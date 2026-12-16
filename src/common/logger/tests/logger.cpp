/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <regex>
#include <string>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <common/logger/logger.hpp>

using namespace testing;

namespace aos::common::logger {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

namespace {

constexpr auto cRedLevel     = "\033[31m";
constexpr auto cColorModule  = "\033[34m";
constexpr auto cColorNone    = "\033[0m";
constexpr auto cFixedTimeStr = "01.02.03 04:05:06.007";

// Logger with controllable colors and time, so output can be compared exactly.
class TestLogger : public Logger {
public:
    void SetColors(bool colored) { sColored = colored; }

private:
    std::string GetCurrentTime() override { return cFixedTimeStr; }
};

// Logger using the real current time.
class RealTimeLogger : public Logger {
public:
    void SetColors(bool colored) { sColored = colored; }
};

void LogMessage(aos::LogLevelEnum level, const char* message)
{
    aos::Log("testmod", level) << message;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class LoggerTest : public Test {
protected:
    void SetUp() override
    {
        mLogger.SetBackend(Logger::Backend::eStdIO);
        mLogger.SetLogLevel(aos::LogLevelEnum::eInfo);
    }

    void TearDown() override
    {
        mLogger.SetBackend(Logger::Backend::eStdIO);
        mLogger.SetLogLevel(aos::LogLevelEnum::eInfo);

        aos::Log::SetCallback(nullptr);
    }

    TestLogger mLogger;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(LoggerTest, InitReturnsNone)
{
    EXPECT_TRUE(mLogger.Init().IsNone());
}

TEST_F(LoggerTest, StdIOColoredLine)
{
    ASSERT_TRUE(mLogger.Init().IsNone());

    testing::internal::CaptureStdout();
    LogMessage(aos::LogLevelEnum::eError, "colored message");
    const auto output = testing::internal::GetCapturedStdout();

    EXPECT_THAT(output, StartsWith(cFixedTimeStr));
    EXPECT_THAT(output, HasSubstr(std::string(cRedLevel) + "[ERR]" + cColorNone));
    EXPECT_THAT(output, HasSubstr(std::string(cColorModule) + "(testmod)" + cColorNone));
    EXPECT_THAT(output, EndsWith(" colored message\n"));
}

TEST_F(LoggerTest, StdIOPlainLine)
{
    ASSERT_TRUE(mLogger.Init().IsNone());

    mLogger.SetColors(false);

    testing::internal::CaptureStdout();
    LogMessage(aos::LogLevelEnum::eWarning, "plain message");
    const auto output = testing::internal::GetCapturedStdout();

    EXPECT_EQ(output, std::string(cFixedTimeStr) + " [WRN] (testmod) plain message\n");
}

TEST_F(LoggerTest, StdIOLevelStrings)
{
    ASSERT_TRUE(mLogger.Init().IsNone());

    mLogger.SetColors(false);
    mLogger.SetLogLevel(aos::LogLevelEnum::eDebug);

    const std::pair<aos::LogLevelEnum, const char*> cases[] = {
        {aos::LogLevelEnum::eDebug, "[DBG]"},
        {aos::LogLevelEnum::eInfo, "[INF]"},
        {aos::LogLevelEnum::eWarning, "[WRN]"},
        {aos::LogLevelEnum::eError, "[ERR]"},
        {aos::LogLevelEnum::eNumLevels, "[UNK]"},
    };

    for (const auto& [level, expected] : cases) {
        testing::internal::CaptureStdout();
        LogMessage(level, "msg");
        const auto output = testing::internal::GetCapturedStdout();

        EXPECT_EQ(output, std::string(cFixedTimeStr) + " " + expected + " (testmod) msg\n") << expected;
    }
}

TEST_F(LoggerTest, StdIOColoredLevelsHaveDistinctColors)
{
    ASSERT_TRUE(mLogger.Init().IsNone());

    mLogger.SetLogLevel(aos::LogLevelEnum::eDebug);

    const std::pair<aos::LogLevelEnum, const char*> cases[] = {
        {aos::LogLevelEnum::eDebug, "\033[37m[DBG]"},
        {aos::LogLevelEnum::eInfo, "\033[32m[INF]"},
        {aos::LogLevelEnum::eWarning, "\033[33m[WRN]"},
        {aos::LogLevelEnum::eError, "\033[31m[ERR]"},
        {aos::LogLevelEnum::eNumLevels, "\033[36m[UNK]"},
    };

    for (const auto& [level, expected] : cases) {
        testing::internal::CaptureStdout();
        LogMessage(level, "msg");
        const auto output = testing::internal::GetCapturedStdout();

        EXPECT_THAT(output, HasSubstr(std::string(expected) + cColorNone)) << expected;
    }
}

TEST_F(LoggerTest, StdIOFiltersBelowLogLevel)
{
    ASSERT_TRUE(mLogger.Init().IsNone());

    testing::internal::CaptureStdout();
    LogMessage(aos::LogLevelEnum::eDebug, "hidden debug");
    EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());

    testing::internal::CaptureStdout();
    LogMessage(aos::LogLevelEnum::eInfo, "visible info");
    EXPECT_THAT(testing::internal::GetCapturedStdout(), HasSubstr("visible info"));

    mLogger.SetLogLevel(aos::LogLevelEnum::eError);

    testing::internal::CaptureStdout();
    LogMessage(aos::LogLevelEnum::eWarning, "hidden warning");
    EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());

    testing::internal::CaptureStdout();
    LogMessage(aos::LogLevelEnum::eError, "visible error");
    EXPECT_THAT(testing::internal::GetCapturedStdout(), HasSubstr("visible error"));
}

TEST_F(LoggerTest, DefaultCurrentTimeFormat)
{
    RealTimeLogger logger;

    ASSERT_TRUE(logger.Init().IsNone());

    logger.SetColors(false);

    testing::internal::CaptureStdout();
    LogMessage(aos::LogLevelEnum::eInfo, "real time");
    const auto output = testing::internal::GetCapturedStdout();

    const std::regex format {R"(\d{2}\.\d{2}\.\d{2} \d{2}:\d{2}:\d{2}\.\d{3} \[INF\] \(testmod\) real time\n)"};

    EXPECT_TRUE(std::regex_match(output, format)) << output;
}

TEST_F(LoggerTest, DefaultCurrentTimeColored)
{
    RealTimeLogger logger;

    ASSERT_TRUE(logger.Init().IsNone());

    logger.SetColors(true);

    testing::internal::CaptureStdout();
    LogMessage(aos::LogLevelEnum::eInfo, "real time");
    const auto output = testing::internal::GetCapturedStdout();

    EXPECT_THAT(output, StartsWith("\033[90m"));
    EXPECT_THAT(output, HasSubstr(std::string(cColorNone) + " "));
}

TEST_F(LoggerTest, JournaldBackendDoesNotWriteToStdout)
{
    mLogger.SetBackend(Logger::Backend::eJournald);
    mLogger.SetLogLevel(aos::LogLevelEnum::eDebug);

    ASSERT_TRUE(mLogger.Init().IsNone());

    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();

    // Journald may be unavailable (containers): the callback only reports the failure to stderr.
    LogMessage(aos::LogLevelEnum::eDebug, "journal debug");
    LogMessage(aos::LogLevelEnum::eInfo, "journal info");
    LogMessage(aos::LogLevelEnum::eWarning, "journal warning");
    LogMessage(aos::LogLevelEnum::eError, "journal error");
    LogMessage(aos::LogLevelEnum::eNumLevels, "journal unknown");

    EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());
    (void)testing::internal::GetCapturedStderr();
}

TEST_F(LoggerTest, JournaldBackendFiltersBelowLogLevel)
{
    mLogger.SetBackend(Logger::Backend::eJournald);
    mLogger.SetLogLevel(aos::LogLevelEnum::eError);

    ASSERT_TRUE(mLogger.Init().IsNone());

    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();

    LogMessage(aos::LogLevelEnum::eInfo, "filtered");

    EXPECT_TRUE(testing::internal::GetCapturedStdout().empty());
    // Filtered line must not reach sd_journal_print, so no failure report is produced either.
    EXPECT_TRUE(testing::internal::GetCapturedStderr().empty());
}

TEST_F(LoggerTest, InitSwitchesBackendBackToStdIO)
{
    mLogger.SetBackend(Logger::Backend::eJournald);
    ASSERT_TRUE(mLogger.Init().IsNone());

    mLogger.SetBackend(Logger::Backend::eStdIO);
    ASSERT_TRUE(mLogger.Init().IsNone());

    testing::internal::CaptureStdout();
    LogMessage(aos::LogLevelEnum::eInfo, "back to stdio");
    EXPECT_THAT(testing::internal::GetCapturedStdout(), HasSubstr("back to stdio"));
}

} // namespace aos::common::logger
