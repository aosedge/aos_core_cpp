/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <mntent.h>
#include <numeric>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include <Poco/UUID.h>
#include <Poco/UUIDGenerator.h>

#include <core/common/tools/fs.hpp>

#include "exception.hpp"
#include "filesystem.hpp"

namespace aos::common::utils {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto cMtabPath       = "/proc/mounts";
constexpr auto cTmpExtension   = ".tmp";
constexpr auto cReadBufferSize = 4096;

}; // namespace

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

RetWithError<std::string> MkTmpDir(const std::string& dir, const std::string& pattern)
{
    std::string tempPattern = pattern.empty() ? "tmp.XXXXXX" : pattern;
    std::string directory   = dir;

    if (directory.empty()) {
        // mkdtemp creates the directory with a unique name and 0700 permissions
        directory = std::filesystem::temp_directory_path().string(); // NOSONAR cpp:S5443 - created by mkdtemp
    }

    if (tempPattern.length() < 7 || tempPattern.substr(tempPattern.length() - 7) != ".XXXXXX") {
        tempPattern += ".XXXXXX";
    }

    std::string fullPath = (std::filesystem::path(directory) / tempPattern).string();

    std::vector<char> mutablePath(fullPath.begin(), fullPath.end());
    mutablePath.push_back('\0');

    const char* result = mkdtemp(mutablePath.data());

    if (result == nullptr) {
        return {"", Error(ErrorEnum::eFailed, strerror(errno))};
    }

    return {std::string(result), ErrorEnum::eNone};
}

RetWithError<uintmax_t> CalculateSize(const std::string& path) // NOSONAR cpp:S6010 - string path is a part of the API
{
    if (std::filesystem::is_regular_file(path)) {
        return std::filesystem::file_size(path);
    }

    if (std::filesystem::is_directory(path)) {
        return std::accumulate(std::filesystem::recursive_directory_iterator(path),
            std::filesystem::recursive_directory_iterator(), uintmax_t {0}, [](uintmax_t total, const auto& entry) {
                return (std::filesystem::is_regular_file(entry)) ? (total + std::filesystem::file_size(entry)) : total;
            });
    }

    return {0, ErrorEnum::eNotSupported};
}

void ChangeOwner(const std::string& path, uid_t uid, gid_t gid) // NOSONAR cpp:S6010 - string path is a part of the API
{
    auto changeOwner = [](const std::string& path, uid_t uid, gid_t gid) {
        if (lchown(path.c_str(), uid, gid) == -1) {
            AOS_ERROR_THROW(errno, "can't change file owner");
        }
    };

    changeOwner(path, uid, gid);

    if (std::filesystem::is_regular_file(path)) {
        return;
    }

    for (const auto& entry : std::filesystem::recursive_directory_iterator(path)) {
        changeOwner(entry.path().string(), uid, gid);
    }
}

RetWithError<std::string> GetMountPoint(const std::string& dir)
{
    struct stat dirStat;

    if (stat(dir.c_str(), &dirStat) != 0) {
        return {"", Error(ErrorEnum::eNotFound, "failed to stat directory")};
    }

    auto mtab = std::unique_ptr<FILE, decltype(&endmntent)>(setmntent(cMtabPath, "r"), &endmntent);
    if (!mtab) {
        return {"", Error(ErrorEnum::eNotFound, "failed to open /proc/mounts")};
    }

    const struct mntent* entry = nullptr;
    std::string          bestMountPoint;

    while ((entry = getmntent(mtab.get())) != nullptr) {
        struct stat mountStat;

        if (stat(entry->mnt_dir, &mountStat) != 0) {
            continue;
        }

        if (dirStat.st_dev == mountStat.st_dev) {
            const char* mp = entry->mnt_dir;

            if (strlen(mp) > bestMountPoint.length()) {
                bestMountPoint = mp;
            }
        }
    }

    if (bestMountPoint.empty()) {
        return {"", Error(ErrorEnum::eNotFound, "failed to find mount point")};
    }

    return bestMountPoint;
}

RetWithError<std::string> GetBlockDevice(const std::string& path)
{
    struct stat dirStat;

    if (stat(path.c_str(), &dirStat) != 0) {
        return {"", Error(ErrorEnum::eNotFound, "failed to stat directory")};
    }

    auto mtab = std::unique_ptr<FILE, decltype(&endmntent)>(setmntent(cMtabPath, "r"), &endmntent);
    if (!mtab) {
        return {"", Error(ErrorEnum::eNotFound, "failed to open /proc/mounts")};
    }

    const struct mntent* entry = nullptr;

    while ((entry = getmntent(mtab.get())) != nullptr) {
        struct stat mountStat;

        if (stat(entry->mnt_dir, &mountStat) != 0) {
            continue;
        }

        if (dirStat.st_dev == mountStat.st_dev) {
            return std::string(entry->mnt_fsname);
        }
    }

    return {"", Error(ErrorEnum::eNotFound, "failed to find block device")};
}

RetWithError<std::string> ReadFile(const std::filesystem::path& path)
{
    const auto fd = open(path.c_str(), O_RDONLY | O_CLOEXEC); // NOSONAR
    if (fd == -1) {
        return {{}, fs::FileErrnoToError(errno, "can't open file")};
    }

    std::string       content;
    std::vector<char> buffer(cReadBufferSize);

    while (true) {
        const auto size = read(fd, buffer.data(), buffer.size());
        if (size == -1) {
            if (errno == EINTR) {
                continue;
            }

            const auto err = fs::FileErrnoToError(errno, "can't read file");

            (void)close(fd);

            return {{}, err};
        }

        if (size == 0) {
            break;
        }

        (void)content.append(buffer.data(), static_cast<size_t>(size));
    }

    if (close(fd) != 0) {
        return {{}, fs::FileErrnoToError(errno, "can't close file")};
    }

    return content;
}

Error WriteFile(const std::filesystem::path& path, const std::string& content, mode_t perm) // NOSONAR cpp:S6009
{
    const auto fd = open(path.c_str(), O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, perm); // NOSONAR
    if (fd == -1) {
        return fs::FileErrnoToError(errno, "can't open file");
    }

    for (size_t pos = 0; pos < content.size();) {
        const auto size = write(fd, content.data() + pos, content.size() - pos);
        if (size == -1) {
            if (errno == EINTR) {
                continue;
            }

            const auto err = fs::FileErrnoToError(errno, "can't write file");

            (void)close(fd);

            return err;
        }

        pos += static_cast<size_t>(size);
    }

    if (close(fd) != 0) {
        return fs::FileErrnoToError(errno, "can't close file");
    }

    return ErrorEnum::eNone;
}

Error SyncPath(const std::filesystem::path& path, bool syncFS)
{
    const auto fd
        = open(path.c_str(), O_RDONLY | O_CLOEXEC); // NOSONAR cppsecurity:S2083 "path is validated by the caller"
    if (fd == -1) {
        return Error(errno, "can't open path");
    }

    Error err;

    if (const auto ret = syncFS ? syncfs(fd) : fsync(fd); ret == -1) {
        err = Error(errno, syncFS ? "can't sync file system" : "can't sync file");
    }

    (void)close(fd);

    return err;
}

std::filesystem::path GetTmpPath(const std::filesystem::path& path)
{
    auto tmpPath = path;

    tmpPath += cTmpExtension;

    return tmpPath;
}

bool IsTmpPath(const std::filesystem::path& path)
{
    return path.extension() == cTmpExtension;
}

Error RemoveFile(const std::filesystem::path& path)
{
    if (unlink(path.c_str()) != 0 && errno != ENOENT) { // NOSONAR
        return Error(errno, "can't remove file");
    }

    return ErrorEnum::eNone;
}

Error RemoveFileDurable(const std::filesystem::path& path)
{
    if (auto err = RemoveFile(path); !err.IsNone()) {
        return err;
    }

    return SyncPath(path.parent_path());
}

Error CommitFile(const std::filesystem::path& tmpPath, const std::filesystem::path& path)
{
    auto err = SyncPath(tmpPath);

    if (err.IsNone() && rename(tmpPath.c_str(), path.c_str()) != 0) { // NOSONAR
        err = Error(errno, "can't rename file");
    }

    if (!err.IsNone()) {
        (void)RemoveFile(tmpPath);

        return err;
    }

    return SyncPath(path.parent_path());
}

Error WriteFileDurable(const std::filesystem::path& path, const std::string& content)
{
    const auto tmpPath = GetTmpPath(path);

    if (auto err = WriteFile(tmpPath, content); !err.IsNone()) {
        (void)RemoveFile(tmpPath);

        return err;
    }

    return CommitFile(tmpPath, path);
}

} // namespace aos::common::utils
