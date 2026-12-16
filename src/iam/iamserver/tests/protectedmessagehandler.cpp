/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cstring>
#include <functional>
#include <future>
#include <mutex>

#include <gmock/gmock.h>

#include <core/common/crypto/cryptoprovider.hpp>
#include <core/common/crypto/itf/certloader.hpp>
#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/mocks/identprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/common/tools/heapallocator.hpp>
#include <core/iam/certhandler/certhandler.hpp>
#include <core/iam/certhandler/certmodules/pkcs11/pkcs11.hpp>
#include <core/iam/tests/mocks/certloadermock.hpp>
#include <core/iam/tests/mocks/currentnodemock.hpp>
#include <core/iam/tests/mocks/nodemanagermock.hpp>
#include <core/iam/tests/mocks/permhandlermock.hpp>
#include <core/iam/tests/mocks/provisionmanagermock.hpp>

#include <common/utils/grpchelper.hpp>
#include <iam/iamserver/protectedmessagehandler.hpp>

#include "stubs/storagestub.hpp"

using namespace testing;

namespace aos::iam::iamserver {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

constexpr auto cServerURL = "0.0.0.0:4456";

template <typename T>
std::unique_ptr<typename T::Stub> CreateClientStub()
{
    auto tlsChannelCreds = grpc::InsecureChannelCredentials();

    if (tlsChannelCreds == nullptr) {
        return nullptr;
    }

    auto channel = grpc::CreateCustomChannel(cServerURL, tlsChannelCreds, common::utils::CreateGRPCChannelArguments());
    if (channel == nullptr) {
        return nullptr;
    }

    return T::NewStub(channel);
}

/**
 * Waits for a log message containing the given text. Used to synchronize with code that has no other observable
 * side effect at the moment of interest.
 */
class LogWaiter {
public:
    explicit LogWaiter(const std::string& text)
    {
        std::lock_guard lock {sMutex};

        sText    = text;
        sPromise = std::promise<void>();
        sFuture  = sPromise.get_future();
        sWaiting = true;

        Log::SetCallback(&LogWaiter::Callback);
    }

    ~LogWaiter()
    {
        tests::utils::InitLog();

        std::lock_guard lock {sMutex};

        sWaiting = false;
    }

    bool Wait(std::chrono::seconds timeout) { return sFuture.wait_for(timeout) == std::future_status::ready; }

private:
    static void Callback(const String& moduleName, LogLevel level, const String& message)
    {
        std::lock_guard lock {sMutex};

        static const char* const sLevelStrings[] = {"DBG", "INF", "WRN", "ERR"};

        std::cout << sLevelStrings[static_cast<size_t>(level.GetValue())] << " | " << moduleName.CStr() << " | "
                  << message.CStr() << std::endl;

        if (sWaiting && std::strstr(message.CStr(), sText.c_str()) != nullptr) {
            sWaiting = false;
            sPromise.set_value();
        }
    }

    static inline std::mutex         sMutex;
    static inline std::string        sText;
    static inline std::promise<void> sPromise;
    static inline std::future<void>  sFuture;
    static inline bool               sWaiting = false;
};

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class ProtectedMessageHandlerTest : public Test {
protected:
    using NodeStream = grpc::ClientReaderWriter<iamproto::IAMOutgoingMessages, iamproto::IAMIncomingMessages>;

    static constexpr auto cRemoteNodeID = "node1";
    static constexpr auto cWaitTimeout  = std::chrono::seconds(5);

    void InitServer();

    // Registers remote node stream and waits until the node is linked to the stream handler.
    std::unique_ptr<NodeStream> RegisterRemoteNode(
        iamproto::IAMPublicNodesService::Stub& stub, grpc::ClientContext& context)
    {
        auto stream = stub.RegisterNode(&context);
        if (!stream) {
            return nullptr;
        }

        iamproto::IAMOutgoingMessages message;

        message.mutable_node_info()->set_node_id(cRemoteNodeID);
        message.mutable_node_info()->set_state(NodeState(NodeStateEnum::eProvisioned).ToString().CStr());

        // The second node info is processed after the first one is linked to the stream handler.
        std::promise<void> secondNodeInfoProcessed;

        EXPECT_CALL(mNodeManager, SetNodeInfo)
            .WillOnce(Return(ErrorEnum::eNone))
            .WillOnce(DoAll(InvokeWithoutArgs([&secondNodeInfoProcessed]() { secondNodeInfoProcessed.set_value(); }),
                Return(ErrorEnum::eNone)));
        EXPECT_CALL(mNodeManager, SetNodeConnected).WillRepeatedly(Return(ErrorEnum::eNone));

        EXPECT_TRUE(stream->Write(message));
        EXPECT_TRUE(stream->Write(message));

        if (secondNodeInfoProcessed.get_future().wait_for(cWaitTimeout) != std::future_status::ready) {
            return nullptr;
        }

        return stream;
    }

    // Reads one request from the remote node stream, checks it and sends the response.
    static std::future<void> RespondOnce(NodeStream&              stream,
        std::function<void(const iamproto::IAMIncomingMessages&)> checkRequest,
        const iamproto::IAMOutgoingMessages&                      response)
    {
        return std::async(std::launch::async, [&stream, checkRequest, response]() {
            iamproto::IAMIncomingMessages incoming;

            ASSERT_TRUE(stream.Read(&incoming));

            checkRequest(incoming);

            ASSERT_TRUE(stream.Write(response));
        });
    }

    NodeController                mNodeController;
    ProtectedMessageHandler       mServerHandler;
    std::unique_ptr<grpc::Server> mServer;

    // mocks
    iamclient::IdentProviderMock           mIdentProvider;
    permhandler::PermHandlerMock           mPermHandler;
    currentnode::CurrentNodeHandlerMock    mCurrentNodeHandler;
    nodemanager::NodeManagerMock           mNodeManager;
    provisionmanager::ProvisionManagerMock mProvisionManager;
    iamclient::CertProviderMock            mCertProvider;
    NiceMock<crypto::CertLoaderMock>       mCertLoader;
    HeapAllocator                          mAllocator;

private:
    void SetUp() override;
    void TearDown() override;
};

void ProtectedMessageHandlerTest::InitServer()
{
    grpc::ServerBuilder builder;

    common::utils::SetGRPCServerOptions(builder);

    builder.AddListeningPort(cServerURL, grpc::InsecureServerCredentials());
    mServerHandler.RegisterServices(builder);

    mServer = builder.BuildAndStart();
}

void ProtectedMessageHandlerTest::SetUp()
{
    tests::utils::InitLog();

    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo).WillRepeatedly(Invoke([&](NodeInfo& nodeInfo) {
        nodeInfo.mNodeID   = "node0";
        nodeInfo.mNodeType = "test-type";
        nodeInfo.mAttrs.PushBack({"MainNode", ""});

        LOG_DBG() << "CurrentNodeHandler::GetCurrentNodeInfo: " << nodeInfo.mNodeID.CStr() << ", "
                  << nodeInfo.mNodeType.CStr();
        return ErrorEnum::eNone;
    }));

    auto err = mServerHandler.Init(mNodeController, mIdentProvider, mPermHandler, mCurrentNodeHandler, mNodeManager,
        mCertProvider, mProvisionManager, mCertLoader);

    ASSERT_TRUE(err.IsNone()) << "Failed to initialize public message handler: " << err.Message();

    InitServer();
}

void ProtectedMessageHandlerTest::TearDown()
{
    if (mServer) {
        mServer->Shutdown();
        mServer->Wait();
    }

    mServerHandler.Close();
}

/***********************************************************************************************************************
 * IAMNodesService tests
 **********************************************************************************************************************/

TEST_F(ProtectedMessageHandlerTest, PauseNodeSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::PauseNodeRequest  request;
    iamproto::PauseNodeResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mNodeManager, SetNodeState).WillOnce(Invoke([](const String& nodeID, NodeState state) {
        EXPECT_EQ(nodeID, "node0");
        EXPECT_EQ(state.GetValue(), NodeStateEnum::ePaused);

        return ErrorEnum::eNone;
    }));

    auto status = clientStub->PauseNode(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "PauseNode failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    EXPECT_TRUE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, PauseNodeFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::PauseNodeRequest  request;
    iamproto::PauseNodeResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mNodeManager, SetNodeState).WillOnce(Invoke([](const String& nodeID, NodeState state) {
        EXPECT_EQ(nodeID, "node0");
        EXPECT_EQ(state.GetValue(), NodeStateEnum::ePaused);

        return ErrorEnum::eFailed;
    }));

    auto status = clientStub->PauseNode(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "PauseNode failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    EXPECT_FALSE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, ResumeNodeSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext          context;
    iamproto::ResumeNodeRequest  request;
    iamproto::ResumeNodeResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mNodeManager, SetNodeState).WillOnce(Invoke([](const String& nodeID, NodeState state) {
        EXPECT_EQ(nodeID, "node0");
        EXPECT_EQ(state.GetValue(), NodeStateEnum::eProvisioned);

        return ErrorEnum::eNone;
    }));

    auto status = clientStub->ResumeNode(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "ResumeNode failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    EXPECT_TRUE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, ResumeNodeFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext          context;
    iamproto::ResumeNodeRequest  request;
    iamproto::ResumeNodeResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mNodeManager, SetNodeState).WillOnce(Invoke([](const String& nodeID, NodeState state) {
        EXPECT_EQ(nodeID, "node0");
        EXPECT_EQ(state.GetValue(), NodeStateEnum::eProvisioned);

        return ErrorEnum::eFailed;
    }));

    auto status = clientStub->ResumeNode(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "ResumeNode failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    EXPECT_FALSE(response.error().message().empty());
}

/***********************************************************************************************************************
 * IAMProvisioningService tests
 **********************************************************************************************************************/

TEST_F(ProtectedMessageHandlerTest, GetCertKeyStorageIDsSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                   context;
    iamproto::GetCertKeyStorageIDsRequest request;
    iamproto::CertKeyStorageIDs           response;

    request.set_node_id("node0");

    iam::provisionmanager::StorageIDs storageIDs;
    storageIDs.PushBack("type1");
    storageIDs.PushBack("type2");

    EXPECT_CALL(mProvisionManager, GetCertKeyStorageIDs)
        .WillOnce(Return(RetWithError<iam::provisionmanager::StorageIDs>(storageIDs, ErrorEnum::eNone)));

    auto status = clientStub->GetCertKeyStorageIDs(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "GetCertKeyStorageIDs failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    ASSERT_EQ(response.storage_ids_size(), storageIDs.Size());
    for (size_t i = 0; i < storageIDs.Size(); i++) {
        EXPECT_EQ(String(response.storage_ids(i).c_str()), storageIDs[i]);
    }
}

TEST_F(ProtectedMessageHandlerTest, GetCertKeyStorageIDsFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                   context;
    iamproto::GetCertKeyStorageIDsRequest request;
    iamproto::CertKeyStorageIDs           response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, GetCertKeyStorageIDs)
        .WillOnce(Return(RetWithError<iam::provisionmanager::StorageIDs>({}, ErrorEnum::eFailed)));

    auto status = clientStub->GetCertKeyStorageIDs(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

TEST_F(ProtectedMessageHandlerTest, StartProvisioningSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                 context;
    iamproto::StartProvisioningRequest  request;
    iamproto::StartProvisioningResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, StartProvisioning).WillOnce(Return(ErrorEnum::eNone));

    auto status = clientStub->StartProvisioning(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "StartProvisioning failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    EXPECT_TRUE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, StartProvisioningFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                 context;
    iamproto::StartProvisioningRequest  request;
    iamproto::StartProvisioningResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, StartProvisioning).WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->StartProvisioning(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "StartProvisioning failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    EXPECT_FALSE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, FinishProvisioningSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                  context;
    iamproto::FinishProvisioningRequest  request;
    iamproto::FinishProvisioningResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, FinishProvisioning).WillOnce(Return(ErrorEnum::eNone));

    auto status = clientStub->FinishProvisioning(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "FinishProvisioning failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    EXPECT_TRUE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, FinishProvisioningFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                  context;
    iamproto::FinishProvisioningRequest  request;
    iamproto::FinishProvisioningResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, FinishProvisioning).WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->FinishProvisioning(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "FinishProvisioning failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    EXPECT_FALSE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, DeprovisionSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext           context;
    iamproto::DeprovisionRequest  request;
    iamproto::DeprovisionResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, Deprovision).WillOnce(Return(ErrorEnum::eNone));

    auto status = clientStub->Deprovision(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "Deprovision failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    EXPECT_TRUE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, DeprovisionFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext           context;
    iamproto::DeprovisionRequest  request;
    iamproto::DeprovisionResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, Deprovision).WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->Deprovision(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "Deprovision failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    EXPECT_FALSE(response.error().message().empty());
}

/***********************************************************************************************************************
 * IAMCertificateService tests
 **********************************************************************************************************************/

TEST_F(ProtectedMessageHandlerTest, UpdateRootCertsSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext               context;
    iamproto::UpdateRootCertsRequest  request;
    iamproto::UpdateRootCertsResponse response;

    request.set_node_id("node0");
    request.add_root_certs("root-cert1");
    request.add_root_certs("root-cert2");

    EXPECT_CALL(mProvisionManager, UpdateRootCerts).WillOnce(Return(ErrorEnum::eNone));

    auto status = clientStub->UpdateRootCerts(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "UpdateRootCerts failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.node_id(), "node0");
    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    EXPECT_TRUE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, UpdateRootCertsFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext               context;
    iamproto::UpdateRootCertsRequest  request;
    iamproto::UpdateRootCertsResponse response;

    request.set_node_id("node0");
    request.add_root_certs("root-cert1");

    EXPECT_CALL(mProvisionManager, UpdateRootCerts).WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->UpdateRootCerts(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "UpdateRootCerts failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.node_id(), "node0");
    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    EXPECT_FALSE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, CreateKeySucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::CreateKeyRequest  request;
    iamproto::CreateKeyResponse response;

    request.set_node_id("node0");

    // empty subject falls back to node ID
    EXPECT_CALL(mProvisionManager, CreateKey(_, String("node0"), _, _)).WillOnce(Return(ErrorEnum::eNone));

    auto status = clientStub->CreateKey(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "CreateKey failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    EXPECT_TRUE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, ApplyCertSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::ApplyCertRequest  request;
    iamproto::ApplyCertResponse response;

    request.set_node_id("node0");
    request.set_storage_id("cert-type");

    EXPECT_CALL(mProvisionManager, ApplyCert).WillOnce(Return(ErrorEnum::eNone));

    auto status = clientStub->ApplyCert(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "ApplyCert failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.node_id(), "node0");
    EXPECT_EQ(response.cert_info().storage_id(), "cert-type");

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    EXPECT_TRUE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, ApplyCertFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::ApplyCertRequest  request;
    iamproto::ApplyCertResponse response;

    request.set_node_id("node0");
    request.set_storage_id("cert-type");

    EXPECT_CALL(mProvisionManager, ApplyCert).WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->ApplyCert(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "ApplyCert failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.node_id(), "node0");
    EXPECT_EQ(response.cert_info().storage_id(), "cert-type");

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    EXPECT_FALSE(response.error().message().empty());
}

/***********************************************************************************************************************
 * IAMPermissionsService tests
 **********************************************************************************************************************/

TEST_F(ProtectedMessageHandlerTest, RegisterInstanceSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPermissionsService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                context;
    iamproto::RegisterInstanceRequest  request;
    iamproto::RegisterInstanceResponse response;

    request.mutable_instance()->set_item_id("item-id-1");
    request.mutable_instance()->set_subject_id("subject-id-1");
    request.mutable_permissions()->operator[]("permission-1").mutable_permissions()->insert({"key", "value"});

    EXPECT_CALL(mPermHandler, RegisterInstance).WillOnce(Return(RetWithError<StaticString<cSecretLen>>("test-secret")));

    const auto status = clientStub->RegisterInstance(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "RegisterInstance failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    ASSERT_EQ(response.secret(), "test-secret");
}

TEST_F(ProtectedMessageHandlerTest, RegisterInstanceFailsNoMemory)
{
    auto clientStub = CreateClientStub<iamproto::IAMPermissionsService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                context;
    iamproto::RegisterInstanceRequest  request;
    iamproto::RegisterInstanceResponse response;

    request.mutable_instance()->set_item_id("item-id-1");
    request.mutable_instance()->set_subject_id("subject-id-1");

    // fill permissions with more items than allowed
    for (size_t i = 0; i < cMaxNumUpdateItems + 1; i++) {
        (*request.mutable_permissions())[std::to_string(i)].mutable_permissions()->insert({"key", "value"});
    }

    EXPECT_CALL(mPermHandler, RegisterInstance).Times(0);

    const auto status = clientStub->RegisterInstance(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

TEST_F(ProtectedMessageHandlerTest, RegisterInstanceFailsOnPermHandler)
{
    auto clientStub = CreateClientStub<iamproto::IAMPermissionsService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                context;
    iamproto::RegisterInstanceRequest  request;
    iamproto::RegisterInstanceResponse response;

    EXPECT_CALL(mPermHandler, RegisterInstance)
        .WillOnce(Return(RetWithError<StaticString<cSecretLen>>("", ErrorEnum::eFailed)));

    auto status = clientStub->RegisterInstance(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

TEST_F(ProtectedMessageHandlerTest, UnregisterInstanceSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPermissionsService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                 context;
    iamproto::UnregisterInstanceRequest request;
    google::protobuf::Empty             response;

    EXPECT_CALL(mPermHandler, UnregisterInstance).WillOnce(Return(ErrorEnum::eNone));

    auto status = clientStub->UnregisterInstance(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "UnregisterInstanceFails failed: code = " << status.error_code()
                             << ", message = " << status.error_message();
}

TEST_F(ProtectedMessageHandlerTest, UnregisterInstanceFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMPermissionsService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                 context;
    iamproto::UnregisterInstanceRequest request;
    google::protobuf::Empty             response;

    EXPECT_CALL(mPermHandler, UnregisterInstance).WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->UnregisterInstance(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

/***********************************************************************************************************************
 * Local node error tests
 **********************************************************************************************************************/

TEST_F(ProtectedMessageHandlerTest, PauseNodeFailsOnCurrentNodeSetState)
{
    auto clientStub = CreateClientStub<iamproto::IAMNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::PauseNodeRequest  request;
    iamproto::PauseNodeResponse response;

    EXPECT_CALL(mCurrentNodeHandler, SetState(NodeState(NodeStateEnum::ePaused))).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(mNodeManager, SetNodeState).Times(0);

    auto status = clientStub->PauseNode(&context, request, &response);

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
}

TEST_F(ProtectedMessageHandlerTest, FinishProvisioningFailsOnSetNodeState)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                  context;
    iamproto::FinishProvisioningRequest  request;
    iamproto::FinishProvisioningResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, FinishProvisioning).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mNodeManager, SetNodeState(String("node0"), NodeState(NodeStateEnum::eProvisioned)))
        .WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->FinishProvisioning(&context, request, &response);

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
}

TEST_F(ProtectedMessageHandlerTest, DeprovisionFailsOnSetNodeState)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext           context;
    iamproto::DeprovisionRequest  request;
    iamproto::DeprovisionResponse response;

    EXPECT_CALL(mProvisionManager, Deprovision).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mNodeManager, SetNodeState(String("node0"), NodeState(NodeStateEnum::eUnprovisioned)))
        .WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->Deprovision(&context, request, &response);

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
}

TEST_F(ProtectedMessageHandlerTest, UpdateRootCertsFailsOnTooManyCerts)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext               context;
    iamproto::UpdateRootCertsRequest  request;
    iamproto::UpdateRootCertsResponse response;

    request.set_node_id("node0");

    for (size_t i = 0; i < certhandler::cCertsPerModule + 1; ++i) {
        request.add_root_certs("root-cert");
    }

    EXPECT_CALL(mProvisionManager, UpdateRootCerts).Times(0);

    auto status = clientStub->UpdateRootCerts(&context, request, &response);

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.node_id(), "node0");
    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNoMemory));
}

TEST_F(ProtectedMessageHandlerTest, CreateKeyWithSubjectSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::CreateKeyRequest  request;
    iamproto::CreateKeyResponse response;

    request.set_node_id("node0");
    request.set_storage_id("iam");
    request.set_subject("subject");
    request.set_password("password");

    EXPECT_CALL(mProvisionManager, CreateKey(String("iam"), String("subject"), String("password"), _))
        .WillOnce(DoAll(SetArgReferee<3>(String("csr")), Return(ErrorEnum::eNone)));

    auto status = clientStub->CreateKey(&context, request, &response);

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.node_id(), "node0");
    EXPECT_EQ(response.storage_id(), "iam");
    EXPECT_EQ(response.csr(), "csr");
}

TEST_F(ProtectedMessageHandlerTest, CreateKeyFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::CreateKeyRequest  request;
    iamproto::CreateKeyResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, CreateKey).WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->CreateKey(&context, request, &response);

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    EXPECT_TRUE(response.csr().empty());
}

TEST_F(ProtectedMessageHandlerTest, ApplyCertReturnsCertInfo)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::ApplyCertRequest  request;
    iamproto::ApplyCertResponse response;

    request.set_node_id("node0");
    request.set_storage_id("iam");
    request.set_cert("cert");

    CertInfo      certInfo;
    const uint8_t serial[] = {0x01, 0xab};

    certInfo.mCertURL = "cert-url";
    certInfo.mSerial  = Array<uint8_t>(serial, sizeof(serial));

    EXPECT_CALL(mProvisionManager, ApplyCert(String("iam"), String("cert"), _))
        .WillOnce(DoAll(SetArgReferee<2>(certInfo), Return(ErrorEnum::eNone)));

    auto status = clientStub->ApplyCert(&context, request, &response);

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.cert_info().cert_url(), "cert-url");
    EXPECT_EQ(response.cert_info().serial(), "01ab");
}

/***********************************************************************************************************************
 * GetRootCertsFingerprints tests
 **********************************************************************************************************************/

TEST_F(ProtectedMessageHandlerTest, GetRootCertsFingerprintsSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                       context;
    iamproto::GetRootCertsFingerprintsRequest request;
    iamproto::RootCertsFingerprints           response;

    request.set_node_id("node0");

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

    auto status = clientStub->GetRootCertsFingerprints(&context, request, &response);

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.node_id(), "node0");
    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    ASSERT_EQ(response.cert_fingerprints_size(), 1);
    EXPECT_EQ(response.cert_fingerprints(0), "039058c6f2c0cb492c533b0a4d14ef77cc0f78abccced5287d84a1a2011cfb81");
}

TEST_F(ProtectedMessageHandlerTest, GetRootCertsFingerprintsFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                       context;
    iamproto::GetRootCertsFingerprintsRequest request;
    iamproto::RootCertsFingerprints           response;

    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->GetRootCertsFingerprints(&context, request, &response);

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    EXPECT_EQ(response.cert_fingerprints_size(), 0);
}

/***********************************************************************************************************************
 * Remote node tests
 **********************************************************************************************************************/

TEST_F(ProtectedMessageHandlerTest, RequestsAreForwardedToRemoteNode)
{
    auto nodesStub = CreateClientStub<iamproto::IAMPublicNodesService>();
    ASSERT_NE(nodesStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext streamContext;

    auto stream = RegisterRemoteNode(*nodesStub, streamContext);
    ASSERT_NE(stream, nullptr) << "Failed to register remote node";

    auto nodesService        = CreateClientStub<iamproto::IAMNodesService>();
    auto provisioningService = CreateClientStub<iamproto::IAMProvisioningService>();
    auto certificateService  = CreateClientStub<iamproto::IAMCertificateService>();

    iamproto::IAMOutgoingMessages remoteResponse;

    // PauseNode
    {
        grpc::ClientContext         context;
        iamproto::PauseNodeRequest  request;
        iamproto::PauseNodeResponse response;

        request.set_node_id(cRemoteNodeID);
        remoteResponse.Clear();
        remoteResponse.mutable_pause_node_response();

        EXPECT_CALL(mCurrentNodeHandler, SetState).Times(0);
        EXPECT_CALL(mNodeManager, SetNodeState(String(cRemoteNodeID), NodeState(NodeStateEnum::ePaused)))
            .WillOnce(Return(ErrorEnum::eNone));

        auto remote = RespondOnce(
            *stream,
            [](const iamproto::IAMIncomingMessages& msg) {
                ASSERT_TRUE(msg.has_pause_node_request());
                EXPECT_EQ(msg.pause_node_request().node_id(), cRemoteNodeID);
            },
            remoteResponse);

        auto status = nodesService->PauseNode(&context, request, &response);

        remote.wait();

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    }

    // ResumeNode
    {
        grpc::ClientContext          context;
        iamproto::ResumeNodeRequest  request;
        iamproto::ResumeNodeResponse response;

        request.set_node_id(cRemoteNodeID);
        remoteResponse.Clear();
        remoteResponse.mutable_resume_node_response();

        EXPECT_CALL(mNodeManager, SetNodeState(String(cRemoteNodeID), NodeState(NodeStateEnum::eProvisioned)))
            .WillOnce(Return(ErrorEnum::eFailed));

        auto remote = RespondOnce(
            *stream, [](const iamproto::IAMIncomingMessages& msg) { ASSERT_TRUE(msg.has_resume_node_request()); },
            remoteResponse);

        auto status = nodesService->ResumeNode(&context, request, &response);

        remote.wait();

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    }

    // GetCertKeyStorageIDs
    {
        grpc::ClientContext                   context;
        iamproto::GetCertKeyStorageIDsRequest request;
        iamproto::CertKeyStorageIDs           response;

        request.set_node_id(cRemoteNodeID);
        remoteResponse.Clear();
        remoteResponse.mutable_cert_key_storage_ids_response()->add_storage_ids("remote-storage");

        EXPECT_CALL(mProvisionManager, GetCertKeyStorageIDs).Times(0);

        auto remote = RespondOnce(
            *stream,
            [](const iamproto::IAMIncomingMessages& msg) { ASSERT_TRUE(msg.has_get_cert_key_storage_ids_request()); },
            remoteResponse);

        auto status = provisioningService->GetCertKeyStorageIDs(&context, request, &response);

        remote.wait();

        ASSERT_TRUE(status.ok()) << status.error_message();
        ASSERT_EQ(response.storage_ids_size(), 1);
        EXPECT_EQ(response.storage_ids(0), "remote-storage");
    }

    // StartProvisioning
    {
        grpc::ClientContext                 context;
        iamproto::StartProvisioningRequest  request;
        iamproto::StartProvisioningResponse response;

        request.set_node_id(cRemoteNodeID);
        request.set_password("password");
        remoteResponse.Clear();
        remoteResponse.mutable_start_provisioning_response()->mutable_error()->set_aos_code(
            static_cast<int>(ErrorEnum::eFailed));

        EXPECT_CALL(mProvisionManager, StartProvisioning).Times(0);

        auto remote = RespondOnce(
            *stream,
            [](const iamproto::IAMIncomingMessages& msg) {
                ASSERT_TRUE(msg.has_start_provisioning_request());
                EXPECT_EQ(msg.start_provisioning_request().password(), "password");
            },
            remoteResponse);

        auto status = provisioningService->StartProvisioning(&context, request, &response);

        remote.wait();

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
    }

    // FinishProvisioning
    {
        grpc::ClientContext                  context;
        iamproto::FinishProvisioningRequest  request;
        iamproto::FinishProvisioningResponse response;

        request.set_node_id(cRemoteNodeID);
        remoteResponse.Clear();
        remoteResponse.mutable_finish_provisioning_response();

        EXPECT_CALL(mProvisionManager, FinishProvisioning).Times(0);
        EXPECT_CALL(mNodeManager, SetNodeState(String(cRemoteNodeID), NodeState(NodeStateEnum::eProvisioned)))
            .WillOnce(Return(ErrorEnum::eNone));

        auto remote = RespondOnce(
            *stream,
            [](const iamproto::IAMIncomingMessages& msg) { ASSERT_TRUE(msg.has_finish_provisioning_request()); },
            remoteResponse);

        auto status = provisioningService->FinishProvisioning(&context, request, &response);

        remote.wait();

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    }

    // Deprovision
    {
        grpc::ClientContext           context;
        iamproto::DeprovisionRequest  request;
        iamproto::DeprovisionResponse response;

        request.set_node_id(cRemoteNodeID);
        remoteResponse.Clear();
        remoteResponse.mutable_deprovision_response();

        EXPECT_CALL(mProvisionManager, Deprovision).Times(0);
        EXPECT_CALL(mNodeManager, SetNodeState(String(cRemoteNodeID), NodeState(NodeStateEnum::eUnprovisioned)))
            .WillOnce(Return(ErrorEnum::eNone));

        auto remote = RespondOnce(
            *stream, [](const iamproto::IAMIncomingMessages& msg) { ASSERT_TRUE(msg.has_deprovision_request()); },
            remoteResponse);

        auto status = provisioningService->Deprovision(&context, request, &response);

        remote.wait();

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    }

    // UpdateRootCerts
    {
        grpc::ClientContext               context;
        iamproto::UpdateRootCertsRequest  request;
        iamproto::UpdateRootCertsResponse response;

        request.set_node_id(cRemoteNodeID);
        request.add_root_certs("root-cert");
        remoteResponse.Clear();
        remoteResponse.mutable_update_root_certs_response()->set_node_id(cRemoteNodeID);

        EXPECT_CALL(mProvisionManager, UpdateRootCerts).Times(0);

        auto remote = RespondOnce(
            *stream,
            [](const iamproto::IAMIncomingMessages& msg) {
                ASSERT_TRUE(msg.has_update_root_certs_request());
                ASSERT_EQ(msg.update_root_certs_request().root_certs_size(), 1);
            },
            remoteResponse);

        auto status = certificateService->UpdateRootCerts(&context, request, &response);

        remote.wait();

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.node_id(), cRemoteNodeID);
    }

    // GetRootCertsFingerprints
    {
        grpc::ClientContext                       context;
        iamproto::GetRootCertsFingerprintsRequest request;
        iamproto::RootCertsFingerprints           response;

        request.set_node_id(cRemoteNodeID);
        remoteResponse.Clear();
        remoteResponse.mutable_get_root_certs_fingerprints_response()->set_node_id(cRemoteNodeID);
        remoteResponse.mutable_get_root_certs_fingerprints_response()->add_cert_fingerprints("remote-fingerprint");

        EXPECT_CALL(mCertProvider, GetRootCerts).Times(0);

        auto remote = RespondOnce(
            *stream,
            [](const iamproto::IAMIncomingMessages& msg) {
                ASSERT_TRUE(msg.has_get_root_certs_fingerprints_request());
            },
            remoteResponse);

        auto status = certificateService->GetRootCertsFingerprints(&context, request, &response);

        remote.wait();

        ASSERT_TRUE(status.ok()) << status.error_message();
        ASSERT_EQ(response.cert_fingerprints_size(), 1);
        EXPECT_EQ(response.cert_fingerprints(0), "remote-fingerprint");
    }

    // CreateKey: empty subject is replaced by node ID before forwarding
    {
        grpc::ClientContext         context;
        iamproto::CreateKeyRequest  request;
        iamproto::CreateKeyResponse response;

        request.set_node_id(cRemoteNodeID);
        request.set_storage_id("iam");
        remoteResponse.Clear();
        remoteResponse.mutable_create_key_response()->set_csr("remote-csr");

        EXPECT_CALL(mProvisionManager, CreateKey).Times(0);

        auto remote = RespondOnce(
            *stream,
            [](const iamproto::IAMIncomingMessages& msg) {
                ASSERT_TRUE(msg.has_create_key_request());
                EXPECT_EQ(msg.create_key_request().subject(), cRemoteNodeID);
                EXPECT_EQ(msg.create_key_request().storage_id(), "iam");
            },
            remoteResponse);

        auto status = certificateService->CreateKey(&context, request, &response);

        remote.wait();

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.csr(), "remote-csr");
    }

    // ApplyCert
    {
        grpc::ClientContext         context;
        iamproto::ApplyCertRequest  request;
        iamproto::ApplyCertResponse response;

        request.set_node_id(cRemoteNodeID);
        request.set_storage_id("iam");
        remoteResponse.Clear();
        remoteResponse.mutable_apply_cert_response()->mutable_cert_info()->set_cert_url("remote-cert-url");

        EXPECT_CALL(mProvisionManager, ApplyCert).Times(0);

        auto remote = RespondOnce(
            *stream, [](const iamproto::IAMIncomingMessages& msg) { ASSERT_TRUE(msg.has_apply_cert_request()); },
            remoteResponse);

        auto status = certificateService->ApplyCert(&context, request, &response);

        remote.wait();

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.cert_info().cert_url(), "remote-cert-url");
    }

    stream->WritesDone();
}

TEST_F(ProtectedMessageHandlerTest, RequestsToUnknownNodeFailOnClose)
{
    constexpr auto cUnknownNodeID = "unknown-node";

    auto nodesService        = CreateClientStub<iamproto::IAMNodesService>();
    auto provisioningService = CreateClientStub<iamproto::IAMProvisioningService>();
    auto certificateService  = CreateClientStub<iamproto::IAMCertificateService>();

    EXPECT_CALL(mNodeManager, SetNodeState).Times(0);

    const std::vector<std::pair<std::string, std::function<grpc::Status(grpc::ClientContext&)>>> requests = {
        {"PauseNode",
            [&](grpc::ClientContext& context) {
                iamproto::PauseNodeRequest  request;
                iamproto::PauseNodeResponse response;

                request.set_node_id(cUnknownNodeID);

                return nodesService->PauseNode(&context, request, &response);
            }},
        {"ResumeNode",
            [&](grpc::ClientContext& context) {
                iamproto::ResumeNodeRequest  request;
                iamproto::ResumeNodeResponse response;

                request.set_node_id(cUnknownNodeID);

                return nodesService->ResumeNode(&context, request, &response);
            }},
        {"GetCertKeyStorageIDs",
            [&](grpc::ClientContext& context) {
                iamproto::GetCertKeyStorageIDsRequest request;
                iamproto::CertKeyStorageIDs           response;

                request.set_node_id(cUnknownNodeID);

                return provisioningService->GetCertKeyStorageIDs(&context, request, &response);
            }},
        {"StartProvisioning",
            [&](grpc::ClientContext& context) {
                iamproto::StartProvisioningRequest  request;
                iamproto::StartProvisioningResponse response;

                request.set_node_id(cUnknownNodeID);

                return provisioningService->StartProvisioning(&context, request, &response);
            }},
        {"FinishProvisioning",
            [&](grpc::ClientContext& context) {
                iamproto::FinishProvisioningRequest  request;
                iamproto::FinishProvisioningResponse response;

                request.set_node_id(cUnknownNodeID);

                return provisioningService->FinishProvisioning(&context, request, &response);
            }},
        {"Deprovision",
            [&](grpc::ClientContext& context) {
                iamproto::DeprovisionRequest  request;
                iamproto::DeprovisionResponse response;

                request.set_node_id(cUnknownNodeID);

                return provisioningService->Deprovision(&context, request, &response);
            }},
        {"UpdateRootCerts",
            [&](grpc::ClientContext& context) {
                iamproto::UpdateRootCertsRequest  request;
                iamproto::UpdateRootCertsResponse response;

                request.set_node_id(cUnknownNodeID);

                return certificateService->UpdateRootCerts(&context, request, &response);
            }},
        {"GetRootCertsFingerprints",
            [&](grpc::ClientContext& context) {
                iamproto::GetRootCertsFingerprintsRequest request;
                iamproto::RootCertsFingerprints           response;

                request.set_node_id(cUnknownNodeID);

                return certificateService->GetRootCertsFingerprints(&context, request, &response);
            }},
        {"CreateKey",
            [&](grpc::ClientContext& context) {
                iamproto::CreateKeyRequest  request;
                iamproto::CreateKeyResponse response;

                request.set_node_id(cUnknownNodeID);

                return certificateService->CreateKey(&context, request, &response);
            }},
        {"ApplyCert",
            [&](grpc::ClientContext& context) {
                iamproto::ApplyCertRequest  request;
                iamproto::ApplyCertResponse response;

                request.set_node_id(cUnknownNodeID);

                return certificateService->ApplyCert(&context, request, &response);
            }},
    };

    for (const auto& [name, sendRequest] : requests) {
        SCOPED_TRACE(name);

        grpc::ClientContext context;

        {
            // The handler retries the request while the stream is not found, closing the handler stops retries.
            LogWaiter waiter(std::string("Stream handler not found: nodeID=") + cUnknownNodeID);

            auto result = std::async(std::launch::async, [&]() { return sendRequest(context); });

            ASSERT_TRUE(waiter.Wait(cWaitTimeout));

            mServerHandler.Close();

            auto status = result.get();

            EXPECT_FALSE(status.ok());
        }

        mServerHandler.Start();
    }
}

TEST_F(ProtectedMessageHandlerTest, RequestFailsIfHandlerIsClosed)
{
    auto nodesService = CreateClientStub<iamproto::IAMNodesService>();
    ASSERT_NE(nodesService, nullptr) << "Failed to create client stub";

    mServerHandler.Close();

    grpc::ClientContext         context;
    iamproto::PauseNodeRequest  request;
    iamproto::PauseNodeResponse response;

    request.set_node_id("unknown-node");

    EXPECT_CALL(mNodeManager, SetNodeState).Times(0);

    auto status = nodesService->PauseNode(&context, request, &response);

    EXPECT_FALSE(status.ok());
    EXPECT_NE(status.error_code(), grpc::StatusCode::NOT_FOUND) << status.error_message();
}

} // namespace aos::iam::iamserver
