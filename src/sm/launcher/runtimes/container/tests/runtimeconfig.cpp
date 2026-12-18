/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <sm/launcher/runtimes/container/runtimeconfig.hpp>

using namespace testing;

namespace aos::sm::launcher {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class ContainerRuntimeConfigTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        auto err = oci::CreateExampleRuntimeConfig(*mRuntimeConfig);
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    }

    std::unique_ptr<oci::RuntimeConfig> mRuntimeConfig = std::make_unique<oci::RuntimeConfig>();
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ContainerRuntimeConfigTest, AddMountReplacesExistingMount)
{
    const auto numMounts = mRuntimeConfig->mMounts.Size();

    auto err = AddMount(Mount {"/host/proc", "/proc", ""}, *mRuntimeConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(mRuntimeConfig->mMounts.Size(), numMounts);

    auto mount = mRuntimeConfig->mMounts.FindIf([](const Mount& mount) { return mount.mDestination == "/proc"; });
    ASSERT_NE(mount, mRuntimeConfig->mMounts.end());

    EXPECT_EQ(mount->mSource, "/host/proc");
    // Mount without type is a bind mount.
    EXPECT_EQ(mount->mType, "bind");
}

TEST_F(ContainerRuntimeConfigTest, AddMountFailsOnOverflow)
{
    Error err;

    for (size_t i = 0; i <= mRuntimeConfig->mMounts.MaxSize() && err.IsNone(); i++) {
        const auto path = "/mount" + std::to_string(i);

        err = AddMount(Mount {path.c_str(), path.c_str(), "bind"}, *mRuntimeConfig);
    }

    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(mRuntimeConfig->mMounts.Size(), mRuntimeConfig->mMounts.MaxSize());
}

TEST_F(ContainerRuntimeConfigTest, AddEnvVarsReplacesExistingVariable)
{
    StaticString<cEnvVarLen> envVars[] = {"NEW_VAR=value", "NEW_VAR = replaced"};

    auto err = AddEnvVars(Array<StaticString<cEnvVarLen>>(envVars, 1), *mRuntimeConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto numEnvVars = mRuntimeConfig->mProcess->mEnv.Size();

    // Variable names are compared without surrounding spaces.
    err = AddEnvVars(Array<StaticString<cEnvVarLen>>(&envVars[1], 1), *mRuntimeConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(mRuntimeConfig->mProcess->mEnv.Size(), numEnvVars);
    EXPECT_NE(mRuntimeConfig->mProcess->mEnv.Find("NEW_VAR = replaced"), mRuntimeConfig->mProcess->mEnv.end());
    EXPECT_EQ(mRuntimeConfig->mProcess->mEnv.Find("NEW_VAR=value"), mRuntimeConfig->mProcess->mEnv.end());
}

TEST_F(ContainerRuntimeConfigTest, AddEnvVarsFailsOnOverflow)
{
    auto envVars = std::make_unique<StaticArray<StaticString<cEnvVarLen>, cMaxNumEnvVariables>>();

    for (size_t i = 0; i < envVars->MaxSize(); i++) {
        ASSERT_TRUE(envVars->PushBack(("VAR" + std::to_string(i) + "=value").c_str()).IsNone());
    }

    auto err = AddEnvVars(*envVars, *mRuntimeConfig);

    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeConfigTest, AddRLimitFailsOnOverflow)
{
    Error err;

    for (size_t i = 0; i <= mRuntimeConfig->mProcess->mRlimits.MaxSize() && err.IsNone(); i++) {
        err = AddRLimit(oci::POSIXRlimit {("RLIMIT_" + std::to_string(i)).c_str(), i, i}, *mRuntimeConfig);
    }

    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeConfigTest, AddAdditionalGID)
{
    auto err = AddAdditionalGID(100, *mRuntimeConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    // Adding the same GID again is a no-op.
    err = AddAdditionalGID(100, *mRuntimeConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(mRuntimeConfig->mProcess->mUser.mAdditionalGIDs.Size(), 1);

    for (uint32_t gid = 101; err.IsNone(); gid++) {
        ASSERT_LE(gid, 101 + mRuntimeConfig->mProcess->mUser.mAdditionalGIDs.MaxSize());

        err = AddAdditionalGID(gid, *mRuntimeConfig);
    }

    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeConfigTest, AddDeviceReplacesExistingDevice)
{
    auto err = AddDevice(oci::LinuxDevice {"/dev/test", "c", 1, 2, {}, {}, {}}, "r", *mRuntimeConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto numDevices = mRuntimeConfig->mLinux->mDevices.Size();
    const auto numCgroups = mRuntimeConfig->mLinux->mResources->mDevices.Size();

    err = AddDevice(oci::LinuxDevice {"/dev/test", "c", 1, 2, {0660}, {}, {}}, "rw", *mRuntimeConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(mRuntimeConfig->mLinux->mDevices.Size(), numDevices);
    EXPECT_EQ(mRuntimeConfig->mLinux->mResources->mDevices.Size(), numCgroups);

    auto device = mRuntimeConfig->mLinux->mDevices.FindIf(
        [](const oci::LinuxDevice& device) { return device.mPath == "/dev/test"; });
    ASSERT_NE(device, mRuntimeConfig->mLinux->mDevices.end());

    EXPECT_EQ(device->mFileMode, Optional<uint32_t>(0660));

    auto cgroup = mRuntimeConfig->mLinux->mResources->mDevices.FindIf(
        [](const oci::LinuxDeviceCgroup& cgroup) { return cgroup.mMajor == 1 && cgroup.mMinor == 2; });
    ASSERT_NE(cgroup, mRuntimeConfig->mLinux->mResources->mDevices.end());

    EXPECT_TRUE(cgroup->mAllow);
    EXPECT_EQ(cgroup->mAccess, "rw");
}

TEST_F(ContainerRuntimeConfigTest, AddDeviceFailsOnDevicesOverflow)
{
    Error err;

    // Same major/minor: only the device list grows, the cgroup rule is shared.
    for (size_t i = 0; i <= mRuntimeConfig->mLinux->mDevices.MaxSize() && err.IsNone(); i++) {
        const auto path = "/dev/test" + std::to_string(i);

        err = AddDevice(oci::LinuxDevice {path.c_str(), "c", 1, 2, {}, {}, {}}, "rw", *mRuntimeConfig);
    }

    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerRuntimeConfigTest, AddDeviceFailsOnCgroupsOverflow)
{
    Error err;

    // Same path: only the cgroup rule list grows, the device entry is replaced.
    for (int64_t i = 0;
         i <= static_cast<int64_t>(mRuntimeConfig->mLinux->mResources->mDevices.MaxSize()) && err.IsNone(); i++) {
        err = AddDevice(oci::LinuxDevice {"/dev/test", "c", 1, i, {}, {}, {}}, "rw", *mRuntimeConfig);
    }

    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

} // namespace aos::sm::launcher
