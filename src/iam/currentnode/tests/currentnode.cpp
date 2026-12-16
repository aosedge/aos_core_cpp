/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <array>
#include <filesystem>
#include <fstream>
#include <sys/utsname.h>
#include <thread>

#include <Poco/Environment.h>
#include <gmock/gmock.h>

#include <core/common/tests/mocks/currentnodeinfoprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/iam/tests/mocks/nodeidprovidermock.hpp>

#include <iam/currentnode/currentnodehandler.hpp>
#include <iam/currentnode/systeminfo.hpp>

using namespace testing;

namespace aos::iam::currentnode {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

#define TEST_TMP_DIR "test-tmp"

const std::string cProvisioningStatePath = TEST_TMP_DIR "/provisioning-state";
const std::string cCPUInfoPath           = TEST_TMP_DIR "/cpuinfo";
const std::string cMemInfoPath           = TEST_TMP_DIR "/meminfo";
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

    config.mProvisioningStatePath = cProvisioningStatePath;
    config.mCPUInfoPath           = cCPUInfoPath;
    config.mMemInfoPath           = cMemInfoPath;
    config.mNodeName              = "node-name";
    config.mMaxDMIPS              = 1000;
    config.mOS                    = "testOS";
    config.mOSVersion             = "1.0";

    config.mAttrs      = {{"attr1", "value1"}, {"attr2", "value2"}};
    config.mPartitions = {cPartitionsInfoConfig.cbegin(), cPartitionsInfoConfig.cend()};

    return config;
}

void SetStateFile(NodeState state)
{
    if (state == NodeStateEnum::eUnprovisioned) {
        std::filesystem::remove(cProvisioningStatePath);

        return;
    }

    std::ofstream file(cProvisioningStatePath);

    if (!file.is_open()) {
        throw std::runtime_error("Failed to create provisioning state file by path: " + cProvisioningStatePath);
    }

    file << state.ToString().CStr();

    file.close();
}

RetWithError<NodeState> GetStateFromFile()
{
    std::ifstream file(cProvisioningStatePath);

    if (!file.is_open()) {
        return NodeState(NodeStateEnum::eUnprovisioned);
    }

    std::string stateStr;

    file >> stateStr;
    file.close();

    NodeState state;

    if (auto err = state.FromString(stateStr.c_str()); !err.IsNone()) {
        return {state, AOS_ERROR_WRAP(err)};
    }

    return state;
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
    }

    void TearDown() override { std::filesystem::remove_all(TEST_TMP_DIR); }

    Error InitHandler(CurrentNodeHandler& handler, const iam::config::NodeInfoConfig& config = CreateConfig())
    {
        return handler.Init(config, mNodeIDProvider);
    }

    NiceMock<NodeIDProviderMock> mNodeIDProvider;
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

TEST_F(CurrentNodeTest, GetCurrentNodeInfoReadsProvisioningStateFromFile)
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

    SetStateFile(NodeStateEnum::eProvisioned);

    err = InitHandler(handler, config);
    ASSERT_TRUE(err.IsNone()) << "Init should succeed, err = " << err.Message();

    err = handler.GetCurrentNodeInfo(nodeInfo);
    ASSERT_TRUE(err.IsNone()) << "GetCurrentNodeInfo should succeed, err = " << err.Message();

    EXPECT_EQ(nodeInfo.mState, NodeStateEnum::eProvisioned) << "Expected provisioned state, got: " << nodeInfo.mState;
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

    SetStateFile(NodeStateEnum::eProvisioned);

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
        {[&handler]() { return handler.SetState(NodeStateEnum::eProvisioned); }, NodeStateEnum::eProvisioned, false},
        {[&handler]() { return handler.SetState(NodeStateEnum::eProvisioned); }, NodeStateEnum::eProvisioned, false},
        {[&handler]() { return handler.SetConnected(true); }, NodeStateEnum::eProvisioned, true},
        {[&handler]() { return handler.SetConnected(true); }, NodeStateEnum::eProvisioned, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::ePaused); }, NodeStateEnum::ePaused, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::ePaused); }, NodeStateEnum::ePaused, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::eProvisioned); }, NodeStateEnum::eProvisioned, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::eProvisioned); }, NodeStateEnum::eProvisioned, true},
        {[&handler]() { return handler.SetConnected(false); }, NodeStateEnum::eProvisioned, false},
        {[&handler]() { return handler.SetConnected(false); }, NodeStateEnum::eProvisioned, false},
        {[&handler]() { return handler.SetState(NodeStateEnum::ePaused); }, NodeStateEnum::ePaused, false},
        {[&handler]() { return handler.SetState(NodeStateEnum::eProvisioned); }, NodeStateEnum::eProvisioned, false},
        {[&handler]() { return handler.SetConnected(true); }, NodeStateEnum::eProvisioned, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::ePaused); }, NodeStateEnum::ePaused, true},
        {[&handler]() { return handler.SetState(NodeStateEnum::eProvisioned); }, NodeStateEnum::eProvisioned, true},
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

        NodeState fileState;

        Tie(fileState, err) = GetStateFromFile();
        ASSERT_TRUE(err.IsNone()) << "GetStateFromFile should succeed, err = " << err.Message();

        EXPECT_EQ(fileState, nodeInfo.mState)
            << "State in file mismatch, expected: " << nodeInfo.mState.ToString().CStr()
            << ", got: " << fileState.ToString().CStr();
    }
}

TEST_F(CurrentNodeTest, ListenersAreNotNotifiedIfStateNotChanged)
{
    SetStateFile(NodeStateEnum::eUnprovisioned);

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
    SetStateFile(NodeStateEnum::eProvisioned);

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

TEST_F(CurrentNodeTest, InitFailsIfOSIsTooLong)
{
    auto config = CreateConfig();
    config.mOS  = std::string(cOSTypeLen + 1, 'a');

    CurrentNodeHandler handler;

    auto err = InitHandler(handler, config);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << "Init should return no memory error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitFailsIfOSVersionIsTooLong)
{
    auto config       = CreateConfig();
    config.mOSVersion = std::string(cVersionLen + 1, '1');

    CurrentNodeHandler handler;

    auto err = InitHandler(handler, config);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << "Init should return no memory error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitFailsIfArchitectureIsTooLong)
{
    auto config          = CreateConfig();
    config.mArchitecture = std::string(cCPUArchLen + 1, 'a');

    CurrentNodeHandler handler;

    auto err = InitHandler(handler, config);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << "Init should return no memory error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitFailsIfArchitectureVariantIsTooLong)
{
    auto config                 = CreateConfig();
    config.mArchitectureVariant = std::string(cCPUVariantLen + 1, 'v');

    CurrentNodeHandler handler;

    auto err = InitHandler(handler, config);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << "Init should return no memory error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitFailsIfTooManyCPUs)
{
    std::ofstream cpuInfoFile(cCPUInfoPath, std::ios::trunc);

    for (size_t i = 0; i < cMaxNumCPUs + 1; ++i) {
        cpuInfoFile << "processor\t: " << i << "\nphysical id\t: " << i << "\n\n";
    }

    cpuInfoFile.close();

    CurrentNodeHandler handler;

    auto err = InitHandler(handler);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << "Init should return no memory error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitFailsIfTooManyPartitions)
{
    auto config = CreateConfig();

    config.mPartitions.clear();

    for (size_t i = 0; i < cMaxNumPartitions + 1; ++i) {
        config.mPartitions.push_back({"name" + std::to_string(i), {}, TEST_TMP_DIR});
    }

    CurrentNodeHandler handler;

    auto err = InitHandler(handler, config);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << "Init should return no memory error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitFailsIfPartitionNameIsTooLong)
{
    auto config = CreateConfig();

    config.mPartitions = {{std::string(cPartitionNameLen + 1, 'n'), {}, TEST_TMP_DIR}};

    CurrentNodeHandler handler;

    auto err = InitHandler(handler, config);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << "Init should return no memory error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitFailsIfPartitionPathIsTooLong)
{
    auto config = CreateConfig();

    config.mPartitions = {{"name", {}, std::string(cFilePathLen + 1, 'p')}};

    CurrentNodeHandler handler;

    auto err = InitHandler(handler, config);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << "Init should return no memory error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitFailsIfTooManyPartitionTypes)
{
    auto config = CreateConfig();

    std::vector<std::string> types;

    for (size_t i = 0; i < cMaxNumPartitionTypes + 1; ++i) {
        types.push_back("type" + std::to_string(i));
    }

    config.mPartitions = {{"name", types, TEST_TMP_DIR}};

    CurrentNodeHandler handler;

    auto err = InitHandler(handler, config);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << "Init should return no memory error, err = " << err.Message();
}

TEST_F(CurrentNodeTest, InitSetsPartitionTotalSize)
{
    auto config = CreateConfig();

    config.mPartitions = {{"name", {"type1", "type2"}, TEST_TMP_DIR}};

    CurrentNodeHandler handler;

    ASSERT_TRUE(InitHandler(handler, config).IsNone());

    NodeInfo nodeInfo;

    ASSERT_TRUE(handler.GetCurrentNodeInfo(nodeInfo).IsNone());

    ASSERT_EQ(nodeInfo.mPartitions.Size(), 1);
    EXPECT_GT(nodeInfo.mPartitions[0].mTotalSize, 0);
    EXPECT_EQ(nodeInfo.mPartitions[0].mTypes.Size(), 2);
}

TEST_F(CurrentNodeTest, InitSetsErrorStateIfProvisioningStateFileIsInvalid)
{
    {
        std::ofstream stateFile(cProvisioningStatePath, std::ios::trunc);
        stateFile << "invalid-state";
    }

    CurrentNodeHandler handler;

    ASSERT_TRUE(InitHandler(handler).IsNone());

    NodeInfo nodeInfo;

    ASSERT_TRUE(handler.GetCurrentNodeInfo(nodeInfo).IsNone());

    EXPECT_EQ(nodeInfo.mState, NodeStateEnum::eError);
    EXPECT_FALSE(nodeInfo.mError.IsNone());
}

TEST_F(CurrentNodeTest, SetStateFailsIfProvisioningStateFileCannotBeWritten)
{
    auto config                   = CreateConfig();
    config.mProvisioningStatePath = TEST_TMP_DIR "/not-existing-dir/provisioning-state";

    CurrentNodeHandler handler;

    ASSERT_TRUE(InitHandler(handler, config).IsNone());

    EXPECT_TRUE(handler.SetState(NodeStateEnum::eProvisioned).Is(ErrorEnum::eNotFound));

    NodeInfo nodeInfo;

    ASSERT_TRUE(handler.GetCurrentNodeInfo(nodeInfo).IsNone());
    EXPECT_EQ(nodeInfo.mState, NodeStateEnum::eUnprovisioned);
}

TEST_F(CurrentNodeTest, GetMemTotalSkipsOtherLines)
{
    std::ofstream memInfoFile(cMemInfoPath, std::ios::trunc);
    memInfoFile << "not a key value line\nMemFree:        1024 kB\nMemTotal:       2048 kB\n";
    memInfoFile.close();

    auto [memTotal, err] = utils::GetMemTotal(cMemInfoPath);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_EQ(memTotal, 2048 * 1024);
}

TEST_F(CurrentNodeTest, GetMemTotalFailsOnInvalidValue)
{
    std::ofstream memInfoFile(cMemInfoPath, std::ios::trunc);
    memInfoFile << "MemTotal:       invalid kB\n";
    memInfoFile.close();

    auto [memTotal, err] = utils::GetMemTotal(cMemInfoPath);

    EXPECT_FALSE(err.IsNone());
    EXPECT_EQ(memTotal, 0);
}

TEST_F(CurrentNodeTest, GetMemTotalFailsIfFileNotFound)
{
    auto [memTotal, err] = utils::GetMemTotal(TEST_TMP_DIR "/no-such-file");

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound));
}

TEST_F(CurrentNodeTest, GetMountFSTotalSize)
{
    auto [size, err] = utils::GetMountFSTotalSize(TEST_TMP_DIR);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_GT(size, 0);

    Tie(size, err) = utils::GetMountFSTotalSize(TEST_TMP_DIR "/no-such-path");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_EQ(size, 0);
}

} // namespace aos::iam::currentnode
