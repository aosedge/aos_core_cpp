/*
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <algorithm>
#include <cstring>
#include <filesystem>

#include <core/common/tools/logger.hpp>

#include "runner.hpp"

namespace aos::sm::launcher {

/***********************************************************************************************************************
 * Statics
 **********************************************************************************************************************/

namespace {

Error GetContainerError(const ContainerStatus& status)
{
    if (status.mState == InstanceStateEnum::eActive) {
        return ErrorEnum::eNone;
    }

    // The exit code is passed as the error code, so it's reported to the cloud.
    const auto exitCode = status.mExitCode.HasValue() ? *status.mExitCode : 0;

    if (status.mOOMKilled) {
        return Error(ErrorEnum::eFailed, exitCode, "container killed by OOM");
    }

    if (exitCode != 0) {
        return Error(ErrorEnum::eFailed, exitCode, ("container exited with code " + std::to_string(exitCode)).c_str());
    }

    return ErrorEnum::eNone;
}

// Error::operator== compares the error enum only, while all container errors are eFailed: compare messages too, so
// a change of the failure reason, e.g. from an exit code to an OOM kill, is reported.
bool IsSameError(const Error& lhs, const Error& rhs)
{
    return lhs == rhs && std::strcmp(lhs.Message(), rhs.Message()) == 0;
}

} // namespace

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

Error Runner::Init(RunStatusReceiverItf& receiver, ContainerRunnerItf& containerRunner)
{
    mRunStatusReceiver = &receiver;
    mContainerRunner   = &containerRunner;

    return ErrorEnum::eNone;
}

Error Runner::Start()
{
    LOG_DBG() << "Start runner";

    mClosed           = false;
    mMonitoringThread = std::thread(&Runner::MonitorContainers, this);

    return ErrorEnum::eNone;
}

Error Runner::Stop()
{
    {
        std::lock_guard lock {mMutex};

        if (mClosed) {
            return ErrorEnum::eNone;
        }

        LOG_DBG() << "Stop runner";

        mClosed = true;
        mCondVar.notify_all();
    }

    if (mMonitoringThread.joinable()) {
        mMonitoringThread.join();
    }

    return ErrorEnum::eNone;
}

RunStatus Runner::GetInstanceStatus(const std::string& instanceID)
{
    LOG_DBG() << "Get instance status" << Log::Field("instanceID", instanceID.c_str());

    auto [status, err] = mContainerRunner->GetContainerStatus(instanceID);
    if (!err.IsNone()) {
        return {instanceID, InstanceStateEnum::eFailed, err};
    }

    return {instanceID, status.mState, GetContainerError(status)};
}

RunStatus Runner::StartInstance(const std::string& instanceID, const RunParameters& params)
{
    RunStatus status = {};

    status.mInstanceID = instanceID;
    status.mState      = InstanceStateEnum::eFailed;

    auto fixedParams = GetFixedParams(params);

    LOG_DBG() << "Start service instance" << Log::Field("instanceID", instanceID.c_str())
              << Log::Field("startInterval", fixedParams.mStartInterval)
              << Log::Field("startBurst", fixedParams.mStartBurst)
              << Log::Field("restartInterval", fixedParams.mRestartInterval);

    if (status.mError = mContainerRunner->StartContainer(instanceID); !status.mError.IsNone()) {
        return status;
    }

    // Get unit status.
    Tie(status.mState, status.mError) = InitContainerState(instanceID, fixedParams);

    LOG_DBG() << "Start service instance" << Log::Field("instanceID", instanceID.c_str())
              << Log::Field("state", status.mState) << Log::Field("error", status.mError);

    return status;
}

RunStatus Runner::WatchInstance(const std::string& instanceID, const RunParameters& params)
{
    RunStatus status = {};

    status.mInstanceID = instanceID;
    status.mState      = InstanceStateEnum::eFailed;

    auto fixedParams = GetFixedParams(params);

    LOG_DBG() << "Watch service instance" << Log::Field("instanceID", instanceID.c_str())
              << Log::Field("startInterval", fixedParams.mStartInterval)
              << Log::Field("startBurst", fixedParams.mStartBurst)
              << Log::Field("restartInterval", fixedParams.mRestartInterval);

    Tie(status.mState, status.mError) = InitContainerState(instanceID, fixedParams);

    LOG_DBG() << "Watch instance" << Log::Field("instanceID", instanceID.c_str()) << Log::Field("state", status.mState)
              << Log::Field("error", status.mError);

    return status;
}

Error Runner::StopInstance(const std::string& instanceID)
{
    LOG_DBG() << "Stop instance" << Log::Field("instanceID", instanceID.c_str());

    {
        std::unique_lock lock {mMutex};

        mCondVar.wait(lock, [this, &instanceID]() {
            return mClosed || mInstancesToRestart.find(instanceID) == mInstancesToRestart.end();
        });

        (void)mRunningContainers.erase(instanceID);
    }

    auto err = mContainerRunner->StopContainer(instanceID);
    if (err.Is(ErrorEnum::eNotFound)) {
        LOG_DBG() << "Process not found" << Log::Field("instanceID", instanceID.c_str());

        err = ErrorEnum::eNone;
    }

    if (auto removeErr = mContainerRunner->RemoveContainer(instanceID);
        !removeErr.IsNone() && !removeErr.Is(ErrorEnum::eNotFound) && err.IsNone()) {
        err = removeErr;
    }

    return err;
}

/***********************************************************************************************************************
 * Private
 **********************************************************************************************************************/

bool Runner::SyncStates()
{
    auto [currentStates, err] = mContainerRunner->ListContainers();
    if (!err.IsNone()) {
        LOG_ERR() << "List containers failed" << Log::Field(err);

        return false;
    }

    bool       stateChanged = false;
    const auto now          = Time::Now();

    for (auto& stored : mRunningContainers) {
        auto currentIt = std::find_if(currentStates.begin(), currentStates.end(),
            [&stored](const ContainerStatus& status) { return status.mInstanceID == stored.first; });

        auto& storedData = stored.second;

        InstanceState newState = InstanceStateEnum::eFailed;
        Error         newError;

        if (currentIt != currentStates.end()) {
            newState = currentIt->mState;
            newError = GetContainerError(*currentIt);
        } else {
            LOG_WRN() << "Unknown container" << Log::Field("id", stored.first.c_str());
        }

        if (newState != storedData.mRunState || !IsSameError(newError, storedData.mRunError)) {
            stateChanged = true;
        }

        storedData.mRunState = newState;
        storedData.mRunError = newError;

        if (newState == InstanceStateEnum::eActive || storedData.mExceedsBurstLimit) {
            storedData.mNextRestartAt.reset();

            continue;
        }

        if (!storedData.mNextRestartAt) {
            const auto restartMs = storedData.mParams.mRestartInterval.GetValue().Milliseconds();

            storedData.mNextRestartAt = now.Add(restartMs);

            LOG_DBG() << "Container is not active, scheduling restart" << Log::Field("instanceID", stored.first.c_str())
                      << Log::Field("restartInterval", restartMs);
        }
    }

    return stateChanged;
}

void Runner::SetInstancesToRestart()
{
    const auto now = Time::Now();

    mInstancesToRestart.clear();

    for (auto& [instanceID, runningState] : mRunningContainers) {
        if (!runningState.mNextRestartAt.has_value() || now < *runningState.mNextRestartAt) {
            continue;
        }

        runningState.mNextRestartAt.reset();

        if (now < runningState.mFirstStartTime.Add(*runningState.mParams.mStartInterval)) {
            LOG_DBG() << "Restart burst detected" << Log::Field("instanceID", instanceID.c_str())
                      << Log::Field("restartCount", runningState.mRestartCount);

            if (const auto burst = runningState.mParams.mStartBurst.GetValue();
                burst > 0 && runningState.mRestartCount >= burst) {
                LOG_ERR() << "Restart burst limit exceeded, stopping restart attempts"
                          << Log::Field("instanceID", instanceID.c_str());

                runningState.mExceedsBurstLimit = true;

                continue;
            }

            ++runningState.mRestartCount;
        }

        (void)mInstancesToRestart.insert(instanceID);
    }
}

void Runner::MonitorContainers()
{
    while (!mClosed) {
        std::optional<std::vector<RunStatus>> runStatusUpdate;

        {
            std::unique_lock lock {mMutex};

            if (mCondVar.wait_for(lock, cStatusPollPeriod, [this]() { return mClosed; })) {
                return;
            }

            if (const auto stateChanged = SyncStates();
                stateChanged || mRunningContainers.size() != mRunningInstances.size()) {
                runStatusUpdate = GetRunningInstances();
            }

            SetInstancesToRestart();
        }

        if (runStatusUpdate) {
            if (auto err = mRunStatusReceiver->UpdateRunStatus(*runStatusUpdate); !err.IsNone()) {
                LOG_ERR() << "Failed to update run status" << Log::Field(err);
            }
        }

        RestartInstances();
    }
}

std::vector<RunStatus>& Runner::GetRunningInstances() const
{
    mRunningInstances.clear();

    (void)std::transform(mRunningContainers.begin(), mRunningContainers.end(), std::back_inserter(mRunningInstances),
        [](const auto& unit) {
            return RunStatus {unit.first, unit.second.mRunState, unit.second.mRunError};
        });

    return mRunningInstances;
}

RunParameters Runner::GetFixedParams(const RunParameters& params) const
{
    RunParameters fixedParams = params;

    if (!params.mStartInterval.HasValue()) {
        fixedParams.mStartInterval = cDefaultStartInterval;
    }

    if (!params.mStartBurst.HasValue()) {
        fixedParams.mStartBurst = cDefaultStartBurst;
    }

    if (!params.mRestartInterval.HasValue()) {
        fixedParams.mRestartInterval = cDefaultRestartInterval;
    }

    return fixedParams;
}

RetWithError<InstanceState> Runner::InitContainerState(const std::string& instanceID, const RunParameters& params)
{
    auto [status, err] = mContainerRunner->GetContainerStatus(instanceID);
    if (!err.IsNone()) {
        return {InstanceStateEnum::eFailed, AOS_ERROR_WRAP(Error(err, "failed to get container status"))};
    }

    const auto runError = GetContainerError(status);

    {
        std::unique_lock lock {mMutex};

        auto& runningUnit     = mRunningContainers[instanceID];
        runningUnit.mRunState = status.mState;
        runningUnit.mRunError = runError;
        runningUnit.mParams   = params;
    }

    return {status.mState, runError};
}

void Runner::RestartInstances()
{
    if (mInstancesToRestart.empty()) {
        return;
    }

    for (const auto& instanceID : mInstancesToRestart) {
        LOG_DBG() << "Restarting container" << Log::Field("instanceID", instanceID.c_str());

        if (auto err = mContainerRunner->RemoveContainer(instanceID); !err.IsNone()) {
            LOG_WRN() << "Failed to remove container" << Log::Field("instanceID", instanceID.c_str())
                      << Log::Field(err);
        }

        if (auto err = mContainerRunner->StartContainer(instanceID); !err.IsNone()) {
            LOG_ERR() << "Failed to restart container" << Log::Field("instanceID", instanceID.c_str())
                      << Log::Field(err);
        }
    }

    {
        std::lock_guard lock {mMutex};

        mInstancesToRestart.clear();
    }

    mCondVar.notify_all();
}

} // namespace aos::sm::launcher
