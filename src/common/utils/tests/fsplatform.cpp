/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>

#include <common/tests/utils/partition.hpp>
#include <common/utils/exec.hpp>
#include <common/utils/fsplatform.hpp>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

namespace aos::common::utils::test {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class DISABLED_FSPlatformTest : public ::testing::Test {
    void SetUp() override
    {
        char tmpDirTemplate[] = "/tmp/um_XXXXXX";
        ASSERT_TRUE(mkdtemp(tmpDirTemplate) != nullptr) << "Error creating tmp dir";

        mTmpDir             = tmpDirTemplate;
        mPlatformMountPoint = mTmpDir / "platform";
        mTestDir            = mPlatformMountPoint / "testdir";

        std::filesystem::create_directory(mPlatformMountPoint);

        std::vector<testtools::PartDesc> partitions = {{"vfat", "efi", 16}, {"ext4", "platform", 32}};

        auto [disk, err] = testtools::NewTestDisk(mTmpDir / "testdisk.img", partitions);
        ASSERT_TRUE(err.IsNone()) << "Failed to create test disk: " << err.Message();
        mDisk = disk;

        auto res = utils::ExecCommand({"mount", mDisk.mPartitions[1].mDevice, mPlatformMountPoint});
        ASSERT_TRUE(res.mError.IsNone()) << "Failed to mount platform partition: " << res.mError.Message();

        std::filesystem::create_directory(mTestDir);

        res = utils::ExecCommand(
            {"dd", "if=/dev/urandom", "of=" + (mTestDir / "largefile").string(), "bs=1M", "count=3"});
        ASSERT_TRUE(res.mError.IsNone()) << "Failed to create 3MB test file: " << res.mError.Message();

        std::ofstream smallFile(mTestDir / "smallfile.txt");
        smallFile << "This is a small text file for testing" << std::endl;
        smallFile.close();
    }

    void TearDown() override
    {
        auto res = utils::ExecCommand({"umount", mPlatformMountPoint});
        ASSERT_TRUE(res.mError.IsNone()) << "Error unmounting platform partition: " << res.mError.Message();

        if (!mDisk.mDevice.empty()) {
            Error err = mDisk.Close();
            ASSERT_TRUE(err.IsNone()) << "Error closing test disk: " << err.Message();
        }

        if (!mTmpDir.empty() && std::filesystem::exists(mTmpDir)) {
            res = utils::ExecCommand({"rm", "-rf", mTmpDir});
            ASSERT_TRUE(res.mError.IsNone()) << "Error removing tmp dir: " << res.mError.Message();
        }
    }

protected:
    std::filesystem::path mTmpDir;
    std::filesystem::path mPlatformMountPoint;
    testtools::TestDisk   mDisk;
    std::filesystem::path mTestDir;
    FSPlatform            mFsplatform;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(DISABLED_FSPlatformTest, DiskCreatedSuccessfully)
{
    ASSERT_FALSE(mDisk.mDevice.empty());
    ASSERT_EQ(mDisk.mPartitions.size(), 2);
    ASSERT_EQ(mDisk.mPartitions[0].mType, "vfat");
    ASSERT_EQ(mDisk.mPartitions[1].mType, "ext4");
}

TEST_F(DISABLED_FSPlatformTest, GetMountPoint)
{
    auto [mountPoint, err] = mFsplatform.GetMountPoint(String(mTestDir.c_str()));
    ASSERT_TRUE(err.IsNone()) << "Failed to get mount point: " << err.Message();
    ASSERT_TRUE(!mountPoint.IsEmpty()) << "Mount point is not empty";
    auto pos = mTestDir.string().find(mountPoint.CStr());
    ASSERT_NE(pos, std::string::npos) << "Mount point is not a prefix of test dir";
}

TEST_F(DISABLED_FSPlatformTest, GetTotalSize)
{
    auto [result, err] = mFsplatform.GetTotalSize(String(mPlatformMountPoint.c_str()));
    ASSERT_TRUE(err.IsNone()) << "Failed to get total size: " << err.Message();

    // The total size should be approximately 32 MiB (minus filesystem overhead)
    // 32 MiB = 33554432 bytes
    // For ext4, substantial space is used for filesystem metadata (journal, inodes, etc.)
    // From test results, we see the actual size is around 25MB
    const int64_t minExpected = 25 * 1024 * 1024; // 25 MB
    const int64_t maxExpected = 30 * 1024 * 1024; // 30 MB

    ASSERT_GE(result, minExpected) << "Total size too small: " << result << " bytes, expected at least " << minExpected
                                   << " bytes";
    ASSERT_LE(result, maxExpected) << "Total size too large: " << result << " bytes, expected at most " << maxExpected
                                   << " bytes";
}

TEST_F(DISABLED_FSPlatformTest, GetDirSize)
{
    auto [dirSize, err] = mFsplatform.GetDirSize(String(mTestDir.c_str()));
    ASSERT_TRUE(err.IsNone()) << "Failed to get directory size: " << err.Message();

    const int64_t expectedMinSize = 3 * 1024 * 1024;

    ASSERT_GE(dirSize, expectedMinSize) << "Directory size too small: " << dirSize << " bytes, expected at least "
                                        << expectedMinSize << " bytes";
    ASSERT_LE(dirSize, expectedMinSize + 1024 * 1024) << "Directory size too large: " << dirSize << " bytes";
}

TEST_F(DISABLED_FSPlatformTest, GetAvailableSize)
{
    auto [availSize, err] = mFsplatform.GetAvailableSize(String(mPlatformMountPoint.c_str()));
    ASSERT_TRUE(err.IsNone()) << "Failed to get available size: " << err.Message();

    auto [totalSize, totalErr] = mFsplatform.GetTotalSize(String(mPlatformMountPoint.c_str()));
    ASSERT_TRUE(totalErr.IsNone()) << "Failed to get total size: " << totalErr.Message();

    ASSERT_GT(availSize, 0) << "Available size should be greater than 0";
    ASSERT_LT(availSize, totalSize) << "Available size should be less than total size";

    const int64_t usedSpace = totalSize - availSize;

    const int64_t expectedMinUsed = 4 * 1024 * 1024;
    const int64_t expectedMaxUsed = 7 * 1024 * 1024;

    ASSERT_GE(usedSpace, expectedMinUsed)
        << "Used space too small: " << usedSpace << " bytes, expected at least " << expectedMinUsed << " bytes";
    ASSERT_LE(usedSpace, expectedMaxUsed)
        << "Used space too large: " << usedSpace << " bytes, expected at most " << expectedMaxUsed << " bytes";
}

TEST_F(DISABLED_FSPlatformTest, GetMountPointInvalidPath)
{
    auto [result, err] = mFsplatform.GetMountPoint(String("/nonexistent/path"));
    ASSERT_TRUE(!err.IsNone()) << "Should fail for nonexistent path";
}

TEST(FSPlatformTest, ChangeDirectoryOwner)
{
    tests::utils::InitLog();

    FSPlatform fsPlatform;

    const auto root = std::filesystem::path("changeOwner") / "change-dir-owner-test";

    std::filesystem::create_directories(root);

    if (getuid() != 0 && getgid() != 0) {
        auto err = fsPlatform.ChangeOwner(root.c_str(), 0, 0);
        EXPECT_EQ(err, ErrorEnum::eRuntime) << "Expected runtime failure, got: " << tests::utils::ErrorToStr(err);
    }

    auto err = fsPlatform.ChangeOwner(root.c_str(), getuid(), getgid());
    EXPECT_TRUE(err.IsNone()) << "Failed to change directory owner: " << tests::utils::ErrorToStr(err);

    err = fsPlatform.ChangeOwner((root / "non_existent_dir").c_str(), getuid(), getgid());
    EXPECT_EQ(err, ErrorEnum::eRuntime) << "Expected runtime failure, got: " << tests::utils::ErrorToStr(err);
}

TEST(FSPlatformTest, ChangeFileOwner)
{
    tests::utils::InitLog();

    FSPlatform fsPlatform;

    const auto file = std::filesystem::path("changeOwner") / "change-file-owner-test.txt";

    fs::WriteStringToFile(file.c_str(), "Test content", 0644);

    if (getuid() != 0 && getgid() != 0) {
        auto err = fsPlatform.ChangeOwner(file.c_str(), 0, 0);
        EXPECT_EQ(err, ErrorEnum::eRuntime) << "Expected runtime failure, got: " << tests::utils::ErrorToStr(err);
    }

    auto err = fsPlatform.ChangeOwner(file.c_str(), getuid(), getgid());
    EXPECT_TRUE(err.IsNone()) << "Failed to change file owner: " << tests::utils::ErrorToStr(err);

    err = fsPlatform.ChangeOwner(file.string().append("-not-exists").c_str(), getuid(), getgid());
    EXPECT_EQ(err, ErrorEnum::eRuntime) << "Expected runtime failure, got: " << tests::utils::ErrorToStr(err);
}

TEST(FSPlatformTest, GetBlockDeviceInvalidPath)
{
    tests::utils::InitLog();

    FSPlatform fsPlatform;

    auto [device, err] = fsPlatform.GetBlockDevice(String("/nonexistent/path"));
    EXPECT_EQ(err, ErrorEnum::eNotFound) << "Expected not found error, got: " << tests::utils::ErrorToStr(err);
}

TEST(FSPlatformTest, GetBlockDeviceValidPath)
{
    tests::utils::InitLog();

    FSPlatform fsPlatform;

    const auto tempDir = std::filesystem::temp_directory_path() / "get-block-device-test";
    std::filesystem::create_directories(tempDir);

    // Get the block device of the temp directory
    auto commandRes = utils::ExecCommand({"findmnt", "-no", "SOURCE", "--target", tempDir.string()});
    EXPECT_TRUE(commandRes.mError.IsNone())
        << "Failed to execute df command: " << tests::utils::ErrorToStr(commandRes.mError);

    commandRes.mValue.erase(commandRes.mValue.find_last_not_of(" \n\r\t") + 1);

    auto getBlockDeviceRes = fsPlatform.GetBlockDevice(tempDir.c_str());
    EXPECT_TRUE(getBlockDeviceRes.mError.IsNone())
        << "Failed to get block device: " << tests::utils::ErrorToStr(getBlockDeviceRes.mError);

    EXPECT_STREQ(getBlockDeviceRes.mValue.CStr(), commandRes.mValue.c_str());

    std::filesystem::remove_all(tempDir);
}

TEST(FSPlatformTest, Sync)
{
    tests::utils::InitLog();

    FSPlatform fsPlatform;

    const auto tempDir = std::filesystem::temp_directory_path() / "sync-test";
    const auto file    = tempDir / "sync-file.txt";

    std::filesystem::create_directories(tempDir);

    auto err = fs::WriteStringToFile(file.c_str(), "Test content", 0644);
    ASSERT_TRUE(err.IsNone()) << "Failed to write file: " << tests::utils::ErrorToStr(err);

    err = fsPlatform.Sync(tempDir.c_str(), true);
    EXPECT_TRUE(err.IsNone()) << "Failed to sync file system by directory: " << tests::utils::ErrorToStr(err);

    err = fsPlatform.Sync(file.c_str(), true);
    EXPECT_TRUE(err.IsNone()) << "Failed to sync file system by file: " << tests::utils::ErrorToStr(err);

    err = fsPlatform.Sync(file.c_str(), false);
    EXPECT_TRUE(err.IsNone()) << "Failed to sync file: " << tests::utils::ErrorToStr(err);

    err = fsPlatform.Sync(tempDir.c_str(), false);
    EXPECT_TRUE(err.IsNone()) << "Failed to sync directory: " << tests::utils::ErrorToStr(err);

    std::filesystem::remove_all(tempDir);
}

TEST(FSPlatformTest, SyncInvalidPath)
{
    tests::utils::InitLog();

    FSPlatform fsPlatform;

    auto err = fsPlatform.Sync(String("/nonexistent/path"), true);
    EXPECT_FALSE(err.IsNone()) << "Sync should fail for nonexistent path";
    EXPECT_EQ(err.Code(), ENOENT) << "Expected ENOENT, got: " << tests::utils::ErrorToStr(err);

    err = fsPlatform.Sync(String("/nonexistent/path"), false);
    EXPECT_FALSE(err.IsNone()) << "Sync should fail for nonexistent path";
    EXPECT_EQ(err.Code(), ENOENT) << "Expected ENOENT, got: " << tests::utils::ErrorToStr(err);
}

TEST(FSPlatformTest, GetMountPoint)
{
    tests::utils::InitLog();

    FSPlatform fsPlatform;

    auto [mountPoint, err] = fsPlatform.GetMountPoint(String("/proc"));

    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(std::string(mountPoint.CStr()).rfind("/proc", 0), 0u) << mountPoint.CStr();

    auto [missing, missingErr] = fsPlatform.GetMountPoint(String("/nonexistent/path"));

    EXPECT_TRUE(missingErr.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(missingErr);
    EXPECT_TRUE(missing.IsEmpty());
}

TEST(FSPlatformTest, GetSizes)
{
    tests::utils::InitLog();

    FSPlatform fsPlatform;

    const auto dir = std::filesystem::temp_directory_path() / "fsplatform-sizes-test";

    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "sub");

    {
        std::ofstream(dir / "file1.bin") << std::string(100, 'a');
        std::ofstream(dir / "sub" / "file2.bin") << std::string(50, 'b');
    }

    auto [total, totalErr] = fsPlatform.GetTotalSize(dir.c_str());
    EXPECT_TRUE(totalErr.IsNone()) << tests::utils::ErrorToStr(totalErr);
    EXPECT_GT(total, 0u);

    auto [available, availableErr] = fsPlatform.GetAvailableSize(dir.c_str());
    EXPECT_TRUE(availableErr.IsNone()) << tests::utils::ErrorToStr(availableErr);
    EXPECT_LE(available, total);

    auto [dirSize, dirSizeErr] = fsPlatform.GetDirSize(dir.c_str());
    EXPECT_TRUE(dirSizeErr.IsNone()) << tests::utils::ErrorToStr(dirSizeErr);
    EXPECT_EQ(dirSize, 150u);

    const auto missing = (dir / "missing").string();

    EXPECT_TRUE(fsPlatform.GetTotalSize(missing.c_str()).mError.Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(fsPlatform.GetAvailableSize(missing.c_str()).mError.Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(fsPlatform.GetDirSize(missing.c_str()).mError.Is(ErrorEnum::eNotSupported));

    std::filesystem::remove_all(dir);
}

TEST(FSPlatformTest, SetUserQuota)
{
    tests::utils::InitLog();

    FSPlatform fsPlatform;

    // Zero quota means no quota: nothing to do.
    EXPECT_TRUE(fsPlatform.SetUserQuota(String("/nonexistent/path"), 1000, 0).IsNone());

    // Unknown path.
    EXPECT_TRUE(fsPlatform.SetUserQuota(String("/nonexistent/path"), 1000, 4096).Is(ErrorEnum::eNotFound));

    // The device of /proc is not a block device, so quotactl fails whatever the privileges are.
    EXPECT_TRUE(fsPlatform.SetUserQuota(String("/proc"), 1000, 4096).Is(ErrorEnum::eFailed));
}

} // namespace aos::common::utils::test
