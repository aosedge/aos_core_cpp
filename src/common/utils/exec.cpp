/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <iterator>
#include <sstream>
#include <string_view>

#include <core/common/tools/memory.hpp>

#include "exec.hpp"

extern char** environ;

namespace aos::common::utils {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

// Builds argv/envp arrays for posix_spawn. NOTIFY_SOCKET is excluded from the environment: it's meant for
// this process's own sd_notify() calls, and a spawned child that inherits it may try to use it for its own
// notifications, which can fail or behave unexpectedly. Building an explicit envp per call (rather than
// mutating the process-wide environment) needs no locking, so concurrent callers spawn fully in parallel.
// Variables given in env override the inherited ones of the same name.
class SpawnArgs {
public:
    SpawnArgs(const std::vector<std::string>& args, const std::vector<std::string>& env)
    {
        mArgv.reserve(args.size() + 1);

        (void)std::transform(args.begin(), args.end(), std::back_inserter(mArgv),
            [](const std::string& arg) { return const_cast<char*>(arg.c_str()); });

        mArgv.push_back(nullptr);

        for (char** var = environ; *var != nullptr; ++var) {
            if (HasName(*var, "NOTIFY_SOCKET=")) {
                continue;
            }

            if (std::any_of(env.begin(), env.end(), [var](const std::string& extra) {
                    const auto nameEnd = extra.find('=');

                    return nameEnd != std::string::npos
                        && HasName(*var, std::string_view(extra).substr(0, nameEnd + 1));
                })) {
                continue;
            }

            mEnvp.push_back(*var);
        }

        (void)std::transform(env.begin(), env.end(), std::back_inserter(mEnvp),
            [](const std::string& var) { return const_cast<char*>(var.c_str()); });

        mEnvp.push_back(nullptr);
    }

    char* const* Argv() { return mArgv.data(); }
    char* const* Envp() { return mEnvp.data(); }

private:
    // name includes the trailing '='.
    static bool HasName(std::string_view var, std::string_view name) { return var.rfind(name, 0) == 0; }

    std::vector<char*> mArgv;
    std::vector<char*> mEnvp;
};

Error SpawnProcess(const std::vector<std::string>& args, const std::vector<std::string>& env,
    const posix_spawn_file_actions_t* fileActions, pid_t& pid)
{
    if (args.empty()) {
        return Error(ErrorEnum::eInvalidArgument, "exec command requires at least one argument");
    }

    if (SpawnArgs spawnArgs(args, env);
        posix_spawnp(&pid, args[0].c_str(), fileActions, nullptr, spawnArgs.Argv(), spawnArgs.Envp()) != 0) {
        return Error(ErrorEnum::eRuntime, "can't spawn process");
    }

    return ErrorEnum::eNone;
}

int WaitForExitCode(pid_t pid)
{
    int status = 0;

    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return -1;
        }
    }

    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

Error CheckExitCode(int rc, std::string_view output, const std::initializer_list<int>& expectedExitCodes)
{
    if (std::find(expectedExitCodes.begin(), expectedExitCodes.end(), rc) != expectedExitCodes.end()) {
        return ErrorEnum::eNone;
    }

    std::ostringstream err;

    err << "exit=" << rc;

    if (!output.empty()) {
        constexpr size_t cMaxOutputLen = 128;

        err << ": " << output.substr(0, cMaxOutputLen);

        if (output.size() > cMaxOutputLen) {
            err << "...";
        }
    }

    return Error(ErrorEnum::eRuntime, err.str().c_str());
}

} // namespace

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

RetWithError<std::string> ExecCommand(
    const std::vector<std::string>& args, const std::initializer_list<int>& expectedExitCodes)
{
    int pipeFDs[2] = {}; // NOSONAR cpp:M23_356 - pipe() C API

    if (pipe(pipeFDs) != 0) {
        return {"", Error(ErrorEnum::eRuntime, "can't create pipe")};
    }

    auto closePipe = DeferRelease(&pipeFDs, [](int(*fds)[2]) {
        (void)close((*fds)[0]);
        (void)close((*fds)[1]);
    });

    posix_spawn_file_actions_t actions;

    (void)posix_spawn_file_actions_init(&actions);

    auto destroyActions = DeferRelease(&actions, posix_spawn_file_actions_destroy);

    (void)posix_spawn_file_actions_adddup2(&actions, pipeFDs[1], STDOUT_FILENO);
    (void)posix_spawn_file_actions_adddup2(&actions, pipeFDs[1], STDERR_FILENO);
    (void)posix_spawn_file_actions_addclose(&actions, pipeFDs[0]);
    (void)posix_spawn_file_actions_addclose(&actions, pipeFDs[1]);

    pid_t pid = -1;

    if (Error err = SpawnProcess(args, {}, &actions, pid); !err.IsNone()) {
        return {"", err};
    }

    // Drain the pipe while the launched command is still running rather than waiting for it to exit first:
    // once the pipe buffer fills up, the command would block in write() while this process blocked in
    // waitpid(), deadlocking both sides. A detached grandchild process can inherit the pipe's write end and
    // keep it open indefinitely, so once the launched command itself has exited, only what's already
    // buffered is drained instead of reading until EOF.
    constexpr int cPollTimeoutMs = 20;

    std::string outStr;
    char        buffer[1024] = {}; // NOSONAR cpp:M23_356 - read() C API buffer
    int         status       = 0;
    bool        exited       = false;

    for (;;) {
        if (pollfd pfd {pipeFDs[0], POLLIN, 0};
            poll(&pfd, 1, exited ? 0 : cPollTimeoutMs) > 0 && (pfd.revents & POLLIN)) {
            const int n = static_cast<int>(read(pipeFDs[0], buffer, sizeof(buffer)));
            if (n > 0) {
                (void)outStr.append(buffer, n);
                continue;
            }
        }

        if (exited) {
            break;
        }

        if (waitpid(pid, &status, WNOHANG) == pid) {
            exited = true;
        }
    }

    const int rc = WIFEXITED(status) ? WEXITSTATUS(status) : -1;

    return {outStr, CheckExitCode(rc, outStr, expectedExitCodes)};
}

Error ExecDetachedCommand(const std::vector<std::string>& args, const std::vector<std::string>& env,
    const std::vector<int>& fds, const std::function<Error(pid_t)>& onSpawned,
    const std::initializer_list<int>& expectedExitCodes)
{
    // No stdout/stderr redirection here: the spawned process inherits this process's actual stdout/stderr. This is
    // for commands that daemonize a long-running process expected to keep producing output for its whole lifetime,
    // which a pipe capturing just the launcher command's own short-lived setup output isn't suited for.
    posix_spawn_file_actions_t actions;

    if (auto rc = posix_spawn_file_actions_init(&actions); rc != 0) {
        return Error(rc, "can't init spawn file actions");
    }

    auto destroyActions = DeferRelease(&actions, posix_spawn_file_actions_destroy);

    const int firstFD = STDERR_FILENO + 1;
    const int lastFD  = firstFD + static_cast<int>(fds.size());

    std::vector<int> dupFDs; // NOSONAR cpp:M23_058 - POSIX file descriptor type

    auto closeDupFDs = DeferRelease(&dupFDs, [](const std::vector<int>* fdList) {
        for (auto fd : *fdList) {
            (void)close(fd);
        }
    });

    for (size_t i = 0; i < fds.size(); ++i) {
        // dup2() onto the very same fd number leaves FD_CLOEXEC set, which would close the fd on exec, and dup2() onto
        // an fd that is still to be passed would replace it. Duplicating every fd above the passed range first makes
        // each dup2() below target a different fd that isn't used as a source.
        const int fd = fcntl(fds[i], F_DUPFD_CLOEXEC, lastFD); // NOSONAR cpp:M23_058 - POSIX file descriptor type
        if (fd < 0) {
            return Error(errno, "can't duplicate fd");
        }

        dupFDs.push_back(fd);

        if (auto rc = posix_spawn_file_actions_adddup2(&actions, fd, firstFD + static_cast<int>(i)); rc != 0) {
            return Error(rc, "can't pass fd");
        }
    }

    // A daemonized process may live much longer than this call: don't let it hold on to any other fd of this process
    // that happens to be inheritable, e.g. a pipe another thread is creating for its own child.
    if (auto rc = posix_spawn_file_actions_addclosefrom_np(&actions, lastFD); rc != 0) {
        return Error(rc, "can't close inherited fds");
    }

    pid_t pid = -1;

    if (auto err = SpawnProcess(args, env, &actions, pid); !err.IsNone()) {
        return err;
    }

    Error spawnedErr;

    if (onSpawned) {
        spawnedErr = onSpawned(pid);
    }

    // Reap the command even if onSpawned failed. onSpawned's error goes first: it may have killed the command.
    auto exitErr = CheckExitCode(WaitForExitCode(pid), "", expectedExitCodes);

    return spawnedErr.IsNone() ? exitErr : spawnedErr;
}

} // namespace aos::common::utils
