/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include <gmock/gmock.h>

#include <core/common/tests/utils/log.hpp>

#include <sm/launcher/runtimes/container/crunrunner.hpp>
#include <sm/tests/mocks/systemdconnmock.hpp>

using namespace testing;

namespace aos::sm::launcher {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

void WriteFile(const std::filesystem::path& path, const std::string& content)
{
    std::filesystem::create_directories(path.parent_path());

    std::ofstream file(path);

    file << content;
}

std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream     file(path);
    std::stringstream content;

    content << file.rdbuf();

    return content.str();
}

// Starts a shell command in the background and returns its pid.
pid_t StartBackground(const std::string& command)
{
    auto* pipe = popen((command + " >/dev/null 2>&1 & echo $!").c_str(), "r");
    if (pipe == nullptr) {
        return -1;
    }

    pid_t pid = -1;

    if (fscanf(pipe, "%d", &pid) != 1) {
        pid = -1;
    }

    pclose(pipe);

    return pid;
}

// Waits until pid has exec'd the command line containing arg, as $! is reported before that happens.
bool WaitForCmdlineArg(pid_t pid, const std::string& arg)
{
    for (int i = 0; i < 100; ++i) {
        std::ifstream file("/proc/" + std::to_string(pid) + "/cmdline");

        for (std::string cur; std::getline(file, cur, '\0');) {
            if (cur == arg) {
                return true;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    return false;
}

bool IsAlive(pid_t pid)
{
    std::ifstream file("/proc/" + std::to_string(pid) + "/stat");
    std::string   stat;

    return std::getline(file, stat) && stat.find(") Z ") == std::string::npos;
}

// Kills a process started with StartBackground() when going out of scope, also when an assertion fails. The process
// is reparented to init once the shell started by popen() exits, so it's not this process's child to reap.
struct ProcessKiller {
    ~ProcessKiller()
    {
        if (mPID > 0) {
            kill(mPID, SIGKILL);
        }
    }

    pid_t mPID = -1;
};

// Returns the pid of a process that has already exited and been reaped.
pid_t GetExitedPID()
{
    const pid_t pid = fork();
    if (pid == 0) {
        _exit(0);
    }

    if (pid > 0) {
        waitpid(pid, nullptr, 0);
    }

    return pid;
}

// Status file of a crun container with the given init pid, as written by "crun create". A zero process-start-time
// makes crun consider the container running as long as the pid is alive.
std::string CRunStatus(const std::string& pidValue, const std::string& bundle)
{
    return R"({"pid": )" + pidValue + R"(, "process-start-time": 0, "cgroup-path": "", "rootfs": "/", "bundle": ")"
        + bundle + R"(", "created": "2026-01-01T00:00:00Z"})";
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CRunRunnerTest : public Test {
public:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        // Unique per test and process, so parallel test runs don't share the directory.
        mTestDir = std::filesystem::absolute(std::string("crunrunner_test_")
            + UnitTest::GetInstance()->current_test_info()->name() + "_" + std::to_string(getpid()));

        std::filesystem::remove_all(mTestDir);
        std::filesystem::create_directories(mTestDir / "crun");

        mConfig.mRuntimeDir       = mTestDir / "runtime";
        mConfig.mCRunStateRoot    = mTestDir / "crun";
        mConfig.mCRunExecutable   = "/usr/bin/crun";
        mConfig.mConmonExecutable = mTestDir / "conmon";
        mConfig.mConmonRunDir     = mTestDir / "conmon-state";

        ASSERT_TRUE(mRunner.Init(mConfig, mSystemdConn).IsNone());
    }

    void TearDown() override { std::filesystem::remove_all(mTestDir); }

protected:
    // Creates a fake conmon: a shell script that records its arguments and runs the given body.
    void CreateConmon(const std::string& body)
    {
        WriteFile(mConfig.mConmonExecutable,
            "#!/bin/sh\necho \"$@\" > " + (mTestDir / "conmon.args").string() + "\n" + body + "\n");

        std::filesystem::permissions(mConfig.mConmonExecutable, std::filesystem::perms::owner_all);
    }

    // Creates the crun state of a created container whose init process has the given pid.
    void WriteCRunState(const std::string& instanceID, pid_t pid)
    {
        const auto stateDir = std::filesystem::path(mConfig.mCRunStateRoot) / instanceID;

        WriteFile(stateDir / "status", CRunStatus(std::to_string(pid), mConfig.mRuntimeDir + "/" + instanceID));
        WriteFile(stateDir / "config.json", R"({"ociVersion": "1.0.0"})");
    }

    std::filesystem::path                  mTestDir;
    ContainerConfig                        mConfig;
    StrictMock<sm::utils::SystemdConnMock> mSystemdConn;
    CRunRunner                             mRunner;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CRunRunnerTest, StartContainerPassesConmonArgs)
{
    CreateConmon(R"(echo '{"data": -1}' >&"$_OCI_SYNCPIPE")");

    EXPECT_FALSE(mRunner.StartContainer("instance0").IsNone());

    const auto persistDir = mConfig.mConmonRunDir + "/instance0";
    const auto expected
        = "--api-version --cid instance0 --cuuid instance0 --runtime /usr/bin/crun --runtime-arg=--root="
        + mConfig.mCRunStateRoot + " --bundle " + mConfig.mRuntimeDir + "/instance0 --container-pidfile " + persistDir
        + "/container.pid --conmon-pidfile " + persistDir + "/conmon.pid --persist-dir " + persistDir
        + " --log-path passthrough --syslog\n";

    EXPECT_EQ(ReadFile(mTestDir / "conmon.args"), expected);
}

TEST_F(CRunRunnerTest, StartContainerClosesInheritedFDs)
{
    // An fd left inheritable (no FD_CLOEXEC), as a pipe another thread creates for its own child would be. Placed at
    // a fixed number well above the sync pipe fd and away from the fds the shell of the fake conmon uses itself.
    constexpr auto cInheritableFD = 20;

    const auto devNull = open("/dev/null", O_RDONLY | O_CLOEXEC);
    ASSERT_GE(devNull, 0);

    const auto fd = fcntl(devNull, F_DUPFD, cInheritableFD);
    close(devNull);
    ASSERT_EQ(fd, cInheritableFD);

    const auto fdsFile = mTestDir / "conmon.fds";

    CreateConmon("ls /proc/$$/fd > " + fdsFile.string() + "\n" + R"(echo '{"data": -1}' >&"$_OCI_SYNCPIPE")");

    EXPECT_FALSE(mRunner.StartContainer("instance0").IsNone());

    close(fd);

    std::vector<std::string> fds;
    std::istringstream       content(ReadFile(fdsFile));

    for (std::string line; std::getline(content, line);) {
        fds.push_back(line);
    }

    EXPECT_THAT(fds, Contains("3"));
    EXPECT_THAT(fds, Contains("4"));
    EXPECT_THAT(fds, Not(Contains(std::to_string(fd))));
}

TEST_F(CRunRunnerTest, StartContainerPassesOnlyPathEnv)
{
    // NOTIFY_SOCKET would be taken by crun as the notify socket of the container: it must not reach conmon.
    ASSERT_EQ(setenv("NOTIFY_SOCKET", "/run/systemd/notify", 1), 0);

    const auto envFile = mTestDir / "conmon.env";

    CreateConmon("env > " + envFile.string() + "\n" + R"(echo '{"data": -1}' >&"$_OCI_SYNCPIPE")");

    EXPECT_FALSE(mRunner.StartContainer("instance0").IsNone());

    unsetenv("NOTIFY_SOCKET");

    std::vector<std::string> vars;
    std::istringstream       content(ReadFile(envFile));

    for (std::string line; std::getline(content, line);) {
        vars.push_back(line);
    }

    EXPECT_THAT(vars, Contains(std::string("PATH=") + getenv("PATH")));
    EXPECT_THAT(vars, Contains("_OCI_SYNCPIPE=3"));
    EXPECT_THAT(vars, Contains("_OCI_STARTPIPE=4"));
    EXPECT_THAT(vars, Not(Contains(StartsWith("NOTIFY_SOCKET="))));
}

TEST_F(CRunRunnerTest, StartContainerMovesConmonToScopeBeforeReleasingIt)
{
    mConfig.mConmonSlice = "test.slice";
    ASSERT_TRUE(mRunner.Init(mConfig, mSystemdConn).IsNone());

    const auto releasedFile = mTestDir / "conmon.released";
    const auto pidFile      = mTestDir / "conmon.pid";

    // Like conmon, blocks on its start socket before doing anything else.
    CreateConmon("echo $$ > " + pidFile.string() + "\nhead -c 1 <&\"$_OCI_STARTPIPE\" > /dev/null\ntouch "
        + releasedFile.string() + "\n" + R"(echo '{"data": -1, "message": "create failed"}' >&"$_OCI_SYNCPIPE")");

    sm::utils::TransientScope scope;
    bool                      releasedBeforeMove = true;

    EXPECT_CALL(mSystemdConn, StartTransientScope(_, _))
        .WillOnce(Invoke([&](const sm::utils::TransientScope& movedScope, const Duration&) {
            scope = movedScope;

            // Gives a conmon that isn't blocked time to get past its start socket.
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            releasedBeforeMove = std::filesystem::exists(releasedFile);

            return ErrorEnum::eNone;
        }));

    auto err = mRunner.StartContainer("instance0");

    EXPECT_STREQ(err.Message(), "create failed");
    EXPECT_FALSE(releasedBeforeMove);
    EXPECT_TRUE(std::filesystem::exists(releasedFile));

    const auto pid = std::stoi(ReadFile(pidFile));

    EXPECT_EQ(scope.mName, "aos-conmon-instance0-" + std::to_string(pid) + ".scope");
    EXPECT_EQ(scope.mSlice, "test.slice");
    EXPECT_EQ(scope.mPIDs, std::vector<pid_t>({pid}));
    ASSERT_TRUE(scope.mKillSignal.HasValue());
    EXPECT_EQ(*scope.mKillSignal, SIGPIPE);
}

TEST_F(CRunRunnerTest, StartContainerScopeFailureKillsConmon)
{
    mConfig.mConmonSlice = "test.slice";
    ASSERT_TRUE(mRunner.Init(mConfig, mSystemdConn).IsNone());

    const auto releasedFile = mTestDir / "conmon.released";

    CreateConmon("head -c 1 <&\"$_OCI_STARTPIPE\" > /dev/null\ntouch " + releasedFile.string() + "\n"
        + R"(echo '{"data": -1, "message": "create failed"}' >&"$_OCI_SYNCPIPE")");

    EXPECT_CALL(mSystemdConn, StartTransientScope(_, _)).WillOnce(Return(Error(ErrorEnum::eTimeout, "scope timeout")));

    // conmon left in SM's cgroup would stop its container along with SM: it's killed before it starts anything.
    auto err = mRunner.StartContainer("instance0");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_STREQ(err.Message(), "can't create conmon scope: scope timeout");
    EXPECT_FALSE(std::filesystem::exists(releasedFile));
    EXPECT_FALSE(std::filesystem::exists(mConfig.mConmonRunDir + "/instance0"));
}

TEST_F(CRunRunnerTest, StartContainerWithoutSliceKeepsConmonInPlace)
{
    // mConmonSlice is empty: StrictMock fails the test on any StartTransientScope call.
    CreateConmon(R"(head -c 1 <&"$_OCI_STARTPIPE" > /dev/null
echo '{"data": -1, "message": "create failed"}' >&"$_OCI_SYNCPIPE")");

    auto err = mRunner.StartContainer("instance0");

    EXPECT_STREQ(err.Message(), "create failed");
}

TEST_F(CRunRunnerTest, StartContainerReportsCreateError)
{
    // Records whether the persist dir exists while conmon runs, so the test can check it's cleaned up afterwards.
    CreateConmon("[ -d \"" + mConfig.mConmonRunDir + "/instance0\" ] && touch " + (mTestDir / "persist.exists").string()
        + "\n" + R"(echo '{"data": -1, "message": "create failed"}' >&"$_OCI_SYNCPIPE")");

    auto err = mRunner.StartContainer("instance0");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_STREQ(err.Message(), "create failed");

    EXPECT_TRUE(std::filesystem::exists(mTestDir / "persist.exists"));
    EXPECT_FALSE(std::filesystem::exists(mConfig.mConmonRunDir + "/instance0"));
}

TEST_F(CRunRunnerTest, StartContainerConmonExitsWithoutResult)
{
    CreateConmon("exit 0");

    auto err = mRunner.StartContainer("instance0");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_STREQ(err.Message(), "container creation failed, see conmon log for details");
}

TEST_F(CRunRunnerTest, StartContainerReportsErrorWithoutNewline)
{
    CreateConmon(R"(printf '{"data": -1, "message": "no newline"}' >&"$_OCI_SYNCPIPE")");

    auto err = mRunner.StartContainer("instance0");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_STREQ(err.Message(), "no newline");
}

TEST_F(CRunRunnerTest, StartContainerUnreadableStatus)
{
    // A status that can't be read, unlike a missing one, doesn't mean there is no container: it must be left as is.
    std::filesystem::create_directories(mTestDir / "crun" / "instance0" / "status");

    CreateConmon(R"(echo '{"data": -1}' >&"$_OCI_SYNCPIPE")");

    auto err = mRunner.StartContainer("instance0");

    EXPECT_FALSE(err.IsNone());
    EXPECT_FALSE(err.Is(ErrorEnum::eNotFound));
    EXPECT_FALSE(std::filesystem::exists(mTestDir / "conmon.args"));
    EXPECT_TRUE(std::filesystem::exists(mTestDir / "crun" / "instance0" / "status"));
}

TEST_F(CRunRunnerTest, StartContainerConmonFails)
{
    CreateConmon("exit 1");

    auto err = mRunner.StartContainer("instance0");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_STREQ(err.Message(), "conmon failed: exit=1");
}

TEST_F(CRunRunnerTest, StartContainerConmonNotFound)
{
    EXPECT_FALSE(mRunner.StartContainer("instance0").IsNone());
}

TEST_F(CRunRunnerTest, StartContainerStartsCreatedContainer)
{
    const auto stateDir     = mConfig.mCRunStateRoot + "/instance0";
    const auto initPIDFile  = mTestDir / "init.pid";
    const auto startedFile  = mTestDir / "init.started";
    const auto statusFormat = CRunStatus("%d", mConfig.mRuntimeDir + "/instance0");

    // Does what "crun create" does for conmon: the container init waits on exec.fifo until "crun start" writes to it.
    // It exits once started, so it doesn't outlive the test.
    CreateConmon("state=" + stateDir + "\n" + "mkdir -p $state && mkfifo $state/exec.fifo\n"
        + "(head -c 1 $state/exec.fifo > /dev/null; touch " + startedFile.string() + ") 3>&- 4>&- &\n" + "echo $! > "
        + initPIDFile.string() + "\n" + "printf '" + statusFormat + "' $! > $state/status\n"
        + R"(echo '{"ociVersion": "1.0.0"}' > $state/config.json)" + "\n"
        + R"(echo "{\"data\": $!}" >&"$_OCI_SYNCPIPE")");

    auto err = mRunner.StartContainer("instance0");

    // Not started, the init process would wait on exec.fifo forever. Once started, it exits on its own and its pid
    // may be reused: it must not be killed then.
    ProcessKiller killer;

    if (!err.IsNone() && std::filesystem::exists(initPIDFile)) {
        killer.mPID = std::stoi(ReadFile(initPIDFile));
    }

    ASSERT_TRUE(err.IsNone()) << err.Message();

    bool started = false;

    for (int i = 0; i < 100 && !started; ++i) {
        started = std::filesystem::exists(startedFile);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    EXPECT_TRUE(started);
    EXPECT_FALSE(std::filesystem::exists(stateDir + "/exec.fifo"));
}

TEST_F(CRunRunnerTest, StartContainerStartFails)
{
    // conmon reports a container that crun has no state for: "crun start" fails.
    CreateConmon(R"(echo "{\"data\": $$}" >&"$_OCI_SYNCPIPE")");

    auto err = mRunner.StartContainer("instance0");

    EXPECT_FALSE(err.IsNone());
    EXPECT_FALSE(std::filesystem::exists(mConfig.mConmonRunDir + "/instance0"));
}

TEST_F(CRunRunnerTest, StartContainerInvalidSyncResult)
{
    CreateConmon(R"(echo 'not json' >&"$_OCI_SYNCPIPE")");

    EXPECT_FALSE(mRunner.StartContainer("instance0").IsNone());
}

TEST_F(CRunRunnerTest, StartContainerAlreadyExists)
{
    WriteCRunState("instance0", getpid());

    CreateConmon(R"(echo '{"data": -1}' >&"$_OCI_SYNCPIPE")");

    EXPECT_TRUE(mRunner.StartContainer("instance0").Is(ErrorEnum::eAlreadyExist));

    // The existing container is left as is, and conmon isn't started.
    EXPECT_TRUE(std::filesystem::exists(mConfig.mCRunStateRoot + "/instance0/status"));
    EXPECT_FALSE(std::filesystem::exists(mTestDir / "conmon.args"));
}

TEST_F(CRunRunnerTest, StartContainerPersistDirFailure)
{
    // The persist dir can't be created under a regular file.
    WriteFile(mConfig.mConmonRunDir, "");

    CreateConmon(R"(echo '{"data": -1}' >&"$_OCI_SYNCPIPE")");

    EXPECT_FALSE(mRunner.StartContainer("instance0").IsNone());
    EXPECT_FALSE(std::filesystem::exists(mTestDir / "conmon.args"));
}

TEST_F(CRunRunnerTest, GetContainerStatusExitCode)
{
    WriteFile(mConfig.mConmonRunDir + "/instance0/exit", "3");

    auto [status, err] = mRunner.GetContainerStatus("instance0");

    ASSERT_TRUE(err.IsNone());
    EXPECT_EQ(status.mInstanceID, "instance0");
    EXPECT_EQ(status.mState, InstanceStateEnum::eFailed);
    ASSERT_TRUE(status.mExitCode.HasValue());
    EXPECT_EQ(*status.mExitCode, 3);
    EXPECT_FALSE(status.mOOMKilled);
}

TEST_F(CRunRunnerTest, GetContainerStatusOOMKilled)
{
    WriteFile(mConfig.mConmonRunDir + "/instance0/exit", "137");
    WriteFile(mConfig.mConmonRunDir + "/instance0/oom", "");

    auto [status, err] = mRunner.GetContainerStatus("instance0");

    ASSERT_TRUE(err.IsNone());
    EXPECT_EQ(status.mState, InstanceStateEnum::eFailed);
    ASSERT_TRUE(status.mExitCode.HasValue());
    EXPECT_EQ(*status.mExitCode, 137);
    EXPECT_TRUE(status.mOOMKilled);
}

TEST_F(CRunRunnerTest, GetContainerStatusOOMEventWithoutKill)
{
    // The container survived the OOM event and exited on its own.
    WriteFile(mConfig.mConmonRunDir + "/instance0/exit", "1");
    WriteFile(mConfig.mConmonRunDir + "/instance0/oom", "");

    auto [status, err] = mRunner.GetContainerStatus("instance0");

    ASSERT_TRUE(err.IsNone());
    EXPECT_EQ(status.mState, InstanceStateEnum::eFailed);
    ASSERT_TRUE(status.mExitCode.HasValue());
    EXPECT_EQ(*status.mExitCode, 1);
    EXPECT_FALSE(status.mOOMKilled);
}

TEST_F(CRunRunnerTest, GetContainerStatusNoExitFile)
{
    auto [status, err] = mRunner.GetContainerStatus("instance0");

    ASSERT_TRUE(err.IsNone());
    EXPECT_EQ(status.mState, InstanceStateEnum::eFailed);
    EXPECT_FALSE(status.mExitCode.HasValue());
    EXPECT_FALSE(status.mOOMKilled);
}

TEST_F(CRunRunnerTest, ListContainers)
{
    WriteCRunState("running", getpid());
    WriteCRunState("exited", GetExitedPID());
    WriteFile(mConfig.mConmonRunDir + "/exited/exit", "2");

    auto [containers, err] = mRunner.ListContainers();

    ASSERT_TRUE(err.IsNone());
    ASSERT_EQ(containers.size(), 2);

    std::sort(containers.begin(), containers.end(),
        [](const ContainerStatus& lhs, const ContainerStatus& rhs) { return lhs.mInstanceID < rhs.mInstanceID; });

    EXPECT_EQ(containers[0].mInstanceID, "exited");
    EXPECT_EQ(containers[0].mState, InstanceStateEnum::eFailed);
    ASSERT_TRUE(containers[0].mExitCode.HasValue());
    EXPECT_EQ(*containers[0].mExitCode, 2);

    EXPECT_EQ(containers[1].mInstanceID, "running");
    EXPECT_EQ(containers[1].mState, InstanceStateEnum::eActive);
    EXPECT_FALSE(containers[1].mExitCode.HasValue());
}

TEST_F(CRunRunnerTest, ListContainersEmptyStateRoot)
{
    std::filesystem::remove_all(mConfig.mCRunStateRoot);

    auto [containers, err] = mRunner.ListContainers();

    EXPECT_TRUE(err.IsNone());
    EXPECT_TRUE(containers.empty());
}

TEST_F(CRunRunnerTest, RemoveContainerCleansPersistDir)
{
    WriteFile(mConfig.mConmonRunDir + "/instance0/exit", "0");

    // crun treats force deleting an unknown container as success.
    EXPECT_TRUE(mRunner.RemoveContainer("instance0").IsNone());
    EXPECT_FALSE(std::filesystem::exists(mConfig.mConmonRunDir + "/instance0"));
}

TEST_F(CRunRunnerTest, RemoveContainerWaitsForConmon)
{
    const auto persistDir    = mConfig.mConmonRunDir + "/instance0";
    const auto conmonPIDFile = persistDir + "/conmon.pid";

    // Stands in for the instance's conmon: started with its --conmon-pidfile, exits on its own shortly. The trailing
    // "true" keeps the shell from exec'ing sleep, which would drop the arguments from its cmdline.
    const auto pid = StartBackground("sh -c 'sleep 0.5; true' sh --conmon-pidfile " + conmonPIDFile);
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(WaitForCmdlineArg(pid, conmonPIDFile));

    WriteFile(conmonPIDFile, std::to_string(pid));

    const auto start = std::chrono::steady_clock::now();

    EXPECT_TRUE(mRunner.RemoveContainer("instance0").IsNone());

    EXPECT_GE(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(300));
    EXPECT_FALSE(IsAlive(pid));
    EXPECT_FALSE(std::filesystem::exists(persistDir));
}

TEST_F(CRunRunnerTest, RemoveContainerKillsHangingConmon)
{
    const auto persistDir    = mConfig.mConmonRunDir + "/instance0";
    const auto conmonPIDFile = persistDir + "/conmon.pid";

    // Stands in for a conmon that doesn't exit on its own.
    const auto pid = StartBackground("sh -c 'sleep 30; true' sh --conmon-pidfile " + conmonPIDFile);
    ASSERT_GT(pid, 0);

    const ProcessKiller killer {pid};

    ASSERT_TRUE(WaitForCmdlineArg(pid, conmonPIDFile));

    WriteFile(conmonPIDFile, std::to_string(pid));

    EXPECT_TRUE(mRunner.RemoveContainer("instance0").IsNone());

    EXPECT_FALSE(IsAlive(pid));
    EXPECT_FALSE(std::filesystem::exists(persistDir));
}

TEST_F(CRunRunnerTest, RemoveContainerIgnoresExitedConmon)
{
    const auto persistDir = mConfig.mConmonRunDir + "/instance0";

    WriteFile(persistDir + "/conmon.pid", std::to_string(GetExitedPID()));

    EXPECT_TRUE(mRunner.RemoveContainer("instance0").IsNone());
    EXPECT_FALSE(std::filesystem::exists(persistDir));
}

TEST_F(CRunRunnerTest, RemoveContainerIgnoresReusedConmonPID)
{
    const auto persistDir = mConfig.mConmonRunDir + "/instance0";

    // The pid in conmon.pid now belongs to an unrelated process: it must be neither waited for nor killed.
    const auto pid = StartBackground("sleep 30");
    ASSERT_GT(pid, 0);

    const ProcessKiller killer {pid};

    WriteFile(persistDir + "/conmon.pid", std::to_string(pid));

    const auto start = std::chrono::steady_clock::now();

    EXPECT_TRUE(mRunner.RemoveContainer("instance0").IsNone());

    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(1));
    EXPECT_TRUE(IsAlive(pid));
}

} // namespace aos::sm::launcher
