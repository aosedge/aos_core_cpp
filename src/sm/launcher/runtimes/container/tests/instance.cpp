/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <core/common/tests/mocks/iteminfoprovidermock.hpp>
#include <core/common/tests/mocks/ocispecmock.hpp>
#include <core/common/tests/mocks/permhandlermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>
#include <core/sm/tests/mocks/instanceidprovidermock.hpp>
#include <core/sm/tests/mocks/networkmanagermock.hpp>
#include <core/sm/tests/mocks/resourcemanagermock.hpp>

#include <sm/launcher/runtimes/container/instance.hpp>

#include "mocks/filesystemmock.hpp"
#include "mocks/monitoringmock.hpp"
#include "mocks/runnermock.hpp"

using namespace testing;

namespace aos::sm::launcher {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto cInstanceID = "instance0";
constexpr auto cRuntimeDir = "/run/aos/runtime/instance0";

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class ContainerInstanceTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        mConfig.mRuntimeDir       = "/run/aos/runtime";
        mConfig.mHostWhiteoutsDir = "/var/aos/whiteouts";
        mConfig.mStorageDir       = "/var/aos/storages";
        mConfig.mStateDir         = "/var/aos/states";

        mNodeInfo.mNodeID   = "node0";
        mNodeInfo.mMaxDMIPS = 10000;
        mNodeInfo.mCPUs.EmplaceBack(CPUInfo {"cpu", 4, 4, {}, {}});

        mInstanceInfo.mItemID    = "item0";
        mInstanceInfo.mSubjectID = "subject0";
        mInstanceInfo.mInstance  = 0;
        mInstanceInfo.mUID       = 1000;
        mInstanceInfo.mGID       = 1001;

        ON_CALL(mInstanceIDProvider, GetInstanceID(_, _)).WillByDefault(Invoke([](const InstanceIdent&, String& id) {
            id = cInstanceID;

            return ErrorEnum::eNone;
        }));
        ON_CALL(mOCISpec, LoadImageManifest(_, _))
            .WillByDefault(Invoke([](const String&, oci::ImageManifest& manifest) {
                manifest.mItemConfig.EmplaceValue();

                return ErrorEnum::eNone;
            }));
        ON_CALL(mOCISpec, LoadImageConfig(_, _)).WillByDefault(Invoke([this](const String&, oci::ImageConfig& config) {
            config = *mImageConfig;

            return ErrorEnum::eNone;
        }));
        ON_CALL(mOCISpec, LoadItemConfig(_, _)).WillByDefault(Invoke([this](const String&, oci::ItemConfig& config) {
            config = *mItemConfig;

            return ErrorEnum::eNone;
        }));
        ON_CALL(mOCISpec, SaveRuntimeConfig(_, _))
            .WillByDefault(Invoke([this](const String&, const oci::RuntimeConfig& config) {
                *mRuntimeConfig = config;

                return ErrorEnum::eNone;
            }));
        ON_CALL(mNetworkManager, GetNetnsPath(_))
            .WillByDefault(Return(RetWithError<StaticString<cFilePathLen>> {"/run/netns/instance0"}));
        ON_CALL(mFileSystem, PathExists(_)).WillByDefault(Return(true));
        ON_CALL(mFileSystem, GetAbsPath(_)).WillByDefault(Invoke([](const std::string& path) {
            return RetWithError<std::string> {path};
        }));
        ON_CALL(mRunner, StartInstance(_, _))
            .WillByDefault(Return(RunStatus {cInstanceID, InstanceStateEnum::eActive, ErrorEnum::eNone}));
        ON_CALL(mRunner, WatchInstance(_, _))
            .WillByDefault(Return(RunStatus {cInstanceID, InstanceStateEnum::eActive, ErrorEnum::eNone}));

        AllowCallsWithDefaultActions();
    }

    // Tests override single calls with RetiresOnSaturation() expectations: once they are retired, these catch-all
    // expectations make further calls fall back to the default actions above.
    void AllowCallsWithDefaultActions()
    {
        EXPECT_CALL(mInstanceIDProvider, GetInstanceID).Times(AnyNumber());
        EXPECT_CALL(mItemInfoProvider, GetBlobPath).Times(AnyNumber());
        EXPECT_CALL(mItemInfoProvider, GetLayerPath).Times(AnyNumber());
        EXPECT_CALL(mOCISpec, LoadImageManifest).Times(AnyNumber());
        EXPECT_CALL(mOCISpec, LoadImageConfig).Times(AnyNumber());
        EXPECT_CALL(mOCISpec, LoadItemConfig).Times(AnyNumber());
        EXPECT_CALL(mOCISpec, SaveRuntimeConfig).Times(AnyNumber());
        EXPECT_CALL(mNetworkManager, GetNetnsPath).Times(AnyNumber());
        EXPECT_CALL(mNetworkManager, GetResolvServers).Times(AnyNumber());
        EXPECT_CALL(mNetworkManager, GetHosts).Times(AnyNumber());
        EXPECT_CALL(mPermHandler, RegisterInstance).Times(AnyNumber());
        EXPECT_CALL(mPermHandler, UnregisterInstance).Times(AnyNumber());
        EXPECT_CALL(mResourceInfoProvider, GetResourceInfo).Times(AnyNumber());
        EXPECT_CALL(mRunner, StartInstance).Times(AnyNumber());
        EXPECT_CALL(mRunner, WatchInstance).Times(AnyNumber());
        EXPECT_CALL(mRunner, StopInstance).Times(AnyNumber());
        EXPECT_CALL(mMonitoring, StartInstanceMonitoring).Times(AnyNumber());
        EXPECT_CALL(mMonitoring, StopInstanceMonitoring).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, ClearDir).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, PathExists).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, GetAbsPath).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, GetGIDByName).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, PopulateHostDevices).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, PrepareServiceState).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, PrepareServiceStorage).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, CreateMountPoints).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, MountServiceRootFS).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, PrepareNetworkDir).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, WriteFile).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, UmountServiceRootFS).Times(AnyNumber());
        EXPECT_CALL(mFileSystem, RemoveAll).Times(AnyNumber());
    }

    std::unique_ptr<Instance> CreateInstance()
    {
        return std::make_unique<Instance>(mInstanceInfo, mConfig, mNodeInfo, mFileSystem, mRunner, mMonitoring,
            mItemInfoProvider, mNetworkManager, mPermHandler, mResourceInfoProvider, mOCISpec, mInstanceIDProvider);
    }

    // Starts a new instance and checks that its status reflects the start result.
    Error StartInstance()
    {
        auto instance = CreateInstance();
        auto err      = instance->Start();

        instance->GetStatus(*mStatus);

        if (!err.IsNone()) {
            EXPECT_EQ(mStatus->mState, InstanceStateEnum::eFailed);
            EXPECT_EQ(mStatus->mError, err);
        }

        return err;
    }

    ContainerConfig mConfig;
    NodeInfo        mNodeInfo;
    InstanceInfo    mInstanceInfo;

    std::unique_ptr<oci::ImageConfig>   mImageConfig   = std::make_unique<oci::ImageConfig>();
    std::unique_ptr<oci::ItemConfig>    mItemConfig    = std::make_unique<oci::ItemConfig>();
    std::unique_ptr<oci::RuntimeConfig> mRuntimeConfig = std::make_unique<oci::RuntimeConfig>();
    std::unique_ptr<InstanceStatus>     mStatus        = std::make_unique<InstanceStatus>();

    NiceMock<FileSystemMock>                             mFileSystem;
    NiceMock<RunnerMock>                                 mRunner;
    NiceMock<MonitoringMock>                             mMonitoring;
    NiceMock<common::imagemanager::ItemInfoProviderMock> mItemInfoProvider;
    NiceMock<networkmanager::NetworkManagerMock>         mNetworkManager;
    NiceMock<iamclient::PermHandlerMock>                 mPermHandler;
    NiceMock<resourcemanager::ResourceInfoProviderMock>  mResourceInfoProvider;
    NiceMock<oci::OCISpecMock>                           mOCISpec;
    NiceMock<launcher::InstanceIDProviderMock>           mInstanceIDProvider;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ContainerInstanceTest, ConstructorFailsOnInstanceIDError)
{
    EXPECT_CALL(mInstanceIDProvider, GetInstanceID(_, _)).WillOnce(Return(ErrorEnum::eNoMemory)).RetiresOnSaturation();

    EXPECT_ANY_THROW(CreateInstance());
}

TEST_F(ContainerInstanceTest, Start)
{
    EXPECT_CALL(mFileSystem, ClearDir(cRuntimeDir)).WillOnce(Return(ErrorEnum::eNone)).RetiresOnSaturation();
    EXPECT_CALL(mRunner, StartInstance(cInstanceID, _)).Times(1);
    EXPECT_CALL(mMonitoring, StartInstanceMonitoring).Times(0);

    auto err = StartInstance();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(mStatus->mState, InstanceStateEnum::eActive);
}

TEST_F(ContainerInstanceTest, StartFailsOnManifestBlobError)
{
    EXPECT_CALL(mItemInfoProvider, GetBlobPath(_, _)).WillOnce(Return(ErrorEnum::eNotFound)).RetiresOnSaturation();
    EXPECT_CALL(mRunner, StartInstance).Times(0);

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnLoadManifestError)
{
    EXPECT_CALL(mOCISpec, LoadImageManifest(_, _)).WillOnce(Return(ErrorEnum::eInvalidArgument)).RetiresOnSaturation();

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnImageConfigBlobError)
{
    EXPECT_CALL(mItemInfoProvider, GetBlobPath(_, _))
        .WillOnce(Return(ErrorEnum::eNone))
        .WillOnce(Return(ErrorEnum::eNotFound))
        .RetiresOnSaturation();

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnLoadImageConfigError)
{
    EXPECT_CALL(mOCISpec, LoadImageConfig(_, _)).WillOnce(Return(ErrorEnum::eInvalidArgument)).RetiresOnSaturation();

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnItemConfigBlobError)
{
    EXPECT_CALL(mItemInfoProvider, GetBlobPath(_, _))
        .WillOnce(Return(ErrorEnum::eNone))
        .WillOnce(Return(ErrorEnum::eNone))
        .WillOnce(Return(ErrorEnum::eNotFound))
        .RetiresOnSaturation();

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnLoadItemConfigError)
{
    EXPECT_CALL(mOCISpec, LoadItemConfig(_, _)).WillOnce(Return(ErrorEnum::eInvalidArgument)).RetiresOnSaturation();

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartWithoutItemConfig)
{
    EXPECT_CALL(mOCISpec, LoadImageManifest(_, _)).WillOnce(Return(ErrorEnum::eNone)).RetiresOnSaturation();
    EXPECT_CALL(mOCISpec, LoadItemConfig).Times(0);

    auto err = StartInstance();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnClearDirError)
{
    EXPECT_CALL(mFileSystem, ClearDir(cRuntimeDir)).WillOnce(Return(ErrorEnum::eRuntime)).RetiresOnSaturation();
    EXPECT_CALL(mOCISpec, SaveRuntimeConfig).Times(0);

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnNetnsError)
{
    EXPECT_CALL(mNetworkManager, GetNetnsPath(String(cInstanceID)))
        .WillOnce(Return(RetWithError<StaticString<cFilePathLen>> {"", ErrorEnum::eNotFound}))
        .RetiresOnSaturation();

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnMissingNetns)
{
    EXPECT_CALL(mFileSystem, PathExists("/run/netns/instance0")).WillOnce(Return(false)).RetiresOnSaturation();
    EXPECT_CALL(mOCISpec, SaveRuntimeConfig).Times(0);

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnSaveRuntimeConfigError)
{
    EXPECT_CALL(mOCISpec, SaveRuntimeConfig(String("/run/aos/runtime/instance0/config.json"), _))
        .WillOnce(Return(ErrorEnum::eFailed))
        .RetiresOnSaturation();
    EXPECT_CALL(mFileSystem, MountServiceRootFS).Times(0);

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnImageArgsOverflow)
{
    for (size_t i = 0; i < mImageConfig->mConfig.mEntryPoint.MaxSize(); i++) {
        mImageConfig->mConfig.mEntryPoint.EmplaceBack(("arg" + std::to_string(i)).c_str());
    }

    mImageConfig->mConfig.mCmd.EmplaceBack("cmd");

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnImageEnvOverflow)
{
    for (size_t i = 0; i < mImageConfig->mConfig.mEnv.MaxSize(); i++) {
        mImageConfig->mConfig.mEnv.EmplaceBack(("IMAGE_VAR" + std::to_string(i) + "=value").c_str());
    }

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnRegisterPermissionsError)
{
    mItemConfig->mPermissions.EmplaceBack(FunctionServicePermissions {"kuksa", {}});

    EXPECT_CALL(mPermHandler, RegisterInstance(_, _))
        .WillOnce(Return(RetWithError<StaticString<cSecretLen>> {"", ErrorEnum::eFailed}))
        .RetiresOnSaturation();

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, CPUQuotaIsLimitedByMinimum)
{
    mItemConfig->mQuotas.mCPUDMIPSLimit = 1;

    auto err = StartInstance();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    ASSERT_TRUE(mRuntimeConfig->mLinux->mResources->mCPU.HasValue());

    EXPECT_EQ(mRuntimeConfig->mLinux->mResources->mCPU->mQuota, Optional<int64_t>(1000));
    EXPECT_EQ(mRuntimeConfig->mLinux->mResources->mCPU->mPeriod, Optional<uint64_t>(100000));
}

TEST_F(ContainerInstanceTest, CPUQuotaWithUnknownNumberOfCores)
{
    mNodeInfo.mCPUs.Clear();

    // 5000 DMIPS of 10000 DMIPS node with 1 core by default.
    mItemConfig->mQuotas.mCPUDMIPSLimit = 5000;

    auto err = StartInstance();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    ASSERT_TRUE(mRuntimeConfig->mLinux->mResources->mCPU.HasValue());

    EXPECT_EQ(mRuntimeConfig->mLinux->mResources->mCPU->mQuota, Optional<int64_t>(50000));
}

TEST_F(ContainerInstanceTest, StartFailsOnResourceErrors)
{
    mItemConfig->mResources.EmplaceBack(oci::ResourceInfo {"resource0", "rw"});

    auto resourceInfo = std::make_unique<resourcemanager::ResourceInfo>();

    resourceInfo->mGroups.EmplaceBack("group0");
    resourceInfo->mDevices.EmplaceBack("/dev/null");

    ON_CALL(mResourceInfoProvider, GetResourceInfo(String("resource0"), _))
        .WillByDefault(DoAll(SetArgReferee<1>(*resourceInfo), Return(ErrorEnum::eNone)));
    ON_CALL(mFileSystem, GetGIDByName("group0")).WillByDefault(Return(RetWithError<gid_t> {100}));

    {
        EXPECT_CALL(mResourceInfoProvider, GetResourceInfo(String("resource0"), _))
            .WillOnce(Return(ErrorEnum::eNotFound))
            .RetiresOnSaturation();

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mFileSystem, GetGIDByName("group0"))
            .WillOnce(Return(RetWithError<gid_t> {0, ErrorEnum::eFailed}))
            .RetiresOnSaturation();

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mFileSystem, PopulateHostDevices("/dev/null", _))
            .WillOnce(Return(ErrorEnum::eRuntime))
            .RetiresOnSaturation();

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
    }
}

TEST_F(ContainerInstanceTest, StartFailsOnInvalidDevices)
{
    mItemConfig->mResources.EmplaceBack(oci::ResourceInfo {"resource0", "rw"});

    auto resourceInfo = std::make_unique<resourcemanager::ResourceInfo>();

    EXPECT_CALL(mResourceInfoProvider, GetResourceInfo(String("resource0"), _))
        .WillRepeatedly(Invoke([&resourceInfo](const String&, resourcemanager::ResourceInfo& info) {
            info = *resourceInfo;

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mFileSystem, PopulateHostDevices).Times(0);

    // Empty device.
    resourceInfo->mDevices.EmplaceBack("");

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << tests::utils::ErrorToStr(err);

    // Too many device parts.
    resourceInfo->mDevices.Clear();
    resourceInfo->mDevices.EmplaceBack("/dev/a:/dev/b:rw:extra");

    err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnResourceOverflow)
{
    mItemConfig->mResources.EmplaceBack(oci::ResourceInfo {"resource0", "rw"});

    auto resourceInfo = std::make_unique<resourcemanager::ResourceInfo>();

    EXPECT_CALL(mResourceInfoProvider, GetResourceInfo(String("resource0"), _))
        .WillRepeatedly(Invoke([&resourceInfo](const String&, resourcemanager::ResourceInfo& info) {
            info = *resourceInfo;

            return ErrorEnum::eNone;
        }));

    // Too many mounts.
    for (size_t i = 0; i < resourceInfo->mMounts.MaxSize(); i++) {
        const auto path = "/resource/mount" + std::to_string(i);

        resourceInfo->mMounts.EmplaceBack(Mount {path.c_str(), path.c_str(), "bind", "ro"});
    }

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);

    // Too many devices.
    resourceInfo->mMounts.Clear();
    resourceInfo->mDevices.EmplaceBack("/dev/host:/dev/container");

    EXPECT_CALL(mFileSystem, PopulateHostDevices("/dev/host", _))
        .WillOnce(Invoke([](const std::string&, std::vector<oci::LinuxDevice>& devices) {
            for (size_t i = 0; i <= cMaxNumHostDevices; i++) {
                const auto path = "/dev/host/device" + std::to_string(i);

                devices.push_back(oci::LinuxDevice {path.c_str(), "c", 1, 2, {}, {}, {}});
            }

            return ErrorEnum::eNone;
        }));

    err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnResourceGroupsAndEnvOverflow)
{
    mItemConfig->mResources.EmplaceBack(oci::ResourceInfo {"resource0", "rw"});
    mItemConfig->mResources.EmplaceBack(oci::ResourceInfo {"resource1", "rw"});

    auto resourceInfo = std::make_unique<resourcemanager::ResourceInfo>();

    EXPECT_CALL(mResourceInfoProvider, GetResourceInfo(_, _))
        .WillRepeatedly(Invoke([&resourceInfo](const String&, resourcemanager::ResourceInfo& info) {
            info = *resourceInfo;

            return ErrorEnum::eNone;
        }));

    // Each resource adds max number of groups, all with different GIDs.
    for (size_t i = 0; i < resourceInfo->mGroups.MaxSize(); i++) {
        resourceInfo->mGroups.EmplaceBack(("group" + std::to_string(i)).c_str());
    }

    gid_t nextGID = 100;

    EXPECT_CALL(mFileSystem, GetGIDByName(_)).WillRepeatedly(InvokeWithoutArgs([&nextGID]() {
        return RetWithError<gid_t> {nextGID++};
    }));

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);

    // Too many env vars.
    resourceInfo->mGroups.Clear();

    for (size_t i = 0; i < resourceInfo->mEnv.MaxSize(); i++) {
        resourceInfo->mEnv.EmplaceBack(("RESOURCE_VAR" + std::to_string(i) + "=value").c_str());
    }

    err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, StartFailsOnTooLongContainerDevicePath)
{
    mItemConfig->mResources.EmplaceBack(oci::ResourceInfo {"resource0", "rw"});

    auto resourceInfo = std::make_unique<resourcemanager::ResourceInfo>();

    resourceInfo->mDevices.EmplaceBack(("/h:/" + std::string(cDeviceNameLen - 8, 'c')).c_str());

    EXPECT_CALL(mResourceInfoProvider, GetResourceInfo(String("resource0"), _))
        .WillOnce(DoAll(SetArgReferee<1>(*resourceInfo), Return(ErrorEnum::eNone)));
    EXPECT_CALL(mFileSystem, PopulateHostDevices("/h", _))
        .WillOnce(Invoke([](const std::string&, std::vector<oci::LinuxDevice>& devices) {
            // Host device path that doesn't fit into the device path once the host prefix is replaced.
            const auto path = "/h/" + std::string(cFilePathLen - 8, 'h');

            devices.push_back(oci::LinuxDevice {path.c_str(), "c", 1, 2, {}, {}, {}});

            return ErrorEnum::eNone;
        }));

    auto err = StartInstance();
    EXPECT_FALSE(err.IsNone());
}

TEST_F(ContainerInstanceTest, StartFailsOnOverrideEnvVarsOverflow)
{
    for (size_t i = 0; i < mInstanceInfo.mEnvVars.MaxSize(); i++) {
        mInstanceInfo.mEnvVars.EmplaceBack();
        mInstanceInfo.mEnvVars.Back().mName  = ("OVERRIDE_VAR" + std::to_string(i)).c_str();
        mInstanceInfo.mEnvVars.Back().mValue = "value";
    }

    auto instance = CreateInstance();

    auto err = instance->Start();
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);

    // All override variables are valid by themselves.
    instance->GetStatus(*mStatus);

    ASSERT_EQ(mStatus->mEnvVarsStatuses.Size(), mInstanceInfo.mEnvVars.Size());

    for (const auto& envVarStatus : mStatus->mEnvVarsStatuses) {
        EXPECT_TRUE(envVarStatus.mError.IsNone()) << tests::utils::ErrorToStr(envVarStatus.mError);
    }
}

TEST_F(ContainerInstanceTest, StartFailsOnStateStorageErrors)
{
    mInstanceInfo.mStatePath   = "state0";
    mInstanceInfo.mStoragePath = "storage0";

    {
        EXPECT_CALL(mFileSystem, GetAbsPath("/var/aos/states/state0"))
            .WillOnce(Return(RetWithError<std::string> {"", ErrorEnum::eFailed}))
            .RetiresOnSaturation();

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mFileSystem, GetAbsPath("/var/aos/storages/storage0"))
            .WillOnce(Return(RetWithError<std::string> {"", ErrorEnum::eRuntime}))
            .RetiresOnSaturation();

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mFileSystem, PrepareServiceState("/var/aos/states/state0", 1000, 1001))
            .WillOnce(Return(ErrorEnum::eNoMemory))
            .RetiresOnSaturation();
        EXPECT_CALL(mFileSystem, PrepareServiceStorage).Times(0);

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mFileSystem, PrepareServiceStorage("/var/aos/storages/storage0", 1000, 1001))
            .WillOnce(Return(ErrorEnum::eNotFound))
            .RetiresOnSaturation();
        EXPECT_CALL(mFileSystem, CreateMountPoints).Times(0);

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
    }
}

TEST_F(ContainerInstanceTest, StartFailsOnRootFSErrors)
{
    mImageConfig->mRootfs.mDiffIDs.EmplaceBack("sha256:layer0");

    {
        EXPECT_CALL(mFileSystem, CreateMountPoints("/run/aos/runtime/instance0/mounts", _))
            .WillOnce(Return(ErrorEnum::eFailed))
            .RetiresOnSaturation();

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mItemInfoProvider, GetLayerPath(String("sha256:layer0"), _))
            .WillOnce(Return(ErrorEnum::eNotFound))
            .RetiresOnSaturation();
        EXPECT_CALL(mFileSystem, MountServiceRootFS).Times(0);

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mFileSystem, MountServiceRootFS("/run/aos/runtime/instance0/rootfs", _))
            .WillOnce(Return(ErrorEnum::eRuntime))
            .RetiresOnSaturation();
        EXPECT_CALL(mFileSystem, PrepareNetworkDir).Times(0);

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
    }
}

TEST_F(ContainerInstanceTest, StartFailsOnNetworkErrors)
{
    {
        EXPECT_CALL(mFileSystem, PrepareNetworkDir("/run/aos/runtime/instance0/mounts"))
            .WillOnce(Return(ErrorEnum::eFailed))
            .RetiresOnSaturation();

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mNetworkManager, GetResolvServers(String(cInstanceID), _))
            .WillOnce(Return(ErrorEnum::eNotFound))
            .RetiresOnSaturation();

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mFileSystem, WriteFile("/run/aos/runtime/instance0/mounts/etc/resolv.conf", _))
            .WillOnce(Return(ErrorEnum::eRuntime))
            .RetiresOnSaturation();

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mNetworkManager, GetHosts(String(cInstanceID), _))
            .WillOnce(Return(ErrorEnum::eNoMemory))
            .RetiresOnSaturation();

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
    }

    {
        EXPECT_CALL(mFileSystem, WriteFile("/run/aos/runtime/instance0/mounts/etc/hosts", _))
            .WillOnce(Return(ErrorEnum::eWrongState))
            .RetiresOnSaturation();
        EXPECT_CALL(mRunner, StartInstance).Times(0);

        auto err = StartInstance();
        EXPECT_TRUE(err.Is(ErrorEnum::eWrongState)) << tests::utils::ErrorToStr(err);
    }
}

TEST_F(ContainerInstanceTest, StartFailsOnMonitoringError)
{
    mInstanceInfo.mMonitoringParams.EmplaceValue();

    EXPECT_CALL(mMonitoring, StartInstanceMonitoring(cInstanceID, 1000, _))
        .WillOnce(Return(ErrorEnum::eFailed))
        .RetiresOnSaturation();

    auto err = StartInstance();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerInstanceTest, Activate)
{
    mInstanceInfo.mMonitoringParams.EmplaceValue();

    auto instance = CreateInstance();

    // Activation watches the already running container without preparing the runtime dir.
    EXPECT_CALL(mFileSystem, ClearDir).Times(0);
    EXPECT_CALL(mRunner, StartInstance).Times(0);
    EXPECT_CALL(mRunner, WatchInstance(cInstanceID, _)).Times(1);
    EXPECT_CALL(mMonitoring, StartInstanceMonitoring(cInstanceID, 1000, _))
        .WillOnce(Return(ErrorEnum::eNone))
        .RetiresOnSaturation();

    auto err = instance->Activate();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(instance->GetRunStatus(), (RunStatus {cInstanceID, InstanceStateEnum::eActive, ErrorEnum::eNone}));
}

TEST_F(ContainerInstanceTest, ActivateFails)
{
    mInstanceInfo.mMonitoringParams.EmplaceValue();

    {
        auto instance = CreateInstance();

        EXPECT_CALL(mOCISpec, LoadImageManifest(_, _)).WillOnce(Return(ErrorEnum::eNotFound)).RetiresOnSaturation();
        EXPECT_CALL(mRunner, WatchInstance).Times(0);

        auto err = instance->Activate();
        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);

        EXPECT_EQ(instance->GetRunStatus().mState, InstanceStateEnum::eFailed);
    }

    {
        auto instance = CreateInstance();

        EXPECT_CALL(mRunner, WatchInstance(cInstanceID, _)).Times(1);
        EXPECT_CALL(mMonitoring, StartInstanceMonitoring(cInstanceID, 1000, _))
            .WillOnce(Return(ErrorEnum::eRuntime))
            .RetiresOnSaturation();

        auto err = instance->Activate();
        EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);

        EXPECT_EQ(instance->GetRunStatus().mState, InstanceStateEnum::eFailed);
        EXPECT_TRUE(instance->GetRunStatus().mError.Is(ErrorEnum::eRuntime));
    }
}

TEST_F(ContainerInstanceTest, StopReturnsFirstError)
{
    mInstanceInfo.mMonitoringParams.EmplaceValue();
    mItemConfig->mPermissions.EmplaceBack(FunctionServicePermissions {"kuksa", {}});

    EXPECT_CALL(mPermHandler, RegisterInstance(_, _))
        .WillOnce(Return(RetWithError<StaticString<cSecretLen>> {"secret"}))
        .RetiresOnSaturation();

    auto instance = CreateInstance();

    auto err = instance->Start();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    // All stop steps are done even if previous ones fail.
    EXPECT_CALL(mMonitoring, StopInstanceMonitoring(cInstanceID))
        .WillOnce(Return(ErrorEnum::eFailed))
        .RetiresOnSaturation();
    EXPECT_CALL(mRunner, StopInstance(cInstanceID)).WillOnce(Return(ErrorEnum::eRuntime)).RetiresOnSaturation();
    EXPECT_CALL(mPermHandler, UnregisterInstance(_)).WillOnce(Return(ErrorEnum::eNotFound)).RetiresOnSaturation();
    EXPECT_CALL(mFileSystem, UmountServiceRootFS("/run/aos/runtime/instance0/rootfs"))
        .WillOnce(Return(ErrorEnum::eNoMemory))
        .RetiresOnSaturation();
    EXPECT_CALL(mFileSystem, RemoveAll(cRuntimeDir)).WillOnce(Return(ErrorEnum::eWrongState)).RetiresOnSaturation();

    err = instance->Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    instance->GetStatus(*mStatus);

    EXPECT_EQ(mStatus->mState, InstanceStateEnum::eFailed);
    EXPECT_TRUE(mStatus->mError.Is(ErrorEnum::eFailed));

    // Permissions are unregistered only once.
    EXPECT_CALL(mPermHandler, UnregisterInstance(_)).Times(0);

    err = instance->Stop();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    instance->GetStatus(*mStatus);

    EXPECT_EQ(mStatus->mState, InstanceStateEnum::eInactive);
}

TEST_F(ContainerInstanceTest, StopFailsOnEachStep)
{
    mItemConfig->mPermissions.EmplaceBack(FunctionServicePermissions {"kuksa", {}});

    ON_CALL(mPermHandler, RegisterInstance(_, _))
        .WillByDefault(Return(RetWithError<StaticString<cSecretLen>> {"secret"}));

    {
        auto instance = CreateInstance();

        ASSERT_TRUE(instance->Start().IsNone());

        EXPECT_CALL(mRunner, StopInstance(cInstanceID)).WillOnce(Return(ErrorEnum::eRuntime)).RetiresOnSaturation();

        auto err = instance->Stop();
        EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
    }

    {
        auto instance = CreateInstance();

        ASSERT_TRUE(instance->Start().IsNone());

        EXPECT_CALL(mPermHandler, UnregisterInstance(_)).WillOnce(Return(ErrorEnum::eNotFound)).RetiresOnSaturation();

        auto err = instance->Stop();
        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
    }

    {
        auto instance = CreateInstance();

        ASSERT_TRUE(instance->Start().IsNone());

        EXPECT_CALL(mFileSystem, UmountServiceRootFS(_)).WillOnce(Return(ErrorEnum::eNoMemory)).RetiresOnSaturation();

        auto err = instance->Stop();
        EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
    }

    {
        auto instance = CreateInstance();

        ASSERT_TRUE(instance->Start().IsNone());

        EXPECT_CALL(mFileSystem, RemoveAll(_)).WillOnce(Return(ErrorEnum::eWrongState)).RetiresOnSaturation();

        auto err = instance->Stop();
        EXPECT_TRUE(err.Is(ErrorEnum::eWrongState)) << tests::utils::ErrorToStr(err);
    }
}

TEST_F(ContainerInstanceTest, UpdateRunStatus)
{
    auto instance  = CreateInstance();
    auto runStatus = RunStatus {cInstanceID, InstanceStateEnum::eFailed, ErrorEnum::eFailed};

    EXPECT_TRUE(instance->UpdateRunStatus(runStatus));
    EXPECT_FALSE(instance->UpdateRunStatus(runStatus));

    EXPECT_EQ(instance->GetRunStatus(), runStatus);
}

} // namespace aos::sm::launcher
