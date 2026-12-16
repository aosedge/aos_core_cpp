/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <future>

#include <gmock/gmock.h>
#include <google/protobuf/util/message_differencer.h>
#include <grpcpp/server_builder.h>

#include <core/common/crypto/itf/certloader.hpp>
#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/mocks/identprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/common/tools/heapallocator.hpp>
#include <core/iam/tests/mocks/certloadermock.hpp>
#include <core/iam/tests/mocks/currentnodemock.hpp>
#include <core/iam/tests/mocks/provisionmanagermock.hpp>

#include <common/iamclient/tests/mocks/tlscredentialsmock.hpp>

#include <iamanager/v7/iamanager.grpc.pb.h>

#include <common/utils/exception.hpp>
#include <common/utils/grpchelper.hpp>
#include <iam/iamclient/iamclient.hpp>

using namespace testing;

/***********************************************************************************************************************
 * Test utils
 **********************************************************************************************************************/

namespace common::v2 {

inline bool operator==(const ErrorInfo& left, const ErrorInfo& right)
{
    return google::protobuf::util::MessageDifferencer::Equals(left, right);
}

} // namespace common::v2

namespace iamanager::v7 {

inline bool operator==(const iamanager::v7::NodeInfo& left, const iamanager::v7::NodeInfo& right)
{
    return google::protobuf::util::MessageDifferencer::Equals(left, right);
}

} // namespace iamanager::v7

namespace aos::iam::iamclient {

namespace {

template <typename T1, typename T2>
void FillArray(const std::initializer_list<T1>& src, Array<T2>& dst)
{
    for (const auto& val : src) {
        ASSERT_TRUE(dst.PushBack(val).IsNone());
    }
}

template <typename T1, typename T2>
void FillArray(const std::initializer_list<T1>& src, google::protobuf::RepeatedPtrField<T2>& dst)
{
    for (const auto& val : src) {
        *dst.Add() = val;
    }
}

template <typename T>
std::vector<T> ConvertFromProtoArray(const google::protobuf::RepeatedPtrField<T>& src)
{
    std::vector<T> dst;

    for (const auto& val : src) {
        dst.push_back(val);
    }

    return dst;
}

CPUInfo CreateCPUInfo()
{
    CPUInfo cpuInfo;

    cpuInfo.mModelName              = "11th Gen Intel(R) Core(TM) i7-1185G7 @ 3.00GHz";
    cpuInfo.mNumCores               = 4;
    cpuInfo.mNumThreads             = 4;
    cpuInfo.mArchInfo.mArchitecture = "GenuineIntel";
    cpuInfo.mArchInfo.mVariant.SetValue("6");

    return cpuInfo;
}

PartitionInfo CreatePartitionInfo(const char* name, const std::initializer_list<const char*> types)
{
    PartitionInfo partitionInfo;

    partitionInfo.mName = name;
    FillArray(types, partitionInfo.mTypes);
    partitionInfo.mTotalSize = 16169908;
    partitionInfo.mPath      = "/sys/kernel/tracing";

    return partitionInfo;
}

NodeAttribute CreateAttribute(const char* name, const char* value)
{
    NodeAttribute attribute;

    attribute.mName  = name;
    attribute.mValue = value;

    return attribute;
}

NodeInfo DefaultNodeInfo(NodeState state = NodeStateEnum::eProvisioned, bool isConnected = true)
{
    NodeInfo nodeInfo;

    nodeInfo.mNodeID      = "node0";
    nodeInfo.mNodeType    = "main";
    nodeInfo.mTitle       = "title node0";
    nodeInfo.mState       = state;
    nodeInfo.mIsConnected = isConnected;

    nodeInfo.mOSInfo.mOS = "linux";
    FillArray({CreateCPUInfo(), CreateCPUInfo(), CreateCPUInfo()}, nodeInfo.mCPUs);
    FillArray({CreatePartitionInfo("trace", {"tracefs"}), CreatePartitionInfo("tmp", {})}, nodeInfo.mPartitions);
    FillArray({CreateAttribute("attr1", "val1"), CreateAttribute("attr2", "val2")}, nodeInfo.mAttrs);
    nodeInfo.mMaxDMIPS = 429138;
    nodeInfo.mTotalRAM = 32 * 1024;

    return nodeInfo;
}

iamanager::v7::CPUInfo CreateCPUInfoProto()
{
    iamanager::v7::CPUInfo cpuInfo;

    cpuInfo.set_model_name("11th Gen Intel(R) Core(TM) i7-1185G7 @ 3.00GHz");
    cpuInfo.set_num_cores(4);
    cpuInfo.set_num_threads(4);
    cpuInfo.mutable_arch_info()->set_architecture("GenuineIntel");
    cpuInfo.mutable_arch_info()->set_variant("6");

    return cpuInfo;
}

iamanager::v7::PartitionInfo CreatePartitionInfoProto(const char* name, const std::initializer_list<const char*> types)
{
    iamanager::v7::PartitionInfo partitionInfo;

    partitionInfo.set_name(name);
    partitionInfo.set_path("/sys/kernel/tracing");
    FillArray(types, *partitionInfo.mutable_types());
    partitionInfo.set_total_size(16169908);

    return partitionInfo;
}

iamanager::v7::NodeAttribute CreateAttributeProto(const char* name, const char* value)
{
    iamanager::v7::NodeAttribute attribute;

    attribute.set_name(name);
    attribute.set_value(value);

    return attribute;
}

iamanager::v7::NodeInfo DefaultNodeInfoProto(const std::string& state = "provisioned")
{
    iamanager::v7::NodeInfo nodeInfo;

    nodeInfo.set_node_id("node0");
    nodeInfo.set_node_type("main");
    nodeInfo.set_title("title node0");
    nodeInfo.set_state(state);
    nodeInfo.mutable_os_info()->set_os("linux");
    FillArray({CreateCPUInfoProto(), CreateCPUInfoProto(), CreateCPUInfoProto()}, *nodeInfo.mutable_cpus());
    FillArray({CreatePartitionInfoProto("trace", {"tracefs"}), CreatePartitionInfoProto("tmp", {})},
        *nodeInfo.mutable_partitions());
    FillArray(
        {CreateAttributeProto("attr1", "val1"), CreateAttributeProto("attr2", "val2")}, *nodeInfo.mutable_attrs());
    nodeInfo.set_max_dmips(429138);
    nodeInfo.set_total_ram(32 * 1024);

    return nodeInfo;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class TestPublicNodeService : public iamanager::v7::IAMPublicNodesService::Service {
public:
    TestPublicNodeService(const std::string& url)
    {
        mStream                 = nullptr;
        const auto& credentials = grpc::InsecureServerCredentials();

        mServer = CreatePublicServer(url, credentials);
    }

    ~TestPublicNodeService()
    {
        if (mRegisterNodeContext) {
            mRegisterNodeContext->TryCancel();
        }
    }

    grpc::Status RegisterNode(grpc::ServerContext*                                                        context,
        grpc::ServerReaderWriter<iamanager::v7::IAMIncomingMessages, iamanager::v7::IAMOutgoingMessages>* stream)
    {
        LOG_INF() << "Test server message thread started";

        try {

            mStream              = stream;
            mRegisterNodeContext = context;

            iamanager::v7::IAMOutgoingMessages incomingMsg;

            while (stream->Read(&incomingMsg)) {
                if (incomingMsg.has_node_info()) {

                    OnNodeInfo(incomingMsg.node_info());
                    mNodeInfoCV.notify_all();
                } else if (incomingMsg.has_start_provisioning_response()) {
                    const auto errorInfo = incomingMsg.start_provisioning_response().error();

                    OnStartProvisioningResponse(errorInfo);
                    mResponseCV.notify_all();
                } else if (incomingMsg.has_finish_provisioning_response()) {
                    const auto errorInfo = incomingMsg.finish_provisioning_response().error();

                    OnFinishProvisioningResponse(errorInfo);
                    mResponseCV.notify_all();
                } else if (incomingMsg.has_deprovision_response()) {
                    const auto errorInfo = incomingMsg.deprovision_response().error();

                    OnDeprovisionResponse(errorInfo);
                    mResponseCV.notify_all();
                } else if (incomingMsg.has_pause_node_response()) {
                    const auto errorInfo = incomingMsg.pause_node_response().error();

                    OnPauseNodeResponse(errorInfo);
                    mResponseCV.notify_all();
                } else if (incomingMsg.has_resume_node_response()) {
                    const auto errorInfo = incomingMsg.resume_node_response().error();

                    OnResumeNodeResponse(errorInfo);
                    mResponseCV.notify_all();
                } else if (incomingMsg.has_create_key_response()) {
                    const auto& response = incomingMsg.create_key_response();

                    OnCreateKeyResponse(response.storage_id(), response.csr(), response.error());
                    mResponseCV.notify_all();
                } else if (incomingMsg.has_apply_cert_response()) {
                    const auto& response = incomingMsg.apply_cert_response();

                    OnApplyCertResponse(response.cert_info().storage_id(), response.cert_info().cert_url(),
                        response.cert_info().serial(), response.error());
                    mResponseCV.notify_all();
                } else if (incomingMsg.has_cert_key_storage_ids_response()) {
                    const auto& response = incomingMsg.cert_key_storage_ids_response();

                    OnCertKeyStorageIDsResponse(ConvertFromProtoArray(response.storage_ids()));
                    mResponseCV.notify_all();
                } else if (incomingMsg.has_update_root_certs_response()) {
                    const auto& response = incomingMsg.update_root_certs_response();

                    OnUpdateRootCertsResponse(response.node_id(), response.error());
                    mResponseCV.notify_all();
                } else if (incomingMsg.has_get_root_certs_fingerprints_response()) {
                    const auto& response = incomingMsg.get_root_certs_fingerprints_response();

                    OnRootCertsFingerprintsResponse(
                        response.node_id(), ConvertFromProtoArray(response.cert_fingerprints()), response.error());
                    mResponseCV.notify_all();
                }
            }
        } catch (const std::exception& e) {
            LOG_ERR() << "Register node failed: err=" << common::utils::ToAosError(e);
        }

        LOG_DBG() << "Test server message thread stoped";

        mRegisterNodeContext = nullptr;

        return grpc::Status::OK;
    }

    void StartProvisioningRequest(const std::string& id, const std::string& password)
    {
        iamanager::v7::IAMIncomingMessages request;

        request.mutable_start_provisioning_request()->set_node_id(id);
        request.mutable_start_provisioning_request()->set_password(password);

        mStream->Write(request);
    }

    void FinishProvisioningRequest(const std::string& id, const std::string& password)
    {
        iamanager::v7::IAMIncomingMessages request;

        request.mutable_finish_provisioning_request()->set_node_id(id);
        request.mutable_finish_provisioning_request()->set_password(password);

        mStream->Write(request);
    }

    void DeprovisionRequest(const std::string& id, const std::string& password)
    {
        iamanager::v7::IAMIncomingMessages request;

        request.mutable_deprovision_request()->set_node_id(id);
        request.mutable_deprovision_request()->set_password(password);

        mStream->Write(request);
    }

    void PauseNodeRequest(const std::string& id)
    {
        iamanager::v7::IAMIncomingMessages request;

        request.mutable_pause_node_request()->set_node_id(id);

        mStream->Write(request);
    }

    void ResumeNodeRequest(const std::string& id)
    {
        iamanager::v7::IAMIncomingMessages request;

        request.mutable_resume_node_request()->set_node_id(id);

        mStream->Write(request);
    }

    void CreateKeyRequest(
        const std::string& id, const std::string& subject, const std::string& type, const std::string& password)
    {
        iamanager::v7::IAMIncomingMessages request;

        request.mutable_create_key_request()->set_node_id(id);
        request.mutable_create_key_request()->set_subject(subject);
        request.mutable_create_key_request()->set_storage_id(type);
        request.mutable_create_key_request()->set_password(password);

        mStream->Write(request);
    }

    void ApplyCertRequest(const std::string& id, const std::string& type, const std::string& cert)
    {
        iamanager::v7::IAMIncomingMessages request;

        request.mutable_apply_cert_request()->set_node_id(id);
        request.mutable_apply_cert_request()->set_storage_id(type);
        request.mutable_apply_cert_request()->set_cert(cert);

        mStream->Write(request);
    }

    void GetCertKeyStorageIDsRequest(const std::string& id)
    {
        iamanager::v7::IAMIncomingMessages request;

        request.mutable_get_cert_key_storage_ids_request()->set_node_id(id);

        mStream->Write(request);
    }

    void UpdateRootCertsRequest(const std::string& id, const std::vector<std::string>& rootCerts)
    {
        iamanager::v7::IAMIncomingMessages request;

        request.mutable_update_root_certs_request()->set_node_id(id);

        for (const auto& rootCert : rootCerts) {
            request.mutable_update_root_certs_request()->add_root_certs(rootCert);
        }

        mStream->Write(request);
    }

    void GetRootCertsFingerprintsRequest(const std::string& id)
    {
        iamanager::v7::IAMIncomingMessages request;

        request.mutable_get_root_certs_fingerprints_request()->set_node_id(id);

        mStream->Write(request);
    }

    MOCK_METHOD(void, OnNodeInfo, (const iamanager::v7::NodeInfo& nodeInfo));
    MOCK_METHOD(void, OnRootCertsFingerprintsResponse,
        (const std::string& nodeID, const std::vector<std::string>& fingerprints,
            const ::common::v2::ErrorInfo& errorInfo));
    MOCK_METHOD(void, OnStartProvisioningResponse, (const ::common::v2::ErrorInfo& errorInfo));
    MOCK_METHOD(void, OnFinishProvisioningResponse, (const ::common::v2::ErrorInfo& errorInfo));
    MOCK_METHOD(void, OnDeprovisionResponse, (const ::common::v2::ErrorInfo& errorInfo));
    MOCK_METHOD(void, OnPauseNodeResponse, (const ::common::v2::ErrorInfo& errorInfo));
    MOCK_METHOD(void, OnResumeNodeResponse, (const ::common::v2::ErrorInfo& errorInfo));
    MOCK_METHOD(void, OnCreateKeyResponse,
        (const std::string& type, const std::string& csr, const ::common::v2::ErrorInfo& errorInfo));
    MOCK_METHOD(void, OnApplyCertResponse,
        (const std::string& type, const std::string& certURL, const std::string& serial,
            const ::common::v2::ErrorInfo& errorInfo));
    MOCK_METHOD(void, OnCertKeyStorageIDsResponse, (const std::vector<std::string>& types));
    MOCK_METHOD(void, OnUpdateRootCertsResponse, (const std::string& nodeID, const ::common::v2::ErrorInfo& errorInfo));

    void WaitNodeInfo(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        mNodeInfoCV.wait_for(lock, timeout);
    }

    void WaitResponse(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        mResponseCV.wait_for(lock, timeout);
    }

private:
    std::unique_ptr<grpc::Server> CreatePublicServer(
        const std::string& addr, const std::shared_ptr<grpc::ServerCredentials>& credentials)
    {
        grpc::ServerBuilder builder;

        common::utils::SetGRPCServerOptions(builder);

        builder.AddListeningPort(addr, credentials);
        builder.RegisterService(static_cast<iamanager::v7::IAMPublicNodesService::Service*>(this));

        return builder.BuildAndStart();
    }

    grpc::ServerReaderWriter<iamanager::v7::IAMIncomingMessages, iamanager::v7::IAMOutgoingMessages>* mStream;
    grpc::ServerContext* mRegisterNodeContext {};

    std::mutex              mLock;
    std::condition_variable mNodeInfoCV;
    std::condition_variable mResponseCV;

    std::unique_ptr<grpc::Server> mServer;
};

class IAMClientTest : public Test {
protected:
    void SetUp() override { tests::utils::InitLog(); }

    static config::IAMClientConfig GetConfig()
    {
        config::IAMClientConfig config;

        config.mMainIAMPublicServerURL    = "localhost:5555";
        config.mMainIAMProtectedServerURL = "localhost:5556";
        config.mCertStorage               = "iam";

        config.mStartProvisioningCmdArgs  = {"/bin/sh", "-c", "echo 'Hello World'"};
        config.mDiskEncryptionCmdArgs     = {"/bin/sh", "-c", "echo 'Hello World'"};
        config.mFinishProvisioningCmdArgs = {"/bin/sh", "-c", "echo 'Hello World'"};
        config.mDeprovisionCmdArgs        = {"/bin/sh", "-c", "echo 'Hello World'"};

        config.mNodeReconnectInterval = 2 * Time::cSeconds;

        return config;
    }

    std::unique_ptr<IAMClient> CreateClient(
        [[maybe_unused]] bool provisionMode, [[maybe_unused]] const config::IAMClientConfig& config = GetConfig())
    {
        EXPECT_CALL(mTLSCredentialsMock, GetTLSClientCredentials())
            .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
                grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));

        auto client = std::make_unique<IAMClient>();

        assert(client
                   ->Init(config, &mIdentProvider, mCertProvider, mProvisionManager, mTLSCredentialsMock,
                       mCurrentNodeHandler, provisionMode, mCertLoader)
                   .IsNone());

        return client;
    }

    std::unique_ptr<TestPublicNodeService> CreateServer(const std::string& url)
    {
        return std::make_unique<TestPublicNodeService>(url);
    }

    std::pair<std::unique_ptr<TestPublicNodeService>, std::unique_ptr<IAMClient>> InitTest(
        const NodeState& state, const config::IAMClientConfig& config = GetConfig())
    {
        auto server = CreateServer(config.mMainIAMPublicServerURL);

        NodeInfo                nodeInfo    = DefaultNodeInfo(state);
        iamanager::v7::NodeInfo expNodeInfo = DefaultNodeInfoProto(state.ToString().CStr());

        EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
            .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));
        EXPECT_CALL(*server, OnNodeInfo(expNodeInfo));

        auto client = CreateClient(true, config);
        EXPECT_TRUE(client->Start().IsNone());

        server->WaitNodeInfo();

        return std::make_pair(std::move(server), std::move(client));
    }

    static config::IAMClientConfig GetNewTestConfig()
    {
        auto config = GetConfig();

        config.mMainIAMPublicServerURL    = "localhost:8390";
        config.mMainIAMProtectedServerURL = "localhost:8391";

        return config;
    }

    // Starts the server and the client in provisioning mode and waits until the node info is received.
    std::pair<std::unique_ptr<TestPublicNodeService>, std::unique_ptr<IAMClient>> InitConnected(const NodeState& state)
    {
        const auto config = GetNewTestConfig();
        auto       server = CreateServer(config.mMainIAMPublicServerURL);

        std::promise<void> nodeInfoReceived;

        EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
            .WillOnce(DoAll(SetArgReferee<0>(DefaultNodeInfo(state)), Return(ErrorEnum::eNone)));
        EXPECT_CALL(*server, OnNodeInfo(DefaultNodeInfoProto(state.ToString().CStr())))
            .WillOnce(InvokeWithoutArgs([&nodeInfoReceived]() { nodeInfoReceived.set_value(); }));

        auto client = CreateClient(true, config);
        EXPECT_TRUE(client->Start().IsNone());

        EXPECT_EQ(nodeInfoReceived.get_future().wait_for(cWaitTimeout), std::future_status::ready);

        return std::make_pair(std::move(server), std::move(client));
    }

    static void WaitSignal(std::promise<void>& signal)
    {
        EXPECT_EQ(signal.get_future().wait_for(cWaitTimeout), std::future_status::ready);
    }

    static constexpr auto cWaitTimeout = std::chrono::seconds(5);

    HeapAllocator mAllocator;

    const String                  cStorageID   = "iam";
    const String                  cPassword    = "admin";
    const ::common::v2::ErrorInfo cErrorInfoOK = ::common::v2::ErrorInfo();

    aos::iamclient::IdentProviderMock           mIdentProvider;
    iam::provisionmanager::ProvisionManagerMock mProvisionManager;
    aos::iamclient::CertProviderMock            mCertProvider;
    TLSCredentialsMock                          mTLSCredentialsMock;
    iam::currentnode::CurrentNodeHandlerMock    mCurrentNodeHandler;
    NiceMock<crypto::CertLoaderMock>            mCertLoader;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(IAMClientTest, InitFailed)
{
    auto server = CreateServer(GetConfig().mMainIAMPublicServerURL);

    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo).WillOnce(Return(ErrorEnum::eFailed));
    // There is no nodeInfo notification if provider failed to return it
    EXPECT_CALL(*server, OnNodeInfo(_)).Times(0);

    auto client = CreateClient(true);
    EXPECT_TRUE(client->Start().IsNone());

    server->WaitNodeInfo(std::chrono::seconds(1));

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, ConnectionFailed)
{
    // No server is started. OnConnected fires only after a successful channel handshake,
    // so node info is never queried while the connection cannot be established.
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo).Times(0);

    auto client = CreateClient(true);
    EXPECT_TRUE(client->Start().IsNone());

    sleep(1);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, Reconnect)
{
    // Init
    auto [server1, client]              = InitTest(NodeStateEnum::eUnprovisioned);
    NodeInfo                nodeInfo    = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);
    iamanager::v7::NodeInfo expNodeInfo = DefaultNodeInfoProto("unprovisioned");

    // close server
    server1.reset();

    // open server & wait for notification
    auto server2 = CreateServer(GetConfig().mMainIAMPublicServerURL);

    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));
    EXPECT_CALL(*server2, OnNodeInfo(expNodeInfo));

    server2->WaitNodeInfo();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, StartProvisioning)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eUnprovisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);

    // StartProvisioning
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));
    EXPECT_CALL(mProvisionManager, StartProvisioning(cPassword)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*server, OnStartProvisioningResponse(cErrorInfoOK));

    server->StartProvisioningRequest(nodeInfo.mNodeID.CStr(), cPassword.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, StartProvisioningExecFailed)
{
    // Init
    auto config                      = GetConfig();
    config.mStartProvisioningCmdArgs = {"/bin/sh", "-c", "echo 'Hello World' && false"};

    auto [server, client] = InitTest(NodeStateEnum::eUnprovisioned, config);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);

    // StartProvisioning
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));
    EXPECT_CALL(mProvisionManager, StartProvisioning(cPassword)).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(*server, OnStartProvisioningResponse(Not(cErrorInfoOK)));

    server->StartProvisioningRequest(nodeInfo.mNodeID.CStr(), cPassword.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, StartProvisioningWrongNodeState)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eProvisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eProvisioned);

    // StartProvisioning
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));

    EXPECT_CALL(*server, OnStartProvisioningResponse(Not(cErrorInfoOK)));

    server->StartProvisioningRequest(nodeInfo.mNodeID.CStr(), cPassword.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, FinishProvisioning)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eUnprovisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);

    // FinishProvisioning
    NodeInfo                provNodeInfo    = DefaultNodeInfo(NodeStateEnum::eProvisioned);
    iamanager::v7::NodeInfo expProvNodeInfo = DefaultNodeInfoProto("provisioned");

    EXPECT_CALL(mCurrentNodeHandler, SetState(NodeState(NodeStateEnum::eProvisioned)));
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));

    EXPECT_CALL(mProvisionManager, FinishProvisioning(cPassword)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*server, OnFinishProvisioningResponse(cErrorInfoOK));

    server->FinishProvisioningRequest(nodeInfo.mNodeID.CStr(), cPassword.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, FinishProvisioningWrongNodeState)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eProvisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eProvisioned);

    // FinishProvisioning
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));
    EXPECT_CALL(*server, OnFinishProvisioningResponse(Not(cErrorInfoOK)));

    server->FinishProvisioningRequest(nodeInfo.mNodeID.CStr(), cPassword.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, Deprovision)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eProvisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eProvisioned);

    // Deprovision
    NodeInfo                deprovNodeInfo    = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);
    iamanager::v7::NodeInfo expDeprovNodeInfo = DefaultNodeInfoProto("unprovisioned");

    EXPECT_CALL(mCurrentNodeHandler, SetState(NodeState(NodeStateEnum::eUnprovisioned)));
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));

    EXPECT_CALL(mProvisionManager, Deprovision(cPassword)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*server, OnDeprovisionResponse(::common::v2::ErrorInfo()));

    server->DeprovisionRequest(nodeInfo.mNodeID.CStr(), cPassword.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, DeprovisionWrongNodeState)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eUnprovisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);

    // Deprovision
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));

    EXPECT_CALL(*server, OnDeprovisionResponse(Not(cErrorInfoOK)));

    server->DeprovisionRequest(nodeInfo.mNodeID.CStr(), cPassword.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, PauseNode)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eProvisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eProvisioned);

    // Pause
    NodeInfo                pausedNodeInfo    = DefaultNodeInfo(NodeStateEnum::ePaused);
    iamanager::v7::NodeInfo expPausedNodeInfo = DefaultNodeInfoProto("paused");

    EXPECT_CALL(mCurrentNodeHandler, SetState(NodeState(NodeStateEnum::ePaused)));
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)))
        .WillOnce(DoAll(SetArgReferee<0>(pausedNodeInfo), Return(ErrorEnum::eNone)));

    EXPECT_CALL(*server, OnNodeInfo(expPausedNodeInfo));
    EXPECT_CALL(*server, OnPauseNodeResponse(::common::v2::ErrorInfo()));

    server->PauseNodeRequest(nodeInfo.mNodeID.CStr());
    server->WaitResponse();
    server->WaitNodeInfo();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, PauseWrongNodeState)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eUnprovisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);

    // Pause
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));

    EXPECT_CALL(*server, OnPauseNodeResponse(Not(cErrorInfoOK)));

    server->PauseNodeRequest(nodeInfo.mNodeID.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, ResumeNode)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::ePaused);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::ePaused);

    // Resume
    NodeInfo                resumedNodeInfo    = DefaultNodeInfo(NodeStateEnum::eProvisioned);
    iamanager::v7::NodeInfo expResumedNodeInfo = DefaultNodeInfoProto("provisioned");

    EXPECT_CALL(mCurrentNodeHandler, SetState(NodeState(NodeStateEnum::eProvisioned)));
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)))
        .WillOnce(DoAll(SetArgReferee<0>(resumedNodeInfo), Return(ErrorEnum::eNone)));

    EXPECT_CALL(*server, OnNodeInfo(expResumedNodeInfo));
    EXPECT_CALL(*server, OnResumeNodeResponse(::common::v2::ErrorInfo()));

    server->ResumeNodeRequest(nodeInfo.mNodeID.CStr());
    server->WaitResponse();
    server->WaitNodeInfo();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, ResumeWrongNodeState)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eUnprovisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);

    // Resume
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(nodeInfo), Return(ErrorEnum::eNone)));

    EXPECT_CALL(*server, OnResumeNodeResponse(Not(cErrorInfoOK)));

    server->ResumeNodeRequest(nodeInfo.mNodeID.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, CreateKey)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eUnprovisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);

    EXPECT_CALL(mProvisionManager, CreateKey(cStorageID, String(nodeInfo.mNodeID), cPassword, _))
        .WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*server, OnCreateKeyResponse(std::string(cStorageID.CStr()), _, ::common::v2::ErrorInfo()));

    server->CreateKeyRequest(nodeInfo.mNodeID.CStr(), "", cStorageID.CStr(), cPassword.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, ApplyCert)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eUnprovisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);

    // ApplyCert
    CertInfo certInfo;

    EXPECT_CALL(mProvisionManager, ApplyCert(cStorageID, _, _))
        .WillOnce(DoAll(SetArgReferee<2>(certInfo), Return(ErrorEnum::eNone)));
    EXPECT_CALL(*server,
        OnApplyCertResponse(
            std::string(cStorageID.CStr()), std::string(certInfo.mCertURL.CStr()), _, ::common::v2::ErrorInfo()));

    server->ApplyCertRequest(nodeInfo.mNodeID.CStr(), cStorageID.CStr(), {});
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, GetCertKeyStorageIDs)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eUnprovisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);

    // GetCertKeyStorageIDs
    provisionmanager::StorageIDs types;
    FillArray({"iam", "online", "offline"}, types);

    EXPECT_CALL(mProvisionManager, GetCertKeyStorageIDs())
        .WillOnce(Return(RetWithError<provisionmanager::StorageIDs>(types)));
    EXPECT_CALL(*server, OnCertKeyStorageIDsResponse(ElementsAre("iam", "online", "offline")));

    server->GetCertKeyStorageIDsRequest(nodeInfo.mNodeID.CStr());
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, UpdateRootCerts)
{
    // Init
    auto [server, client] = InitTest(NodeStateEnum::eUnprovisioned);
    NodeInfo nodeInfo     = DefaultNodeInfo(NodeStateEnum::eUnprovisioned);

    // UpdateRootCerts
    EXPECT_CALL(mProvisionManager, UpdateRootCerts(_, _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*server, OnUpdateRootCertsResponse(std::string(nodeInfo.mNodeID.CStr()), ::common::v2::ErrorInfo()));

    server->UpdateRootCertsRequest(nodeInfo.mNodeID.CStr(), {"root_cert1", "root_cert2"});
    server->WaitResponse();

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, GetRootCertsFingerprints)
{
    auto [server, client] = InitConnected(NodeStateEnum::eProvisioned);

    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(Invoke([](Array<CertInfo>& certs) {
        CertInfo info;

        info.mCertURL = "file:///root.pem";

        return certs.PushBack(info);
    }));
    EXPECT_CALL(mCertLoader, LoadCertsChainByURL(String("file:///root.pem"))).WillOnce(Invoke([this](const String&) {
        auto                      chain = MakeShared<crypto::x509::CertificateChain>(&mAllocator);
        crypto::x509::Certificate cert;
        const uint8_t             raw[] = {1, 2, 3};

        EXPECT_TRUE(cert.mRaw.Assign(Array<uint8_t>(raw, sizeof(raw))).IsNone());
        EXPECT_TRUE(chain->PushBack(cert).IsNone());

        return RetWithError<SharedPtr<crypto::x509::CertificateChain>> {chain, ErrorEnum::eNone};
    }));

    std::promise<void> responseReceived;

    EXPECT_CALL(*server,
        OnRootCertsFingerprintsResponse(
            "node0", ElementsAre("039058c6f2c0cb492c533b0a4d14ef77cc0f78abccced5287d84a1a2011cfb81"), cErrorInfoOK))
        .WillOnce(InvokeWithoutArgs([&responseReceived]() { responseReceived.set_value(); }));

    server->GetRootCertsFingerprintsRequest("node0");
    WaitSignal(responseReceived);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, GetRootCertsFingerprintsFails)
{
    auto [server, client] = InitConnected(NodeStateEnum::eProvisioned);

    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(Return(ErrorEnum::eFailed));

    std::promise<void> responseReceived;

    EXPECT_CALL(*server, OnRootCertsFingerprintsResponse("node0", IsEmpty(), Not(cErrorInfoOK)))
        .WillOnce(InvokeWithoutArgs([&responseReceived]() { responseReceived.set_value(); }));

    server->GetRootCertsFingerprintsRequest("node0");
    WaitSignal(responseReceived);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, FinishProvisioningFails)
{
    auto [server, client] = InitConnected(NodeStateEnum::eUnprovisioned);

    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(DefaultNodeInfo(NodeStateEnum::eUnprovisioned)), Return(ErrorEnum::eNone)));
    EXPECT_CALL(mProvisionManager, FinishProvisioning(cPassword)).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(mCurrentNodeHandler, SetState(_)).Times(0);

    std::promise<void> responseReceived;

    EXPECT_CALL(*server, OnFinishProvisioningResponse(Not(cErrorInfoOK)))
        .WillOnce(InvokeWithoutArgs([&responseReceived]() { responseReceived.set_value(); }));

    server->FinishProvisioningRequest("node0", cPassword.CStr());
    WaitSignal(responseReceived);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, DeprovisionFails)
{
    auto [server, client] = InitConnected(NodeStateEnum::ePaused);

    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(DefaultNodeInfo(NodeStateEnum::ePaused)), Return(ErrorEnum::eNone)));
    EXPECT_CALL(mProvisionManager, Deprovision(cPassword)).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(mCurrentNodeHandler, SetState(_)).Times(0);

    std::promise<void> responseReceived;

    EXPECT_CALL(*server, OnDeprovisionResponse(Not(cErrorInfoOK))).WillOnce(InvokeWithoutArgs([&responseReceived]() {
        responseReceived.set_value();
    }));

    server->DeprovisionRequest("node0", cPassword.CStr());
    WaitSignal(responseReceived);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, PauseNodeSetStateFails)
{
    auto [server, client] = InitConnected(NodeStateEnum::eProvisioned);

    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(DefaultNodeInfo(NodeStateEnum::eProvisioned)), Return(ErrorEnum::eNone)));
    EXPECT_CALL(mCurrentNodeHandler, SetState(NodeState(NodeStateEnum::ePaused))).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(*server, OnNodeInfo(_)).Times(0);

    std::promise<void> responseReceived;

    EXPECT_CALL(*server, OnPauseNodeResponse(Not(cErrorInfoOK))).WillOnce(InvokeWithoutArgs([&responseReceived]() {
        responseReceived.set_value();
    }));

    server->PauseNodeRequest("node0");
    WaitSignal(responseReceived);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, ResumeNodeSetStateFails)
{
    auto [server, client] = InitConnected(NodeStateEnum::ePaused);

    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo)
        .WillOnce(DoAll(SetArgReferee<0>(DefaultNodeInfo(NodeStateEnum::ePaused)), Return(ErrorEnum::eNone)));
    EXPECT_CALL(mCurrentNodeHandler, SetState(NodeState(NodeStateEnum::eProvisioned)))
        .WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(*server, OnNodeInfo(_)).Times(0);

    std::promise<void> responseReceived;

    EXPECT_CALL(*server, OnResumeNodeResponse(Not(cErrorInfoOK))).WillOnce(InvokeWithoutArgs([&responseReceived]() {
        responseReceived.set_value();
    }));

    server->ResumeNodeRequest("node0");
    WaitSignal(responseReceived);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, CreateKeyWithSubjectFails)
{
    auto [server, client] = InitConnected(NodeStateEnum::eUnprovisioned);

    EXPECT_CALL(mProvisionManager, CreateKey(cStorageID, String("subject"), cPassword, _))
        .WillOnce(Return(ErrorEnum::eFailed));

    std::promise<void> responseReceived;

    EXPECT_CALL(*server, OnCreateKeyResponse(std::string(cStorageID.CStr()), "", Not(cErrorInfoOK)))
        .WillOnce(InvokeWithoutArgs([&responseReceived]() { responseReceived.set_value(); }));

    server->CreateKeyRequest("node0", "subject", cStorageID.CStr(), cPassword.CStr());
    WaitSignal(responseReceived);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, ApplyCertFails)
{
    auto [server, client] = InitConnected(NodeStateEnum::eUnprovisioned);

    EXPECT_CALL(mProvisionManager, ApplyCert(cStorageID, _, _)).WillOnce(Return(ErrorEnum::eFailed));

    std::promise<void> responseReceived;

    EXPECT_CALL(*server, OnApplyCertResponse(std::string(cStorageID.CStr()), "", "", Not(cErrorInfoOK)))
        .WillOnce(InvokeWithoutArgs([&responseReceived]() { responseReceived.set_value(); }));

    server->ApplyCertRequest("node0", cStorageID.CStr(), "cert");
    WaitSignal(responseReceived);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, GetCertKeyStorageIDsFails)
{
    auto [server, client] = InitConnected(NodeStateEnum::eUnprovisioned);

    EXPECT_CALL(mProvisionManager, GetCertKeyStorageIDs())
        .WillOnce(Return(RetWithError<provisionmanager::StorageIDs>({}, ErrorEnum::eFailed)));

    std::promise<void> responseReceived;

    EXPECT_CALL(*server, OnCertKeyStorageIDsResponse(IsEmpty())).WillOnce(InvokeWithoutArgs([&responseReceived]() {
        responseReceived.set_value();
    }));

    server->GetCertKeyStorageIDsRequest("node0");
    WaitSignal(responseReceived);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, UpdateRootCertsFails)
{
    auto [server, client] = InitConnected(NodeStateEnum::eUnprovisioned);

    EXPECT_CALL(mProvisionManager, UpdateRootCerts(_, _)).WillOnce(Return(ErrorEnum::eFailed));

    std::promise<void> responseReceived;

    EXPECT_CALL(*server, OnUpdateRootCertsResponse("node0", Not(cErrorInfoOK)))
        .WillOnce(InvokeWithoutArgs([&responseReceived]() { responseReceived.set_value(); }));

    server->UpdateRootCertsRequest("node0", {"root_cert"});
    WaitSignal(responseReceived);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, SetConnectedFailuresAreIgnored)
{
    EXPECT_CALL(mCurrentNodeHandler, SetConnected(true)).WillOnce(Return(ErrorEnum::eFailed));

    auto [server, client] = InitConnected(NodeStateEnum::eProvisioned);

    std::promise<void> disconnected;

    EXPECT_CALL(mCurrentNodeHandler, SetConnected(false))
        .WillOnce(DoAll(InvokeWithoutArgs([&disconnected]() { disconnected.set_value(); }), Return(ErrorEnum::eFailed)))
        .WillRepeatedly(Return(ErrorEnum::eFailed));

    server.reset();
    WaitSignal(disconnected);

    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, StartStopSubscribesCertChanges)
{
    EXPECT_CALL(mCertProvider, SubscribeCertKeyListener(String("iam"), _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mCertProvider, SubscribeRootCertsListener(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mCertProvider, UnsubscribeListener(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mTLSCredentialsMock, GetMTLSClientCredentials(_))
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));

    auto client = CreateClient(false, GetNewTestConfig());

    EXPECT_TRUE(client->Start().IsNone());
    EXPECT_TRUE(client->Stop().IsNone());
}

TEST_F(IAMClientTest, StartFailsOnSubscribeCertChanges)
{
    EXPECT_CALL(mCertProvider, SubscribeCertKeyListener(String("iam"), _)).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(mTLSCredentialsMock, GetMTLSClientCredentials(_))
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));

    auto client = CreateClient(false, GetNewTestConfig());

    EXPECT_TRUE(client->Start().Is(ErrorEnum::eFailed));
}

} // namespace aos::iam::iamclient
