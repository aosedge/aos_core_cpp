/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <future>
#include <stdexcept>

#include <gtest/gtest.h>

#include <core/common/tests/mocks/currentnodeinfoprovidermock.hpp>
#include <core/common/tests/mocks/iteminfoprovidermock.hpp>
#include <core/common/tests/mocks/ocispecmock.hpp>
#include <core/common/tests/mocks/permhandlermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>
#include <core/sm/tests/mocks/instanceidprovidermock.hpp>
#include <core/sm/tests/mocks/instancestatusreceivermock.hpp>
#include <core/sm/tests/mocks/networkmanagermock.hpp>
#include <core/sm/tests/mocks/resourcemanagermock.hpp>

#include <sm/launcher/runtimes/container/container.hpp>
#include <sm/tests/mocks/systemdconnmock.hpp>

#include "mocks/containerrunnermock.hpp"
#include "mocks/filesystemmock.hpp"
#include "mocks/monitoringmock.hpp"
#include "mocks/runnermock.hpp"

using namespace testing;

namespace aos::sm::launcher {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

NodeInfo CreateNodeInfo()
{
    NodeInfo nodeInfo;

    nodeInfo.mNodeID     = "node0";
    nodeInfo.mOSInfo.mOS = "linux";
    nodeInfo.mMaxDMIPS   = 10000;
    nodeInfo.mCPUs.EmplaceBack(CPUInfo {"amd64", 4, 2500, {}, {}});

    nodeInfo.mCPUs.EmplaceBack();
    nodeInfo.mCPUs.Back().mArchInfo.mArchitecture = "amd64";

    return nodeInfo;
}

std::string CreateInstanceID(const InstanceIdent& instanceIdent)
{
    auto idStr = std::string(instanceIdent.mItemID.CStr()) + ":" + std::string(instanceIdent.mSubjectID.CStr()) + ":"
        + std::to_string(instanceIdent.mInstance);

    return common::utils::NameUUID(idStr);
}

Error CheckMount(const oci::RuntimeConfig& runtimeConfig, const Mount& mount)
{
    if (auto it = std::find(runtimeConfig.mMounts.begin(), runtimeConfig.mMounts.end(), mount);
        it == runtimeConfig.mMounts.end()) {
        return ErrorEnum::eNotFound;
    }

    return ErrorEnum::eNone;
}

Error CheckNameSpace(const oci::RuntimeConfig& runtimeConfig, const oci::LinuxNamespace& ns)
{
    if (auto it = std::find(runtimeConfig.mLinux->mNamespaces.begin(), runtimeConfig.mLinux->mNamespaces.end(), ns);
        it == runtimeConfig.mLinux->mNamespaces.end()) {
        return ErrorEnum::eNotFound;
    }

    return ErrorEnum::eNone;
}

Error CheckEnvVar(const oci::RuntimeConfig& runtimeConfig, const std::string& envVar)
{
    if (auto it = std::find(runtimeConfig.mProcess->mEnv.begin(), runtimeConfig.mProcess->mEnv.end(), envVar.c_str());
        it == runtimeConfig.mProcess->mEnv.end()) {
        return ErrorEnum::eNotFound;
    }

    return ErrorEnum::eNone;
}

Error CheckRLimits(const oci::RuntimeConfig& runtimeConfig, const oci::POSIXRlimit& rLimit)
{
    auto it = std::find(runtimeConfig.mProcess->mRlimits.begin(), runtimeConfig.mProcess->mRlimits.end(), rLimit);
    if (it == runtimeConfig.mProcess->mRlimits.end()) {
        return ErrorEnum::eNotFound;
    }

    return ErrorEnum::eNone;
}

Error CheckAdditionalGID(const oci::RuntimeConfig& runtimeConfig, gid_t gid)
{
    if (auto it = std::find(runtimeConfig.mProcess->mUser.mAdditionalGIDs.begin(),
            runtimeConfig.mProcess->mUser.mAdditionalGIDs.end(), gid);
        it == runtimeConfig.mProcess->mUser.mAdditionalGIDs.end()) {
        return ErrorEnum::eNotFound;
    }

    return ErrorEnum::eNone;
}

Error CheckLinuxDevice(
    const oci::RuntimeConfig& runtimeConfig, const oci::LinuxDevice& device, const std::string& permissions)
{
    if (auto it = std::find(runtimeConfig.mLinux->mDevices.begin(), runtimeConfig.mLinux->mDevices.end(), device);
        it == runtimeConfig.mLinux->mDevices.end()) {
        return ErrorEnum::eNotFound;
    }

    auto it = std::find_if(runtimeConfig.mLinux->mResources->mDevices.begin(),
        runtimeConfig.mLinux->mResources->mDevices.end(), [&device](const oci::LinuxDeviceCgroup& cgroupDevice) {
            return cgroupDevice.mType == device.mType && cgroupDevice.mMajor == device.mMajor
                && cgroupDevice.mMinor == device.mMinor;
        });
    if (it == runtimeConfig.mLinux->mResources->mDevices.end()) {
        return ErrorEnum::eNotFound;
    }

    if (!it->mAllow) {
        return ErrorEnum::eFailed;
    }

    if (it->mAccess != permissions.c_str()) {
        return ErrorEnum::eFailed;
    }

    return ErrorEnum::eNone;
}

void CreateInstanceStatus(InstanceStatus& instanceStatus, const InstanceInfo& instanceInfo, InstanceStateEnum state,
    const Error& error = ErrorEnum::eNone)
{
    static_cast<InstanceIdent&>(instanceStatus) = instanceInfo;
    instanceStatus.mState                       = state;
    instanceStatus.mError                       = error;
}

std::vector<PartitionInfo> CreatePartitionsInfos(const InstanceInfo& instanceInfo)
{
    std::vector<PartitionInfo> partitions;

    if (!instanceInfo.mStoragePath.IsEmpty()) {
        auto storagePart = std::make_unique<PartitionInfo>();

        storagePart->mName = "storages";
        storagePart->mTypes.EmplaceBack(storagePart->mName);
        storagePart->mPath = (std::string("/var/aos/workdir/storages/") + instanceInfo.mStoragePath.CStr()).c_str();

        partitions.push_back(*storagePart);
    }

    if (!instanceInfo.mStatePath.IsEmpty()) {
        auto statePart = std::make_unique<PartitionInfo>();

        statePart->mName = "states";
        statePart->mTypes.EmplaceBack(statePart->mName);
        statePart->mPath = (std::string("/var/aos/workdir/states/") + instanceInfo.mStatePath.CStr()).c_str();

        partitions.push_back(*statePart);
    }

    return partitions;
}

InstanceInfo CreateInstanceInfo()
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;

    return instance;
}

} // namespace

/***********************************************************************************************************************
 * Structs
 **********************************************************************************************************************/

class TestRuntime : public ContainerRuntime {
public:
    std::shared_ptr<NiceMock<RunnerMock>>          mRunner          = std::make_shared<NiceMock<RunnerMock>>();
    std::shared_ptr<NiceMock<FileSystemMock>>      mFileSystem      = std::make_shared<NiceMock<FileSystemMock>>();
    std::shared_ptr<NiceMock<MonitoringMock>>      mMonitoring      = std::make_shared<NiceMock<MonitoringMock>>();
    std::shared_ptr<NiceMock<ContainerRunnerMock>> mContainerRunner = std::make_shared<NiceMock<ContainerRunnerMock>>();

private:
    std::shared_ptr<RunnerItf>          CreateRunner() override { return mRunner; }
    std::shared_ptr<FileSystemItf>      CreateFileSystem() override { return mFileSystem; }
    std::shared_ptr<MonitoringItf>      CreateMonitoring() override { return mMonitoring; }
    std::shared_ptr<ContainerRunnerItf> CreateContainerRunner(
        const ContainerConfig&, sm::utils::SystemdConnItf&) override
    {
        return mContainerRunner;
    }
};

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class ContainerRuntimeTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        RuntimeConfig config = {"container", "runc", false, "/var/aos/workdir", nullptr};

        mNodeInfo = CreateNodeInfo();

        EXPECT_CALL(mCurrentNodeInfoProviderMock, GetCurrentNodeInfo(_))
            .WillRepeatedly(DoAll(SetArgReferee<0>(mNodeInfo), Return(ErrorEnum::eNone)));
        EXPECT_CALL(*mRuntime.mFileSystem, CreateHostFSWhiteouts(_, _)).WillOnce(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mRuntime.mRunner, Init)
            .WillOnce(Invoke([&](RunStatusReceiverItf& runStatusReceiver, ContainerRunnerItf&) {
                mRunStatusReceiver = &runStatusReceiver;

                return ErrorEnum::eNone;
            }));

        EXPECT_CALL(mInstanceIDProviderMock, GetInstanceID(_, _))
            .WillRepeatedly(Invoke([](const InstanceIdent& ident, String& instanceID) {
                auto idStr = std::string(ident.mItemID.CStr()) + ":" + std::string(ident.mSubjectID.CStr()) + ":"
                    + std::to_string(ident.mInstance);
                instanceID = common::utils::NameUUID(idStr).c_str();

                return ErrorEnum::eNone;
            }));

        EXPECT_CALL(mNetworkManagerMock, GetNetnsPath(_))
            .WillRepeatedly(Return(RetWithError<StaticString<cFilePathLen>> {"/netns/path"}));
        EXPECT_CALL(*mRuntime.mFileSystem, PrepareNetworkDir(_)).WillRepeatedly(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mRuntime.mFileSystem, WriteFile(_, _)).WillRepeatedly(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mRuntime.mFileSystem, PathExists(_)).WillRepeatedly(Return(true));

        auto err = mRuntime.Init(config, mCurrentNodeInfoProviderMock, mItemInfoProviderMock, mNetworkManagerMock,
            mPermHandlerMock, mResourceInfoProviderMock, mOCISpecMock, mInstanceStatusReceiverMock,
            mInstanceIDProviderMock, mSystemdConnMock);
        ASSERT_TRUE(err.IsNone()) << "Failed to init runtime: " << tests::utils::ErrorToStr(err);

        err = mRuntime.Start();
        ASSERT_TRUE(err.IsNone()) << "Failed to start runtime: " << tests::utils::ErrorToStr(err);
    }

    void TearDown() override
    {
        auto err = mRuntime.Stop();
        ASSERT_TRUE(err.IsNone()) << "Failed to stop runtime: " << tests::utils::ErrorToStr(err);
    }

    TestRuntime                                          mRuntime;
    NodeInfo                                             mNodeInfo;
    NiceMock<iamclient::CurrentNodeInfoProviderMock>     mCurrentNodeInfoProviderMock;
    NiceMock<common::imagemanager::ItemInfoProviderMock> mItemInfoProviderMock;
    NiceMock<networkmanager::NetworkManagerMock>         mNetworkManagerMock;
    NiceMock<iamclient::PermHandlerMock>                 mPermHandlerMock;
    NiceMock<resourcemanager::ResourceInfoProviderMock>  mResourceInfoProviderMock;
    NiceMock<oci::OCISpecMock>                           mOCISpecMock;
    NiceMock<InstanceStatusReceiverMock>                 mInstanceStatusReceiverMock;
    RunStatusReceiverItf*                                mRunStatusReceiver {};
    NiceMock<launcher::InstanceIDProviderMock>           mInstanceIDProviderMock;
    NiceMock<sm::utils::SystemdConnMock>                 mSystemdConnMock;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ContainerRuntimeTest, InitInstances)
{
    InstanceInfo activeInstance;

    activeInstance.mItemID    = "item0";
    activeInstance.mSubjectID = "subject0";
    activeInstance.mInstance  = 0;

    InstanceInfo inactiveInstance;

    inactiveInstance.mItemID    = "item1";
    inactiveInstance.mSubjectID = "subject1";
    inactiveInstance.mInstance  = 1;

    auto activeID   = CreateInstanceID(static_cast<const InstanceIdent&>(activeInstance));
    auto inactiveID = CreateInstanceID(static_cast<const InstanceIdent&>(inactiveInstance));
    auto unknownID  = std::string("unknown-instance");

    EXPECT_CALL(*mRuntime.mFileSystem, ListDir(_)).WillOnce(Invoke([&](const std::string&) {
        std::vector<std::string> instances = {activeID, inactiveID, unknownID};

        return RetWithError<std::vector<std::string>> {instances, ErrorEnum::eNone};
    }));

    EXPECT_CALL(*mRuntime.mRunner, GetInstanceStatus(activeID))
        .WillOnce(Return(RunStatus {activeID, InstanceStateEnum::eActive, ErrorEnum::eNone}));
    EXPECT_CALL(*mRuntime.mRunner, WatchInstance(activeID, _))
        .WillOnce(Return(RunStatus {activeID, InstanceStateEnum::eActive, ErrorEnum::eNone}));

    // activeInstance is in the init list and active, so it must be kept running, not stopped.
    EXPECT_CALL(*mRuntime.mRunner, StopInstance(activeID)).Times(0);

    EXPECT_CALL(*mRuntime.mRunner, GetInstanceStatus(inactiveID))
        .WillOnce(Return(RunStatus {inactiveID, InstanceStateEnum::eInactive, ErrorEnum::eNone}));
    EXPECT_CALL(*mRuntime.mRunner, StopInstance(inactiveID)).WillOnce(Return(ErrorEnum::eNone));

    // unknownID is not present in the init list, so it must be stopped without querying its state.
    EXPECT_CALL(*mRuntime.mRunner, GetInstanceStatus(unknownID)).Times(0);
    EXPECT_CALL(*mRuntime.mRunner, StopInstance(unknownID)).WillOnce(Return(ErrorEnum::eNone));

    InstanceInfo instancesInfoArray[] = {activeInstance, inactiveInstance};

    Array<InstanceInfo> instancesInfo(instancesInfoArray, 2);

    auto err = mRuntime.InitInstances(instancesInfo);
    ASSERT_TRUE(err.IsNone()) << "Failed to init instances: " << tests::utils::ErrorToStr(err);

    // activeInstance must be registered as a current instance after init.

    std::vector<std::string> instanceIDs;

    err = mRuntime.GetInstanceIDs(LogFilter(), instanceIDs);
    ASSERT_TRUE(err.IsNone()) << "Failed to get instance IDs: " << tests::utils::ErrorToStr(err);

    EXPECT_THAT(instanceIDs, ElementsAre(activeID));
}

TEST_F(ContainerRuntimeTest, InitInstancesListDirError)
{
    EXPECT_CALL(*mRuntime.mFileSystem, ListDir(_))
        .WillOnce(Return(RetWithError<std::vector<std::string>> {{}, ErrorEnum::eFailed}));

    Array<InstanceInfo> instancesInfo;

    auto err = mRuntime.InitInstances(instancesInfo);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << "Unexpected error: " << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, InitInstancesActivateFailure)
{
    InstanceInfo failingInstance;

    failingInstance.mItemID    = "item0";
    failingInstance.mSubjectID = "subject0";
    failingInstance.mInstance  = 0;

    auto failingID = CreateInstanceID(static_cast<const InstanceIdent&>(failingInstance));

    EXPECT_CALL(*mRuntime.mFileSystem, ListDir(_)).WillOnce(Invoke([&](const std::string&) {
        std::vector<std::string> instances = {failingID};

        return RetWithError<std::vector<std::string>> {instances, ErrorEnum::eNone};
    }));

    EXPECT_CALL(*mRuntime.mRunner, GetInstanceStatus(failingID))
        .WillOnce(Return(RunStatus {failingID, InstanceStateEnum::eActive, ErrorEnum::eNone}));

    // Activation fails, so the instance must be stopped instead of kept and registered.
    EXPECT_CALL(*mRuntime.mRunner, WatchInstance(failingID, _))
        .WillOnce(Return(RunStatus {failingID, InstanceStateEnum::eFailed, ErrorEnum::eFailed}));
    EXPECT_CALL(*mRuntime.mRunner, StopInstance(failingID)).WillOnce(Return(ErrorEnum::eNone));

    InstanceInfo instancesInfoArray[] = {failingInstance};

    Array<InstanceInfo> instancesInfo(instancesInfoArray, 1);

    auto err = mRuntime.InitInstances(instancesInfo);
    ASSERT_TRUE(err.IsNone()) << "Failed to init instances: " << tests::utils::ErrorToStr(err);

    std::vector<std::string> instanceIDs;

    err = mRuntime.GetInstanceIDs(LogFilter(), instanceIDs);
    ASSERT_TRUE(err.IsNone()) << "Failed to get instance IDs: " << tests::utils::ErrorToStr(err);

    EXPECT_THAT(instanceIDs, IsEmpty());
}

TEST_F(ContainerRuntimeTest, StartInstance)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;

    auto instanceID = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status     = std::make_unique<InstanceStatus>();

    auto receivedStatus1 = std::make_unique<InstanceStatus>();
    auto receivedStatus2 = std::make_unique<InstanceStatus>();

    CreateInstanceStatus(*receivedStatus1, instance, InstanceStateEnum::eActivating);
    CreateInstanceStatus(*receivedStatus2, instance, InstanceStateEnum::eActive);

    EXPECT_CALL(
        mInstanceStatusReceiverMock, OnInstancesStatusesReceived(Array<InstanceStatus>(receivedStatus1.get(), 1)))
        .Times(1);
    EXPECT_CALL(
        mInstanceStatusReceiverMock, OnInstancesStatusesReceived(Array<InstanceStatus>(receivedStatus2.get(), 1)))
        .Times(1);
    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
        .WillOnce(Return(RunStatus {"", InstanceStateEnum::eActive, ErrorEnum::eNone}));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(status->mState, InstanceStateEnum::eActive);

    // Start the same instance again

    err = mRuntime.StartInstance(instance, *status);
    EXPECT_TRUE(err.Is(ErrorEnum::eAlreadyExist)) << "Unexpected error: " << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, StopInstance)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;

    auto instanceID = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status     = std::make_unique<InstanceStatus>();

    auto receivedStatus = std::make_unique<InstanceStatus>();

    CreateInstanceStatus(*receivedStatus, instance, InstanceStateEnum::eInactive);

    EXPECT_CALL(mOCISpecMock, LoadImageManifest(_, _)).WillOnce(Invoke([](const String&, oci::ImageManifest& manifest) {
        manifest.mItemConfig.EmplaceValue();

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mOCISpecMock, LoadItemConfig(_, _)).WillOnce(Invoke([](const String&, oci::ItemConfig& config) {
        config.mPermissions.EmplaceBack(FunctionServicePermissions {"kuksa", {}});

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mNetworkManagerMock, GetNetnsPath(_))
        .WillOnce(Return(RetWithError<StaticString<cFilePathLen>> {"/netns/path"}));
    EXPECT_CALL(mPermHandlerMock, RegisterInstance(_, _))
        .WillOnce(Return(RetWithError<StaticString<cSecretLen>> {"instance-secret"}));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mRuntime.mRunner, StopInstance(instanceID)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mPermHandlerMock, UnregisterInstance(instance)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mRuntime.mFileSystem, UmountServiceRootFS(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mRuntime.mFileSystem, RemoveAll(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(
        mInstanceStatusReceiverMock, OnInstancesStatusesReceived(Array<InstanceStatus>(receivedStatus.get(), 1)))
        .Times(1);

    err = mRuntime.StopInstance(static_cast<const InstanceIdent&>(instance), *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to stop instance: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(status->mState, InstanceStateEnum::eInactive);

    // Stop the same instance again

    err = mRuntime.StopInstance(static_cast<const InstanceIdent&>(instance), *status);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << "Unexpected error: " << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, UpdateInstanceStatus)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;

    auto instanceID     = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status         = std::make_unique<InstanceStatus>();
    auto receivedStatus = std::make_unique<InstanceStatus>();

    CreateInstanceStatus(*receivedStatus, instance, InstanceStateEnum::eFailed, ErrorEnum::eFailed);

    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
        .WillOnce(Return(RunStatus {"", InstanceStateEnum::eActive, ErrorEnum::eNone}));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // Check update status

    EXPECT_CALL(
        mInstanceStatusReceiverMock, OnInstancesStatusesReceived(Array<InstanceStatus>(receivedStatus.get(), 1)))
        .Times(1);

    mRunStatusReceiver->UpdateRunStatus(
        std::vector<RunStatus> {RunStatus {instanceID, InstanceStateEnum::eFailed, ErrorEnum::eFailed}});
}

TEST_F(ContainerRuntimeTest, UpdateInstanceStatusOnRunErrorChange)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;

    auto instanceID = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status     = std::make_unique<InstanceStatus>();

    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
        .WillOnce(Return(RunStatus {"", InstanceStateEnum::eActive, ErrorEnum::eNone}));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // The run error changes from the exit code to the OOM kill while the instance stays failed: both are reported,
    // while repeating the same run status isn't.

    std::vector<std::string> errorMessages;

    EXPECT_CALL(mInstanceStatusReceiverMock, OnInstancesStatusesReceived(_))
        .Times(2)
        .WillRepeatedly(Invoke([&errorMessages](const Array<InstanceStatus>& statuses) -> Error {
            EXPECT_EQ(statuses.Size(), 1);

            if (!statuses.IsEmpty()) {
                errorMessages.emplace_back(statuses[0].mError.Message());
            }

            return ErrorEnum::eNone;
        }));

    const auto exitedStatus = RunStatus {
        instanceID, InstanceStateEnum::eFailed, Error(ErrorEnum::eFailed, 1, "container exited with code 1")};
    const auto oomStatus
        = RunStatus {instanceID, InstanceStateEnum::eFailed, Error(ErrorEnum::eFailed, 137, "container killed by OOM")};

    mRunStatusReceiver->UpdateRunStatus(std::vector<RunStatus> {exitedStatus});
    mRunStatusReceiver->UpdateRunStatus(std::vector<RunStatus> {oomStatus});
    mRunStatusReceiver->UpdateRunStatus(std::vector<RunStatus> {oomStatus});

    EXPECT_EQ(errorMessages, std::vector<std::string>({"container exited with code 1", "container killed by OOM"}));
}

TEST_F(ContainerRuntimeTest, UpdateRunStatusReleasesLockBeforeCallback)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;

    auto instanceID = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status     = std::make_unique<InstanceStatus>();

    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
        .WillOnce(Return(RunStatus {"", InstanceStateEnum::eActive, ErrorEnum::eNone}));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // Inside OnInstancesStatusesReceived, call GetInstanceMonitoringData which also acquires mMutex.
    // If mMutex is still held during the callback (AB/BA deadlock regression), this deadlocks.
    EXPECT_CALL(*mRuntime.mMonitoring, GetInstanceMonitoringData(instanceID, _)).WillOnce(Return(ErrorEnum::eNone));

    std::promise<void> callbackCalledPromise;

    EXPECT_CALL(mInstanceStatusReceiverMock, OnInstancesStatusesReceived(_))
        .WillOnce(Invoke([&](const Array<InstanceStatus>&) -> Error {
            monitoring::InstanceMonitoringData monitoringData;

            auto callErr
                = mRuntime.GetInstanceMonitoringData(static_cast<const InstanceIdent&>(instance), monitoringData);
            EXPECT_TRUE(callErr.IsNone()) << tests::utils::ErrorToStr(callErr);

            callbackCalledPromise.set_value();

            return ErrorEnum::eNone;
        }));

    auto asyncUpdateRunStatus = std::async(std::launch::async, [&]() {
        mRunStatusReceiver->UpdateRunStatus(
            std::vector<RunStatus> {RunStatus {instanceID, InstanceStateEnum::eFailed, ErrorEnum::eFailed}});
    });

    ASSERT_EQ(callbackCalledPromise.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready)
        << "Callback was not called within timeout, possible deadlock";

    asyncUpdateRunStatus.get();
}

TEST_F(ContainerRuntimeTest, RuntimeConfig)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;

    auto instanceID    = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status        = std::make_unique<InstanceStatus>();
    auto runtimeConfig = std::make_unique<oci::RuntimeConfig>();

    EXPECT_CALL(mOCISpecMock, SaveRuntimeConfig(_, _))
        .WillOnce(Invoke([&runtimeConfig](const String&, const oci::RuntimeConfig& config) {
            *runtimeConfig = config;

            return ErrorEnum::eNone;
        }));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // Check process

    ASSERT_TRUE(runtimeConfig->mProcess.HasValue());
    EXPECT_FALSE(runtimeConfig->mProcess->mTerminal);
    EXPECT_EQ(runtimeConfig->mProcess->mUser.mUID, instance.mUID);
    EXPECT_EQ(runtimeConfig->mProcess->mUser.mGID, instance.mGID);

    // Check cgroups path

    ASSERT_TRUE(runtimeConfig->mLinux.HasValue());
    EXPECT_EQ(runtimeConfig->mLinux->mCgroupsPath,
        ("/system.slice/system-aos.slice/system-aos-service.slice/" + instanceID).c_str());

    // Check root

    ASSERT_TRUE(runtimeConfig->mRoot.HasValue());
    EXPECT_EQ(runtimeConfig->mRoot->mPath, ("/run/aos/runtime/" + instanceID + "/rootfs").c_str());
    EXPECT_FALSE(runtimeConfig->mRoot->mReadonly);

    // Check host binds

    std::vector<std::string> expectedBindings = {"/etc/nsswitch.conf", "/etc/ssl"};

    for (const auto& bind : expectedBindings) {
        EXPECT_TRUE(CheckMount(*runtimeConfig, Mount {bind.c_str(), bind.c_str(), "bind", "bind,ro"}).IsNone());
    }

    // Check Aos env vars

    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "AOS_ITEM_ID=" + std::string(instance.mItemID.CStr())).IsNone());
    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "AOS_SUBJECT_ID=" + std::string(instance.mSubjectID.CStr())).IsNone());
    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "AOS_INSTANCE_INDEX=" + std::to_string(instance.mInstance)).IsNone());
    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "AOS_INSTANCE_ID=" + instanceID).IsNone());
}

TEST_F(ContainerRuntimeTest, ImageConfig)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;

    auto instanceID    = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status        = std::make_unique<InstanceStatus>();
    auto runtimeConfig = std::make_unique<oci::RuntimeConfig>();
    auto imageConfig   = std::make_unique<oci::ImageConfig>();

    EXPECT_CALL(mOCISpecMock, LoadImageConfig(_, _))
        .WillOnce(Invoke([&imageConfig](const String&, oci::ImageConfig& config) {
            imageConfig->mConfig.mEnv.EmplaceBack("ENV_VAR1=value1");
            imageConfig->mConfig.mEnv.EmplaceBack("ENV_VAR2=value2");
            imageConfig->mConfig.mEnv.EmplaceBack("ENV_VAR3=value3");
            imageConfig->mConfig.mEntryPoint.EmplaceBack("/bin/example1");
            imageConfig->mConfig.mEntryPoint.EmplaceBack("/bin/example2");
            imageConfig->mConfig.mCmd.EmplaceBack("arg1");
            imageConfig->mConfig.mCmd.EmplaceBack("arg2");
            imageConfig->mConfig.mCmd.EmplaceBack("arg3");
            imageConfig->mConfig.mWorkingDir = "/work/dir";

            config = *imageConfig;

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mOCISpecMock, SaveRuntimeConfig(_, _))
        .WillOnce(Invoke([&runtimeConfig](const String&, const oci::RuntimeConfig& config) {
            *runtimeConfig = config;

            return ErrorEnum::eNone;
        }));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // Check args

    auto expectedArgs = std::make_unique<StaticArray<StaticString<oci::cMaxParamLen>, oci::cMaxParamCount>>();

    for (const auto& arg : imageConfig->mConfig.mEntryPoint) {
        expectedArgs->PushBack(arg);
    }

    for (const auto& arg : imageConfig->mConfig.mCmd) {
        expectedArgs->PushBack(arg);
    }

    EXPECT_EQ(runtimeConfig->mProcess->mArgs, *expectedArgs);

    // Check image config env vars

    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "ENV_VAR1=value1").IsNone());
    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "ENV_VAR2=value2").IsNone());
    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "ENV_VAR3=value3").IsNone());
}

TEST_F(ContainerRuntimeTest, ItemConfig)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;

    auto instanceID    = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status        = std::make_unique<InstanceStatus>();
    auto runtimeConfig = std::make_unique<oci::RuntimeConfig>();
    auto itemConfig    = std::make_unique<oci::ItemConfig>();

    std::vector<resourcemanager::ResourceInfo> resourceInfos;

    resourceInfos.emplace_back();

    resourceInfos.back().mGroups.EmplaceBack("group1");
    resourceInfos.back().mGroups.EmplaceBack("group2");
    resourceInfos.back().mMounts.EmplaceBack(Mount {"/host/path1", "/container/path1", "bind", "ro"});
    resourceInfos.back().mMounts.EmplaceBack(Mount {"/host/path2", "/container/path2", "bind", "ro"});
    resourceInfos.back().mEnv.EmplaceBack("RESOURCE_ENV_VAR1=res_value1");
    resourceInfos.back().mEnv.EmplaceBack("RESOURCE_ENV_VAR2=res_value2");
    resourceInfos.back().mDevices.EmplaceBack("/dev/hostDevice1:/dev/containerDevice1");

    resourceInfos.emplace_back();

    resourceInfos.back().mGroups.EmplaceBack("group3");
    resourceInfos.back().mGroups.EmplaceBack("group4");
    resourceInfos.back().mMounts.EmplaceBack(Mount {"/host/path3", "/container/path3", "bind", "ro"});
    resourceInfos.back().mMounts.EmplaceBack(Mount {"/host/path4", "/container/path4", "bind", "ro"});
    resourceInfos.back().mEnv.EmplaceBack("RESOURCE_ENV_VAR3=res_value3");
    resourceInfos.back().mEnv.EmplaceBack("RESOURCE_ENV_VAR4=res_value4");
    resourceInfos.back().mDevices.EmplaceBack("/dev/hostDevice2:/dev/containerDevice2");

    std::vector<oci::LinuxDevice> ociLinuxDevices
        = {{"/dev/containerDevice1", "c", 1, 2, 3, 4, 5}, {"/dev/containerDevice2", "b", 6, 7, 8, 9, 10}};
    std::vector<std::string> devicePermissions = {"rw", "ro"};

    EXPECT_CALL(mOCISpecMock, LoadImageManifest(_, _)).WillOnce(Invoke([](const String&, oci::ImageManifest& manifest) {
        manifest.mItemConfig.EmplaceValue();

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mOCISpecMock, LoadItemConfig(_, _))
        .WillOnce(Invoke([&itemConfig](const String&, oci::ItemConfig& config) {
            itemConfig->mHostname.SetValue("example-host");
            itemConfig->mSysctl.Emplace("net.ipv4.ip_forward", "1");
            itemConfig->mSysctl.Emplace("net.ipv4.conf.all.rp_filter", "1");
            itemConfig->mSysctl.Emplace("net.ipv4.conf.default.rp_filter", "1");

            itemConfig->mQuotas.mCPUDMIPSLimit = 5000;
            itemConfig->mQuotas.mRAMLimit      = 256 * 1024 * 1024;
            itemConfig->mQuotas.mPIDsLimit     = 100;
            itemConfig->mQuotas.mNoFileLimit   = 2048;
            itemConfig->mQuotas.mTmpLimit      = 512 * 1024 * 1024;

            itemConfig->mPermissions.EmplaceBack(FunctionServicePermissions {"kuksa", {}});

            itemConfig->mResources.EmplaceBack(oci::ResourceInfo {"resource1", "rw"});
            itemConfig->mResources.EmplaceBack(oci::ResourceInfo {"resource2", "ro"});

            config = *itemConfig;

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mResourceInfoProviderMock, GetResourceInfo(_, _))
        .WillRepeatedly(Invoke([&resourceInfos](const String& resource, resourcemanager::ResourceInfo& resourceInfo) {
            if (resource == "resource1") {
                resourceInfo = resourceInfos[0];
            } else if (resource == "resource2") {
                resourceInfo = resourceInfos[1];
            }

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(*mRuntime.mFileSystem, GetGIDByName(_))
        .WillOnce(Return(RetWithError<gid_t> {1}))
        .WillOnce(Return(RetWithError<gid_t> {2}))
        .WillOnce(Return(RetWithError<gid_t> {3}))
        .WillOnce(Return(RetWithError<gid_t> {4}));
    EXPECT_CALL(*mRuntime.mFileSystem, PopulateHostDevices(_, _))
        .WillRepeatedly(Invoke([&ociLinuxDevices](const std::string& path, std::vector<oci::LinuxDevice>& ociDevices) {
            if (path == "/dev/hostDevice1") {
                ociDevices.push_back(ociLinuxDevices[0]);
            } else if (path == "/dev/hostDevice2") {
                ociDevices.push_back(ociLinuxDevices[1]);
            } else {
                return ErrorEnum::eNotFound;
            }

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mPermHandlerMock, RegisterInstance(_, _))
        .WillOnce(Return(RetWithError<StaticString<cSecretLen>> {"instance-secret"}));
    EXPECT_CALL(mOCISpecMock, SaveRuntimeConfig(_, _))
        .WillOnce(Invoke([&runtimeConfig](const String&, const oci::RuntimeConfig& config) {
            *runtimeConfig = config;

            return ErrorEnum::eNone;
        }));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // Check hostname

    EXPECT_EQ(runtimeConfig->mHostname, *itemConfig->mHostname);

    // Check sysctl

    EXPECT_EQ(runtimeConfig->mLinux->mSysctl, itemConfig->mSysctl);

    // Check CPU quota

    ASSERT_TRUE(runtimeConfig->mLinux->mResources.HasValue());
    ASSERT_TRUE(runtimeConfig->mLinux->mResources->mCPU.HasValue());
    EXPECT_EQ(*runtimeConfig->mLinux->mResources->mCPU->mQuota,
        100000 * mNodeInfo.mCPUs[0].mNumCores * (*itemConfig->mQuotas.mCPUDMIPSLimit) / mNodeInfo.mMaxDMIPS);
    EXPECT_EQ(runtimeConfig->mLinux->mResources->mCPU->mPeriod, 100000);

    // Check memory quota

    ASSERT_TRUE(runtimeConfig->mLinux->mResources->mMemory.HasValue());
    EXPECT_EQ(runtimeConfig->mLinux->mResources->mMemory->mLimit, *itemConfig->mQuotas.mRAMLimit);

    // Check PID limit

    ASSERT_TRUE(runtimeConfig->mLinux->mResources->mPids.HasValue());
    EXPECT_EQ(runtimeConfig->mLinux->mResources->mPids->mLimit, *itemConfig->mQuotas.mPIDsLimit);

    EXPECT_TRUE(CheckRLimits(*runtimeConfig,
        oci::POSIXRlimit {"RLIMIT_NPROC", *itemConfig->mQuotas.mPIDsLimit, *itemConfig->mQuotas.mPIDsLimit})
                    .IsNone());

    // Check NoFile limit

    EXPECT_TRUE(CheckRLimits(*runtimeConfig,
        oci::POSIXRlimit {"RLIMIT_NOFILE", *itemConfig->mQuotas.mNoFileLimit, *itemConfig->mQuotas.mNoFileLimit})
                    .IsNone());

    // Check /tmp limit

    EXPECT_TRUE(CheckMount(*runtimeConfig,
        Mount {"tmpfs", "/tmp", "tmpfs",
            ("nosuid,strictatime,mode=1777,size=" + std::to_string(*itemConfig->mQuotas.mTmpLimit)).c_str()})
                    .IsNone());

    // Check permissions registration

    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "AOS_SECRET=instance-secret").IsNone());

    // Check resources

    EXPECT_TRUE(CheckAdditionalGID(*runtimeConfig, 1).IsNone());
    EXPECT_TRUE(CheckAdditionalGID(*runtimeConfig, 2).IsNone());
    EXPECT_TRUE(CheckAdditionalGID(*runtimeConfig, 3).IsNone());
    EXPECT_TRUE(CheckAdditionalGID(*runtimeConfig, 4).IsNone());

    for (const auto& resourceInfo : resourceInfos) {
        for (const auto& mount : resourceInfo.mMounts) {
            EXPECT_TRUE(CheckMount(*runtimeConfig, mount).IsNone());
        }

        for (const auto& envVar : resourceInfo.mEnv) {
            EXPECT_TRUE(CheckEnvVar(*runtimeConfig, envVar.CStr()).IsNone());
        }
    }

    for (size_t i = 0; i < ociLinuxDevices.size(); ++i) {
        EXPECT_TRUE(CheckLinuxDevice(*runtimeConfig, ociLinuxDevices[i], devicePermissions[i]).IsNone());
    }
}

TEST_F(ContainerRuntimeTest, StorageState)
{
    InstanceInfo instance;

    instance.mItemID      = "item0";
    instance.mSubjectID   = "subject0";
    instance.mInstance    = 0;
    instance.mUID         = 1000;
    instance.mGID         = 1001;
    instance.mStatePath   = "state";
    instance.mStoragePath = "storage";

    auto status      = std::make_unique<InstanceStatus>();
    auto statePath   = "/var/aos/workdir/states/" + std::string(instance.mStatePath.CStr());
    auto storagePath = "/var/aos/workdir/storages/" + std::string(instance.mStoragePath.CStr());

    auto runtimeConfig = std::make_unique<oci::RuntimeConfig>();

    EXPECT_CALL(*mRuntime.mFileSystem, GetAbsPath(_)).WillRepeatedly(Invoke([](const std::string& path) {
        return RetWithError<std::string> {path};
    }));
    EXPECT_CALL(mOCISpecMock, SaveRuntimeConfig(_, _))
        .WillOnce(Invoke([&runtimeConfig](const String&, const oci::RuntimeConfig& config) {
            *runtimeConfig = config;

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(*mRuntime.mFileSystem, PrepareServiceState(statePath, 1000, 1001)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mRuntime.mFileSystem, PrepareServiceStorage(storagePath, 1000, 1001))
        .WillOnce(Return(ErrorEnum::eNone));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // Check state and storage

    EXPECT_TRUE(CheckMount(*runtimeConfig, Mount {(statePath).c_str(), "/state.dat", "bind", "bind,rw"}).IsNone());
    EXPECT_TRUE(CheckMount(*runtimeConfig, Mount {(storagePath).c_str(), "/storage", "bind", "bind,rw"}).IsNone());
}

TEST_F(ContainerRuntimeTest, OverrideEnvVars)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;
    instance.mEnvVars.EmplaceBack(EnvVar {"OVERRIDE_ENV_VAR1", "override_value1"});
    instance.mEnvVars.EmplaceBack(EnvVar {"OVERRIDE_ENV_VAR2", "override_value2"});
    instance.mEnvVars.EmplaceBack(EnvVar {"OVERRIDE_ENV_VAR3", "override_value3"});

    auto status        = std::make_unique<InstanceStatus>();
    auto runtimeConfig = std::make_unique<oci::RuntimeConfig>();

    EXPECT_CALL(mOCISpecMock, SaveRuntimeConfig(_, _))
        .WillOnce(Invoke([&runtimeConfig](const String&, const oci::RuntimeConfig& config) {
            *runtimeConfig = config;

            return ErrorEnum::eNone;
        }));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // Check overridden env vars

    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "OVERRIDE_ENV_VAR1=override_value1").IsNone());
    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "OVERRIDE_ENV_VAR2=override_value2").IsNone());
    EXPECT_TRUE(CheckEnvVar(*runtimeConfig, "OVERRIDE_ENV_VAR3=override_value3").IsNone());
}

TEST_F(ContainerRuntimeTest, Rootfs)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;

    auto instanceID    = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status        = std::make_unique<InstanceStatus>();
    auto runtimeConfig = std::make_unique<oci::RuntimeConfig>();

    std::vector<Mount> expectedMounts = {
        Mount {"proc", "/proc", "proc"},
        Mount {"tmpfs", "/dev", "tmpfs", "nosuid,strictatime,mode=755,size=65536k"},
        Mount {"devpts", "/dev/pts", "devpts", "nosuid,noexec,newinstance,ptmxmode=0666,mode=0620,gid=5"},
        Mount {"shm", "/dev/shm", "tmpfs", "nosuid,noexec,nodev,mode=1777,size=65536k"},
        Mount {"mqueue", "/dev/mqueue", "mqueue", "nosuid,noexec,nodev"},
        Mount {"sysfs", "/sys", "sysfs", "nosuid,noexec,nodev,ro"},
        Mount {"cgroup", "/sys/fs/cgroup", "cgroup", "nosuid,noexec,nodev,relatime,ro"},
        Mount {"/etc/nsswitch.conf", "/etc/nsswitch.conf", "bind", "bind,ro"},
        Mount {"/etc/ssl", "/etc/ssl", "bind", "bind,ro"},
    };

    std::vector<std::string> expectedLayerPaths = {"/run/aos/runtime/" + instanceID + "/mounts",
        "/images/sha256/layer1", "/images/sha256/layer2", "/images/sha256/layer3", "/var/aos/workdir/whiteouts", "/"};

    EXPECT_CALL(mOCISpecMock, LoadImageConfig(_, _)).WillOnce(Invoke([](const String&, oci::ImageConfig& config) {
        config.mRootfs.mDiffIDs.EmplaceBack("sha256:layer1");
        config.mRootfs.mDiffIDs.EmplaceBack("sha256:layer2");
        config.mRootfs.mDiffIDs.EmplaceBack("sha256:layer3");

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mOCISpecMock, SaveRuntimeConfig(_, _))
        .WillOnce(Invoke([&runtimeConfig](const String&, const oci::RuntimeConfig& config) {
            *runtimeConfig = config;

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(*mRuntime.mFileSystem, CreateMountPoints(_, expectedMounts)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mItemInfoProviderMock, GetLayerPath(_, _))
        .WillRepeatedly(Invoke([](const String& digest, String& path) {
            auto s = "/images/" + std::string(digest.CStr());

            std::replace(s.begin(), s.end(), ':', '/');

            path = s.c_str();

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(*mRuntime.mFileSystem, MountServiceRootFS(_, expectedLayerPaths)).WillOnce(Return(ErrorEnum::eNone));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, Network)
{
    InstanceInfo instance;

    instance.mItemID    = "item0";
    instance.mSubjectID = "subject0";
    instance.mInstance  = 0;
    instance.mOwnerID   = "owner0";

    auto instanceID = CreateInstanceID(static_cast<const InstanceIdent&>(instance));

    auto status        = std::make_unique<InstanceStatus>();
    auto runtimeConfig = std::make_unique<oci::RuntimeConfig>();

    StaticArray<StaticString<cIPLen>, cMaxNumDNSServers> dnsServers;
    dnsServers.PushBack("8.8.8.8");
    dnsServers.PushBack("1.1.1.1");

    StaticArray<Host, cMaxNumHosts> hosts;
    hosts.PushBack(Host {"192.168.1.1", "host1"});
    hosts.PushBack(Host {"192.168.1.2", "host2"});

    EXPECT_CALL(mOCISpecMock, LoadImageManifest(_, _)).WillOnce(Invoke([](const String&, oci::ImageManifest& manifest) {
        manifest.mItemConfig.EmplaceValue();

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mOCISpecMock, LoadItemConfig(_, _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mNetworkManagerMock, GetNetnsPath(_))
        .WillOnce(Return(RetWithError<StaticString<cFilePathLen>> {"/netns/path"}));
    EXPECT_CALL(mOCISpecMock, SaveRuntimeConfig(_, _))
        .WillOnce(Invoke([&runtimeConfig](const String&, const oci::RuntimeConfig& config) {
            *runtimeConfig = config;

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mNetworkManagerMock, GetResolvServers(String(instanceID.c_str()), _))
        .WillOnce(DoAll(SetArgReferee<1>(dnsServers), Return(ErrorEnum::eNone)));
    EXPECT_CALL(mNetworkManagerMock, GetHosts(String(instanceID.c_str()), _))
        .WillOnce(DoAll(SetArgReferee<1>(hosts), Return(ErrorEnum::eNone)));

    auto etcDir = "/run/aos/runtime/" + instanceID + "/mounts/etc";

    EXPECT_CALL(*mRuntime.mFileSystem,
        WriteFile(etcDir + "/resolv.conf", std::string("nameserver 8.8.8.8\nnameserver 1.1.1.1\n")))
        .WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(
        *mRuntime.mFileSystem, WriteFile(etcDir + "/hosts", std::string("192.168.1.1\thost1\n192.168.1.2\thost2\n")))
        .WillOnce(Return(ErrorEnum::eNone));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // Check netns

    EXPECT_TRUE(CheckNameSpace(*runtimeConfig, oci::LinuxNamespace {oci::LinuxNamespaceEnum::eNetwork, "/netns/path"})
                    .IsNone());
}

TEST_F(ContainerRuntimeTest, GetInstanceIDs)
{
    InstanceInfo instance1;

    instance1.mItemID    = "item0";
    instance1.mSubjectID = "subject0";
    instance1.mInstance  = 0;

    InstanceInfo instance2;

    instance2.mItemID    = "item1";
    instance2.mSubjectID = "subject1";
    instance2.mInstance  = 1;

    auto status = std::make_unique<InstanceStatus>();

    auto err = mRuntime.StartInstance(instance1, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    err = mRuntime.StartInstance(instance2, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // Get instance IDs

    std::vector<std::string> instanceIDs;

    err = mRuntime.GetInstanceIDs(LogFilter(), instanceIDs);
    ASSERT_TRUE(err.IsNone()) << "Failed to get instance IDs: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(instanceIDs.size(), 2);
    EXPECT_NE(std::find(instanceIDs.begin(), instanceIDs.end(),
                  CreateInstanceID(static_cast<const InstanceIdent&>(instance1))),
        instanceIDs.end());
    EXPECT_NE(std::find(instanceIDs.begin(), instanceIDs.end(),
                  CreateInstanceID(static_cast<const InstanceIdent&>(instance2))),
        instanceIDs.end());
}

TEST_F(ContainerRuntimeTest, GetInstanceMonitoringData)
{
    InstanceInfo instance;

    instance.mItemID      = "item0";
    instance.mSubjectID   = "subject0";
    instance.mInstance    = 0;
    instance.mUID         = 1000;
    instance.mStoragePath = "storage";
    instance.mStatePath   = "state";
    instance.mMonitoringParams.EmplaceValue();

    auto instanceID     = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status         = std::make_unique<InstanceStatus>();
    auto monitoringData = std::make_unique<monitoring::InstanceMonitoringData>();

    EXPECT_CALL(*mRuntime.mFileSystem, GetAbsPath(_)).WillRepeatedly(Invoke([](const std::string& path) {
        return RetWithError<std::string> {path};
    }));
    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
        .WillOnce(Return(RunStatus {"", InstanceStateEnum::eActive, ErrorEnum::eNone}));
    EXPECT_CALL(
        *mRuntime.mMonitoring, StartInstanceMonitoring(instanceID, instance.mUID, CreatePartitionsInfos(instance)))
        .WillOnce(Return(ErrorEnum::eNone));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to start instance: " << tests::utils::ErrorToStr(err);

    // Get monitoring data

    EXPECT_CALL(*mRuntime.mMonitoring, GetInstanceMonitoringData(instanceID, _))
        .WillOnce(Invoke([](const std::string&, monitoring::InstanceMonitoringData& data) {
            data.mMonitoringData.mTimestamp = Time::Unix(123, 456);
            data.mMonitoringData.mCPU       = 12.5;
            data.mMonitoringData.mRAM       = 256 * 1024 * 1024;

            return ErrorEnum::eNone;
        }));

    err = mRuntime.GetInstanceMonitoringData(static_cast<const InstanceIdent&>(instance), *monitoringData);
    ASSERT_TRUE(err.IsNone()) << "Failed to get instance monitoring data: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(monitoringData->mInstanceIdent, static_cast<const InstanceIdent&>(instance));
    EXPECT_EQ(monitoringData->mMonitoringData.mTimestamp, Time::Unix(123, 456));
    EXPECT_EQ(monitoringData->mMonitoringData.mCPU, 12.5);
    EXPECT_EQ(monitoringData->mMonitoringData.mRAM, 256 * 1024 * 1024);

    // Stop instance

    EXPECT_CALL(*mRuntime.mMonitoring, StopInstanceMonitoring(instanceID)).WillOnce(Return(ErrorEnum::eNone));

    err = mRuntime.StopInstance(static_cast<const InstanceIdent&>(instance), *status);
    ASSERT_TRUE(err.IsNone()) << "Failed to stop instance: " << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, InitFailsOnNodeInfoError)
{
    TestRuntime                                      runtime;
    NiceMock<iamclient::CurrentNodeInfoProviderMock> nodeInfoProvider;

    EXPECT_CALL(nodeInfoProvider, GetCurrentNodeInfo(_)).WillOnce(Return(ErrorEnum::eNotFound));
    EXPECT_CALL(*runtime.mRunner, Init).Times(0);

    auto err = runtime.Init(RuntimeConfig {"container", "runc", false, "/var/aos/workdir", nullptr}, nodeInfoProvider,
        mItemInfoProviderMock, mNetworkManagerMock, mPermHandlerMock, mResourceInfoProviderMock, mOCISpecMock,
        mInstanceStatusReceiverMock, mInstanceIDProviderMock, mSystemdConnMock);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, InitFailsOnNodeWithoutCPUs)
{
    TestRuntime                                      runtime;
    NiceMock<iamclient::CurrentNodeInfoProviderMock> nodeInfoProvider;
    NodeInfo                                         nodeInfo;

    nodeInfo.mNodeID = "node0";

    EXPECT_CALL(nodeInfoProvider, GetCurrentNodeInfo(_))
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));
    EXPECT_CALL(*runtime.mRunner, Init).Times(0);

    auto err = runtime.Init(RuntimeConfig {"container", "runc", false, "/var/aos/workdir", nullptr}, nodeInfoProvider,
        mItemInfoProviderMock, mNetworkManagerMock, mPermHandlerMock, mResourceInfoProviderMock, mOCISpecMock,
        mInstanceStatusReceiverMock, mInstanceIDProviderMock, mSystemdConnMock);
    EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, InitFailsOnComponentErrors)
{
    auto initRuntime = [this](TestRuntime& runtime) {
        return runtime.Init(RuntimeConfig {"container", "runc", false, "/var/aos/workdir", nullptr},
            mCurrentNodeInfoProviderMock, mItemInfoProviderMock, mNetworkManagerMock, mPermHandlerMock,
            mResourceInfoProviderMock, mOCISpecMock, mInstanceStatusReceiverMock, mInstanceIDProviderMock,
            mSystemdConnMock);
    };

    {
        TestRuntime runtime;

        EXPECT_CALL(*runtime.mRunner, Init).WillOnce(Return(ErrorEnum::eFailed));
        EXPECT_CALL(*runtime.mMonitoring, Init).Times(0);

        auto err = initRuntime(runtime);
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
    }

    {
        TestRuntime runtime;

        EXPECT_CALL(*runtime.mMonitoring, Init).WillOnce(Return(ErrorEnum::eRuntime));
        EXPECT_CALL(*runtime.mFileSystem, CreateHostFSWhiteouts).Times(0);

        auto err = initRuntime(runtime);
        EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
    }

    {
        TestRuntime runtime;

        EXPECT_CALL(*runtime.mFileSystem, CreateHostFSWhiteouts("/var/aos/workdir/whiteouts", _))
            .WillOnce(Return(ErrorEnum::eNoMemory));

        auto err = initRuntime(runtime);
        EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
    }

    {
        TestRuntime runtime;

        EXPECT_CALL(*runtime.mRunner, Init).WillOnce(Throw(std::runtime_error("runner init exception")));

        auto err = initRuntime(runtime);
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
    }
}

TEST_F(ContainerRuntimeTest, StartStopFailOnComponentErrors)
{
    TestRuntime runtime;

    auto err = runtime.Init(RuntimeConfig {"container", "runc", false, "/var/aos/workdir", nullptr},
        mCurrentNodeInfoProviderMock, mItemInfoProviderMock, mNetworkManagerMock, mPermHandlerMock,
        mResourceInfoProviderMock, mOCISpecMock, mInstanceStatusReceiverMock, mInstanceIDProviderMock,
        mSystemdConnMock);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*runtime.mRunner, Start).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(*runtime.mFileSystem, MakeDirAll).Times(0);

    err = runtime.Start();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*runtime.mRunner, Start).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*runtime.mFileSystem, MakeDirAll("/run/aos/runtime")).WillOnce(Return(ErrorEnum::eRuntime));

    err = runtime.Start();
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*runtime.mRunner, Start).WillOnce(Throw(std::runtime_error("runner start exception")));

    err = runtime.Start();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*runtime.mRunner, Stop).WillOnce(Return(ErrorEnum::eWrongState));

    err = runtime.Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eWrongState)) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*runtime.mRunner, Stop).WillOnce(Throw(std::runtime_error("runner stop exception")));

    err = runtime.Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, InitInstancesStopsInstancesOnErrors)
{
    auto instance = CreateInstanceInfo();

    EXPECT_CALL(*mRuntime.mFileSystem, ListDir(_))
        .WillOnce(Return(RetWithError<std::vector<std::string>> {std::vector<std::string> {"instance0"}}));

    // Instance ID can't be calculated: the found instance is not managed and has to be stopped.
    EXPECT_CALL(mInstanceIDProviderMock, GetInstanceID(_, _)).WillRepeatedly(Return(ErrorEnum::eFailed));
    EXPECT_CALL(*mRuntime.mRunner, GetInstanceStatus(_)).Times(0);

    // Stop error doesn't break the initialization.
    EXPECT_CALL(*mRuntime.mRunner, StopInstance("instance0")).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(*mRuntime.mFileSystem, RemoveAll(_)).WillOnce(Return(ErrorEnum::eNone));

    auto err = mRuntime.InitInstances(Array<InstanceInfo>(&instance, 1));
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    std::vector<std::string> instanceIDs;

    err = mRuntime.GetInstanceIDs(LogFilter(), instanceIDs);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(instanceIDs.empty());
}

TEST_F(ContainerRuntimeTest, StartInstanceRestartsFailedInstance)
{
    auto instance   = CreateInstanceInfo();
    auto instanceID = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status     = std::make_unique<InstanceStatus>();

    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
        .WillOnce(Return(RunStatus {instanceID, InstanceStateEnum::eFailed, ErrorEnum::eFailed}));

    auto err = mRuntime.StartInstance(instance, *status);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(status->mState, InstanceStateEnum::eFailed);
    EXPECT_TRUE(status->mError.Is(ErrorEnum::eFailed));

    // Failed instance is stopped before it is started again, a stop error is only logged.

    std::vector<InstanceStateEnum> receivedStates;

    EXPECT_CALL(mInstanceStatusReceiverMock, OnInstancesStatusesReceived(_))
        .WillRepeatedly(Invoke([&receivedStates](const Array<InstanceStatus>& statuses) {
            for (const auto& instanceStatus : statuses) {
                receivedStates.push_back(instanceStatus.mState.GetValue());
            }

            return ErrorEnum::eNone;
        }));

    {
        InSequence seq;

        EXPECT_CALL(*mRuntime.mRunner, StopInstance(instanceID)).WillOnce(Return(ErrorEnum::eFailed));
        EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
            .WillOnce(Return(RunStatus {instanceID, InstanceStateEnum::eActive, ErrorEnum::eNone}));
    }

    err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(status->mState, InstanceStateEnum::eActive);
    EXPECT_THAT(receivedStates,
        ElementsAre(InstanceStateEnum::eFailed, InstanceStateEnum::eActivating, InstanceStateEnum::eActive));
}

TEST_F(ContainerRuntimeTest, StartInstanceFailsOnInstanceIDError)
{
    auto instance = CreateInstanceInfo();
    auto status   = std::make_unique<InstanceStatus>();

    EXPECT_CALL(mInstanceIDProviderMock, GetInstanceID(_, _)).WillRepeatedly(Return(ErrorEnum::eNoMemory));
    EXPECT_CALL(*mRuntime.mRunner, StartInstance).Times(0);

    auto err = mRuntime.StartInstance(instance, *status);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, StopInstanceFails)
{
    auto instance   = CreateInstanceInfo();
    auto instanceID = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status     = std::make_unique<InstanceStatus>();

    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
        .WillOnce(Return(RunStatus {instanceID, InstanceStateEnum::eActive, ErrorEnum::eNone}));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mRuntime.mRunner, StopInstance(instanceID)).WillOnce(Return(ErrorEnum::eTimeout));

    err = mRuntime.StopInstance(static_cast<const InstanceIdent&>(instance), *status);
    EXPECT_TRUE(err.Is(ErrorEnum::eTimeout)) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(status->mState, InstanceStateEnum::eFailed);
    EXPECT_TRUE(status->mError.Is(ErrorEnum::eTimeout));

    // The instance is removed even if stop failed.
    err = mRuntime.StopInstance(static_cast<const InstanceIdent&>(instance), *status);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, StopInstanceHandlesException)
{
    auto instance   = CreateInstanceInfo();
    auto instanceID = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status     = std::make_unique<InstanceStatus>();

    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
        .WillOnce(Return(RunStatus {instanceID, InstanceStateEnum::eActive, ErrorEnum::eNone}));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mRuntime.mRunner, StopInstance(instanceID)).WillOnce(Throw(std::runtime_error("stop exception")));
    EXPECT_CALL(mInstanceStatusReceiverMock, OnInstancesStatusesReceived(_)).Times(1);

    err = mRuntime.StopInstance(static_cast<const InstanceIdent&>(instance), *status);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, RebootIsNotSupported)
{
    auto err = mRuntime.Reboot();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotSupported)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, GetInstanceMonitoringDataFails)
{
    auto instance       = CreateInstanceInfo();
    auto instanceID     = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status         = std::make_unique<InstanceStatus>();
    auto monitoringData = std::make_unique<monitoring::InstanceMonitoringData>();

    auto err = mRuntime.GetInstanceMonitoringData(static_cast<const InstanceIdent&>(instance), *monitoringData);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
        .WillOnce(Return(RunStatus {instanceID, InstanceStateEnum::eActive, ErrorEnum::eNone}));

    err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mRuntime.mMonitoring, GetInstanceMonitoringData(instanceID, _)).WillOnce(Return(ErrorEnum::eFailed));

    err = mRuntime.GetInstanceMonitoringData(static_cast<const InstanceIdent&>(instance), *monitoringData);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, UpdateRunStatusSendsOnlyChangedStatuses)
{
    auto instance   = CreateInstanceInfo();
    auto instanceID = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status     = std::make_unique<InstanceStatus>();
    auto runStatus  = RunStatus {instanceID, InstanceStateEnum::eActive, ErrorEnum::eNone};

    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _)).WillOnce(Return(runStatus));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    // Unknown instances and not changed statuses are not reported.
    EXPECT_CALL(mInstanceStatusReceiverMock, OnInstancesStatusesReceived(_)).Times(0);

    err = mRunStatusReceiver->UpdateRunStatus(
        {RunStatus {"unknown", InstanceStateEnum::eFailed, ErrorEnum::eFailed}, runStatus});
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    // Status receiver error is returned.
    EXPECT_CALL(mInstanceStatusReceiverMock, OnInstancesStatusesReceived(_)).WillOnce(Return(ErrorEnum::eFailed));

    err = mRunStatusReceiver->UpdateRunStatus({RunStatus {instanceID, InstanceStateEnum::eFailed, ErrorEnum::eFailed}});
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeTest, StartInstanceIgnoresStatusReceiverErrors)
{
    auto instance   = CreateInstanceInfo();
    auto instanceID = CreateInstanceID(static_cast<const InstanceIdent&>(instance));
    auto status     = std::make_unique<InstanceStatus>();

    EXPECT_CALL(mInstanceStatusReceiverMock, OnInstancesStatusesReceived(_))
        .Times(2)
        .WillRepeatedly(Return(ErrorEnum::eFailed));
    EXPECT_CALL(*mRuntime.mRunner, StartInstance(instanceID, _))
        .WillOnce(Return(RunStatus {instanceID, InstanceStateEnum::eActive, ErrorEnum::eNone}));

    auto err = mRuntime.StartInstance(instance, *status);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(status->mState, InstanceStateEnum::eActive);
}

} // namespace aos::sm::launcher
