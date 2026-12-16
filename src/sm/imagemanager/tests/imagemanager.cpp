/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <sys/stat.h>

#include <filesystem>
#include <fstream>

#include <Poco/Pipe.h>
#include <Poco/PipeStream.h>
#include <Poco/Process.h>
#include <Poco/StreamCopier.h>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <common/utils/exec.hpp>
#include <common/utils/filesystem.hpp>
#include <common/utils/image.hpp>
#include <sm/imagemanager/imagehandler.hpp>

using namespace testing;

namespace aos::sm::imagemanager {

namespace {

/***********************************************************************************************************************
 * Constants
 **********************************************************************************************************************/

constexpr auto cTestDirRoot = "/tmp/imagemanager_test";

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

void CreateTarGzArchive(const std::filesystem::path& sourceDir, const std::filesystem::path& archivePath)
{
    auto [_, err] = common::utils::ExecCommand({"tar", "-czf", archivePath.string(), "-C", sourceDir.string(), "."});
    EXPECT_TRUE(err.IsNone()) << "Failed to create tar.gz archive: " << tests::utils::ErrorToStr(err);

    std::filesystem::remove_all(sourceDir);
}

void CreateFileWithContent(const std::filesystem::path& filePath, const std::string& content)
{
    std::ofstream ofs(filePath);

    ofs << content;
    ofs.close();
}

void CreateTestLayerContent(const std::filesystem::path& path)
{
    std::filesystem::create_directories(path);

    CreateFileWithContent(path / "file1.txt", "This is file 1");
    CreateFileWithContent(path / "file2.txt", "This is file 2");
    CreateFileWithContent(path / "file3.txt", "This is file 3");

    std::filesystem::create_directory(path / "dir1");

    CreateFileWithContent(path / "dir1" / "file4.txt", "This is file 4 in dir1");
    CreateFileWithContent(path / "dir1" / "file5.txt", "This is file 5 in dir1");
    CreateFileWithContent(path / "dir1" / "file6.txt", "This is file 6 in dir1");

    std::filesystem::create_directory(path / "dir2");

    CreateFileWithContent(path / "dir2" / "file7.txt", "This is file 7 in dir2");
    CreateFileWithContent(path / "dir2" / "file8.txt", "This is file 8 in dir2");
    CreateFileWithContent(path / "dir2" / "file9.txt", "This is file 9 in dir2");
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class ImageManagerTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        auto err = mImageHandler.Init(getuid(), getgid());
        ASSERT_TRUE(err.IsNone()) << "Failed to init image handler: " << tests::utils::ErrorToStr(err);
    }

    void TearDown() override { std::filesystem::remove_all(cTestDirRoot); }

    ImageHandler mImageHandler;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ImageManagerTest, UnpackLayer)
{
    auto layerPath = std::filesystem::path(cTestDirRoot) / "input-layer";

    CreateTestLayerContent(layerPath.string());

    auto [layerDigest, err] = common::utils::CalculateDirDigest(layerPath.string());
    EXPECT_TRUE(err.IsNone()) << "Failed to calculate test layer digest: " << tests::utils::ErrorToStr(err);

    size_t layerSize;

    Tie(layerSize, err) = common::utils::CalculateSize(layerPath.string());
    EXPECT_TRUE(err.IsNone()) << "Failed to calculate test layer size: " << tests::utils::ErrorToStr(err);

    auto archivePath = std::filesystem::path(cTestDirRoot) / "layer.tar.gz";

    CreateTarGzArchive(layerPath, archivePath);

    size_t unpackedSize;

    Tie(unpackedSize, err) = mImageHandler.GetUnpackedLayerSize(archivePath.c_str(), oci::cMediaTypeLayerTarGZip);
    EXPECT_TRUE(err.IsNone()) << "Failed to get unpacked layer size: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(unpackedSize, layerSize) << "Unpacked layer size mismatch, expected: " << layerSize
                                       << ", got: " << unpackedSize;

    auto unpackedPath = std::filesystem::path(cTestDirRoot) / "unpacked-layer";

    err = mImageHandler.UnpackLayer(archivePath.c_str(), unpackedPath.string().c_str(), oci::cMediaTypeLayerTarGZip);
    EXPECT_TRUE(err.IsNone()) << "Failed to unpack layer: " << tests::utils::ErrorToStr(err);

    StaticString<oci::cDigestLen> unpackedDigest;

    Tie(unpackedDigest, err) = mImageHandler.GetUnpackedLayerDigest(unpackedPath.string().c_str());
    EXPECT_TRUE(err.IsNone()) << "Failed to get unpacked layer digest: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(unpackedDigest, layerDigest.c_str())
        << "Unpacked layer digest mismatch, expected: " << layerDigest.c_str() << ", got: " << unpackedDigest.CStr();
}

TEST_F(ImageManagerTest, UnsupportedMediaTypeIsRejected)
{
    const auto unpackedPath = std::filesystem::path(cTestDirRoot) / "unpacked";

    auto err = mImageHandler.UnpackLayer("archive.tar", unpackedPath.string().c_str(), "application/unknown");
    EXPECT_TRUE(err.Is(ErrorEnum::eNotSupported)) << tests::utils::ErrorToStr(err);

    EXPECT_FALSE(std::filesystem::exists(unpackedPath));

    auto [size, sizeErr] = mImageHandler.GetUnpackedLayerSize("archive.tar", "application/unknown");
    EXPECT_TRUE(sizeErr.Is(ErrorEnum::eNotSupported)) << tests::utils::ErrorToStr(sizeErr);
    EXPECT_EQ(size, 0);
}

TEST_F(ImageManagerTest, UnpackLayerFailsIfArchiveDoesNotExist)
{
    const auto unpackedPath = std::filesystem::path(cTestDirRoot) / "unpacked";

    auto err = mImageHandler.UnpackLayer(
        "not_existing_archive.tar.gz", unpackedPath.string().c_str(), oci::cMediaTypeLayerTarGZip);
    EXPECT_FALSE(err.IsNone());
}

TEST_F(ImageManagerTest, GetUnpackedLayerSizeFailsIfArchiveDoesNotExist)
{
    auto [size, err] = mImageHandler.GetUnpackedLayerSize("not_existing_archive.tar", oci::cMediaTypeLayerTar);

    EXPECT_FALSE(err.IsNone());
    EXPECT_EQ(size, 0);
}

TEST_F(ImageManagerTest, UnpackLayerHandlesOCIWhiteouts)
{
    const auto layerPath = std::filesystem::path(cTestDirRoot) / "whiteout-layer";

    std::filesystem::create_directories(layerPath / "dir");

    CreateFileWithContent(layerPath / "dir" / "kept.txt", "kept");
    CreateFileWithContent(layerPath / "dir" / ".wh.removed.txt", "");

    const auto archivePath = std::filesystem::path(cTestDirRoot) / "whiteout.tar.gz";

    CreateTarGzArchive(layerPath, archivePath);

    const auto unpackedPath = std::filesystem::path(cTestDirRoot) / "whiteout-unpacked";

    auto err
        = mImageHandler.UnpackLayer(archivePath.c_str(), unpackedPath.string().c_str(), oci::cMediaTypeLayerTarGZip);

    // Whiteout conversion creates a character device node, which depends on the privileges of the test runner:
    // either the node is created and the marker removed, or the conversion reports an error.
    if (err.IsNone()) {
        struct stat st { };

        ASSERT_EQ(lstat((unpackedPath / "dir" / "removed.txt").c_str(), &st), 0);
        EXPECT_TRUE(S_ISCHR(st.st_mode));
        EXPECT_FALSE(std::filesystem::exists(unpackedPath / "dir" / ".wh.removed.txt"));
    } else {
        EXPECT_FALSE(std::filesystem::exists(unpackedPath / "dir" / "removed.txt"));
        EXPECT_TRUE(std::filesystem::exists(unpackedPath / "dir" / ".wh.removed.txt"));
    }

    EXPECT_TRUE(std::filesystem::exists(unpackedPath / "dir" / "kept.txt"));
}

TEST_F(ImageManagerTest, UnpackLayerHandlesOCIOpaqueWhiteout)
{
    const auto layerPath = std::filesystem::path(cTestDirRoot) / "opaque-layer";

    std::filesystem::create_directories(layerPath / "dir");

    CreateFileWithContent(layerPath / "dir" / ".wh..wh..opq", "");

    const auto archivePath = std::filesystem::path(cTestDirRoot) / "opaque.tar.gz";

    CreateTarGzArchive(layerPath, archivePath);

    const auto unpackedPath = std::filesystem::path(cTestDirRoot) / "opaque-unpacked";

    auto err
        = mImageHandler.UnpackLayer(archivePath.c_str(), unpackedPath.string().c_str(), oci::cMediaTypeLayerTarGZip);

    // Setting the trusted.overlay.opaque attribute requires CAP_SYS_ADMIN: without it the conversion fails and the
    // marker file stays in place, with it the marker is removed.
    EXPECT_EQ(err.IsNone(), !std::filesystem::exists(unpackedPath / "dir" / ".wh..wh..opq"));
}

} // namespace aos::sm::imagemanager
