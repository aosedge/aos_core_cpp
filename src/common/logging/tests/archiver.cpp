/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <filesystem>
#include <fstream>
#include <numeric>
#include <vector>

#include <Poco/InflatingStream.h>
#include <Poco/StreamCopier.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <common/logging/archiver.hpp>

using namespace testing;

namespace aos::common::logging {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

constexpr auto cLogID = "TestLogID";

std::string DecompressGZIP(const std::string& compressedData)
{
    std::istringstream         compressedStream(compressedData);
    Poco::InflatingInputStream inflater(compressedStream, Poco::InflatingStreamBuf::STREAM_GZIP);

    std::ostringstream decompressedStream;
    Poco::StreamCopier::copyStream(inflater, decompressedStream);

    return decompressedStream.str();
}

/**
 * Log sender mock.
 */
class LogSenderMock : public aos::logging::SenderItf {
public:
    MOCK_METHOD(Error, SendLog, (const PushLog&), (override));
};

class ArchiverTest : public Test {
public:
    LogSenderMock        mLogSender;
    aos::logging::Config mConfig {1024, 5};
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ArchiverTest, ArchiveEmpty)
{
    const auto logMessage = std::string {};

    Archiver archiver(mLogSender, mConfig);

    EXPECT_CALL(mLogSender, SendLog(_)).WillOnce(Invoke([](const PushLog& log) {
        EXPECT_STREQ(log.mCorrelationID.CStr(), cLogID);
        EXPECT_EQ(log.mPartsCount, 1);
        EXPECT_EQ(log.mPart, 1);
        EXPECT_EQ(log.mStatus, LogStatusEnum::eEmpty);
        EXPECT_TRUE(log.mContent.IsEmpty());

        return ErrorEnum::eNone;
    }));

    EXPECT_EQ(archiver.SendLog(cLogID), ErrorEnum::eNone);
}

TEST_F(ArchiverTest, ArchiveChunks)
{
    const std::vector<std::string> logMessages = {
        "Test log message 1",
        "Test log message 2",
        "Test log message 3",
        "Test log message 4",
        "Test log message 5",
    };
    const auto expectedUncompressedString = std::accumulate(logMessages.begin(), logMessages.end(), std::string {});

    Archiver archiver(mLogSender, mConfig);

    for (const auto& logMessage : logMessages) {
        EXPECT_EQ(archiver.AddLog(logMessage), ErrorEnum::eNone);
    }

    EXPECT_CALL(mLogSender, SendLog(_)).WillOnce(Invoke([&expectedUncompressedString](const PushLog& log) {
        EXPECT_STREQ(log.mCorrelationID.CStr(), cLogID);
        EXPECT_EQ(log.mPartsCount, 1);
        EXPECT_EQ(log.mPart, 1);
        EXPECT_EQ(log.mStatus, LogStatusEnum::eOK);

        auto decompressed = DecompressGZIP(std::string(log.mContent.begin(), log.mContent.end()));
        EXPECT_EQ(decompressed, expectedUncompressedString);

        return ErrorEnum::eNone;
    }));

    EXPECT_EQ(archiver.SendLog(cLogID), ErrorEnum::eNone);
}

TEST_F(ArchiverTest, ArchiveLongChunks)
{
    const std::vector<std::string> logMessages = {
        std::string(mConfig.mMaxPartSize, 'a'),
        std::string(mConfig.mMaxPartSize, 'b'),
        std::string(mConfig.mMaxPartSize, 'c'),
        std::string(mConfig.mMaxPartSize, 'd'),
    };

    Archiver archiver(mLogSender, mConfig);

    for (const auto& logMessage : logMessages) {
        EXPECT_EQ(archiver.AddLog(logMessage), ErrorEnum::eNone);
    }

    std::vector<PushLog> pushedLogs;

    EXPECT_CALL(mLogSender, SendLog(_)).WillRepeatedly(Invoke([&pushedLogs](const PushLog& log) {
        pushedLogs.push_back(log);

        return ErrorEnum::eNone;
    }));

    EXPECT_EQ(archiver.SendLog(cLogID), ErrorEnum::eNone);

    EXPECT_EQ(pushedLogs.size(), logMessages.size());

    for (size_t i = 0; i < pushedLogs.size(); ++i) {
        const auto& log = pushedLogs[i];

        EXPECT_STREQ(log.mCorrelationID.CStr(), cLogID);
        EXPECT_EQ(log.mPartsCount, logMessages.size());
        EXPECT_EQ(log.mPart, i + 1);
        EXPECT_EQ(log.mStatus, LogStatusEnum::eOK);

        auto decompressed = DecompressGZIP(std::string(log.mContent.begin(), log.mContent.end()));
        EXPECT_EQ(decompressed, logMessages[i]);
    }
}

TEST_F(ArchiverTest, AddLogFailsIfMaxPartCountExceeded)
{
    Archiver archiver(mLogSender, aos::logging::Config {4, 2});

    EXPECT_EQ(archiver.AddLog("aaaa"), ErrorEnum::eNone);
    EXPECT_EQ(archiver.AddLog("bbbb"), ErrorEnum::eNone);
    EXPECT_EQ(archiver.AddLog("cccc"), ErrorEnum::eNone);
    EXPECT_TRUE(archiver.AddLog("dddd").Is(ErrorEnum::eInvalidArgument));
}

TEST_F(ArchiverTest, SendLogFailsIfSenderFailsOnEmptyLog)
{
    Archiver archiver(mLogSender, mConfig);

    EXPECT_CALL(mLogSender, SendLog(_)).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_TRUE(archiver.SendLog(cLogID).Is(ErrorEnum::eFailed));
}

TEST_F(ArchiverTest, SendLogFailsIfSenderFails)
{
    Archiver archiver(mLogSender, mConfig);

    EXPECT_EQ(archiver.AddLog("message"), ErrorEnum::eNone);

    EXPECT_CALL(mLogSender, SendLog(_)).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_TRUE(archiver.SendLog(cLogID).Is(ErrorEnum::eFailed));
}

TEST_F(ArchiverTest, SendLogFailsIfCompressedPartDoesNotFitPushLog)
{
    // Pseudo random data is not compressible, so the compressed part exceeds the PushLog content capacity.
    constexpr size_t cDataSize = 2 * 1024 * 1024;

    std::string data(cDataSize, '\0');
    uint32_t    seed = 12345;

    for (auto& c : data) {
        seed = seed * 1664525U + 1013904223U;
        c    = static_cast<char>(seed >> 24);
    }

    Archiver archiver(mLogSender, aos::logging::Config {cDataSize, 1});

    EXPECT_EQ(archiver.AddLog(data), ErrorEnum::eNone);

    EXPECT_CALL(mLogSender, SendLog(_)).Times(0);

    EXPECT_FALSE(archiver.SendLog(cLogID).IsNone());
}

} // namespace aos::common::logging
