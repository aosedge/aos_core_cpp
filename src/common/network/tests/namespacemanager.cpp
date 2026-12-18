/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <climits>

#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/sm/networkmanager/tests/mocks/interfacemanagermock.hpp>

#include <common/network/namespacemanager.hpp>

#include "utils/netns.hpp"

using namespace testing;

namespace aos::common::network {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto cNetNSDir = "/run/netns";

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class NamespaceManagerTest : public Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        mNetNSDirExisted = std::filesystem::exists(cNetNSDir);
        mNSName          = "aos-nsmgr-test-" + std::to_string(getpid());
        mNSPath          = std::string(cNetNSDir) + "/" + mNSName;

        mNetNS = std::make_unique<tests::PrivateNetNS>();

        ASSERT_TRUE(mManager.Init(mInterfaceManager).IsNone());
    }

    void TearDown() override
    {
        std::error_code ec;

        // Safety net for failed tests: drop a leftover namespace bind mount and file.
        if (std::filesystem::exists(mNSPath, ec)) {
            (void)umount2(mNSPath.c_str(), MNT_DETACH);
            std::filesystem::remove(mNSPath, ec);
        }

        mNetNS.reset();

        // Remove the directory created by Init, it is removed only when empty.
        if (!mNetNSDirExisted) {
            std::filesystem::remove(cNetNSDir, ec);
        }
    }

    bool HasNetAdmin() const { return mNetNS->HasNetAdmin(); }

    // Creates a regular file at the namespace path, which is enough for the existence checks.
    void CreateNSFile()
    {
        std::ofstream file(mNSPath);

        ASSERT_TRUE(file.good());
    }

    bool                                                 mNetNSDirExisted {};
    std::string                                          mNSName;
    std::string                                          mNSPath;
    StrictMock<sm::networkmanager::InterfaceManagerMock> mInterfaceManager;
    NamespaceManager                                     mManager;
    std::unique_ptr<tests::PrivateNetNS>                 mNetNS;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(NamespaceManagerTest, InitCreatesNetNSDirectory)
{
    EXPECT_TRUE(std::filesystem::is_directory(cNetNSDir));

    // Repeated init with existing directory succeeds.
    EXPECT_TRUE(mManager.Init(mInterfaceManager).IsNone());
}

TEST_F(NamespaceManagerTest, GetNetworkNamespacePath)
{
    auto [path, err] = mManager.GetNetworkNamespacePath(mNSName.c_str());

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_EQ(std::string(path.CStr()), mNSPath);
}

TEST_F(NamespaceManagerTest, IsNetworkNamespaceExist)
{
    auto [exists, err] = mManager.IsNetworkNamespaceExist(mNSName.c_str());

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_FALSE(exists);

    CreateNSFile();

    Tie(exists, err) = mManager.IsNetworkNamespaceExist(mNSName.c_str());

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_TRUE(exists);
}

TEST_F(NamespaceManagerTest, IsNetworkNamespaceExistInvalidName)
{
    // Name longer than NAME_MAX makes stat() fail with ENAMETOOLONG.
    const std::string longName(NAME_MAX + 1, 'a');

    auto [exists, err] = mManager.IsNetworkNamespaceExist(longName.c_str());

    EXPECT_FALSE(exists);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
}

TEST_F(NamespaceManagerTest, CreateNetworkNamespaceAlreadyExists)
{
    CreateNSFile();

    auto err = mManager.CreateNetworkNamespace(mNSName.c_str());

    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(NamespaceManagerTest, CreateNetworkNamespace)
{
    if (HasNetAdmin()) {
        EXPECT_CALL(mInterfaceManager, SetupLink(String("lo"), _)).WillOnce(Return(ErrorEnum::eNone));

        auto err = mManager.CreateNetworkNamespace(mNSName.c_str());
        ASSERT_TRUE(err.IsNone()) << err.Message();

        auto [exists, existErr] = mManager.IsNetworkNamespaceExist(mNSName.c_str());

        ASSERT_TRUE(existErr.IsNone());
        EXPECT_TRUE(exists);

        err = mManager.DeleteNetworkNamespace(mNSName.c_str());
        EXPECT_TRUE(err.IsNone()) << err.Message();
        EXPECT_FALSE(std::filesystem::exists(mNSPath));

        return;
    }

    // Creating a namespace requires CAP_SYS_ADMIN, nothing is left behind.
    auto err = mManager.CreateNetworkNamespace(mNSName.c_str());

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_EQ(std::string(err.Message()), tests::cPermissionDenied);
    EXPECT_FALSE(std::filesystem::exists(mNSPath));
}

TEST_F(NamespaceManagerTest, DeleteNetworkNamespaceNotExists)
{
    auto err = mManager.DeleteNetworkNamespace(mNSName.c_str());

    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(NamespaceManagerTest, DeleteNetworkNamespaceNotMounted)
{
    CreateNSFile();

    // Not a mount point (EINVAL) or no CAP_SYS_ADMIN (EPERM): the file is kept.
    auto err = mManager.DeleteNetworkNamespace(mNSName.c_str());

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_EQ(std::string(err.Message()), "failed to unmount namespace");
    EXPECT_TRUE(std::filesystem::exists(mNSPath));

    std::filesystem::remove(mNSPath);
}

} // namespace aos::common::network
