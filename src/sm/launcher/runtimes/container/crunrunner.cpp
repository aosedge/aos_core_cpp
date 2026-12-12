/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

// glibc's sys/pidfd.h doesn't declare its functions extern "C" (fixed in glibc 2.40).
extern "C" {
#include <sys/pidfd.h>
}

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <system_error>

#include <Poco/JSON/Parser.h>

#include <core/common/tools/logger.hpp>
#include <core/common/tools/memory.hpp>

#include <common/utils/exception.hpp>
#include <common/utils/exec.hpp>
#include <common/utils/filesystem.hpp>

#include "crunrunner.hpp"
#include "libcrun.hpp"

namespace aos::sm::launcher {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto cConmonPIDFile     = "conmon.pid";
constexpr auto cContainerPIDFile  = "container.pid";
constexpr auto cExitFile          = "exit";
constexpr auto cOOMFile           = "oom";
constexpr auto cSyncPipeEnv       = "_OCI_SYNCPIPE";
constexpr auto cSyncPipeFD        = 3;
constexpr auto cCreateTimeout     = std::chrono::seconds(30);
constexpr auto cConmonExitTimeout = std::chrono::seconds(5);
constexpr auto cConmonKillTimeout = std::chrono::seconds(1);
// conmon records the exit code of a container killed by a signal as 128 + signal.
constexpr int32_t cSIGKILLExitCode = 128 + SIGKILL;
// conmon reports at most 8 KiB of runtime stderr, which JSON escaping can grow up to 6 times.
constexpr size_t cSyncMessageMaxSize = 64 * 1024;

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

libcrun_context_t MakeContext(std::string_view stateRoot, const std::string& id)
{
    libcrun_context_t ctx = {};

    ctx.state_root        = stateRoot.data();
    ctx.id                = id.c_str();
    ctx.fifo_exec_wait_fd = -1;

    return ctx;
}

Error ReleaseLibcrunError(libcrun_error_t& err)
{
    auto release = DeferRelease(&err, libcrun_error_release);

    const char* msg = (err && err->msg) ? err->msg : "unknown error";

    if (err) {
        return Error((err->status == ENOENT || err->status == ESRCH) ? ErrorEnum::eNotFound : ErrorEnum::eFailed, msg);
    }

    return Error(ErrorEnum::eFailed, msg);
}

void CloseFD(const int* fd) // NOSONAR cpp:M23_058 - POSIX file descriptor type
{
    if (*fd >= 0) {
        static_cast<void>(close(*fd));
    }
}

// Spawns conmon with one end of its sync socket passed as cSyncPipeFD and waits for conmon's launcher process to exit:
// conmon double-forks, so that returns as soon as the monitor process is detached, not when the container is created.
// The container creation result is then reported by the monitor through the sync socket whose other end is returned in
// syncFD.
Error SpawnConmon(const std::vector<std::string>& args, int& syncFD) // NOSONAR cpp:M23_058 - POSIX file descriptor type
{
    std::array<int, 2> socketFDs {}; // NOSONAR cpp:M23_058 - socketpair() fd type

    // Unlike a pipe, a SOCK_SEQPACKET socket keeps message boundaries: conmon writes its result with a single write(),
    // so it's received with a single recv(). podman hands conmon a socket the same way.
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, socketFDs.data()) != 0) {
        return Error(errno, "can't create conmon sync socket");
    }

    auto closeParent = DeferRelease(&socketFDs[0], CloseFD);
    auto closeChild  = DeferRelease(&socketFDs[1], CloseFD);

    // ExecDetachedCommand() passes the first fd given to it as fd 3.
    static_assert(cSyncPipeFD == STDERR_FILENO + 1);

    if (auto err = common::utils::ExecDetachedCommand(
            args, {std::string(cSyncPipeEnv) + "=" + std::to_string(cSyncPipeFD)}, {socketFDs[1]});
        !err.IsNone()) {
        return Error(ErrorEnum::eFailed, ("conmon failed: " + std::string(err.Message())).c_str());
    }

    syncFD = *closeParent.Release();

    return ErrorEnum::eNone;
}

// Reads the container creation result conmon reports on its sync socket: {"data": <container pid>} on success or
// {"data": -1, "message": "..."} on failure. conmon exits without reporting anything when the runtime fails without
// any stderr output, which happens with the passthrough log driver since the runtime stderr isn't captured then.
RetWithError<pid_t> ReadSyncResult(int syncFD) // NOSONAR cpp:M23_058 - POSIX file descriptor type
{
    if (const timeval timeout {static_cast<time_t>(cCreateTimeout.count()), 0};
        setsockopt(syncFD, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0) {
        return {-1, Error(errno, "can't set conmon sync socket timeout")};
    }

    std::string data(cSyncMessageMaxSize, '\0');
    ssize_t     n = -1;

    do {
        n = recv(syncFD, data.data(), data.size(), 0);
    } while (n < 0 && errno == EINTR);

    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return {-1, Error(ErrorEnum::eTimeout, "timeout waiting for container creation")};
        }

        return {-1, Error(errno, "can't read conmon sync socket")};
    }

    // All ends of the socket held by conmon are closed without a message.
    if (n == 0) {
        return {-1, Error(ErrorEnum::eFailed, "container creation failed, see conmon log for details")};
    }

    data.resize(static_cast<size_t>(n));

    // conmon ends the message with a newline.
    if (const auto newline = data.find('\n'); newline != std::string::npos) {
        data.resize(newline);
    }

    try {
        auto object = Poco::JSON::Parser().parse(data).extract<Poco::JSON::Object::Ptr>();

        if (const auto pid = object->getValue<pid_t>("data"); pid > 0) {
            return pid;
        }

        return {-1,
            Error(ErrorEnum::eFailed, object->optValue<std::string>("message", "container creation failed").c_str())};
    } catch (const Poco::Exception& e) {
        return {-1, common::utils::ToAosError(e)};
    }
}

// Reports whether pid is a live conmon started with the given conmon pid file. A zombie has an empty cmdline, and
// matching the pid file, which is unique per instance, protects against the pid having been reused by any other
// process, including the conmon of another instance.
bool IsConmonAlive(pid_t pid, std::string_view conmonPIDFile)
{
    std::ifstream file("/proc/" + std::to_string(pid) + "/cmdline");
    std::string   prevArg;
    std::string   arg;

    while (std::getline(file, arg, '\0')) {
        if (prevArg == "--conmon-pidfile" && arg == conmonPIDFile) {
            return true;
        }

        prevArg.swap(arg);
    }

    return false;
}

// Waits for the process referred to by pidFD to exit. Returns false if it's still alive after the timeout.
bool WaitProcessExit(int pidFD, std::chrono::milliseconds timeout) // NOSONAR cpp:M23_058 - POSIX fd type
{
    pollfd pfd {pidFD, POLLIN, 0};
    int    rc = 0; // NOSONAR cpp:M23_058 - poll() API

    do {
        rc = poll(&pfd, 1, static_cast<int>(timeout.count()));
    } while (rc < 0 && errno == EINTR);

    return rc > 0;
}

} // namespace

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

Error CRunRunner::Init(const ContainerConfig& config)
{
    LOG_DBG() << "Initialize crun runner" << Log::Field("runtimeDir", config.mRuntimeDir.c_str())
              << Log::Field("stateRoot", config.mCRunStateRoot.c_str())
              << Log::Field("crunExecutable", config.mCRunExecutable.c_str())
              << Log::Field("conmonExecutable", config.mConmonExecutable.c_str())
              << Log::Field("conmonRunDir", config.mConmonRunDir.c_str());

    mRuntimeDir       = config.mRuntimeDir;
    mStateRoot        = config.mCRunStateRoot;
    mCRunExecutable   = config.mCRunExecutable;
    mConmonExecutable = config.mConmonExecutable;
    mConmonRunDir     = config.mConmonRunDir;

    return ErrorEnum::eNone;
}

Error CRunRunner::StartContainer(const std::string& instanceID)
{
    LOG_DBG() << "Start crun container" << Log::Field("instanceID", instanceID.c_str());

    // Refuse to touch an existing container: the failure cleanup below would otherwise destroy it. Only a missing
    // status file means there is no container: any other failure to read it, e.g. a permission error or a corrupt
    // status file, can't rule out an existing container.
    {
        libcrun_error_t err = nullptr;

        if (libcrun_container_status_t crunStatus = {};
            libcrun_read_container_status(&crunStatus, mStateRoot.c_str(), instanceID.c_str(), &err) == 0) {
            libcrun_free_container_status(&crunStatus);

            return AOS_ERROR_WRAP(Error(ErrorEnum::eAlreadyExist, "container already exists"));
        }

        if (auto statusErr = ReleaseLibcrunError(err); !statusErr.Is(ErrorEnum::eNotFound)) {
            return AOS_ERROR_WRAP(Error(statusErr, "can't read container status"));
        }
    }

    if (auto err = LaunchContainer(instanceID); !err.IsNone()) {
        if (auto removeErr = RemoveContainer(instanceID); !removeErr.IsNone() && !removeErr.Is(ErrorEnum::eNotFound)) {
            LOG_WRN() << "Failed to remove container" << Log::Field("instanceID", instanceID.c_str())
                      << Log::Field(removeErr);
        }

        return AOS_ERROR_WRAP(err);
    }

    return ErrorEnum::eNone;
}

RetWithError<ContainerStatus> CRunRunner::GetContainerStatus(const std::string& instanceID)
{
    LOG_DBG() << "Get crun container status" << Log::Field("instanceID", instanceID.c_str());

    return GetStatus(instanceID);
}

RetWithError<std::vector<ContainerStatus>> CRunRunner::ListContainers()
{
    // Enumerate crun's own state root instead of keeping a separate in-memory set of managed instances: this
    // stays correct even for containers this object did not itself start (WatchInstance re-attaching after
    // a restart) and can never drift from what crun itself considers alive. mStateRoot is exclusively ours
    // (libcrun_get_containers_list() fails outright if the directory holds anything crun didn't create), so
    // every entry found here is, by construction, a container this runner manages - never a foreign one.
    libcrun_error_t           err  = nullptr;
    libcrun_container_list_t* list = nullptr;

    if (libcrun_get_containers_list(&list, mStateRoot.c_str(), &err) < 0) {
        auto aosErr = ReleaseLibcrunError(err);
        if (aosErr.Is(ErrorEnum::eNotFound)) {
            return {{}};
        }

        return {{}, AOS_ERROR_WRAP(aosErr)};
    }

    auto release = DeferRelease(list, libcrun_free_containers_list);

    std::vector<ContainerStatus> result;

    for (auto* entry = list; entry != nullptr; entry = entry->next) {
        auto [status, statusErr] = GetStatus(entry->name);
        if (!statusErr.IsNone()) {
            LOG_WRN() << "Failed to check process status" << Log::Field("instanceID", entry->name)
                      << Log::Field(statusErr);
        }

        result.push_back(status);
    }

    return {result, ErrorEnum::eNone};
}

Error CRunRunner::StopContainer(const std::string& instanceID)
{
    LOG_DBG() << "Stop crun container" << Log::Field("instanceID", instanceID.c_str());

    libcrun_error_t err = nullptr;

    if (libcrun_context_t ctx = MakeContext(mStateRoot, instanceID);
        libcrun_container_kill(&ctx, instanceID.c_str(), "SIGKILL", &err) < 0) {
        return AOS_ERROR_WRAP(ReleaseLibcrunError(err));
    }

    return ErrorEnum::eNone;
}

Error CRunRunner::RemoveContainer(const std::string& instanceID)
{
    LOG_DBG() << "Remove crun container" << Log::Field("instanceID", instanceID.c_str());

    Error             aosErr;
    libcrun_error_t   err = nullptr;
    libcrun_context_t ctx = MakeContext(mStateRoot, instanceID);

    if (libcrun_container_delete(&ctx, nullptr, instanceID.c_str(), true, &err) < 0) {
        aosErr = AOS_ERROR_WRAP(ReleaseLibcrunError(err));

        // The container may still be alive: keep its conmon monitor and persist dir.
        if (!aosErr.Is(ErrorEnum::eNotFound)) {
            return aosErr;
        }
    }

    // conmon writes the exit file once it has reaped the container: let it finish before its persist dir is removed,
    // otherwise it could write a stale exit file into the persist dir of the next container started for the instance.
    if (auto waitErr = WaitConmonExit(instanceID); !waitErr.IsNone()) {
        return AOS_ERROR_WRAP(waitErr);
    }

    std::error_code ec;

    static_cast<void>(std::filesystem::remove_all(GetPersistDir(instanceID), ec));

    if (ec) {
        LOG_WRN() << "Failed to remove conmon persist dir" << Log::Field("instanceID", instanceID.c_str())
                  << Log::Field("error", ec.message().c_str());
    }

    return aosErr;
}

/***********************************************************************************************************************
 * Private
 **********************************************************************************************************************/

RetWithError<ContainerStatus> CRunRunner::GetStatus(const std::string& instanceID) const
{
    ContainerStatus status;

    status.mInstanceID = instanceID;
    status.mState      = InstanceStateEnum::eActive;

    libcrun_error_t            err        = nullptr;
    libcrun_container_status_t crunStatus = {};

    if (libcrun_read_container_status(&crunStatus, mStateRoot.c_str(), instanceID.c_str(), &err) < 0) {
        (void)libcrun_error_release(&err);

        status.mState = InstanceStateEnum::eFailed;
        ReadExitStatus(instanceID, status);

        return {status, ErrorEnum::eNone};
    }

    const int running = libcrun_is_container_running(&crunStatus, &err);

    libcrun_free_container_status(&crunStatus);

    if (running <= 0) {
        (void)libcrun_error_release(&err);

        status.mState = InstanceStateEnum::eFailed;
        ReadExitStatus(instanceID, status);
    }

    return {status, ErrorEnum::eNone};
}

void CRunRunner::ReadExitStatus(const std::string& instanceID, ContainerStatus& status) const
{
    const auto persistDir = GetPersistDir(instanceID);

    // The exit file is missing until conmon has reaped the container, or when conmon itself is gone (e.g. killed
    // along with a previous SM instance): the exit code is unknown then.
    std::ifstream exitFile(common::utils::JoinPath(persistDir, cExitFile));

    if (int32_t exitCode = 0; exitFile >> exitCode) {
        status.mExitCode.SetValue(exitCode);
    }

    // The oom marker means an OOM event in the container's cgroup, which the container may have survived: count it as
    // an OOM kill only if the container was killed by SIGKILL.
    if (!status.mExitCode.HasValue() || *status.mExitCode != cSIGKILLExitCode) {
        return;
    }

    std::error_code ec;

    status.mOOMKilled = std::filesystem::exists(common::utils::JoinPath(persistDir, cOOMFile), ec);
}

Error CRunRunner::LaunchContainer(const std::string& instanceID) const
{
    // Kept as std::string: it's passed to conmon as an argument and joined with common::utils::JoinPath.
    const auto persistDir = GetPersistDir(instanceID); // NOSONAR cpp:S6010 - see above

    // A conmon of a previous run that couldn't be removed may still write into the persist dir.
    if (auto err = WaitConmonExit(instanceID); !err.IsNone()) {
        return err;
    }

    std::error_code ec;

    // Drop leftovers of a previous run, so a stale exit or oom file can't be attributed to this container.
    static_cast<void>(std::filesystem::remove_all(persistDir, ec));

    if (ec) {
        return Error(ErrorEnum::eFailed, ("can't remove conmon persist dir: " + ec.message()).c_str());
    }

    if (!std::filesystem::create_directories(persistDir, ec) && ec) {
        return Error(ErrorEnum::eFailed, ("can't create conmon persist dir: " + ec.message()).c_str());
    }

    // conmon runs "crun create" and then stays alive as the container's subreaper, recording the container exit code
    // into <persistDir>/exit and an OOM kill into <persistDir>/oom. The passthrough log driver lets the container
    // inherit this process's stdout/stderr, so container output goes to the same place as before.
    const std::vector<std::string> args = {
        mConmonExecutable,
        "--api-version",
        "--cid",
        instanceID,
        "--cuuid",
        instanceID,
        "--runtime",
        mCRunExecutable,
        "--runtime-arg=--root=" + mStateRoot,
        "--bundle",
        common::utils::JoinPath(mRuntimeDir, instanceID),
        "--container-pidfile",
        common::utils::JoinPath(persistDir, cContainerPIDFile),
        "--conmon-pidfile",
        common::utils::JoinPath(persistDir, cConmonPIDFile),
        "--persist-dir",
        persistDir,
        "--log-path",
        "passthrough",
        "--syslog",
    };

    int syncFD = -1; // NOSONAR cpp:M23_058 - POSIX file descriptor type

    if (auto err = SpawnConmon(args, syncFD); !err.IsNone()) {
        return err;
    }

    auto closeSync = DeferRelease(&syncFD, CloseFD);

    auto [pid, err] = ReadSyncResult(syncFD);
    if (!err.IsNone()) {
        return err;
    }

    LOG_DBG() << "Crun container created" << Log::Field("instanceID", instanceID.c_str()) << Log::Field("pid", pid);

    libcrun_error_t crunErr = nullptr;

    if (auto ctx = MakeContext(mStateRoot, instanceID);
        libcrun_container_start(&ctx, instanceID.c_str(), &crunErr) < 0) {
        return ReleaseLibcrunError(crunErr);
    }

    return ErrorEnum::eNone;
}

Error CRunRunner::WaitConmonExit(const std::string& instanceID) const
{
    const auto    conmonPIDFile = common::utils::JoinPath(GetPersistDir(instanceID), cConmonPIDFile);
    std::ifstream pidFile(conmonPIDFile);
    pid_t         pid = 0;

    if (!(pidFile >> pid) || pid <= 0) {
        return ErrorEnum::eNone;
    }

    // A pidfd keeps referring to the process it was opened for, even if the pid is reused afterwards. Once the check
    // below has confirmed that this process is the instance's conmon, waiting and killing through the pidfd can't
    // affect any other process.
    int pidFD = pidfd_open(pid, 0); // NOSONAR cpp:M23_058 - POSIX fd type
    if (pidFD < 0) {
        if (errno != ESRCH) {
            return Error(errno, "can't open conmon pidfd");
        }

        return ErrorEnum::eNone;
    }

    auto closePidFD = DeferRelease(&pidFD, CloseFD);

    if (!IsConmonAlive(pid, conmonPIDFile) || WaitProcessExit(pidFD, cConmonExitTimeout)) {
        return ErrorEnum::eNone;
    }

    LOG_WRN() << "Conmon didn't exit in time, kill it" << Log::Field("instanceID", instanceID.c_str())
              << Log::Field("pid", pid);

    if (pidfd_send_signal(pidFD, SIGKILL, nullptr, 0) != 0) {
        return Error(errno, "can't kill conmon");
    }

    // SIGKILL is delivered asynchronously: wait for conmon to go away, so it can't write into the persist dir once that
    // is removed.
    if (!WaitProcessExit(pidFD, cConmonKillTimeout)) {
        return Error(ErrorEnum::eTimeout, "conmon is still alive after kill");
    }

    return ErrorEnum::eNone;
}

std::string CRunRunner::GetPersistDir(const std::string& instanceID) const
{
    return common::utils::JoinPath(mConmonRunDir, instanceID);
}

} // namespace aos::sm::launcher
