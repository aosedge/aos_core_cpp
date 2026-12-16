/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <csignal>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <cm/networkmanager/dnsserver.hpp>
#include <common/utils/exception.hpp>

using namespace testing;

namespace aos::cm::networkmanager {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CMDNSServerTest : public Test {
protected:
    void SetUp() override
    {
        tests::utils::InitLog();

        mDir = std::filesystem::current_path() / "cm_dnsserver_test_tmp";

        std::filesystem::remove_all(mDir);
        std::filesystem::create_directories(mDir);

        mPidFile = (mDir / "pidfile").string();

        mServer.Init(mDir.string(), mPidFile, "172.17.0.1");
    }

    void TearDown() override
    {
        if (mChild > 0) {
            ::kill(mChild, SIGKILL);
            ::waitpid(mChild, nullptr, 0);
        }

        std::filesystem::remove_all(mDir);
    }

    void WritePidFile(const std::string& content) const
    {
        std::ofstream file(mPidFile, std::ios::out | std::ios::trunc);

        file << content;
    }

    // Spawns a child that records receiving of SIGHUP by exiting with code 42.
    void SpawnChild()
    {
        int fds[2];

        ASSERT_EQ(::pipe(fds), 0);

        mChild = ::fork();
        ASSERT_GE(mChild, 0);

        if (mChild == 0) {
            ::signal(SIGHUP, [](int) { ::_exit(42); });

            char ready = 1;

            (void)!::write(fds[1], &ready, 1);

            for (;;) {
                ::pause();
            }
        }

        // Wait until the child has installed its signal handler.
        char ready = 0;

        ASSERT_EQ(::read(fds[0], &ready, 1), 1);

        ::close(fds[0]);
        ::close(fds[1]);
    }

    std::filesystem::path mDir;
    std::string           mPidFile;
    pid_t                 mChild {};
    DNSServer             mServer;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CMDNSServerTest, GetIP)
{
    EXPECT_EQ(mServer.GetIP(), "172.17.0.1");
}

TEST_F(CMDNSServerTest, UpdateHostsFileWritesEntries)
{
    HostsMap hosts {{"10.0.0.1", {"host1", "host2"}}};

    ASSERT_TRUE(mServer.UpdateHostsFile(hosts).IsNone());

    std::ifstream     file(mDir / "addnhosts");
    std::stringstream content;

    content << file.rdbuf();

    EXPECT_EQ(content.str(), "10.0.0.1\thost1\thost2\n");
}

TEST_F(CMDNSServerTest, UpdateHostsFileTruncatesPreviousContent)
{
    ASSERT_TRUE(mServer.UpdateHostsFile({{"10.0.0.1", {"host1"}}}).IsNone());
    ASSERT_TRUE(mServer.UpdateHostsFile({}).IsNone());

    EXPECT_EQ(std::filesystem::file_size(mDir / "addnhosts"), 0);
}

TEST_F(CMDNSServerTest, UpdateHostsFileFailsIfStoragePathMissing)
{
    DNSServer server;

    server.Init((mDir / "missing").string(), mPidFile, "10.0.0.1");

    EXPECT_TRUE(server.UpdateHostsFile({{"10.0.0.1", {"host1"}}}).Is(ErrorEnum::eRuntime));
}

TEST_F(CMDNSServerTest, UpdateHostsFileFailsIfWriteFails)
{
    // Writing to /dev/full always fails with ENOSPC; the file is opened through the storage path symlink.
    std::filesystem::create_symlink("/dev/full", mDir / "addnhosts");

    // The entry must be bigger than the stream buffer to make the failure visible right after the write.
    EXPECT_TRUE(mServer.UpdateHostsFile({{"10.0.0.1", {std::string(1024 * 1024, 'h')}}}).Is(ErrorEnum::eRuntime));
}

TEST_F(CMDNSServerTest, RestartSendsSighupToProcess)
{
    SpawnChild();
    WritePidFile(std::to_string(mChild) + "\n");

    ASSERT_TRUE(mServer.Restart().IsNone());

    int status = 0;

    ASSERT_EQ(::waitpid(mChild, &status, 0), mChild);
    mChild = 0;

    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 42);
}

// Restart() catches only std::runtime_error, but errors are thrown as AosException (Poco::Exception), so the
// exception escapes Restart() instead of being converted to Error.
TEST_F(CMDNSServerTest, RestartMissingPidFileThrows)
{
    EXPECT_THROW(mServer.Restart(), common::utils::AosException);
}

TEST_F(CMDNSServerTest, RestartEmptyPidFileThrows)
{
    WritePidFile("");

    EXPECT_THROW(mServer.Restart(), common::utils::AosException);
}

TEST_F(CMDNSServerTest, RestartInvalidPidThrows)
{
    WritePidFile("garbage\n");

    EXPECT_THROW(mServer.Restart(), common::utils::AosException);
}

TEST_F(CMDNSServerTest, RestartDeadProcessThrows)
{
    SpawnChild();

    const pid_t pid = mChild;

    ::kill(pid, SIGKILL);
    ::waitpid(pid, nullptr, 0);
    mChild = 0;

    WritePidFile(std::to_string(pid));

    EXPECT_THROW(mServer.Restart(), common::utils::AosException);
}

} // namespace aos::cm::networkmanager
