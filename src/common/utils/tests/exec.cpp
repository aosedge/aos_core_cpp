/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cstdlib>
#include <string>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <common/utils/exec.hpp>

using namespace testing;

namespace aos::common::utils {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class ExecDetachedCommandTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }
};

class ExecTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ExecDetachedCommandTest, Succeeds)
{
    EXPECT_TRUE(ExecDetachedCommand({"true"}).IsNone());
}

TEST_F(ExecDetachedCommandTest, UnexpectedExitCode)
{
    EXPECT_FALSE(ExecDetachedCommand({"sh", "-c", "exit 3"}).IsNone());
    EXPECT_TRUE(ExecDetachedCommand({"sh", "-c", "exit 3"}, {}, {}, {}, {3}).IsNone());
}

TEST_F(ExecDetachedCommandTest, EnvOverridesInheritedVariable)
{
    ASSERT_EQ(setenv("AOS_EXEC_TEST_VAR", "inherited", 1), 0);

    const auto err
        = ExecDetachedCommand({"sh", "-c", R"([ "$AOS_EXEC_TEST_VAR" = given ] && [ "$AOS_EXEC_TEST_EXTRA" = extra ])"},
            {"AOS_EXEC_TEST_VAR=given", "AOS_EXEC_TEST_EXTRA=extra"});

    unsetenv("AOS_EXEC_TEST_VAR");

    EXPECT_TRUE(err.IsNone());
}

TEST_F(ExecDetachedCommandTest, PassesFDs)
{
    std::array<int, 2> fds {};

    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds.data()), 0);

    // The passed fd is available to the command as fd 3, although it's close-on-exec in this process.
    EXPECT_TRUE(ExecDetachedCommand({"sh", "-c", "echo passed >&3"}, {}, {fds[1]}).IsNone());

    close(fds[1]);

    std::array<char, 16> buf {};

    ASSERT_EQ(read(fds[0], buf.data(), buf.size()), 7);
    EXPECT_EQ(std::string(buf.data(), 7), "passed\n");

    close(fds[0]);
}

TEST_F(ExecDetachedCommandTest, InvalidFD)
{
    EXPECT_FALSE(ExecDetachedCommand({"true"}, {}, {-1}).IsNone());
}

TEST_F(ExecDetachedCommandTest, NoArgs)
{
    EXPECT_TRUE(ExecDetachedCommand({}).Is(ErrorEnum::eInvalidArgument));
}

TEST_F(ExecDetachedCommandTest, OnSpawnedGetsPID)
{
    pid_t spawnedPID = -1;

    EXPECT_TRUE(ExecDetachedCommand({"true"}, {}, {}, [&spawnedPID](pid_t pid) {
        spawnedPID = pid;

        return ErrorEnum::eNone;
    }).IsNone());

    EXPECT_GT(spawnedPID, 0);
}

TEST_F(ExecDetachedCommandTest, OnSpawnedErrorIsReturned)
{
    // The command would block forever: onSpawned kills it, and its error is returned rather than the exit status of
    // the killed command.
    auto err = ExecDetachedCommand({"sleep", "30"}, {}, {}, [](pid_t pid) {
        kill(pid, SIGKILL);

        return Error(ErrorEnum::eTimeout, "spawned failed");
    });

    EXPECT_TRUE(err.Is(ErrorEnum::eTimeout));
    EXPECT_STREQ(err.Message(), "spawned failed");
}

TEST_F(ExecDetachedCommandTest, KilledCommand)
{
    EXPECT_TRUE(ExecDetachedCommand({"sh", "-c", "kill -9 $$"}).Is(ErrorEnum::eRuntime));
}

TEST_F(ExecDetachedCommandTest, MissingExecutable)
{
    EXPECT_TRUE(ExecDetachedCommand({"/nonexistent/binary"}).Is(ErrorEnum::eRuntime));
}

TEST_F(ExecTest, ExecCommandReturnsOutput)
{
    auto [output, err] = ExecCommand({"echo", "hello"});

    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(output, "hello\n");
}

TEST_F(ExecTest, ExecCommandCapturesStdoutAndStderr)
{
    auto [output, err] = ExecCommand({"sh", "-c", "echo out; echo err 1>&2"});

    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_NE(output.find("out"), std::string::npos);
    EXPECT_NE(output.find("err"), std::string::npos);
}

TEST_F(ExecTest, ExecCommandFailsWithoutArguments)
{
    auto [output, err] = ExecCommand({});

    EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << tests::utils::ErrorToStr(err);
    EXPECT_TRUE(output.empty());
}

TEST_F(ExecTest, ExecCommandFailsForMissingExecutable)
{
    auto [output, err] = ExecCommand({"/nonexistent/binary"});

    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
    EXPECT_TRUE(output.empty());
}

TEST_F(ExecTest, ExecCommandChecksExitCode)
{
    auto [output, err] = ExecCommand({"sh", "-c", "echo failed; exit 3"});

    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(output, "failed\n");
    EXPECT_NE(std::string(err.Message()).find("exit=3: failed"), std::string::npos) << err.Message();

    // Exit code without output.
    auto [emptyOutput, emptyErr] = ExecCommand({"sh", "-c", "exit 4"});

    EXPECT_TRUE(emptyErr.Is(ErrorEnum::eRuntime));
    EXPECT_EQ(std::string(emptyErr.Message()).find(':'), std::string::npos) << emptyErr.Message();
}

TEST_F(ExecTest, ExecCommandAcceptsExpectedExitCodes)
{
    EXPECT_TRUE(ExecCommand({"sh", "-c", "exit 3"}, {0, 3}).mError.IsNone());
    EXPECT_TRUE(ExecCommand({"sh", "-c", "exit 1"}, {0, 3}).mError.Is(ErrorEnum::eRuntime));
}

TEST_F(ExecTest, ExecCommandTruncatesLongOutputInError)
{
    auto [output, err] = ExecCommand({"sh", "-c", "head -c 500 /dev/zero | tr '\\0' 'x'; exit 1"});

    EXPECT_EQ(output.size(), 500u);
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime));

    const std::string message = err.Message();

    // The output in the error message is limited.
    EXPECT_EQ(message.rfind("exit=1: xxxx", 0), 0u) << message;
    EXPECT_LT(message.size(), 200u);
}

TEST_F(ExecTest, ExecCommandReportsKilledProcess)
{
    auto [output, err] = ExecCommand({"sh", "-c", "kill -9 $$"});

    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
    EXPECT_NE(std::string(err.Message()).find("exit=-1"), std::string::npos) << err.Message();
}

TEST_F(ExecTest, ExecCommandDrainsOutputLargerThanPipeBuffer)
{
    constexpr size_t cOutputSize = 300000;

    auto [output, err]
        = ExecCommand({"sh", "-c", "head -c " + std::to_string(cOutputSize) + " /dev/zero | tr '\\0' 'x'"});

    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(output.size(), cOutputSize);
}

TEST_F(ExecTest, ExecCommandDoesNotPassNotifySocketToChild)
{
    ASSERT_EQ(setenv("NOTIFY_SOCKET", "/run/test-notify.sock", 1), 0);
    ASSERT_EQ(setenv("EXEC_TEST_VARIABLE", "present", 1), 0);

    auto [output, err] = ExecCommand({"env"});

    unsetenv("NOTIFY_SOCKET");
    unsetenv("EXEC_TEST_VARIABLE");

    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(output.find("NOTIFY_SOCKET="), std::string::npos);
    EXPECT_NE(output.find("EXEC_TEST_VARIABLE=present"), std::string::npos);
}

} // namespace aos::common::utils
