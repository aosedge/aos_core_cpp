/*
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <climits>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <grp.h>
#include <map>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <sm/launcher/runtimes/container/filesystem.hpp>

using namespace testing;

namespace aos::sm::launcher {

namespace fs = std::filesystem;

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto cTestDirRoot = "/tmp/test_dir/launcher";

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

void CreateFile(const fs::path& filePath, const std::string& payload)
{
    std::ofstream file(filePath);

    file << payload;
    file.close();
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class ContainerFileSystemTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override { fs::remove_all(cTestDirRoot); }

    void TearDown() override { fs::remove_all(cTestDirRoot); }

    FileSystem mFileSystem;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ContainerFileSystemTest, CreateHostFSWhiteouts)
{
    std::vector<std::string> hostBinds     = {"bin", "sbin", "lib", "lib64", "usr"};
    auto                     whiteoutsPath = fs::path(cTestDirRoot) / "host" / "whiteouts";

    auto err = mFileSystem.CreateHostFSWhiteouts(whiteoutsPath.string(), hostBinds);
    EXPECT_EQ(err, ErrorEnum::eNone) << "CreateHostFSWhiteouts failed: " << tests::utils::ErrorToStr(err);

    for (const auto& entry : fs::directory_iterator(whiteoutsPath)) {
        auto item = entry.path().filename();

        EXPECT_TRUE(fs::exists(fs::path("/") / item));

        auto status = fs::status(entry.path());

        EXPECT_TRUE(fs::is_character_file(status));
        EXPECT_EQ(status.permissions(), fs::perms::none);

        EXPECT_EQ(std::find(hostBinds.begin(), hostBinds.end(), item.string()), hostBinds.end());
    }
}

TEST_F(ContainerFileSystemTest, CreateMountPoints)
{
    std::vector<Mount> mounts = {
        Mount {"proc", "/proc", "proc"},
        Mount {"tmpfs", "/dev", "tmpfs"},
        Mount {"sysfs", "/sys", "sysfs"},
        Mount {"/etc/hosts", "/etc/hosts", "bind", "rbind,ro"},
        Mount {"/var/log", "/var/log", "bind", "rbind"},
        Mount {"/tmp", "/tmp", "bind", "rw"},
    };

    auto mountPointDir = fs::path(cTestDirRoot) / "mountpoints";

    auto err = mFileSystem.CreateMountPoints(mountPointDir.string(), mounts);
    EXPECT_EQ(err, ErrorEnum::eNone) << "CreateMountPoints failed: " << tests::utils::ErrorToStr(err);

    for (const auto& mount : mounts) {
        auto mountPoint = mountPointDir / mount.mDestination.CStr();

        EXPECT_TRUE(fs::exists(mountPoint)) << "Mount point not created: " << mountPoint.string();

        if (mount.mType == "proc" || mount.mType == "tmpfs" || mount.mType == "sysfs") {
            EXPECT_TRUE(fs::is_directory(mountPoint));
        } else {
            if (fs::is_directory(mount.mSource.CStr())) {
                EXPECT_TRUE(fs::is_directory(mountPoint));
            } else {
                EXPECT_TRUE(fs::is_regular_file(mountPoint));
            }
        }
    }
}

TEST_F(ContainerFileSystemTest, PrepareNetworkDir)
{
    auto networkDir = fs::path(cTestDirRoot) / "network";

    auto err = mFileSystem.PrepareNetworkDir(networkDir.string());
    EXPECT_EQ(err, ErrorEnum::eNone) << "PrepareNetworkDir failed: " << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(fs::exists(networkDir / "etc")) << "Network etc dir not created";
}

TEST_F(ContainerFileSystemTest, WriteFile)
{
    auto filePath = fs::path(cTestDirRoot) / "file";

    fs::create_directories(filePath.parent_path());

    auto err = mFileSystem.WriteFile(filePath.string(), "line1\nline2\n");
    EXPECT_EQ(err, ErrorEnum::eNone) << "WriteFile failed: " << tests::utils::ErrorToStr(err);

    std::ifstream file(filePath);
    std::string   content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    EXPECT_EQ(content, "line1\nline2\n");
}

TEST_F(ContainerFileSystemTest, WriteFileFailsOnMissingDir)
{
    auto filePath = fs::path(cTestDirRoot) / "no-such-dir" / "file";

    auto err = mFileSystem.WriteFile(filePath.string(), "content");
    EXPECT_FALSE(err.IsNone()) << "WriteFile should fail for a missing directory";
}

TEST_F(ContainerFileSystemTest, GetAbsPath)
{
    auto relativePath = fs::path("some") / "relative" / "path";
    auto expectedPath = fs::absolute(relativePath).string();

    auto [absPath, err] = mFileSystem.GetAbsPath(relativePath.string());
    EXPECT_EQ(err, ErrorEnum::eNone) << "GetAbsPath failed: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(absPath, expectedPath) << "Absolute path mismatch";
}

TEST_F(ContainerFileSystemTest, GetGIDByName)
{
    const std::string groupName = "nogroup";

    auto [gid, err] = mFileSystem.GetGIDByName(groupName);
    EXPECT_EQ(err, ErrorEnum::eNone) << "GetGIDByName failed: " << tests::utils::ErrorToStr(err);

    auto grp = getgrnam(groupName.c_str());
    EXPECT_NE(grp, nullptr) << "can't get group id";

    EXPECT_EQ(gid, grp->gr_gid) << "GID mismatch";
}

TEST_F(ContainerFileSystemTest, GetGIDByNameFailsOnUnknownGroup)
{
    auto [gid, err] = mFileSystem.GetGIDByName("aos-unknown-test-group");

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << "Unexpected error: " << tests::utils::ErrorToStr(err);
    EXPECT_EQ(gid, 0);
}

TEST_F(ContainerFileSystemTest, DISABLED_PopulateHostDevices)
{
    const auto cRootDevicePath     = fs::path(cTestDirRoot) / "dev";
    const auto cTestDeviceFullPath = cRootDevicePath / "device1";

    if (!fs::exists(cRootDevicePath)) {
        fs::create_directories(cRootDevicePath);
    }

    if (auto res = mknod(cTestDeviceFullPath.c_str(), S_IFCHR, 0); res != 0) {
        FAIL() << "Can't create test device node: " << strerror(errno);
    }

    std::vector<oci::LinuxDevice> devices;

    auto err = mFileSystem.PopulateHostDevices(cTestDeviceFullPath, devices);
    EXPECT_EQ(err, ErrorEnum::eNone) << "PopulateHostDevices failed: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(devices.size(), 1);
    EXPECT_EQ(devices.front().mPath, cTestDeviceFullPath.c_str());
}

TEST_F(ContainerFileSystemTest, DISABLED_PopulateHostDevicesSymlink)
{
    const auto cRootDevicePath     = fs::path(cTestDirRoot) / "dev";
    const auto cTestDeviceFullPath = cRootDevicePath / "device1";

    if (!fs::exists(cRootDevicePath)) {
        fs::create_directories(cRootDevicePath);
    }

    if (auto res = mknod(cTestDeviceFullPath.c_str(), S_IFCHR, 0); res != 0) {
        FAIL() << "Can't create test device node: " << strerror(errno);
    }

    const auto currentPath = fs::current_path();

    fs::current_path(cRootDevicePath);
    fs::create_symlink("device1", "link");
    fs::current_path(currentPath);

    std::vector<oci::LinuxDevice> devices;

    auto err = mFileSystem.PopulateHostDevices((cRootDevicePath / "link"), devices);
    EXPECT_EQ(err, ErrorEnum::eNone) << "PopulateHostDevices failed: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(devices.size(), 1);
    EXPECT_EQ(devices.front().mPath, (cRootDevicePath / "link").c_str());
}

TEST_F(ContainerFileSystemTest, MakeDirAll)
{
    const auto testDir = fs::path(cTestDirRoot) / "dir" / "subdir1" / "subdir2";

    auto err = mFileSystem.MakeDirAll(testDir.string());
    EXPECT_EQ(err, ErrorEnum::eNone) << "MakeDirAll failed: " << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(fs::exists(testDir)) << "Directory not created";
}

TEST_F(ContainerFileSystemTest, ClearDir)
{
    const auto testDir = fs::path(cTestDirRoot) / "dir";

    fs::create_directories(testDir / "subdir");

    CreateFile(testDir / "file1", "test");
    CreateFile(testDir / "subdir" / "file2", "test");

    auto err = mFileSystem.ClearDir(testDir.string());
    EXPECT_EQ(err, ErrorEnum::eNone) << "ClearDir failed: " << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(fs::exists(testDir)) << "Directory removed";
    EXPECT_TRUE(fs::is_empty(testDir)) << "Directory not empty";
}

TEST_F(ContainerFileSystemTest, RemoveAll)
{
    const auto testDir = fs::path(cTestDirRoot) / "dir";

    fs::create_directories(testDir / "subdir");

    CreateFile(testDir / "file1", "test");
    CreateFile(testDir / "subdir" / "file2", "test");

    auto err = mFileSystem.RemoveAll(testDir.string());
    EXPECT_EQ(err, ErrorEnum::eNone) << "RemoveAll failed: " << tests::utils::ErrorToStr(err);

    EXPECT_FALSE(fs::exists(testDir)) << "Directory not removed";
}

TEST_F(ContainerFileSystemTest, ListDir)
{
    const auto testDir = fs::path(cTestDirRoot) / "dir";

    fs::create_directories(testDir);
    fs::create_directories(testDir / "subdir1");
    fs::create_directories(testDir / "subdir2");
    fs::create_directories(testDir / "subdir3");

    CreateFile(testDir / "file1", "test");
    CreateFile(testDir / "file2", "test");

    auto [entries, err] = mFileSystem.ListDir(testDir.string());
    EXPECT_TRUE(err.IsNone()) << "ListDir failed: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(entries.size(), 3);
    EXPECT_NE(std::find(entries.begin(), entries.end(), "subdir1"), entries.end()) << "subdir1 not listed";
    EXPECT_NE(std::find(entries.begin(), entries.end(), "subdir2"), entries.end()) << "subdir2 not listed";
    EXPECT_NE(std::find(entries.begin(), entries.end(), "subdir3"), entries.end()) << "subdir3 not listed";
}

TEST_F(ContainerFileSystemTest, ListDirFailsOnMissingDir)
{
    auto [entries, err] = mFileSystem.ListDir((fs::path(cTestDirRoot) / "no-such-dir").string());

    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
    EXPECT_TRUE(entries.empty());
}

TEST_F(ContainerFileSystemTest, CreateHostFSWhiteoutsFailsOnInvalidPath)
{
    const auto filePath = fs::path(cTestDirRoot) / "file";

    fs::create_directories(cTestDirRoot);
    CreateFile(filePath, "test");

    auto err = mFileSystem.CreateHostFSWhiteouts((filePath / "whiteouts").string(), {});
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerFileSystemTest, CreateMountPointsAppliesModeOption)
{
    std::vector<Mount> mounts = {
        Mount {"tmpfs", "/tmp", "tmpfs", "nosuid,size=65536k,mode=1777"},
        Mount {"tmpfs", "/run", "tmpfs", "nosuid,mode=0750"},
    };

    auto mountPointDir = fs::path(cTestDirRoot) / "mountpoints";

    auto err = mFileSystem.CreateMountPoints(mountPointDir.string(), mounts);
    ASSERT_TRUE(err.IsNone()) << "CreateMountPoints failed: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(fs::status(mountPointDir / "tmp").permissions(), static_cast<fs::perms>(01777));
    EXPECT_EQ(fs::status(mountPointDir / "run").permissions(), static_cast<fs::perms>(0750));
}

TEST_F(ContainerFileSystemTest, CreateMountPointsFailsOnInvalidPath)
{
    const auto filePath = fs::path(cTestDirRoot) / "file";

    fs::create_directories(cTestDirRoot);
    CreateFile(filePath, "test");

    auto err = mFileSystem.CreateMountPoints(filePath.string(), {Mount {"proc", "/proc", "proc"}});
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerFileSystemTest, PrepareNetworkDirFailsOnInvalidPath)
{
    const auto filePath = fs::path(cTestDirRoot) / "file";

    fs::create_directories(cTestDirRoot);
    CreateFile(filePath, "test");

    auto err = mFileSystem.PrepareNetworkDir(filePath.string());
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerFileSystemTest, PrepareServiceStorage)
{
    const auto storagePath = fs::path(cTestDirRoot) / "storages" / "storage1";

    auto err = mFileSystem.PrepareServiceStorage(storagePath.string(), getuid(), getgid());
    ASSERT_TRUE(err.IsNone()) << "PrepareServiceStorage failed: " << tests::utils::ErrorToStr(err);

    struct stat sb { };

    ASSERT_EQ(stat(storagePath.c_str(), &sb), 0);

    EXPECT_TRUE(S_ISDIR(sb.st_mode));
    EXPECT_EQ(sb.st_mode & 0777, 0755);
    EXPECT_EQ(sb.st_uid, getuid());
    EXPECT_EQ(sb.st_gid, getgid());

    // Existing storage is kept as is.
    CreateFile(storagePath / "data", "data");

    err = mFileSystem.PrepareServiceStorage(storagePath.string(), getuid(), getgid());
    ASSERT_TRUE(err.IsNone()) << "PrepareServiceStorage failed: " << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(fs::exists(storagePath / "data"));
}

TEST_F(ContainerFileSystemTest, PrepareServiceStorageFailsOnInvalidPath)
{
    const auto filePath = fs::path(cTestDirRoot) / "file";

    fs::create_directories(cTestDirRoot);
    CreateFile(filePath, "test");

    auto err = mFileSystem.PrepareServiceStorage((filePath / "storage").string(), getuid(), getgid());
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerFileSystemTest, PrepareServiceState)
{
    const auto statePath = fs::path(cTestDirRoot) / "states" / "state1.dat";

    auto err = mFileSystem.PrepareServiceState(statePath.string(), getuid(), getgid());
    ASSERT_TRUE(err.IsNone()) << "PrepareServiceState failed: " << tests::utils::ErrorToStr(err);

    struct stat sb { };

    ASSERT_EQ(stat(statePath.c_str(), &sb), 0);

    EXPECT_TRUE(S_ISREG(sb.st_mode));
    EXPECT_EQ(sb.st_mode & 0777, 0600);
    EXPECT_EQ(sb.st_size, 0);
    EXPECT_EQ(sb.st_uid, getuid());
    EXPECT_EQ(sb.st_gid, getgid());

    // Existing state is kept as is.
    CreateFile(statePath, "state");

    err = mFileSystem.PrepareServiceState(statePath.string(), getuid(), getgid());
    ASSERT_TRUE(err.IsNone()) << "PrepareServiceState failed: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(fs::file_size(statePath), 5);
}

TEST_F(ContainerFileSystemTest, PrepareServiceStateFailsOnInvalidPath)
{
    const auto filePath = fs::path(cTestDirRoot) / "file";

    fs::create_directories(cTestDirRoot);
    CreateFile(filePath, "test");

    auto err = mFileSystem.PrepareServiceState((filePath / "states" / "state.dat").string(), getuid(), getgid());
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerFileSystemTest, PopulateHostDevicesFromCharDevice)
{
    struct stat sb { };

    ASSERT_EQ(stat("/dev/null", &sb), 0);

    std::vector<oci::LinuxDevice> devices;

    auto err = mFileSystem.PopulateHostDevices("/dev/null", devices);
    ASSERT_TRUE(err.IsNone()) << "PopulateHostDevices failed: " << tests::utils::ErrorToStr(err);

    ASSERT_EQ(devices.size(), 1);

    EXPECT_EQ(devices[0].mPath, "/dev/null");
    EXPECT_EQ(devices[0].mType, "c");
    EXPECT_EQ(devices[0].mMajor, major(sb.st_rdev));
    EXPECT_EQ(devices[0].mMinor, minor(sb.st_rdev));
    EXPECT_EQ(devices[0].mFileMode, Optional<uint32_t>(sb.st_mode & ~S_IFMT));
    EXPECT_EQ(devices[0].mUID, Optional<uid_t>(sb.st_uid));
    EXPECT_EQ(devices[0].mGID, Optional<gid_t>(sb.st_gid));
}

TEST_F(ContainerFileSystemTest, PopulateHostDevicesFromDir)
{
    const auto devDir = fs::path(cTestDirRoot) / "dev";

    fs::create_directories(devDir / "subdir");

    ASSERT_EQ(mkfifo((devDir / "fifo").c_str(), 0600), 0) << strerror(errno);

    // Absolute and relative symlinks are resolved, but reported with the link path.
    fs::create_symlink("/dev/null", devDir / "subdir" / "null");
    fs::create_symlink("../fifo", devDir / "subdir" / "fifo-link");

    std::vector<oci::LinuxDevice> devices;

    auto err = mFileSystem.PopulateHostDevices(devDir.string(), devices);
    ASSERT_TRUE(err.IsNone()) << "PopulateHostDevices failed: " << tests::utils::ErrorToStr(err);

    std::map<std::string, std::string> deviceTypes;

    for (const auto& device : devices) {
        deviceTypes[device.mPath.CStr()] = device.mType.CStr();
    }

    std::map<std::string, std::string> expectedTypes = {
        {(devDir / "fifo").string(), "p"},
        {(devDir / "subdir" / "null").string(), "c"},
        {(devDir / "subdir" / "fifo-link").string(), "p"},
    };

    EXPECT_EQ(deviceTypes, expectedTypes);
}

TEST_F(ContainerFileSystemTest, PopulateHostDevicesFailsOnRegularFile)
{
    const auto devDir = fs::path(cTestDirRoot) / "dev";

    fs::create_directories(devDir);
    CreateFile(devDir / "file", "not a device");

    std::vector<oci::LinuxDevice> devices;

    auto err = mFileSystem.PopulateHostDevices(devDir.string(), devices);
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(devices.empty());
}

TEST_F(ContainerFileSystemTest, PopulateHostDevicesFailsOnMissingDevice)
{
    std::vector<oci::LinuxDevice> devices;

    auto err = mFileSystem.PopulateHostDevices((fs::path(cTestDirRoot) / "no-such-device").string(), devices);
    EXPECT_FALSE(err.IsNone());

    EXPECT_TRUE(devices.empty());
}

TEST_F(ContainerFileSystemTest, MakeDirAllFailsOnInvalidPath)
{
    const auto filePath = fs::path(cTestDirRoot) / "file";

    fs::create_directories(cTestDirRoot);
    CreateFile(filePath, "test");

    auto err = mFileSystem.MakeDirAll((filePath / "dir").string());
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);

    err = mFileSystem.ClearDir((filePath / "dir").string());
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerFileSystemTest, PathExists)
{
    fs::create_directories(cTestDirRoot);

    EXPECT_TRUE(mFileSystem.PathExists(cTestDirRoot));
    EXPECT_FALSE(mFileSystem.PathExists((fs::path(cTestDirRoot) / "no-such-path").string()));

    // Too long path name component: stat fails with ENAMETOOLONG, which is reported as not existing path.
    EXPECT_FALSE(mFileSystem.PathExists((fs::path(cTestDirRoot) / std::string(NAME_MAX + 1, 'a')).string()));
}

TEST_F(ContainerFileSystemTest, UmountServiceRootFSOnMissingPath)
{
    auto err = mFileSystem.UmountServiceRootFS((fs::path(cTestDirRoot) / "rootfs").string());
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

// Umount is retried with 1s and 2s delays, so this test takes about 3 seconds.
TEST_F(ContainerFileSystemTest, UmountServiceRootFSFailsOnNotMountedDir)
{
    const auto rootfsPath = fs::path(cTestDirRoot) / "rootfs";

    fs::create_directories(rootfsPath);

    // Umounting a dir which is not a mount point fails with or without privileges.
    auto err = mFileSystem.UmountServiceRootFS(rootfsPath.string());
    EXPECT_FALSE(err.IsNone());

    EXPECT_TRUE(fs::exists(rootfsPath));
}

// Mount is retried with 1s and 2s delays, so this test takes about 3 seconds.
TEST_F(ContainerFileSystemTest, MountServiceRootFSFailsOnMissingLayer)
{
    const auto rootfsPath = fs::path(cTestDirRoot) / "rootfs";

    // Mounting overlay with not existing lower dirs fails with or without privileges.
    auto err = mFileSystem.MountServiceRootFS(rootfsPath.string(),
        {(fs::path(cTestDirRoot) / "layer1").string(), (fs::path(cTestDirRoot) / "layer2").string()});
    EXPECT_FALSE(err.IsNone());

    EXPECT_TRUE(fs::is_directory(rootfsPath));
}

} // namespace aos::sm::launcher
