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

} // namespace aos::common::utils
