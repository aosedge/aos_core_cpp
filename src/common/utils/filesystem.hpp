/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_COMMON_UTILS_FILESYSTEM_HPP_
#define AOS_COMMON_UTILS_FILESYSTEM_HPP_

#include <sys/stat.h>

#include <filesystem>
#include <string>
#include <utility>

#include <core/common/tools/error.hpp>

namespace aos::common::utils {

/**
 * Creates a temporary directory using mkdtemp.
 *
 * @param dir Directory path where the temporary directory will be created.
 *            If empty, the system's temp directory will be used.
 * @param pattern Directory name pattern. The pattern must end with ".XXXXXX",
 *                where each 'X' will be replaced by a random character.
 *                If the pattern doesn't end with ".XXXXXX", it will be appended.
 *                Examples:
 *                - "tempdir.XXXXXX" might result in "tempdir.a1b2c3"
 *                - "mydir_" will become "mydir_.XXXXXX" and might result in "mydir_.a1b2c3"
 *                - If empty, "tmp.XXXXXX" will be used
 * @return RetWithError<std::string> containing the path of the created directory
 *         on success, or an error message on failure.
 */
RetWithError<std::string> MkTmpDir(const std::string& dir = "", const std::string& pattern = "");

/**
 * Calculates the size of a file or directory.
 *
 * @param path path to the file or directory.
 * @return RetWithError<uintmax_t>.
 */
RetWithError<uintmax_t> CalculateSize(const std::string& path);

/**
 * Changes owner of file or directory.
 *
 * @param path file or directory path.
 * @param uid user ID.
 * @param gid group ID.
 */
void ChangeOwner(const std::string& path, uid_t uid, gid_t gid);

/**
 * Joins base path and one or more entries into a single path.
 *
 * @param base base path.
 * @param entry first path entry.
 * @param entries additional path entries (variadic).
 * @return std::string.
 */
template <typename... Args>
std::string JoinPath(const std::string& base, const std::string& entry, Args&&... entries)
{
    auto append = [](std::filesystem::path& path, const std::string& component) {
        path /= (!component.empty() && component.front() == '/') ? component.substr(1) : component;
    };

    std::filesystem::path path(base);

    append(path, entry);
    (append(path, std::string(std::forward<Args>(entries))), ...);

    return path.string();
}

/**
 * Gets mount point for the given directory.
 *
 * @param dir directory path.
 * @return RetWithError<std::string>.
 */
RetWithError<std::string> GetMountPoint(const std::string& dir);

/**
 * Gets block device for the given path.
 *
 * @param path file or directory path.
 * @return RetWithError<std::string>.
 */
RetWithError<std::string> GetBlockDevice(const std::string& path);

/**
 * Reads file content.
 *
 * EIO and EBADMSG errors are returned as ErrorEnum::eIntegrity, ENOENT as ErrorEnum::eNotFound, any other errno as is.
 *
 * @param path file path.
 * @return RetWithError<std::string>.
 */
RetWithError<std::string> ReadFile(const std::filesystem::path& path);

/**
 * Writes file content. The file is created if it doesn't exist and truncated otherwise.
 *
 * EIO and EBADMSG errors are returned as ErrorEnum::eIntegrity, ENOENT as ErrorEnum::eNotFound, any other errno as is.
 *
 * @param path file path.
 * @param content file content.
 * @param perm permissions of a created file.
 * @return Error.
 */
Error WriteFile(const std::filesystem::path& path, const std::string& content, mode_t perm = S_IRUSR | S_IWUSR);

/**
 * Syncs file or directory content to the storage.
 *
 * @param path file or directory path.
 * @param syncFS sync the whole file system containing the path instead of the path only.
 * @return Error.
 */
Error SyncPath(const std::filesystem::path& path, bool syncFS = false);

/**
 * Returns temporary file path for the given path.
 *
 * @param path file path.
 * @return std::filesystem::path.
 */
std::filesystem::path GetTmpPath(const std::filesystem::path& path);

/**
 * Checks if the path is a temporary file path.
 *
 * @param path file path.
 * @return bool.
 */
bool IsTmpPath(const std::filesystem::path& path);

/**
 * Removes file. Missing file is not an error.
 *
 * @param path file path.
 * @return Error.
 */
Error RemoveFile(const std::filesystem::path& path);

/**
 * Removes file and syncs parent directory. Missing file is not an error.
 *
 * @param path file path.
 * @return Error.
 */
Error RemoveFileDurable(const std::filesystem::path& path);

/**
 * Makes file content durable: syncs temporary file, then atomically renames it to the destination path and syncs
 * parent directory. On error temporary file is removed.
 *
 * @param tmpPath temporary file path.
 * @param path destination file path.
 * @return Error.
 */
Error CommitFile(const std::filesystem::path& tmpPath, const std::filesystem::path& path);

/**
 * Writes file durably through a temporary file. The file is created with owner read and write permissions.
 *
 * @param path file path.
 * @param content file content.
 * @return Error.
 */
Error WriteFileDurable(const std::filesystem::path& path, const std::string& content);

} // namespace aos::common::utils

#endif
