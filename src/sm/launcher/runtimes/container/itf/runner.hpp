/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_SM_LAUNCHER_RUNTIMES_CONTAINER_ITF_RUNNER_HPP_
#define AOS_SM_LAUNCHER_RUNTIMES_CONTAINER_ITF_RUNNER_HPP_

#include <cstring>
#include <string>

#include <core/common/types/instance.hpp>

#include "containerrunner.hpp"

namespace aos::sm::launcher {

/**
 * Instance run status.
 */
struct RunStatus {
    std::string   mInstanceID;
    InstanceState mState;
    Error         mError;

    /**
     * Compares run statuses.
     *
     * @param lhs run status.
     * @param rhs run status to compare.
     * @return bool.
     */
    friend bool operator==(const RunStatus& lhs, const RunStatus& rhs)
    {
        // Error::operator== compares the error enum only: compare messages too, so a change of the failure reason,
        // e.g. from an exit code to an OOM kill, isn't lost.
        return lhs.mInstanceID == rhs.mInstanceID && lhs.mState == rhs.mState && lhs.mError == rhs.mError
            && std::strcmp(lhs.mError.Message(), rhs.mError.Message()) == 0;
    }

    /**
     * Compares run statuses.
     *
     * @param lhs run status.
     * @param rhs run status to compare.
     * @return bool.
     */
    friend bool operator!=(const RunStatus& lhs, const RunStatus& rhs) { return !(lhs == rhs); }
};

/**
 * Instance run status receiver interface.
 */
class RunStatusReceiverItf {
public:
    /**
     * Destructs run status receiver interface.
     */
    virtual ~RunStatusReceiverItf() = default;

    /**
     * Updates run instances status.
     *
     * @param instances instances state.
     * @return Error.
     */
    virtual Error UpdateRunStatus(const std::vector<RunStatus>& instances) = 0;
};

/**
 * Runner interface.
 */
class RunnerItf {
public:
    /**
     * Destructor.
     */
    virtual ~RunnerItf() = default;

    /**
     * Initializes runner.
     *
     * @param receiver run status receiver.
     * @param containerRunner container runner.
     * @return Error.
     */
    virtual Error Init(RunStatusReceiverItf& receiver, ContainerRunnerItf& containerRunner) = 0;

    /**
     * Starts runner.
     *
     * @return Error.
     */
    virtual Error Start() = 0;

    /**
     * Stops runner.
     *
     * @return Error.
     */
    virtual Error Stop() = 0;

    /**
     * Returns instance status.
     *
     * @param instanceID instance ID.
     * @return RunStatus.
     */
    virtual RunStatus GetInstanceStatus(const std::string& instanceID) = 0;

    /**
     * Starts instance.
     *
     * @param instanceID instance ID.
     * @param runParams runtime parameters.
     * @return RunStatus.
     */
    virtual RunStatus StartInstance(const std::string& instanceID, const RunParameters& runParams) = 0;

    /**
     * Starts watching an already running instance.
     *
     * @param instanceID instance ID.
     * @param runParams runtime parameters.
     * @return RunStatus.
     */
    virtual RunStatus WatchInstance(const std::string& instanceID, const RunParameters& runParams) = 0;

    /**
     * Stops instance.
     *
     * @param instanceID instance ID.
     * @return Error.
     */
    virtual Error StopInstance(const std::string& instanceID) = 0;
};

} // namespace aos::sm::launcher

#endif
