/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_COMMON_UTILS_EXEC_HPP_
#define AOS_COMMON_UTILS_EXEC_HPP_

#include <functional>
#include <initializer_list>
#include <string>
#include <sys/types.h>
#include <vector>

#include <core/common/tools/error.hpp>
#include <core/common/types/common.hpp>

namespace aos::common::utils {

/**
 * Executes command and return its output.
 *
 * @param args command arguments (first argument is program name).
 * @param expectedExitCodes expected command exit codes (default is 0).
 * @return RetWithError<std::string>.
 */
RetWithError<std::string> ExecCommand(
    const std::vector<std::string>& args, const std::initializer_list<int>& expectedExitCodes = {0});

/**
 * Executes a command that daemonizes into a long-running process, letting it inherit this process's
 * stdout/stderr instead of a pipe that would have to be closed once the immediate command exits, cutting
 * off the daemonized process's own output. No other file descriptor of this process is inherited, except
 * the ones given in fds.
 *
 * @param args command arguments (first argument is program name).
 * @param env additional environment variables in NAME=value form.
 * @param fds file descriptors passed to the command: fds[i] is available to it as fd 3 + i.
 * @param onSpawned called with the command's pid once it's spawned, before waiting for it to exit, e.g. to move it
 * into another cgroup. The command is still waited for if it fails: it must not leave the command blocked, e.g. it
 * may kill it. Its error is returned then, instead of the command's exit status.
 * @param expectedExitCodes expected command exit codes (default is 0).
 * @return Error.
 */
Error ExecDetachedCommand(const std::vector<std::string>& args, const std::vector<std::string>& env = {},
    const std::vector<int>& fds = {}, const std::function<Error(pid_t)>& onSpawned = {},
    const std::initializer_list<int>& expectedExitCodes = {0});

} // namespace aos::common::utils

#endif
