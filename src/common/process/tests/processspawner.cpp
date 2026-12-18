/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <chrono>
#include <csignal>
#include <string>
#include <thread>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <common/process/processspawner.hpp>

using namespace testing;

namespace aos::common::process {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

namespace {

constexpr auto cSleepBinary = "/bin/sleep";
constexpr auto cSleepArg    = "10";
constexpr auto cWaitTimeout = std::chrono::seconds(5);

// Pid that can not belong to any process: it is above the kernel pid_max limit.
constexpr Poco::Process::PID cInvalidPID = 0x7ffffff0;

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class ProcessSpawnerTest : public Test {
protected:
    void SetUp() override { tests::utils::InitLog(); }

    void TearDown() override
    {
        // Always reap everything spawned by the test.
        for (auto pid : mSpawned) {
            EXPECT_TRUE(mSpawner.Kill(pid).IsNone());
        }
    }

    Poco::Process::PID SpawnSleep()
    {
        auto [pid, err] = mSpawner.Spawn(cSleepBinary, {cSleepArg});

        EXPECT_TRUE(err.IsNone()) << err.Message();

        if (err.IsNone()) {
            mSpawned.push_back(pid);
        }

        return pid;
    }

    // Waits until the child has exec'ed the requested binary (cmdline is the parent one before exec).
    std::string WaitForCmdLine(Poco::Process::PID pid)
    {
        const auto deadline = std::chrono::steady_clock::now() + cWaitTimeout;

        std::string cmdLine;

        while (std::chrono::steady_clock::now() < deadline) {
            auto [content, err] = mSpawner.GetCmdLine(pid);

            if (err.IsNone() && content.find(cSleepBinary) != std::string::npos) {
                cmdLine = content;

                break;
            }

            std::this_thread::yield();
        }

        return cmdLine;
    }

    PocoProcessSpawner              mSpawner;
    std::vector<Poco::Process::PID> mSpawned;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ProcessSpawnerTest, SpawnReturnsAlivePID)
{
    const auto pid = SpawnSleep();

    EXPECT_GT(pid, 0);
    EXPECT_TRUE(mSpawner.IsAlive(pid));
}

TEST_F(ProcessSpawnerTest, GetCmdLineReturnsArgumentsSeparatedBySpaces)
{
    const auto pid = SpawnSleep();

    const auto cmdLine = WaitForCmdLine(pid);

    EXPECT_THAT(cmdLine, StartsWith(std::string(cSleepBinary) + " " + cSleepArg));
    EXPECT_THAT(cmdLine, Not(HasSubstr(std::string(1, '\0'))));
}

TEST_F(ProcessSpawnerTest, GetCmdLineFailsForMissingProcess)
{
    auto [cmdLine, err] = mSpawner.GetCmdLine(cInvalidPID);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
    EXPECT_TRUE(cmdLine.empty());
}

TEST_F(ProcessSpawnerTest, IsAliveFalseForMissingProcess)
{
    EXPECT_FALSE(mSpawner.IsAlive(cInvalidPID));
}

TEST_F(ProcessSpawnerTest, SignalZeroChecksLivenessWithoutKilling)
{
    const auto pid = SpawnSleep();

    EXPECT_TRUE(mSpawner.Signal(pid, 0).IsNone());
    EXPECT_TRUE(mSpawner.IsAlive(pid));
}

TEST_F(ProcessSpawnerTest, SignalMissingProcessReturnsNotFound)
{
    EXPECT_TRUE(mSpawner.Signal(cInvalidPID, SIGTERM).Is(ErrorEnum::eNotFound));
}

TEST_F(ProcessSpawnerTest, SignalInvalidSignalReturnsRuntimeError)
{
    const auto pid = SpawnSleep();

    const auto err = mSpawner.Signal(pid, 9999);

    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << err.Message();
    EXPECT_TRUE(mSpawner.IsAlive(pid));
}

TEST_F(ProcessSpawnerTest, KillTerminatesAndReapsProcess)
{
    const auto pid = SpawnSleep();

    ASSERT_TRUE(mSpawner.IsAlive(pid));

    EXPECT_TRUE(mSpawner.Kill(pid).IsNone());

    // Reaped: neither a zombie nor a running process is left.
    EXPECT_FALSE(mSpawner.IsAlive(pid));
    EXPECT_TRUE(mSpawner.Signal(pid, 0).Is(ErrorEnum::eNotFound));
}

TEST_F(ProcessSpawnerTest, KillIsIdempotentForGonePID)
{
    const auto pid = SpawnSleep();

    ASSERT_TRUE(mSpawner.Kill(pid).IsNone());

    // ESRCH and ECHILD are tolerated.
    EXPECT_TRUE(mSpawner.Kill(pid).IsNone());
    EXPECT_TRUE(mSpawner.Kill(cInvalidPID).IsNone());
}

} // namespace aos::common::process
