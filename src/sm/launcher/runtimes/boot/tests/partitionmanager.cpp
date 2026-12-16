/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <sm/launcher/runtimes/boot/partitionmanager.hpp>

using namespace testing;

namespace aos::sm::launcher {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

const auto cTestDir = std::filesystem::absolute("testPartitionManager");

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

void WriteFile(const std::filesystem::path& path, const std::string& content)
{
    std::ofstream file(path, std::ios::binary);

    file << content;
}

std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);

    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class PartitionManagerTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        std::error_code ec;

        std::filesystem::remove_all(cTestDir, ec);
        std::filesystem::create_directories(cTestDir);
    }

    void TearDown() override
    {
        std::error_code ec;

        std::filesystem::remove_all(cTestDir, ec);
    }

    PartitionManager mPartitionManager;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(PartitionManagerTest, GetPartInfoFailsForMissingDevice)
{
    PartInfo partInfo;

    auto err = mPartitionManager.GetPartInfo((cTestDir / "missing").string(), partInfo);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(PartitionManagerTest, GetPartInfoFailsForDeviceWithoutFileSystem)
{
    const auto device = cTestDir / "empty.img";

    WriteFile(device, std::string(64 * 1024, '\0'));

    PartInfo partInfo;

    auto err = mPartitionManager.GetPartInfo(device.string(), partInfo);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(PartitionManagerTest, GetPartInfoFailsForRegularFileWithFileSystem)
{
    // Ext2 signature is recognized by blkid, but a regular file is not a partition of a block device.
    const auto device = cTestDir / "ext2.img";

    std::string content(64 * 1024, '\0');

    content[1024 + 4]  = 64; // s_blocks_count
    content[1024 + 24] = 0; // s_log_block_size: 1K blocks
    content[1024 + 32] = 0x40; // s_blocks_per_group = 8192 (low bytes)
    content[1024 + 33] = 0x20;
    content[1024 + 40] = 0x20; // s_inodes_per_group
    content[1024 + 56] = static_cast<char>(0x53); // s_magic
    content[1024 + 57] = static_cast<char>(0xEF);
    content[1024 + 76] = 1; // s_rev_level
    content[1024 + 88] = static_cast<char>(128); // s_inode_size

    WriteFile(device, content);

    PartInfo partInfo;

    auto err = mPartitionManager.GetPartInfo(device.string(), partInfo);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(PartitionManagerTest, MountFails)
{
    const auto mountPoint = cTestDir / "mnt";

    std::filesystem::create_directories(mountPoint);

    PartInfo partInfo;
    partInfo.mDevice = (cTestDir / "missing").string();
    partInfo.mFSType = "unknownfs";

    auto err = mPartitionManager.Mount(partInfo, mountPoint.string(), 0);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

// Unmount retries with 1 and 2 seconds delays before the forced attempt: the test takes about 3 seconds.
TEST_F(PartitionManagerTest, UnmountFailsForNotMountedDirectory)
{
    const auto mountPoint = cTestDir / "mnt";

    std::filesystem::create_directories(mountPoint);

    const auto start = std::chrono::steady_clock::now();

    auto err = mPartitionManager.Unmount(mountPoint.string());
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    EXPECT_GE(std::chrono::steady_clock::now() - start, std::chrono::seconds(1));
}

TEST_F(PartitionManagerTest, CopyDevice)
{
    const auto src = cTestDir / "src.img";
    const auto dst = cTestDir / "dst.img";

    WriteFile(src, "source device content");
    WriteFile(dst, "stale destination content which is longer");

    auto err = mPartitionManager.CopyDevice(src.string(), dst.string());
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(ReadFile(dst), ReadFile(src));
}

TEST_F(PartitionManagerTest, CopyDeviceToItselfDoesNothing)
{
    const auto src = cTestDir / "src.img";

    WriteFile(src, "source device content");

    auto err = mPartitionManager.CopyDevice(src.string(), src.string());
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(ReadFile(src), "source device content");
}

TEST_F(PartitionManagerTest, CopyDeviceFailsForMissingSource)
{
    const auto dst = cTestDir / "dst.img";

    auto err = mPartitionManager.CopyDevice((cTestDir / "missing.img").string(), dst.string());
    EXPECT_FALSE(err.IsNone());
}

TEST_F(PartitionManagerTest, InstallImage)
{
    const auto image  = cTestDir / "boot.img";
    const auto device = cTestDir / "device";

    WriteFile(image, "boot image content");

    auto err = mPartitionManager.InstallImage(image.string(), device.string());
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(ReadFile(device), "boot image content");
}

TEST_F(PartitionManagerTest, InstallImageFailsForMissingImage)
{
    const auto device = cTestDir / "device";

    auto err = mPartitionManager.InstallImage((cTestDir / "missing.img").string(), device.string());
    EXPECT_FALSE(err.IsNone());
}

} // namespace aos::sm::launcher
