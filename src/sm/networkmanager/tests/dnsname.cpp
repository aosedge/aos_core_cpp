/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/types/common.hpp>

#include <common/tests/mocks/processspawnermock.hpp>
#include <sm/networkmanager/dnsname.hpp>

using namespace aos;
using namespace aos::common::process;
using namespace aos::sm::networkmanager;
using namespace testing;

namespace {

constexpr auto cDnsmasqBinary = "dnsmasq";

constexpr Poco::Process::PID cSpawnedPID = 12345;
constexpr Poco::Process::PID cAdoptPID   = 4242;
constexpr Poco::Process::PID cStalePID   = 4242;
constexpr Poco::Process::PID cRespawnPID = 4243;
constexpr Poco::Process::PID cOrphanPID  = 55;

} // namespace

class DNSNameTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        const auto* testInfo = ::testing::UnitTest::GetInstance()->current_test_info();

        mRoot = std::filesystem::temp_directory_path()
            / ("aos-dnsname-" + std::to_string(::getpid()) + "-" + testInfo->name());

        std::filesystem::remove_all(mRoot);

        ASSERT_TRUE(mName.Init(mRoot.string(), mSpawner).IsNone());
    }

    void TearDown() override { std::filesystem::remove_all(mRoot); }

    DNSServerParams MakeParams() const
    {
        DNSServerParams params;

        params.mBridgeIP     = "10.0.0.1";
        params.mBridgeIfName = "br0";

        return params;
    }

    std::vector<std::string> ExpectedArgs(const std::filesystem::path& storageDir) const
    {
        return {
            "--keep-in-foreground",
            "--no-hosts",
            "--no-resolv",
            "--resolv-file=/etc/resolv.conf",
            "--bind-interfaces",
            "--interface=br0",
            "--listen-address=10.0.0.1",
            "--addn-hosts=" + storageDir.string() + "/addnhosts",
            "--pid-file=" + storageDir.string() + "/pidfile",
            "--conf-file=/dev/null",
        };
    }

    void WritePidFile(const std::filesystem::path& dir, Poco::Process::PID pid) const
    {
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "pidfile") << pid;
    }

    std::filesystem::path          mRoot;
    StrictMock<MockProcessSpawner> mSpawner;
    DNSName                        mName;
};

TEST_F(DNSNameTest, CreateServerFreshSpawnsDnsmasq)
{
    const auto storageDir = mRoot / "net1";

    EXPECT_CALL(mSpawner, Spawn(std::string(cDnsmasqBinary), ExpectedArgs(storageDir)))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone}));

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    ASSERT_TRUE(err.IsNone());
    EXPECT_NE(handle, nullptr);
    EXPECT_TRUE(std::filesystem::exists(storageDir));
}

TEST_F(DNSNameTest, CreateServerSamePointerOnRepeat)
{
    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone}));

    auto [first, errFirst] = mName.CreateServer("net1", MakeParams());

    ASSERT_TRUE(errFirst.IsNone());

    auto [second, errSecond] = mName.CreateServer("net1", MakeParams());

    ASSERT_TRUE(errSecond.IsNone());
    EXPECT_EQ(first, second);
}

TEST_F(DNSNameTest, CreateServerConcurrentSpawnsOnce)
{
    constexpr auto cNumThreads = 8;

    // The sleep widens the window in which the other threads would spawn their own dnsmasq without the lock.
    EXPECT_CALL(mSpawner, Spawn(_, _)).WillOnce(InvokeWithoutArgs([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        return RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone};
    }));

    std::vector<DNSServerItf*> handles(cNumThreads);
    std::vector<Error>         errs(cNumThreads);
    std::vector<std::thread>   threads;

    for (auto i = 0; i < cNumThreads; ++i) {
        threads.emplace_back([&, i] { Tie(handles[i], errs[i]) = mName.CreateServer("net1", MakeParams()); });
    }

    for (auto& thread : threads) {
        thread.join();
    }

    for (auto i = 0; i < cNumThreads; ++i) {
        ASSERT_TRUE(errs[i].IsNone()) << "thread " << i;
        EXPECT_NE(handles[i], nullptr);
        EXPECT_EQ(handles[i], handles[0]);
    }
}

TEST_F(DNSNameTest, CreateServerAdoptsAlivePidFile)
{
    const auto storageDir = mRoot / "net1";

    WritePidFile(storageDir, cAdoptPID);

    const std::string cmdline = "dnsmasq --pid-file=" + storageDir.string() + "/pidfile";

    EXPECT_CALL(mSpawner, IsAlive(cAdoptPID)).WillOnce(Return(true));
    EXPECT_CALL(mSpawner, GetCmdLine(cAdoptPID))
        .WillOnce(Return(RetWithError<std::string> {cmdline, ErrorEnum::eNone}));

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    ASSERT_TRUE(err.IsNone());
    EXPECT_NE(handle, nullptr);
}

TEST_F(DNSNameTest, CreateServerRespawnsStalePidFile)
{
    const auto storageDir = mRoot / "net1";

    WritePidFile(storageDir, cStalePID);

    InSequence seq;

    EXPECT_CALL(mSpawner, IsAlive(cStalePID)).WillOnce(Return(false));
    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cRespawnPID, ErrorEnum::eNone}));

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    ASSERT_TRUE(err.IsNone());
    EXPECT_NE(handle, nullptr);
}

TEST_F(DNSNameTest, CreateServerRespawnsWhenPidIsNotDnsmasq)
{
    const auto storageDir = mRoot / "net1";

    WritePidFile(storageDir, cAdoptPID);

    InSequence seq;

    EXPECT_CALL(mSpawner, IsAlive(cAdoptPID)).WillOnce(Return(true));
    EXPECT_CALL(mSpawner, GetCmdLine(cAdoptPID))
        .WillOnce(Return(RetWithError<std::string> {"/bin/bash", ErrorEnum::eNone}));
    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cRespawnPID, ErrorEnum::eNone}));

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    ASSERT_TRUE(err.IsNone());
    EXPECT_NE(handle, nullptr);
}

TEST_F(DNSNameTest, RemoveServerKillsAndWipesDir)
{
    const auto storageDir = mRoot / "net1";

    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone}));

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    ASSERT_TRUE(err.IsNone());
    ASSERT_TRUE(std::filesystem::exists(storageDir));

    EXPECT_CALL(mSpawner, Kill(cSpawnedPID)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_TRUE(mName.RemoveServer("net1").IsNone());
    EXPECT_FALSE(std::filesystem::exists(storageDir));
}

TEST_F(DNSNameTest, RemoveOrphansReapsUnknownDirsOnly)
{
    const auto orphanDir = mRoot / "orphan1";
    const auto knownDir  = mRoot / "known1";

    WritePidFile(orphanDir, cOrphanPID);
    std::filesystem::create_directories(knownDir);

    EXPECT_CALL(mSpawner, Kill(cOrphanPID)).WillOnce(Return(ErrorEnum::eNone));

    StaticArray<StaticString<cIDLen>, cMaxNumOwners> known;
    ASSERT_TRUE(known.PushBack("known1").IsNone());

    EXPECT_TRUE(mName.RemoveOrphans(known).IsNone());
    EXPECT_FALSE(std::filesystem::exists(orphanDir));
    EXPECT_TRUE(std::filesystem::exists(knownDir));
}

TEST_F(DNSNameTest, RemoveServerAbsentIsNoOp)
{
    // StrictMock asserts zero spawner interaction.
    EXPECT_TRUE(mName.RemoveServer("nope").IsNone());
}

TEST_F(DNSNameTest, CreateServerSlowSpawnDoesNotBlockOtherNetwork)
{
    std::promise<void> net1InSpawn;
    std::promise<void> net2Created;
    auto               net2CreatedFuture = net2Created.get_future();

    // net1 spawn completes only after net2 is created: with one lock for all networks net2 waits for net1, and the
    // wait below times out.
    EXPECT_CALL(mSpawner, Spawn(_, Contains(HasSubstr("/net1/"))))
        .WillOnce(InvokeWithoutArgs([&net1InSpawn, &net2CreatedFuture] {
            net1InSpawn.set_value();

            const auto status = net2CreatedFuture.wait_for(std::chrono::seconds(5));

            EXPECT_EQ(status, std::future_status::ready) << "net2 creation blocked by net1 spawn";

            return RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone};
        }));
    EXPECT_CALL(mSpawner, Spawn(_, Contains(HasSubstr("/net2/"))))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cRespawnPID, ErrorEnum::eNone}));

    RetWithError<DNSServerItf*> net1Result {nullptr};

    std::thread net1Thread([&] { net1Result = mName.CreateServer("net1", MakeParams()); });

    // net1 holds its lock inside the spawn from here until net2 is created.
    net1InSpawn.get_future().wait();

    auto [net2Handle, net2Err] = mName.CreateServer("net2", MakeParams());

    net2Created.set_value();
    net1Thread.join();

    ASSERT_TRUE(net2Err.IsNone());
    EXPECT_NE(net2Handle, nullptr);
    ASSERT_TRUE(net1Result.mError.IsNone());
    EXPECT_NE(net1Result.mValue, nullptr);
    EXPECT_NE(net1Result.mValue, net2Handle);
}

TEST_F(DNSNameTest, CreateServerDuringRemoveSpawnsFresh)
{
    const auto storageDir = mRoot / "net1";

    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone}))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cRespawnPID, ErrorEnum::eNone}));

    auto [first, errFirst] = mName.CreateServer("net1", MakeParams());

    ASSERT_TRUE(errFirst.IsNone());

    std::promise<void> killStarted;

    // The slow kill keeps RemoveServer() inside its critical section while CreateServer() for the same network runs.
    EXPECT_CALL(mSpawner, Kill(cSpawnedPID)).WillOnce(InvokeWithoutArgs([&killStarted] {
        killStarted.set_value();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        return Error(ErrorEnum::eNone);
    }));

    Error removeErr;

    std::thread removeThread([&] { removeErr = mName.RemoveServer("net1"); });

    killStarted.get_future().wait();

    auto [second, errSecond] = mName.CreateServer("net1", MakeParams());

    removeThread.join();

    ASSERT_TRUE(removeErr.IsNone());
    ASSERT_TRUE(errSecond.IsNone());
    EXPECT_NE(second, nullptr);
    // The new dnsmasq storage dir must survive the wipe of the removed one.
    EXPECT_TRUE(std::filesystem::exists(storageDir));

    EXPECT_CALL(mSpawner, Kill(cRespawnPID)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_TRUE(mName.RemoveServer("net1").IsNone());
}

TEST_F(DNSNameTest, CreateServerRetriesAfterSpawnFailure)
{
    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {0, ErrorEnum::eFailed}))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone}));

    auto [failed, errFailed] = mName.CreateServer("net1", MakeParams());

    EXPECT_FALSE(errFailed.IsNone());
    EXPECT_EQ(failed, nullptr);

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    ASSERT_TRUE(err.IsNone());
    EXPECT_NE(handle, nullptr);

    // The entry left by the failed call has no dnsmasq to kill: removing it after success kills only the new one.
    EXPECT_CALL(mSpawner, Kill(cSpawnedPID)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_TRUE(mName.RemoveServer("net1").IsNone());
}

TEST_F(DNSNameTest, RemoveServerAfterFailedCreateIsNoOp)
{
    EXPECT_CALL(mSpawner, Spawn(_, _)).WillOnce(Return(RetWithError<Poco::Process::PID> {0, ErrorEnum::eFailed}));

    EXPECT_FALSE(mName.CreateServer("net1", MakeParams()).mError.IsNone());
    EXPECT_FALSE(std::filesystem::exists(mRoot / "net1"));

    // StrictMock: no Kill() for a network whose dnsmasq never started.
    EXPECT_TRUE(mName.RemoveServer("net1").IsNone());
}

TEST_F(DNSNameTest, RemoveOrphansKeepsRunningServers)
{
    const auto storageDir = mRoot / "net1";

    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone}));

    ASSERT_TRUE(mName.CreateServer("net1", MakeParams()).mError.IsNone());

    StaticArray<StaticString<cIDLen>, cMaxNumOwners> known;

    // StrictMock: no Kill() for the running server although it is not in the known list.
    EXPECT_TRUE(mName.RemoveOrphans(known).IsNone());
    EXPECT_TRUE(std::filesystem::exists(storageDir));
}

TEST_F(DNSNameTest, RemoveServerKillFailureStillWipesAndForgets)
{
    const auto storageDir = mRoot / "net1";

    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone}));

    ASSERT_TRUE(mName.CreateServer("net1", MakeParams()).mError.IsNone());

    EXPECT_CALL(mSpawner, Kill(cSpawnedPID)).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_FALSE(mName.RemoveServer("net1").IsNone());
    EXPECT_FALSE(std::filesystem::exists(storageDir));

    // StrictMock: the server is forgotten, a second remove does not kill again.
    EXPECT_TRUE(mName.RemoveServer("net1").IsNone());
}

/***********************************************************************************************************************
 * Error paths
 **********************************************************************************************************************/

TEST_F(DNSNameTest, RemoveOrphansWithoutStorageDirIsNoOp)
{
    StaticArray<StaticString<cIDLen>, cMaxNumOwners> known;

    EXPECT_TRUE(mName.RemoveOrphans(known).IsNone());
    EXPECT_FALSE(std::filesystem::exists(mRoot));
}

TEST_F(DNSNameTest, RemoveOrphansWipesDirEvenIfKillFails)
{
    const auto orphanDir = mRoot / "orphan1";

    WritePidFile(orphanDir, cOrphanPID);

    EXPECT_CALL(mSpawner, Kill(cOrphanPID)).WillOnce(Return(Error(ErrorEnum::eFailed)));

    StaticArray<StaticString<cIDLen>, cMaxNumOwners> known;

    EXPECT_TRUE(mName.RemoveOrphans(known).IsNone());
    EXPECT_FALSE(std::filesystem::exists(orphanDir));
}

TEST_F(DNSNameTest, RemoveOrphansIgnoresInvalidPidFilesAndRegularFiles)
{
    std::filesystem::create_directories(mRoot / "empty");
    std::ofstream(mRoot / "empty" / "pidfile") << "\n";

    std::filesystem::create_directories(mRoot / "garbage");
    std::ofstream(mRoot / "garbage" / "pidfile") << "not-a-pid\n";

    std::filesystem::create_directories(mRoot / "nopid");

    std::ofstream(mRoot / "regular-file") << "data";

    // StrictMock asserts nothing is killed.
    StaticArray<StaticString<cIDLen>, cMaxNumOwners> known;

    EXPECT_TRUE(mName.RemoveOrphans(known).IsNone());

    EXPECT_FALSE(std::filesystem::exists(mRoot / "empty"));
    EXPECT_FALSE(std::filesystem::exists(mRoot / "garbage"));
    EXPECT_FALSE(std::filesystem::exists(mRoot / "nopid"));
    EXPECT_TRUE(std::filesystem::exists(mRoot / "regular-file"));
}

TEST_F(DNSNameTest, RemoveOrphansToleratesUnreadableStoragePath)
{
    // The storage path is a regular file, so it can not be iterated.
    std::ofstream(mRoot) << "data";

    StaticArray<StaticString<cIDLen>, cMaxNumOwners> known;

    EXPECT_TRUE(mName.RemoveOrphans(known).IsNone());
}

TEST_F(DNSNameTest, CreateServerFailsIfStorageDirCannotBeCreated)
{
    std::ofstream(mRoot) << "data";

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    EXPECT_FALSE(err.IsNone());
    EXPECT_EQ(handle, nullptr);
}

TEST_F(DNSNameTest, CreateServerFailsIfSpawnFails)
{
    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {0, Error(ErrorEnum::eFailed)}));

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    EXPECT_FALSE(err.IsNone());
    EXPECT_EQ(handle, nullptr);
}

TEST_F(DNSNameTest, CreateServerRespawnsIfCmdLineUnavailable)
{
    const auto storageDir = mRoot / "net1";

    WritePidFile(storageDir, cAdoptPID);

    InSequence seq;

    EXPECT_CALL(mSpawner, IsAlive(cAdoptPID)).WillOnce(Return(true));
    EXPECT_CALL(mSpawner, GetCmdLine(cAdoptPID))
        .WillOnce(Return(RetWithError<std::string> {"", Error(ErrorEnum::eNotFound)}));
    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cRespawnPID, ErrorEnum::eNone}));

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    EXPECT_TRUE(err.IsNone());
    EXPECT_NE(handle, nullptr);
}

// The hosts file can neither be read nor created: a dangling symlink points to a missing directory.
TEST_F(DNSNameTest, CreateServerRollsBackIfServerInitFails)
{
    const auto storageDir = mRoot / "net1";

    std::filesystem::create_directories(storageDir);
    std::filesystem::create_symlink(mRoot / "missing" / "addnhosts", storageDir / "addnhosts");

    InSequence seq;

    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone}));
    EXPECT_CALL(mSpawner, Kill(cSpawnedPID)).WillOnce(Return(ErrorEnum::eNone));

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    EXPECT_FALSE(err.IsNone());
    EXPECT_EQ(handle, nullptr);
    EXPECT_FALSE(std::filesystem::exists(storageDir));
}

TEST_F(DNSNameTest, CreateServerRollbackToleratesKillFailure)
{
    const auto storageDir = mRoot / "net1";

    std::filesystem::create_directories(storageDir);
    std::filesystem::create_symlink(mRoot / "missing" / "addnhosts", storageDir / "addnhosts");

    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone}));
    EXPECT_CALL(mSpawner, Kill(cSpawnedPID)).WillOnce(Return(Error(ErrorEnum::eFailed)));

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    EXPECT_FALSE(err.IsNone());
    EXPECT_EQ(handle, nullptr);
    EXPECT_FALSE(std::filesystem::exists(storageDir));
}

TEST_F(DNSNameTest, RemoveServerReportsKillFailureAndWipesDir)
{
    const auto storageDir = mRoot / "net1";

    EXPECT_CALL(mSpawner, Spawn(_, _))
        .WillOnce(Return(RetWithError<Poco::Process::PID> {cSpawnedPID, ErrorEnum::eNone}));

    auto [handle, err] = mName.CreateServer("net1", MakeParams());

    ASSERT_TRUE(err.IsNone());

    EXPECT_CALL(mSpawner, Kill(cSpawnedPID)).WillOnce(Return(Error(ErrorEnum::eFailed)));

    EXPECT_FALSE(mName.RemoveServer("net1").IsNone());
    EXPECT_FALSE(std::filesystem::exists(storageDir));
}
