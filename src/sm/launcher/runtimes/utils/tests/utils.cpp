/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <common/utils/utils.hpp>

#include <sm/launcher/runtimes/utils/utils.hpp>

using namespace testing;

namespace aos::sm::launcher::utils {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

const auto cTestDir     = std::filesystem::absolute("testRuntimeUtils");
const auto cVersionFile = cTestDir / "version";

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

void WriteVersionFile(const std::string& content)
{
    std::ofstream file(cVersionFile, std::ios::binary | std::ios::trunc);

    file << content;
}

} // namespace

class RuntimeUtilsTests : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        std::filesystem::remove_all(cTestDir);
        std::filesystem::create_directories(cTestDir);
    }

    void TearDown() override { std::filesystem::remove_all(cTestDir); }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(RuntimeUtilsTests, CreateRuntimeInfo)
{
    const auto cExpectedRuntimeID = common::utils::NameUUID("runtimeType-nodeID");

    auto nodeInfo       = std::make_unique<NodeInfo>();
    nodeInfo->mNodeID   = "nodeID";
    nodeInfo->mNodeType = "nodeType";

    nodeInfo->mCPUs.EmplaceBack();
    nodeInfo->mCPUs[0].mArchInfo.mArchitecture = "amd64";

    nodeInfo->mOSInfo.mOS = "linux";

    auto runtimeInfo = std::make_unique<RuntimeInfo>();

    auto err = CreateRuntimeInfo("runtimeType", *nodeInfo, 2, *runtimeInfo);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(runtimeInfo->mMaxInstances, 2u);

    EXPECT_STREQ(runtimeInfo->mRuntimeType.CStr(), "runtimeType");
    EXPECT_EQ(runtimeInfo->mMaxInstances, 2u);
    EXPECT_STREQ(runtimeInfo->mRuntimeID.CStr(), cExpectedRuntimeID.c_str());

    EXPECT_STREQ(runtimeInfo->mArchInfo.mArchitecture.CStr(), "amd64");
    EXPECT_STREQ(runtimeInfo->mOSInfo.mOS.CStr(), "linux");
}

TEST_F(RuntimeUtilsTests, CreateRuntimeInfoErrorOnEmptyCPUInfo)
{
    auto nodeInfo         = std::make_unique<NodeInfo>();
    nodeInfo->mNodeID     = "nodeID";
    nodeInfo->mNodeType   = "nodeType";
    nodeInfo->mOSInfo.mOS = "linux";

    auto runtimeInfo = std::make_unique<RuntimeInfo>();

    auto err = CreateRuntimeInfo("runtimeType", *nodeInfo, 2, *runtimeInfo);
    ASSERT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << tests::utils::ErrorToStr(err);
}

TEST_F(RuntimeUtilsTests, GetCurrentVersion)
{
    struct TestCase {
        std::string mContent;
        std::string mVersion;
    };

    const std::vector<TestCase> cTestCases = {
        {R"(VERSION="1.0.0")", "1.0.0"},
        {"VERSION=\"1.0.0\"\n", "1.0.0"},
        {"VERSION=\"1.0.0\"\r\n", "1.0.0"},
        {R"(VERSION = "1.0.0")", "1.0.0"},
        {" VERSION=1.0.0 ", "1.0.0"},
        {"VERSION=1.0.0", "1.0.0"},
        {"VERSION='1.0.0'", "1.0.0"},
        {"VERSION=1.0", "1.0"},
        {R"(VERSION="1.0.0-rc.2")", "1.0.0-rc.2"},
        {R"(VERSION="1.0.0+build.5")", "1.0.0+build.5"},
        {"VERSION=\"1.0.0\"\nNAME=\"board\"", "1.0.0"},
    };

    for (const auto& testCase : cTestCases) {
        WriteVersionFile(testCase.mContent);

        auto [version, err] = GetCurrentVersion(cVersionFile);
        ASSERT_TRUE(err.IsNone()) << testCase.mContent << ": " << tests::utils::ErrorToStr(err);

        EXPECT_STREQ(version.CStr(), testCase.mVersion.c_str()) << testCase.mContent;
    }
}

TEST_F(RuntimeUtilsTests, GetCurrentVersionInvalidFormat)
{
    const std::vector<std::string> cContents = {
        "",
        "VERSION",
        "VERSION=",
        R"(VERSION="")",
        "VERSION=''",
        R"(AOS_VERSION="1.0.0")",
        R"(# VERSION="1.0.0")",
        R"(VERSION="1.0.0" BUILD="42")",
        R"(VERSION="1.0"0")",
        R"(VERSION="1.0.0')",
        R"(VERSION="1.0.0)",
        "VERSION=1.0.0 beta",
        R"(VERSION="1.0.0 beta")",
        R"(VERSION="1.0.0-rc=2")",
        R"(VERSION="1.2=3")",
        "VERSION=v1.0.0",
        "VERSION=01.0",
        "VERSION=1.0.0.0",
        "NAME=\"board\"\nVERSION=\"1.0.0\"",
    };

    for (const auto& content : cContents) {
        WriteVersionFile(content);

        auto [version, err] = GetCurrentVersion(cVersionFile);
        EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << content << ": " << tests::utils::ErrorToStr(err);
    }
}

TEST_F(RuntimeUtilsTests, GetCurrentVersionErrors)
{
    auto [version, err] = GetCurrentVersion(cVersionFile);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);

    WriteVersionFile("VERSION=" + std::string(cVersionLen + 1, '1'));

    Tie(version, err) = GetCurrentVersion(cVersionFile);
    EXPECT_FALSE(err.IsNone());
}

} // namespace aos::sm::launcher::utils
