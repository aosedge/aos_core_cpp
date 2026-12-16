/*
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <future>
#include <mutex>

#include <gmock/gmock.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <sm/launcher/runtimes/container/runner.hpp>

#include "mocks/containerrunnermock.hpp"
#include "mocks/runnermock.hpp"

using namespace testing;

namespace aos::sm::launcher {

class ContainerRunnerTest : public Test {
public:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override { mRunner.Init(mRunStatusReceiver, mContainerRunnerMock); }

protected:
    RunStatusReceiverMock           mRunStatusReceiver;
    StrictMock<ContainerRunnerMock> mContainerRunnerMock;
    Runner                          mRunner;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ContainerRunnerTest, StartInstance)
{
    RunParameters   params = {{500 * Time::cMilliseconds}, {0}, {0}};
    ContainerStatus status = {"service0", InstanceStateEnum::eActive, {}};
    Error           err    = ErrorEnum::eNone;

    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0")).WillOnce(Return(err));
    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>(status, err)));

    std::vector<ContainerStatus> statuses = {status};
    EXPECT_CALL(mContainerRunnerMock, ListContainers())
        .WillRepeatedly(Return(RetWithError<std::vector<ContainerStatus>>(statuses, err)));

    std::promise<void> updateRunStatusCalled;

    std::vector<RunStatus> expectedInstances {{"service0", InstanceStateEnum::eActive, Error()}};
    EXPECT_CALL(mRunStatusReceiver, UpdateRunStatus(expectedInstances))
        .WillOnce(InvokeWithoutArgs([&updateRunStatusCalled]() {
            updateRunStatusCalled.set_value();
            return true;
        }));

    mRunner.Start();

    const auto expectedRes = RunStatus {"service0", InstanceStateEnum::eActive, ErrorEnum::eNone};

    EXPECT_EQ(mRunner.StartInstance("service0", params), expectedRes);

    EXPECT_TRUE(updateRunStatusCalled.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready);

    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(err));
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0")).WillOnce(Return(err));

    EXPECT_TRUE(mRunner.StopInstance("service0").IsNone());

    mRunner.Stop();
}

TEST_F(ContainerRunnerTest, GetInstanceStatusReportsExitCode)
{
    ContainerStatus status = {"service0", InstanceStateEnum::eFailed, {3}};

    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>(status, ErrorEnum::eNone)));

    auto runStatus = mRunner.GetInstanceStatus("service0");

    EXPECT_EQ(runStatus.mState, InstanceStateEnum::eFailed);
    EXPECT_TRUE(runStatus.mError.Is(ErrorEnum::eFailed));
    EXPECT_STREQ(runStatus.mError.Message(), "container exited with code 3");
}

TEST_F(ContainerRunnerTest, StartContainerFailed)
{
    RunParameters params = {};

    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0")).WillOnce(Return(ErrorEnum::eFailed));

    mRunner.Start();

    const auto expectedRes = RunStatus {"service0", InstanceStateEnum::eFailed, ErrorEnum::eFailed};

    EXPECT_EQ(mRunner.StartInstance("service0", params), expectedRes);

    mRunner.Stop();
}

TEST_F(ContainerRunnerTest, GetContainerStatusFailed)
{
    mRunner.Start();

    RunParameters   params = {};
    ContainerStatus status = {"service0", InstanceStateEnum::eFailed, {1}};
    Error           err    = ErrorEnum::eFailed;

    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0")).WillOnce(Return(Error()));
    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>(status, err)));

    const auto expectedRes = RunStatus {
        "service0", InstanceStateEnum::eFailed, Error(ErrorEnum::eFailed, "failed to get container status")};

    EXPECT_EQ(mRunner.StartInstance("service0", params), expectedRes);

    mRunner.Stop();
}

TEST_F(ContainerRunnerTest, ListContainersFailed)
{
    mRunner.Start();

    RunParameters params = {};

    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0")).WillOnce(Return(ErrorEnum::eFailed));

    const auto expectedRes = RunStatus {"service0", InstanceStateEnum::eFailed, ErrorEnum::eFailed};

    EXPECT_EQ(mRunner.StartInstance("service0", params), expectedRes);

    std::vector<ContainerStatus> statuses = {{"service0", InstanceStateEnum::eFailed, {1}}};

    std::promise<void> listContainersCalled;

    EXPECT_CALL(mContainerRunnerMock, ListContainers())
        .WillOnce(InvokeWithoutArgs([&listContainersCalled, &statuses]() -> RetWithError<std::vector<ContainerStatus>> {
            listContainersCalled.set_value();

            return RetWithError<std::vector<ContainerStatus>>(statuses, Error(ErrorEnum::eFailed));
        }));

    EXPECT_TRUE(listContainersCalled.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready);

    mRunner.Stop();
}

TEST_F(ContainerRunnerTest, RestartOnContainerFailure)
{
    // startInterval=500ms (burst window), restartInterval=0ms, burst=3
    RunParameters params = {{500 * Time::cMilliseconds}, {0}, {3}};

    Error           err          = ErrorEnum::eNone;
    ContainerStatus activeStatus = {"service0", InstanceStateEnum::eActive, {}};
    ContainerStatus failedStatus = {"service0", InstanceStateEnum::eFailed, {}};

    std::promise<void> restartedPromise;
    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0"))
        .WillOnce(Return(err))
        .WillOnce(InvokeWithoutArgs([&restartedPromise, err]() -> Error {
            restartedPromise.set_value();
            return err;
        }));

    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>(activeStatus, err)));

    std::vector<ContainerStatus> activeStatuses = {activeStatus};
    std::vector<ContainerStatus> failedStatuses = {failedStatus};
    EXPECT_CALL(mContainerRunnerMock, ListContainers())
        .WillOnce(Return(RetWithError<std::vector<ContainerStatus>>(activeStatuses, err)))
        .WillOnce(Return(RetWithError<std::vector<ContainerStatus>>(failedStatuses, err)))
        .WillRepeatedly(Return(RetWithError<std::vector<ContainerStatus>>(activeStatuses, err)));

    // RemoveContainer: once from restart logic, once from StopInstance
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0")).Times(2).WillRepeatedly(Return(err));
    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(err));

    EXPECT_CALL(mRunStatusReceiver, UpdateRunStatus(_)).WillRepeatedly(Return(Error()));

    mRunner.Start();

    EXPECT_EQ(mRunner.StartInstance("service0", params).mState, InstanceStateEnum::eActive);

    EXPECT_TRUE(restartedPromise.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);

    EXPECT_TRUE(mRunner.StopInstance("service0").IsNone());

    mRunner.Stop();
}

TEST_F(ContainerRunnerTest, ReportContainerExitStatus)
{
    RunParameters params = {{10 * Time::cSeconds}, {0}, {0}};

    Error           err          = ErrorEnum::eNone;
    ContainerStatus activeStatus = {"service0", InstanceStateEnum::eActive, {}};
    ContainerStatus exitedStatus = {"service0", InstanceStateEnum::eFailed, {1}};
    ContainerStatus oomStatus    = {"service0", InstanceStateEnum::eFailed, {137}, true};

    // Failed containers are restarted in between, which doesn't matter for the reported statuses.
    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0")).WillRepeatedly(Return(err));
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0")).WillRepeatedly(Return(err));
    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>(activeStatus, err)));

    std::vector<ContainerStatus> activeStatuses = {activeStatus};
    std::vector<ContainerStatus> exitedStatuses = {exitedStatus};
    std::vector<ContainerStatus> oomStatuses    = {oomStatus};

    EXPECT_CALL(mContainerRunnerMock, ListContainers())
        .WillOnce(Return(RetWithError<std::vector<ContainerStatus>>(exitedStatuses, err)))
        .WillOnce(Return(RetWithError<std::vector<ContainerStatus>>(activeStatuses, err)))
        .WillRepeatedly(Return(RetWithError<std::vector<ContainerStatus>>(oomStatuses, err)));

    std::vector<std::string> errorMessages;
    std::promise<void>       oomReported;

    EXPECT_CALL(mRunStatusReceiver, UpdateRunStatus(_))
        .WillRepeatedly(Invoke([&errorMessages, &oomReported](const std::vector<RunStatus>& instances) {
            // StopInstance at the end of the test may trigger an empty update before the runner is stopped.
            EXPECT_LE(instances.size(), 1);

            if (!instances.empty() && !instances[0].mError.IsNone()) {
                errorMessages.emplace_back(instances[0].mError.Message());

                if (errorMessages.back() == "container killed by OOM") {
                    oomReported.set_value();
                }
            }

            return Error();
        }));

    mRunner.Start();

    EXPECT_EQ(mRunner.StartInstance("service0", params).mState, InstanceStateEnum::eActive);

    const auto oomReportStatus = oomReported.get_future().wait_for(std::chrono::seconds(5));

    // Stop the runner before a fatal assertion: its thread calls the receiver, which captures locals of this test.
    if (oomReportStatus != std::future_status::ready) {
        mRunner.Stop();
    }

    ASSERT_EQ(oomReportStatus, std::future_status::ready);

    EXPECT_EQ(errorMessages, std::vector<std::string>({"container exited with code 1", "container killed by OOM"}));

    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(err));

    EXPECT_TRUE(mRunner.StopInstance("service0").IsNone());

    mRunner.Stop();
}

TEST_F(ContainerRunnerTest, ReportRunErrorChangeWithoutActiveState)
{
    // A long restart interval keeps the failed container from being restarted while the test runs.
    RunParameters params = {{10 * Time::cSeconds}, {10 * Time::cSeconds}, {0}};

    Error           err          = ErrorEnum::eNone;
    ContainerStatus activeStatus = {"service0", InstanceStateEnum::eActive, {}};
    ContainerStatus exitedStatus = {"service0", InstanceStateEnum::eFailed, {1}};
    ContainerStatus oomStatus    = {"service0", InstanceStateEnum::eFailed, {137}, true};

    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0")).WillRepeatedly(Return(err));
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0")).WillRepeatedly(Return(err));
    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>(activeStatus, err)));

    std::vector<ContainerStatus> exitedStatuses = {exitedStatus};
    std::vector<ContainerStatus> oomStatuses    = {oomStatus};

    // The run error changes from the exit code to the OOM kill without the container becoming active in between.
    EXPECT_CALL(mContainerRunnerMock, ListContainers())
        .WillOnce(Return(RetWithError<std::vector<ContainerStatus>>(exitedStatuses, err)))
        .WillRepeatedly(Return(RetWithError<std::vector<ContainerStatus>>(oomStatuses, err)));

    std::vector<std::string> errorMessages;
    std::promise<void>       oomReported;

    EXPECT_CALL(mRunStatusReceiver, UpdateRunStatus(_))
        .WillRepeatedly(Invoke([&errorMessages, &oomReported](const std::vector<RunStatus>& instances) {
            // StopInstance at the end of the test may trigger an empty update before the runner is stopped.
            EXPECT_LE(instances.size(), 1);

            if (!instances.empty() && !instances[0].mError.IsNone()) {
                EXPECT_EQ(instances[0].mState, InstanceStateEnum::eFailed);

                errorMessages.emplace_back(instances[0].mError.Message());

                if (errorMessages.back() == "container killed by OOM") {
                    oomReported.set_value();
                }
            }

            return Error();
        }));

    mRunner.Start();

    EXPECT_EQ(mRunner.StartInstance("service0", params).mState, InstanceStateEnum::eActive);

    const auto oomReportStatus = oomReported.get_future().wait_for(std::chrono::seconds(5));

    // Stop the runner before a fatal assertion: its thread calls the receiver, which captures locals of this test.
    if (oomReportStatus != std::future_status::ready) {
        mRunner.Stop();
    }

    ASSERT_EQ(oomReportStatus, std::future_status::ready);

    EXPECT_EQ(errorMessages, std::vector<std::string>({"container exited with code 1", "container killed by OOM"}));

    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(err));

    EXPECT_TRUE(mRunner.StopInstance("service0").IsNone());

    mRunner.Stop();
}

TEST_F(ContainerRunnerTest, RestartOnMissingContainer)
{
    // Regression test: if a tracked container disappears from ListContainers() (e.g. removed via
    // `crun delete --force`, or its status file vanishes), it must be treated as failed and restarted,
    // not silently kept in whatever state it last reported.
    RunParameters params = {{500 * Time::cMilliseconds}, {0}, {3}};

    Error           err          = ErrorEnum::eNone;
    ContainerStatus activeStatus = {"service0", InstanceStateEnum::eActive, {}};

    std::promise<void> restartedPromise;
    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0"))
        .WillOnce(Return(err))
        .WillOnce(InvokeWithoutArgs([&restartedPromise, err]() -> Error {
            restartedPromise.set_value();
            return err;
        }));

    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>(activeStatus, err)));

    std::vector<ContainerStatus> activeStatuses  = {activeStatus};
    std::vector<ContainerStatus> missingStatuses = {};
    EXPECT_CALL(mContainerRunnerMock, ListContainers())
        .WillOnce(Return(RetWithError<std::vector<ContainerStatus>>(activeStatuses, err)))
        .WillOnce(Return(RetWithError<std::vector<ContainerStatus>>(missingStatuses, err)))
        .WillRepeatedly(Return(RetWithError<std::vector<ContainerStatus>>(activeStatuses, err)));

    // RemoveContainer: once from restart logic, once from StopInstance
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0")).Times(2).WillRepeatedly(Return(err));
    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(err));

    EXPECT_CALL(mRunStatusReceiver, UpdateRunStatus(_)).WillRepeatedly(Return(Error()));

    mRunner.Start();

    EXPECT_EQ(mRunner.StartInstance("service0", params).mState, InstanceStateEnum::eActive);

    EXPECT_TRUE(restartedPromise.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);

    EXPECT_TRUE(mRunner.StopInstance("service0").IsNone());

    mRunner.Stop();
}

TEST_F(ContainerRunnerTest, StopInstanceWaitsForInFlightRestart)
{
    // Regression test: StopInstance must block while a restart for the same instance is in flight
    // (so the container isn't resurrected right after being stopped), but must NOT deadlock once
    // the restart settles.
    RunParameters params = {{500 * Time::cMilliseconds}, {0}, {0}};

    Error           err          = ErrorEnum::eNone;
    ContainerStatus activeStatus = {"service0", InstanceStateEnum::eActive, {}};
    ContainerStatus failedStatus = {"service0", InstanceStateEnum::eFailed, {}};

    // Exactly 2 StartContainer calls are expected: the initial start and the one restart.
    // If StopInstance let a second restart race in after being asked to stop, this would be
    // called a 3rd time and the strict mock would fail the test.
    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0")).Times(2).WillRepeatedly(Return(err));

    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>(activeStatus, err)));

    std::vector<ContainerStatus> activeStatuses = {activeStatus};
    std::vector<ContainerStatus> failedStatuses = {failedStatus};
    EXPECT_CALL(mContainerRunnerMock, ListContainers())
        .WillOnce(Return(RetWithError<std::vector<ContainerStatus>>(activeStatuses, err)))
        .WillOnce(Return(RetWithError<std::vector<ContainerStatus>>(failedStatuses, err)))
        .WillRepeatedly(Return(RetWithError<std::vector<ContainerStatus>>(activeStatuses, err)));

    std::promise<void>       removeStartedPromise;
    std::promise<void>       proceedPromise;
    std::shared_future<void> proceedFuture = proceedPromise.get_future().share();

    // RemoveContainer: 1st call is the monitor's restart (held open to force the race window),
    // 2nd call is StopInstance's own cleanup.
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0"))
        .WillOnce(InvokeWithoutArgs([&removeStartedPromise, proceedFuture, err]() -> Error {
            removeStartedPromise.set_value();
            proceedFuture.wait();

            return err;
        }))
        .WillOnce(Return(err));

    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(err));

    EXPECT_CALL(mRunStatusReceiver, UpdateRunStatus(_)).WillRepeatedly(Return(Error()));

    mRunner.Start();

    EXPECT_EQ(mRunner.StartInstance("service0", params).mState, InstanceStateEnum::eActive);

    // Wait until the monitor thread is blocked inside the in-flight restart.
    ASSERT_EQ(removeStartedPromise.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    std::promise<Error> stopResultPromise;
    std::thread         stopThread([&]() { stopResultPromise.set_value(mRunner.StopInstance("service0")); });

    auto stopFuture = stopResultPromise.get_future();

    // StopInstance must not complete while the restart is still in flight.
    EXPECT_EQ(stopFuture.wait_for(std::chrono::milliseconds(300)), std::future_status::timeout);

    // Let the in-flight restart finish.
    proceedPromise.set_value();

    // StopInstance must complete promptly afterwards, not deadlock.
    ASSERT_EQ(stopFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    EXPECT_TRUE(stopFuture.get().IsNone());

    stopThread.join();

    mRunner.Stop();
}

TEST_F(ContainerRunnerTest, RestartBurstLimitExceeded)
{
    RunParameters params = {{10 * Time::cSeconds}, {1 * Time::cSeconds}, {1}};

    Error           err          = ErrorEnum::eNone;
    ContainerStatus activeStatus = {"service0", InstanceStateEnum::eActive, {}};
    ContainerStatus failedStatus = {"service0", InstanceStateEnum::eFailed, {}};

    std::promise<void> restartedPromise;

    // StartContainer called exactly twice: initial start + 1 restart (burst=1 blocks further restarts)
    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0"))
        .WillOnce(Return(err))
        .WillOnce(InvokeWithoutArgs([&restartedPromise, err]() -> Error {
            restartedPromise.set_value();
            return err;
        }));

    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>(activeStatus, err)));

    std::vector<ContainerStatus> activeStatuses = {activeStatus};
    std::vector<ContainerStatus> failedStatuses = {failedStatus};
    // Sequence: active → failed(restart) → active → failed(burst exceeded) → active…
    EXPECT_CALL(mContainerRunnerMock, ListContainers())
        .WillRepeatedly(Return(RetWithError<std::vector<ContainerStatus>>(failedStatuses, err)));

    // RemoveContainer: once from restart logic, once from StopInstance
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0")).Times(2).WillRepeatedly(Return(err));
    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(err));

    EXPECT_CALL(mRunStatusReceiver, UpdateRunStatus(_)).WillRepeatedly(Return(Error()));

    mRunner.Start();

    EXPECT_EQ(mRunner.StartInstance("service0", params).mState, InstanceStateEnum::eActive);

    // Wait for the single allowed restart
    EXPECT_TRUE(restartedPromise.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);

    // Allow 3 more monitoring cycles to pass (covering the second failure + burst-limited non-restart)
    sleep(3);

    EXPECT_TRUE(mRunner.StopInstance("service0").IsNone());

    mRunner.Stop();
}

TEST_F(ContainerRunnerTest, GetInstanceStatus)
{
    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>({"service0", InstanceStateEnum::eActive, {}})));
    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service1"))
        .WillOnce(Return(RetWithError<ContainerStatus>({}, ErrorEnum::eNotFound)));

    EXPECT_EQ(
        mRunner.GetInstanceStatus("service0"), (RunStatus {"service0", InstanceStateEnum::eActive, ErrorEnum::eNone}));
    EXPECT_EQ(mRunner.GetInstanceStatus("service1"),
        (RunStatus {"service1", InstanceStateEnum::eFailed, ErrorEnum::eNotFound}));
}

TEST_F(ContainerRunnerTest, WatchInstance)
{
    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>({"service0", InstanceStateEnum::eActive, {}})));
    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service1"))
        .WillOnce(Return(RetWithError<ContainerStatus>({}, ErrorEnum::eFailed)));

    // Watching doesn't start the container, it only takes it under monitoring.
    EXPECT_CALL(mContainerRunnerMock, StartContainer(_)).Times(0);

    EXPECT_EQ(
        mRunner.WatchInstance("service0", {}), (RunStatus {"service0", InstanceStateEnum::eActive, ErrorEnum::eNone}));

    auto status = mRunner.WatchInstance("service1", {});

    EXPECT_EQ(status.mInstanceID, "service1");
    EXPECT_EQ(status.mState, InstanceStateEnum::eFailed);
    EXPECT_TRUE(status.mError.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(status.mError);
}

TEST_F(ContainerRunnerTest, StopInstanceIgnoresMissingContainer)
{
    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(ErrorEnum::eNotFound));
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0")).WillOnce(Return(ErrorEnum::eNotFound));

    auto err = mRunner.StopInstance("service0");
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRunnerTest, StopInstanceReturnsFirstError)
{
    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0")).WillOnce(Return(ErrorEnum::eFailed));

    auto err = mRunner.StopInstance("service0");
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    // Remove is still done when stop fails, but the stop error is reported.
    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(ErrorEnum::eRuntime));
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0")).WillOnce(Return(ErrorEnum::eFailed));

    err = mRunner.StopInstance("service0");
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRunnerTest, StopTwice)
{
    mRunner.Start();

    EXPECT_TRUE(mRunner.Stop().IsNone());
    EXPECT_TRUE(mRunner.Stop().IsNone());
}

// Takes about 1 second: the restart is done by the status poll loop.
TEST_F(ContainerRunnerTest, RestartContinuesOnRemoveAndStartErrors)
{
    RunParameters params = {{500 * Time::cMilliseconds}, {0}, {3}};

    ContainerStatus              activeStatus   = {"service0", InstanceStateEnum::eActive, {}};
    std::vector<ContainerStatus> failedStatuses = {{"service0", InstanceStateEnum::eFailed, {}}};

    std::promise<void> restartedPromise;
    std::once_flag     restartedFlag;

    EXPECT_CALL(mContainerRunnerMock, StartContainer("service0"))
        .WillOnce(Return(ErrorEnum::eNone))
        .WillRepeatedly(InvokeWithoutArgs([&restartedPromise, &restartedFlag]() -> Error {
            std::call_once(restartedFlag, [&restartedPromise]() { restartedPromise.set_value(); });

            return ErrorEnum::eFailed;
        }));
    EXPECT_CALL(mContainerRunnerMock, GetContainerStatus("service0"))
        .WillOnce(Return(RetWithError<ContainerStatus>(activeStatus)));
    EXPECT_CALL(mContainerRunnerMock, ListContainers())
        .WillRepeatedly(Return(RetWithError<std::vector<ContainerStatus>>(failedStatuses)));
    EXPECT_CALL(mContainerRunnerMock, RemoveContainer("service0")).WillRepeatedly(Return(ErrorEnum::eFailed));
    EXPECT_CALL(mContainerRunnerMock, StopContainer("service0")).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mRunStatusReceiver, UpdateRunStatus(_)).WillRepeatedly(Return(Error()));

    mRunner.Start();

    EXPECT_EQ(mRunner.StartInstance("service0", params).mState, InstanceStateEnum::eActive);

    // Restart is still attempted when removing the old container fails.
    EXPECT_EQ(restartedPromise.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    auto err = mRunner.StopInstance("service0");
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    mRunner.Stop();
}

} // namespace aos::sm::launcher
