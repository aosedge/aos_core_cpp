/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <filesystem>
#include <fstream>
#include <limits>

#include <unistd.h>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>
#include <core/common/tools/fs.hpp>

#include <common/utils/filesystem.hpp>

using namespace testing;

namespace aos::common::utils {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

namespace {

constexpr auto cTestDir = "fs_tests";

}

using namespace testing;

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class FSTest : public Test {
protected:
    void SetUp() override
    {
        fs::ClearDir(cTestDir);
        tests::utils::InitLog();
    }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(FSTest, CreatesDirectory)
{
    auto result = MkTmpDir(cTestDir, "my_temp_dir.XXXXXX");

    ASSERT_EQ(result.mError, aos::ErrorEnum::eNone);
    EXPECT_TRUE(std::filesystem::exists(result.mValue));
    EXPECT_TRUE(std::filesystem::is_directory(result.mValue));
    EXPECT_TRUE(result.mValue.find("my_temp_dir.") != std::string::npos);

    std::filesystem::remove_all(result.mValue);

    result = MkTmpDir();

    ASSERT_EQ(result.mError, aos::ErrorEnum::eNone);
    EXPECT_TRUE(std::filesystem::exists(result.mValue));
    EXPECT_TRUE(std::filesystem::is_directory(result.mValue));
    EXPECT_TRUE(result.mValue.find("tmp.") != std::string::npos);

    std::filesystem::remove_all(result.mValue);
}

TEST_F(FSTest, WithCustomDir)
{
    std::string customDir = std::filesystem::path(cTestDir) / "custom_temp_dir";
    std::filesystem::create_directory(customDir);

    auto result = MkTmpDir(customDir, "my_temp_dir.XXXXXX");

    ASSERT_EQ(result.mError, aos::ErrorEnum::eNone);
    EXPECT_TRUE(std::filesystem::exists(result.mValue));
    EXPECT_TRUE(std::filesystem::is_directory(result.mValue));
    EXPECT_TRUE(result.mValue.find(customDir) != std::string::npos);
    EXPECT_TRUE(result.mValue.find("my_temp_dir.") != std::string::npos);

    std::filesystem::remove_all(result.mValue);

    result = MkTmpDir(customDir);

    ASSERT_EQ(result.mError, aos::ErrorEnum::eNone);
    EXPECT_TRUE(std::filesystem::exists(result.mValue));
    EXPECT_TRUE(std::filesystem::is_directory(result.mValue));
    EXPECT_TRUE(result.mValue.find(customDir) != std::string::npos);
    EXPECT_TRUE(result.mValue.find("tmp.") != std::string::npos);

    std::filesystem::remove_all(result.mValue);
    std::filesystem::remove_all(customDir);
}

TEST_F(FSTest, PatternHandling)
{
    auto result = MkTmpDir(cTestDir, "test_dir");

    ASSERT_EQ(result.mError, aos::ErrorEnum::eNone);
    EXPECT_TRUE(std::filesystem::exists(result.mValue));
    EXPECT_TRUE(std::filesystem::is_directory(result.mValue));
    EXPECT_TRUE(result.mValue.find("test_dir.") != std::string::npos);

    std::filesystem::remove_all(result.mValue);

    result = MkTmpDir(cTestDir, "another_test.XXXXXX");

    ASSERT_EQ(result.mError, aos::ErrorEnum::eNone);
    EXPECT_TRUE(std::filesystem::exists(result.mValue));
    EXPECT_TRUE(std::filesystem::is_directory(result.mValue));
    EXPECT_TRUE(result.mValue.find("another_test.") != std::string::npos);

    std::filesystem::remove_all(result.mValue);
}

TEST_F(FSTest, CalculateSize)
{
    std::array<char, 1024> buffer;

    const auto root = std::filesystem::path(cTestDir) / "size-test";
    const auto f1   = root / "f1";
    const auto f1s1 = f1 / "s1";
    const auto f2   = root / "f2";

    std::filesystem::create_directories(f1s1);
    std::filesystem::create_directories(f2);

    if (auto file = std::ofstream(root / "root.txt", std::ios::binary); file.good()) {
        file.write(buffer.data(), buffer.size());
    }

    if (auto file = std::ofstream(f1 / "f1.txt", std::ios::binary); file.good()) {
        file.write(buffer.data(), buffer.size());
    }

    if (auto file = std::ofstream(f1s1 / "f1s1.txt", std::ios::binary); file.good()) {
        file.write(buffer.data(), buffer.size());
    }

    if (auto file = std::ofstream(f2 / "f2.txt", std::ios::binary); file.good()) {
        file.write(buffer.data(), buffer.size());
    }

    auto [size, err] = CalculateSize(root.string());

    ASSERT_EQ(err, aos::ErrorEnum::eNone);
    EXPECT_EQ(size, 4 * buffer.size());
}

TEST_F(FSTest, CalculateSizeOverflow)
{
    // Each file is below INT_MAX, but their sum is above it. This catches accumulators that start
    // from an `int` zero and overflow before the result is converted to uintmax_t.

    constexpr uintmax_t cFileSize = 1500000000ULL;

    const auto root = std::filesystem::path(cTestDir) / "size-overflow-test";
    const auto f1   = root / "f1";
    const auto f2   = root / "f2";

    std::filesystem::create_directories(f1);
    std::filesystem::create_directories(f2);

    for (const auto& file : {f1 / "f1.bin", f2 / "f2.bin"}) {
        std::ofstream stream(file, std::ios::binary);
        ASSERT_TRUE(stream.good());

        stream.seekp(static_cast<std::streamoff>(cFileSize) - 1);
        stream.put('\0');
    }

    auto [size, err] = CalculateSize(root.string());

    ASSERT_EQ(err, aos::ErrorEnum::eNone);
    EXPECT_EQ(size, 2 * cFileSize);
    EXPECT_GT(size, static_cast<uintmax_t>(std::numeric_limits<int>::max()));
}

TEST_F(FSTest, MkTmpDirFailsIfParentMissing)
{
    auto [path, err] = MkTmpDir(std::string(cTestDir) + "/missing/parent", "pattern");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
    EXPECT_TRUE(path.empty());
}

TEST_F(FSTest, CalculateSizeNotSupported)
{
    auto [missingSize, missingErr] = CalculateSize(std::string(cTestDir) + "/missing");

    EXPECT_TRUE(missingErr.Is(ErrorEnum::eNotSupported)) << tests::utils::ErrorToStr(missingErr);
    EXPECT_EQ(missingSize, 0u);

    auto [deviceSize, deviceErr] = CalculateSize("/dev/null");

    EXPECT_TRUE(deviceErr.Is(ErrorEnum::eNotSupported)) << tests::utils::ErrorToStr(deviceErr);
    EXPECT_EQ(deviceSize, 0u);
}

TEST_F(FSTest, CalculateSizeOfRegularFile)
{
    const auto file = std::filesystem::path(cTestDir) / "file.bin";

    std::filesystem::create_directories(cTestDir);

    {
        std::ofstream stream(file, std::ios::binary);

        stream << "12345";
    }

    auto [size, err] = CalculateSize(file.string());

    EXPECT_TRUE(err.IsNone());
    EXPECT_EQ(size, 5u);
}

TEST_F(FSTest, ChangeOwnerFailsForMissingPath)
{
    EXPECT_ANY_THROW(ChangeOwner(std::string(cTestDir) + "/missing", getuid(), getgid()));
}

TEST_F(FSTest, ChangeOwnerRecursive)
{
    const auto root = std::filesystem::path(cTestDir) / "owner";

    std::filesystem::create_directories(root / "sub");

    {
        std::ofstream stream(root / "sub" / "file.txt");

        stream << "data";
    }

    // Changing the owner to the current one is always permitted.
    EXPECT_NO_THROW(ChangeOwner(root.string(), getuid(), getgid()));
}

TEST_F(FSTest, JoinPath)
{
    EXPECT_EQ(JoinPath("/base", "entry"), "/base/entry");
    EXPECT_EQ(JoinPath("/base/", "/entry"), "/base/entry");
    EXPECT_EQ(JoinPath("base", "a", "/b", std::string("c")), "base/a/b/c");
    EXPECT_EQ(JoinPath("", "a"), "a");
}

TEST_F(FSTest, GetMountPoint)
{
    auto [mountPoint, err] = GetMountPoint("/proc");

    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(mountPoint.rfind("/proc", 0), 0u) << mountPoint;

    std::filesystem::create_directories(cTestDir);

    auto [dirMountPoint, dirErr] = GetMountPoint(std::filesystem::absolute(cTestDir).string());

    ASSERT_TRUE(dirErr.IsNone()) << tests::utils::ErrorToStr(dirErr);
    EXPECT_FALSE(dirMountPoint.empty());
}

TEST_F(FSTest, GetMountPointFailsForMissingPath)
{
    auto [mountPoint, err] = GetMountPoint(std::string(cTestDir) + "/missing");

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
    EXPECT_TRUE(mountPoint.empty());
}

TEST_F(FSTest, GetBlockDevice)
{
    auto [device, err] = GetBlockDevice("/proc");

    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(device, "proc");

    auto [missingDevice, missingErr] = GetBlockDevice(std::string(cTestDir) + "/missing");

    EXPECT_TRUE(missingErr.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(missingErr);
    EXPECT_TRUE(missingDevice.empty());
}

} // namespace aos::common::utils
