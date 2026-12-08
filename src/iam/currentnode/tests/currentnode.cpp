/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <array>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sys/utsname.h>
#include <thread>

#include <Poco/Environment.h>
#include <gmock/gmock.h>

#include <core/common/tests/mocks/currentnodeinfoprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/iam/tests/mocks/certhandlermock.hpp>
#include <core/iam/tests/mocks/nodeidprovidermock.hpp>

#include <iam/currentnode/currentnodehandler.hpp>

using namespace testing;

namespace aos::iam::currentnode {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

#define TEST_TMP_DIR "test-tmp"

const std::string cMarkerPath  = TEST_TMP_DIR "/unprovisioned";
const std::string cCPUInfoPath = TEST_TMP_DIR "/cpuinfo";
const std::string cMemInfoPath = TEST_TMP_DIR "/meminfo";
constexpr auto    cStorageID   = "iam";
const std::array  cPartitionsInfoConfig {iam::config::PartitionInfoConfig {"Name1", {"Type1"}, ""}};
constexpr auto    cNodeID                      = "node-id";
constexpr auto    cCPUInfoFileContent          = R"(processor	: 0
cpu family	: 6
model		: 141
model name	: 11th Gen Intel(R) Core(TM) i7-11800H @ 2.30GHz
cpu MHz		: 2304.047
cache size	: 16384 KB
physical id	: 0
siblings	: 1
core id		: 0
cpu cores	: 1

processor	: 1
cpu family	: 6
model		: 141
model name	: 2nd processor model name
cpu MHz		: 2304.047
cache size	: 16384 KB
physical id	: 1
siblings	: 1
core id		: 0
cpu cores	: 1

processor	: 2
cpu family	: 6
model		: 141
model name	: 3nd processor model name
cpu MHz		: 2304.047
cache size	: 16384 KB
physical id	: 2
siblings	: 1
core id		: 0
cpu cores	: 1
)";
constexpr auto    cCPUInfoFileCorruptedContent = "physical id		: number_is_expected_here";
constexpr auto    cEmptyProcFileContent        = R"()";
constexpr auto    cMemInfoFileContent          = "MemTotal:       16384 kB";
constexpr auto    cExpectedMemSizeBytes        = 16384 * 1024;

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

iam::config::NodeInfoConfig CreateConfig()
{
    iam::config::NodeInfoConfig config;

    config.mUnprovisionedMarkerPath = cMarkerPath;
    config.mCPUInfoPath             = cCPUInfoPath;
    config.mMemInfoPath             = cMemInfoPath;
    config.mNodeName                = "node-name";
    config.mMaxDMIPS                = 1000;
    config.mOS                      = "testOS";
    config.mOSVersion               = "1.0";

    config.mAttrs      = {{"attr1", "value1"}, {"attr2", "value2"}};
    config.mPartitions = {cPartitionsInfoConfig.cbegin(), cPartitionsInfoConfig.cend()};

    return config;
}

void SetMarker(bool exists)
{
    if (exists) {
        std::ofstream file(cMarkerPath);

        return;
    }

    std::filesystem::remove(cMarkerPath);
}

bool MarkerExists()
{
    return std::filesystem::exists(cMarkerPath);
}

std::string GetCPUArch()
{
    struct utsname buffer;

    if (auto ret = uname(&buffer); ret != 0) {
        return "unknown";
    }

    return buffer.machine;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CurrentNodeTest : public Test {
protected:
    void SetUp() override
    {
        tests::utils::InitLog();

        std::filesystem::create_directory(TEST_TMP_DIR);

        std::ofstream cpuInfoFile(cCPUInfoPath);
        if (!cpuInfoFile.is_open()) {
            FAIL() << "Failed to create test CPU info file by path: " << cCPUInfoPath;
        }

        std::ofstream memInfoFile(cMemInfoPath);
        if (!memInfoFile.is_open()) {
            FAIL() << "Failed to create test memory info file by path: " << cMemInfoPath;
        }

        cpuInfoFile << cCPUInfoFileContent;
        memInfoFile << cMemInfoFileContent;

        ON_CALL(mNodeIDProvider, GetNodeID).WillByDefault(Invoke([](String& nodeID) {
            return nodeID.Assign(cNodeID);
        }));

        ON_CALL(mHSMDataStorage, GetHSMData)
            .WillByDefault(Invoke([this](const String& storageID, const String&, String& value) -> Error {
                EXPECT_EQ(storageID, String(cStorageID));

                if (!mGetHSMDataError.IsNone()) {
                    return mGetHSMDataError;
                }

                if (!mStoredState.has_value()) {
                    return ErrorEnum::eNotFound;
                }

                return value.Assign(mStoredState->c_str());
            }));

        ON_CALL(mHSMDataStorage, SetHSMData)
            .WillByDefault(Invoke([this](const String& storageID, const String&, const String& value) -> Error {
                EXPECT_EQ(storageID, String(cStorageID));

                mStoredState = value.CStr();

                return ErrorEnum::eNone;
            }));

        ON_CALL(mHSMDataStorage, RemoveHSMData)
            .WillByDefault(Invoke([this](const String& storageID, const String&) -> Error {
                EXPECT_EQ(storageID, String(cStorageID));

                mStoredState.reset();

                return ErrorEnum::eNone;
            }));

        // unprovisioned node by default
        SetMarker(true);
    }

    void TearDown() override { std::filesystem::remove_all(TEST_TMP_DIR); }

    Error InitHandler(CurrentNodeHandler& handler, const iam::config::NodeInfoConfig& config = CreateConfig())
    {
        return handler.Init(config, mNodeIDProvider, mHSMDataStorage, cStorageID);
    }

    void SetStoredState(NodeState state)
    {
        SetMarker(false);

        mStoredState = state.ToString().CStr();
    }

    NiceMock<NodeIDProviderMock>              mNodeIDProvider;
    NiceMock<certhandler::HSMDataStorageMock> mHSMDataStorage;
    std::optional<std::string>                mStoredState;
    Error                                     mGetHSMDataError;
};

TEST_F(CurrentNodeTest, InitFailsWithEmptyNodeConfigStruct)
{
    CurrentNodeHandler handler;

    auto err = InitHandler(handler, iam::config::NodeInfoConfig {});
    EXPECT_FALSE(err.IsNone()) << "Init should fail with empty config";
}

TEST_F(CurrentNodeTest, InitFailsIfGetNodeIDFails)
{
    CurrentNodeHandler handler;

    EXPECT_CALL(mNodeIDProvider, GetNodeID).WillOnce(Return(ErrorEnum::eNotFound));

    auto err = InitHandler(handler);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << "Init should return not found error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitFailsIfMemInfoFileNotFound)
{
    iam::config::NodeInfoConfig config = CreateConfig();

    CurrentNodeHandler handler;

    // remove test memory info file
    std::filesystem::remove(cMemInfoPath);

    auto err = InitHandler(handler, config);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << "Init should return not found error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitFailsIfMemInfoFileIsEmpty)
{
    std::ofstream memInfoFile(cMemInfoPath);
    if (!memInfoFile.is_open()) {
        FAIL() << "Failed to create test memory info file";
    }

    memInfoFile.close();

    CurrentNodeHandler handler;

    auto err = InitHandler(handler);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << "Init should return failed error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitReturnsDefaultInfoCPUInfoFileNotFound)
{
    CurrentNodeHandler handler;

    // remove test cpu info file
    std::filesystem::remove(cCPUInfoPath);

    auto err = InitHandler(handler);
    EXPECT_TRUE(err.IsNone());

    NodeInfo nodeInfo;

    err = handler.GetCurrentNodeInfo(nodeInfo);
    ASSERT_TRUE(err.IsNone()) << "GetCurrentNodeInfo should succeed, err = " << err.Message();

    ASSERT_EQ(nodeInfo.mCPUs.Size(), 1) << "Invalid number of CPUs";
    EXPECT_EQ(nodeInfo.mCPUs[0].mNumCores, 1) << "Invalid number of cores";
    EXPECT_EQ(nodeInfo.mCPUs[0].mNumThreads, 1) << "Invalid number of threads";
    EXPECT_STREQ(nodeInfo.mCPUs[0].mArchInfo.mArchitecture.CStr(), GetCPUArch().c_str()) << "Invalid CPU architecture";
}

TEST_F(CurrentNodeTest, InitReturnsDefaultInfoCPUInfoCorrupted)
{
    CurrentNodeHandler handler;

    // remove test cpu info file
    std::ofstream cpuInfoFile(cCPUInfoPath);
    if (!cpuInfoFile.is_open()) {
        FAIL() << "Failed to create test CPU info file";
    }

    cpuInfoFile << cCPUInfoFileCorruptedContent;
    cpuInfoFile.close();

    auto err = InitHandler(handler);
    EXPECT_TRUE(err.IsNone());

    NodeInfo nodeInfo;

    err = handler.GetCurrentNodeInfo(nodeInfo);
    ASSERT_TRUE(err.IsNone()) << "GetCurrentNodeInfo should succeed, err = " << err.Message();

    ASSERT_EQ(nodeInfo.mCPUs.Size(), 1) << "Invalid number of CPUs";
    EXPECT_EQ(nodeInfo.mCPUs[0].mNumCores, 1) << "Invalid number of cores";
    EXPECT_EQ(nodeInfo.mCPUs[0].mNumThreads, 1) << "Invalid number of threads";
    EXPECT_STREQ(nodeInfo.mCPUs[0].mArchInfo.mArchitecture.CStr(), GetCPUArch().c_str()) << "Invalid CPU architecture";
}

TEST_F(CurrentNodeTest, InitFailsIfConfigAttributesExceedMaxAllowed)
{
    iam::config::NodeInfoConfig config = CreateConfig();

    for (size_t i = 0; i < cMaxNumNodeAttributes + 1; ++i) {
        config.mAttrs[std::to_string(i).append("-name")] = std::to_string(i).append("-value");
    }

    CurrentNodeHandler handler;

    auto err = InitHandler(handler, config);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << "Init should return no memory error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitSucceedsOnNonStandardProcFile)
{
    CurrentNodeHandler handler;

    // remove test cpu info file
    std::ofstream cpuInfoFile(cCPUInfoPath);
    if (!cpuInfoFile.is_open()) {
        FAIL() << "Failed to create test CPU info file";
    }

    cpuInfoFile << cEmptyProcFileContent;
    cpuInfoFile.close();

    auto err = InitHandler(handler);
    ASSERT_TRUE(err.IsNone());

    NodeInfo nodeInfo;

    err = handler.GetCurrentNodeInfo(nodeInfo);
    ASSERT_TRUE(err.IsNone()) << "GetCurrentNodeInfo should succeed, err = " << err.Message();

    ASSERT_EQ(nodeInfo.mCPUs.Size(), 1) << "Invalid number of CPUs";
    EXPECT_EQ(nodeInfo.mCPUs[0].mNumCores, 1) << "Invalid number of cores";
    EXPECT_EQ(nodeInfo.mCPUs[0].mNumThreads, 1) << "Invalid number of threads";

    const auto expectedCPUArch = GetCPUArch();
    EXPECT_STREQ(nodeInfo.mCPUs[0].mArchInfo.mArchitecture.CStr(), expectedCPUArch.c_str())
        << "Invalid CPU architecture";
}

TEST_F(CurrentNodeTest, GetCurrentNodeInfoSucceeds)
{
    const iam::config::NodeInfoConfig config = CreateConfig();

    CurrentNodeHandler handler;
    NodeInfo           nodeInfo;

    auto err = InitHandler(handler, config);
    ASSERT_TRUE(err.IsNone()) << "Init should succeed, err = " << err.Message();

    err = handler.GetCurrentNodeInfo(nodeInfo);
    ASSERT_TRUE(err.IsNone()) << "GetCurrentNodeInfo should succeed, err = " << err.Message();

    EXPECT_STREQ(nodeInfo.mNodeID.CStr(), cNodeID);
    EXPECT_STREQ(nodeInfo.mNodeType.CStr(), config.mNodeType.c_str());
    EXPECT_STREQ(nodeInfo.mTitle.CStr(), config.mNodeName.c_str());
    EXPECT_STREQ(nodeInfo.mOSInfo.mOS.CStr(), config.mOS->c_str());
    EXPECT_EQ(nodeInfo.mTotalRAM, cExpectedMemSizeBytes);

    // check partition info
    ASSERT_EQ(nodeInfo.mPartitions.Size(), cPartitionsInfoConfig.size());
    for (size_t i = 0; i < cPartitionsInfoConfig.size(); ++i) {
        const auto& partitionInfo         = nodeInfo.mPartitions[i];
        const auto& expectedPartitionInfo = cPartitionsInfoConfig[i];

        EXPECT_STREQ(partitionInfo.mName.CStr(), expectedPartitionInfo.mName.c_str());
        EXPECT_STREQ(partitionInfo.mPath.CStr(), expectedPartitionInfo.mPath.c_str());

        ASSERT_EQ(partitionInfo.mTypes.Size(), expectedPartitionInfo.mTypes.size());
        for (size_t j = 0; j < expectedPartitionInfo.mTypes.size(); ++j) {
            EXPECT_STREQ(partitionInfo.mTypes[j].CStr(), expectedPartitionInfo.mTypes[j].c_str());
        }
    }

    for (const auto& nodeAttribute : nodeInfo.mAttrs) {
        const auto it = config.mAttrs.find(nodeAttribute.mName.CStr());

        ASSERT_NE(it, config.mAttrs.end()) << "Attribute not found: " << nodeAttribute.mName.CStr();
        ASSERT_STREQ(nodeAttribute.mValue.CStr(), it->second.c_str())
            << "Attribute value mismatch: " << nodeAttribute.mName.CStr();
    }

    ASSERT_EQ(nodeInfo.mCPUs.Size(), 3) << "Invalid number of CPUs";
}

TEST_F(CurrentNodeTest, GetCurrentNodeInfoReadsNodeStateFromHSM)
{
    const iam::config::NodeInfoConfig config = CreateConfig();

    CurrentNodeHandler handler;
    NodeInfo           nodeInfo;

    auto err = InitHandler(handler, config);
    ASSERT_TRUE(err.IsNone()) << "Init should succeed, err = " << err.Message();

    err = handler.GetCurrentNodeInfo(nodeInfo);
    ASSERT_TRUE(err.IsNone()) << "GetCurrentNodeInfo should succeed, err = " << err.Message();

    EXPECT_EQ(nodeInfo.mState, NodeStateEnum::eUnprovisioned)
        << "Expected unprovisioned state, got: " << nodeInfo.mState;
    EXPECT_TRUE(nodeInfo.mError.IsNone());

    SetStoredState(NodeStateEnum::eAttached);

    err = InitHandler(handler, config);
    ASSERT_TRUE(err.IsNone()) << "Init should succeed, err = " << err.Message();

    err = handler.GetCurrentNodeInfo(nodeInfo);
    ASSERT_TRUE(err.IsNone()) << "GetCurrentNodeInfo should succeed, err = " << err.Message();

    EXPECT_EQ(nodeInfo.mState, NodeStateEnum::eAttached) << "Expected attached state, got: " << nodeInfo.mState;
    EXPECT_TRUE(nodeInfo.mError.IsNone());
}

TEST_F(CurrentNodeTest, ErrorStateIfNodeStateCantBeLoaded)
{
    struct TestCase {
        std::optional<std::string> mStoredState;
        bool                       mMarkerExists;
        Error                      mGetHSMDataError;
    };

    const std::vector<TestCase> testCases = {
        // HSM read error
        {std::nullopt, true, ErrorEnum::eFailed},
        // state stored and marker exists
        {"attached", true, ErrorEnum::eNone},
        // no state and no marker
        {std::nullopt, false, ErrorEnum::eNone},
    };

    for (size_t i = 0; i < testCases.size(); ++i) {
        const auto& testCase = testCases[i];

        LOG_DBG() << "Executing test case: " << i;

        mStoredState     = testCase.mStoredState;
        mGetHSMDataError = testCase.mGetHSMDataError;
        SetMarker(testCase.mMarkerExists);

        CurrentNodeHandler handler;
        NodeInfo           nodeInfo;

        auto err = InitHandler(handler);
        ASSERT_TRUE(err.IsNone()) << "Init should succeed, err = " << err.Message();

        ASSERT_TRUE(handler.GetCurrentNodeInfo(nodeInfo).IsNone());

        EXPECT_EQ(nodeInfo.mState, NodeStateEnum::eError) << "test case: " << i;
        EXPECT_FALSE(nodeInfo.mError.IsNone()) << "test case: " << i;

        // error state is not stored and the stored state is not changed
        EXPECT_EQ(mStoredState, testCase.mStoredState) << "test case: " << i;
        EXPECT_EQ(MarkerExists(), testCase.mMarkerExists) << "test case: " << i;

        // reset from error state
        mGetHSMDataError = ErrorEnum::eNone;

        ASSERT_TRUE(handler.SetState(NodeStateEnum::eUnprovisioned).IsNone());
        ASSERT_TRUE(handler.GetCurrentNodeInfo(nodeInfo).IsNone());

        EXPECT_EQ(nodeInfo.mState, NodeStateEnum::eUnprovisioned) << "test case: " << i;
        EXPECT_TRUE(nodeInfo.mError.IsNone()) << "test case: " << i;
        EXPECT_FALSE(mStoredState.has_value()) << "test case: " << i;
        EXPECT_TRUE(MarkerExists()) << "test case: " << i;
    }
}

TEST_F(CurrentNodeTest, NodeConfigOSAndArchInfoApplied)
{
    iam::config::NodeInfoConfig config = CreateConfig();

    config.mArchitecture        = "CustomArch";
    config.mArchitectureVariant = "CustomVariant";
    config.mOS                  = "CustomOS";
    config.mOSVersion           = "1.0";

    CurrentNodeHandler handler;
    NodeInfo           nodeInfo;

    auto err = InitHandler(handler, config);
    ASSERT_TRUE(err.IsNone()) << "Init should succeed, err = " << err.Message();

    err = handler.GetCurrentNodeInfo(nodeInfo);
    ASSERT_TRUE(err.IsNone()) << "GetCurrentNodeInfo should succeed, err = " << err.Message();

    EXPECT_EQ(nodeInfo.mState, NodeStateEnum::eUnprovisioned)
        << "Expected unprovisioned state, got: " << nodeInfo.mState;

    SetStoredState(NodeStateEnum::eAttached);

    err = InitHandler(handler, config);
    ASSERT_TRUE(err.IsNone()) << "Init should succeed, err = " << err.Message();

    err = handler.GetCurrentNodeInfo(nodeInfo);
    ASSERT_TRUE(err.IsNone()) << "GetCurrentNodeInfo should succeed, err = " << err.Message();

    EXPECT_EQ(nodeInfo.mOSInfo.mOS, "CustomOS");
    ASSERT_TRUE(nodeInfo.mOSInfo.mVersion.HasValue());
    EXPECT_STREQ(nodeInfo.mOSInfo.mVersion->CStr(), "1.0");

    ASSERT_FALSE(nodeInfo.mCPUs.IsEmpty());

    for (const auto& cpu : nodeInfo.mCPUs) {
        EXPECT_STREQ(cpu.mArchInfo.mArchitecture.CStr(), "CustomArch");
        EXPECT_STREQ(cpu.mArchInfo.mVariant->CStr(), "CustomVariant");
    }
}

TEST_F(CurrentNodeTest, CheckStates)
{
    CurrentNodeHandler handler;

    auto err = InitHandler(handler);
    ASSERT_TRUE(err.IsNone()) << "Init should succeed, err = " << err.Message();

    struct TestCase {
        std::function<Error()> mAction;
        NodeState              mState;
        bool                   mIsConnected;
    };

    const std::vector<TestCase> testCases = {
        {[&handler]() { return handler.SetState(NodeStateEnum::eAttached); }, NodeStateEnum::eAttached, false},
        {[&handler]() { return handler.SetState(NodeStateEnum::eAttached); }, NodeStateEnum::eAttached, false},
        {[&handler]() { return handler.SetConnected(true); }, NodeStateEnum::eAttached, true},
        {[&handler]() { return handler.SetConnected(true); }, NodeStateEnum::eAttached, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::ePaused); }, NodeStateEnum::ePaused, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::ePaused); }, NodeStateEnum::ePaused, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::eAttached); }, NodeStateEnum::eAttached, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::eAttached); }, NodeStateEnum::eAttached, true},
        {[&handler]() { return handler.SetConnected(false); }, NodeStateEnum::eAttached, false},
        {[&handler]() { return handler.SetConnected(false); }, NodeStateEnum::eAttached, false},
        {[&handler]() { return handler.SetState(NodeStateEnum::ePaused); }, NodeStateEnum::ePaused, false},
        {[&handler]() { return handler.SetState(NodeStateEnum::eAttached); }, NodeStateEnum::eAttached, false},
        {[&handler]() { return handler.SetConnected(true); }, NodeStateEnum::eAttached, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::ePaused); }, NodeStateEnum::ePaused, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::eAttached); }, NodeStateEnum::eAttached, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::eUnprovisioned); }, NodeStateEnum::eUnprovisioned, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::eUnprovisioned); }, NodeStateEnum::eUnprovisioned, true},
        {[&handler]() { return handler.SetConnected(false); }, NodeStateEnum::eUnprovisioned, false},
    };

    for (size_t i = 0; i < testCases.size(); ++i) {
        LOG_DBG() << "Executing test case: " << (i + 1);

        err = testCases[i].mAction();
        ASSERT_TRUE(err.IsNone()) << "Action should succeed, err = " << err.Message();

        NodeInfo nodeInfo;

        err = handler.GetCurrentNodeInfo(nodeInfo);
        ASSERT_TRUE(err.IsNone()) << "GetCurrentNodeInfo should succeed, err = " << err.Message();

        EXPECT_EQ(nodeInfo.mState, testCases[i].mState)
            << "Invalid node state, expected: " << testCases[i].mState.ToString().CStr()
            << ", got: " << nodeInfo.mState.ToString().CStr();
        EXPECT_EQ(nodeInfo.mIsConnected, testCases[i].mIsConnected)
            << "Invalid connected state, expected: " << testCases[i].mIsConnected << ", got: " << nodeInfo.mIsConnected;

        if (nodeInfo.mState == NodeStateEnum::eUnprovisioned) {
            EXPECT_FALSE(mStoredState.has_value()) << "State object should be removed";
            EXPECT_TRUE(MarkerExists()) << "Marker should exist";
        } else {
            EXPECT_EQ(mStoredState, nodeInfo.mState.ToString().CStr()) << "Stored state mismatch";
            EXPECT_FALSE(MarkerExists()) << "Marker should be removed";
        }
    }
}

TEST_F(CurrentNodeTest, SetStateFailsOnStorageError)
{
    iamclient::CurrentNodeInfoListenerMock listener;
    CurrentNodeHandler                     handler;
    NodeInfo                               nodeInfo;

    auto err = InitHandler(handler);
    ASSERT_TRUE(err.IsNone()) << "Init should succeed, err = " << err.Message();

    ASSERT_TRUE(handler.SubscribeListener(listener).IsNone());

    EXPECT_CALL(listener, OnCurrentNodeInfoChanged(_)).Times(0);
    EXPECT_CALL(mHSMDataStorage, SetHSMData).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_TRUE(handler.SetState(NodeStateEnum::eAttached).Is(ErrorEnum::eFailed));

    ASSERT_TRUE(handler.GetCurrentNodeInfo(nodeInfo).IsNone());

    EXPECT_EQ(nodeInfo.mState, NodeStateEnum::eUnprovisioned);
    EXPECT_TRUE(MarkerExists());

    EXPECT_TRUE(handler.SetState(NodeStateEnum::eError).Is(ErrorEnum::eInvalidArgument));

    ASSERT_TRUE(handler.GetCurrentNodeInfo(nodeInfo).IsNone());

    EXPECT_EQ(nodeInfo.mState, NodeStateEnum::eUnprovisioned);
}

TEST_F(CurrentNodeTest, ListenersAreNotNotifiedIfStateNotChanged)
{
    iamclient::CurrentNodeInfoListenerMock listener1, listener2;
    CurrentNodeHandler                     handler;

    auto err = InitHandler(handler);
    ASSERT_TRUE(err.IsNone()) << "Init should succeed, err=" << err.Message();

    err = handler.SubscribeListener(listener1);
    ASSERT_TRUE(err.IsNone()) << "SubscribeListener should succeed, err=" << err.Message();

    err = handler.SubscribeListener(listener2);
    ASSERT_TRUE(err.IsNone()) << "SubscribeListener should succeed, err=" << err.Message();

    EXPECT_CALL(listener1, OnCurrentNodeInfoChanged(_)).Times(0);
    EXPECT_CALL(listener2, OnCurrentNodeInfoChanged(_)).Times(0);

    err = handler.SetState(NodeStateEnum::eUnprovisioned);
    EXPECT_TRUE(err.IsNone()) << "SetState should succeed, err=" << err.Message();

    err = handler.SetConnected(false);
    EXPECT_TRUE(err.IsNone()) << "SetConnected should succeed, err=" << err.Message();
}

TEST_F(CurrentNodeTest, ObserversAreNotifiedOnStateChange)
{
    SetStoredState(NodeStateEnum::eAttached);

    iamclient::CurrentNodeInfoListenerMock listener1, listener2;
    CurrentNodeHandler                     handler;

    auto err = InitHandler(handler);
    ASSERT_TRUE(err.IsNone()) << "Init should succeed, err=" << err.Message();

    err = handler.SubscribeListener(listener1);
    ASSERT_TRUE(err.IsNone()) << "SubscribeListener should succeed, err=" << err.Message();

    err = handler.SubscribeListener(listener2);
    ASSERT_TRUE(err.IsNone()) << "SubscribeListener should succeed, err=" << err.Message();

    EXPECT_CALL(listener1, OnCurrentNodeInfoChanged(_)).Times(1);
    EXPECT_CALL(listener2, OnCurrentNodeInfoChanged(_)).Times(1);

    err = handler.SetConnected(true);
    EXPECT_TRUE(err.IsNone()) << "SetConnected should succeed, err=" << err.Message();

    // unsubscribe listener1
    err = handler.UnsubscribeListener(listener1);
    ASSERT_TRUE(err.IsNone()) << "UnsubscribeListener should succeed, err=" << err.Message();

    EXPECT_CALL(listener1, OnCurrentNodeInfoChanged(_)).Times(0);
    EXPECT_CALL(listener2, OnCurrentNodeInfoChanged(_)).Times(1);

    err = handler.SetConnected(false);
    EXPECT_TRUE(err.IsNone()) << "SetConnected should succeed, err=" << err.Message();
}

} // namespace aos::iam::currentnode
