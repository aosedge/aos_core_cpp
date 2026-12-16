/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <future>
#include <thread>

#include <gmock/gmock.h>
#include <grpcpp/security/credentials.h>
#include <grpcpp/server_builder.h>
#include <openssl/engine.h>

#include <core/common/tests/utils/log.hpp>
#include <core/iam/tests/mocks/nodemanagermock.hpp>

#include <iamanager/v7/iamanager.grpc.pb.h>

#include <common/utils/grpchelper.hpp>

#include <iam/iamserver/nodecontroller.hpp>

using namespace testing;

namespace aos::iam::iamserver {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

constexpr auto cServerURL        = "0.0.0.0:50051";
const auto     cProvisionedState = NodeState(NodeStateEnum::eProvisioned);

class TestServer : public iamproto::IAMPublicNodesService::Service {
public:
    MOCK_METHOD(grpc::Status, GetAllNodeIDs, (grpc::ServerContext*, const google::protobuf::Empty*, iamproto::NodesID*),
        (override));

    MOCK_METHOD(grpc::Status, GetNodeInfo,
        (grpc::ServerContext*, const iamproto::GetNodeInfoRequest*, iamproto::NodeInfo*), (override));

    MOCK_METHOD(grpc::Status, SubscribeNodeChanged,
        (grpc::ServerContext*, const google::protobuf::Empty*, grpc::ServerWriter<iamproto::NodeInfo>*), (override));

    grpc::Status RegisterNode(grpc::ServerContext*                                              context,
        grpc::ServerReaderWriter<iamproto::IAMIncomingMessages, iamproto::IAMOutgoingMessages>* stream) override
    {

        return mNodeController.HandleRegisterNodeStream(stream, context, &mNodeManager, false);
    }

    void Start()
    {
        grpc::ServerBuilder serverBuilder;

        common::utils::SetGRPCServerOptions(serverBuilder);

        serverBuilder.AddListeningPort(cServerURL, grpc::InsecureServerCredentials());
        serverBuilder.RegisterService(this);

        mServer = serverBuilder.BuildAndStart();

        if (!mServer) {
            LOG_ERR() << "Failed to start public TestServer: URL = " << cServerURL;

            return;
        }
    }

    void Stop()
    {
        mNodeController.Close();

        if (mServer) {
            mServer->Shutdown();
            mServer->Wait();
        }
    }

    NodeController* GetNodeController() { return &mNodeController; }

    iam::nodemanager::NodeManagerMock& GetNodeManager() { return mNodeManager; }

private:
    std::unique_ptr<grpc::Server>     mServer;
    NodeController                    mNodeController;
    iam::nodemanager::NodeManagerMock mNodeManager;
};

std::unique_ptr<iamproto::IAMPublicNodesService::Stub> CreateClientStub(const std::string& url)
{
    auto channel = grpc::CreateCustomChannel(
        url, grpc::InsecureChannelCredentials(), common::utils::CreateGRPCChannelArguments());
    if (channel == nullptr) {
        return nullptr;
    }

    return iamproto::IAMPublicNodesService::NewStub(channel);
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class NodeControllerTest : public Test {
protected:
    using ClientStream = grpc::ClientReaderWriter<iamproto::IAMOutgoingMessages, iamproto::IAMIncomingMessages>;

    static constexpr auto cWaitTimeout     = std::chrono::seconds(5);
    static constexpr auto cResponseTimeout = std::chrono::seconds(5);

    NodeController* GetNodeController() { return mServer.GetNodeController(); }
    auto            CreateRegisterNodeClientStream() { return mClientStub->RegisterNode(&mContext); }

    static iamproto::IAMOutgoingMessages CreateNodeInfoMessage(const std::string& nodeID, const std::string& state)
    {
        iamproto::IAMOutgoingMessages message;

        message.mutable_node_info()->set_node_id(nodeID);
        message.mutable_node_info()->set_state(state);

        return message;
    }

    // Sends node info twice and waits until the second one is processed: at this moment the first node info is
    // already linked to the stream handler.
    void RegisterNodeAndWait(ClientStream& stream, const std::string& nodeID)
    {
        std::promise<void> secondNodeInfoProcessed;

        EXPECT_CALL(mServer.GetNodeManager(), SetNodeInfo)
            .WillOnce(Return(ErrorEnum::eNone))
            .WillOnce(DoAll(InvokeWithoutArgs([&secondNodeInfoProcessed]() { secondNodeInfoProcessed.set_value(); }),
                Return(ErrorEnum::eNone)));

        const auto message = CreateNodeInfoMessage(nodeID, cProvisionedState.ToString().CStr());

        ASSERT_TRUE(stream.Write(message));
        ASSERT_TRUE(stream.Write(message));

        ASSERT_EQ(secondNodeInfoProcessed.get_future().wait_for(cWaitTimeout), std::future_status::ready);

        Mock::VerifyAndClearExpectations(&mServer.GetNodeManager());
    }

    // Waits until the stream handler finishes with the given node info and returns the RPC status.
    grpc::Status FinishWithNodeInfo(ClientStream& stream, const iamproto::IAMOutgoingMessages& message)
    {
        EXPECT_TRUE(stream.Write(message));

        stream.WritesDone();

        iamproto::IAMIncomingMessages incoming;

        while (stream.Read(&incoming)) { }

        return stream.Finish();
    }

private:
    void SetUp() override
    {
        tests::utils::InitLog();

        mServer.Start();

        mClientStub = CreateClientStub(cServerURL);
        ASSERT_NE(mClientStub, nullptr);
    }

    void TearDown() override
    {
        mClientStub.reset();

        mServer.Stop();
    }

protected:
    TestServer                                             mServer;
    std::unique_ptr<iamproto::IAMPublicNodesService::Stub> mClientStub;
    grpc::ClientContext                                    mContext;
    iamproto::IAMOutgoingMessages                          mOutgoingMessage;
    iamproto::IAMIncomingMessages                          mIncomingMessage;
};

TEST_F(NodeControllerTest, RegisterNode)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    stream->Write(mOutgoingMessage);

    stream->WritesDone();
}

TEST_F(NodeControllerTest, RegisterNode2ClientsWithSameID)
{
    std::vector<std::unique_ptr<iamproto::IAMPublicNodesService::Stub>> stubs;
    std::vector<std::unique_ptr<grpc::ClientReaderWriter<iamproto::IAMOutgoingMessages, iamproto::IAMIncomingMessages>>>
        streams;

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    for (size_t i = 0; i < 2; ++i) {
        stubs.push_back(CreateClientStub(cServerURL));

        auto& stub = stubs.back();

        ASSERT_NE(stub, nullptr);
    }

    for (auto& stub : stubs) {
        grpc::ClientContext context;

        auto stream = stub->RegisterNode(&context);
        ASSERT_NE(stream, nullptr) << "Failed to create client stream";

        stream->Write(mOutgoingMessage);
    }

    for (auto& stream : streams) {
        auto status = stream->Finish();

        ASSERT_TRUE(status.ok()) << "Failed to finish stream";

        stream->WritesDone();
    }
}

TEST_F(NodeControllerTest, StartProvisioningFailsOnUnknownNodeID)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    stream->Write(mOutgoingMessage);

    auto steamHandler = GetNodeController()->GetNodeStreamHandler("unknown");
    EXPECT_EQ(steamHandler, nullptr);

    stream->WritesDone();
}

TEST_F(NodeControllerTest, StartProvisioningFailsDueTimeout)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    stream->Write(mOutgoingMessage);

    iamproto::StartProvisioningRequest  request;
    iamproto::StartProvisioningResponse response;

    request.set_node_id("node1");

    grpc::Status status = grpc::Status::CANCELLED;

    for (size_t i = 1; i < 4; ++i) {
        auto steamHandler = GetNodeController()->GetNodeStreamHandler("node1");
        if (!steamHandler) {
            LOG_ERR() << "Node stream handler not found: nodeID = node1";

            std::this_thread::sleep_for(std::chrono::milliseconds(100 * i));

            continue;
        }

        status = steamHandler->StartProvisioning(&request, &response, std::chrono::seconds(1));

        break;
    }

    ASSERT_FALSE(status.ok());

    stream->WritesDone();
}

TEST_F(NodeControllerTest, StartProvisioningSucceeds)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    ASSERT_TRUE(stream->Write(mOutgoingMessage));

    iamproto::StartProvisioningRequest  request;
    iamproto::StartProvisioningResponse response;

    request.set_node_id("node1");

    auto async = std::async(std::launch::async, [&]() {
        ASSERT_TRUE(stream->Read(&mIncomingMessage));
        ASSERT_TRUE(mIncomingMessage.has_start_provisioning_request());
        ASSERT_EQ(mIncomingMessage.start_provisioning_request().node_id(), "node1");

        iamproto::IAMOutgoingMessages mOutgoingMessage;
        mOutgoingMessage.mutable_start_provisioning_response();

        ASSERT_TRUE(stream->Write(mOutgoingMessage));
    });

    grpc::Status status;

    for (size_t i = 1; i < 4; ++i) {
        auto steamHandler = GetNodeController()->GetNodeStreamHandler("node1");
        if (!steamHandler) {
            LOG_ERR() << "Node stream handler not found: nodeID = node1";

            std::this_thread::sleep_for(std::chrono::milliseconds(100 * i));

            continue;
        }

        status = steamHandler->StartProvisioning(&request, &response, std::chrono::seconds(1));

        if (status.ok()) {
            break;
        }
    }

    stream->WritesDone();

    ASSERT_TRUE(status.ok()) << status.error_message();
}

TEST_F(NodeControllerTest, FinishProvisioningSucceeds)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    stream->Write(mOutgoingMessage);

    iamproto::FinishProvisioningRequest  request;
    iamproto::FinishProvisioningResponse response;

    request.set_node_id("node1");

    auto async = std::async(std::launch::async, [&]() {
        ASSERT_TRUE(stream->Read(&mIncomingMessage));
        ASSERT_TRUE(mIncomingMessage.has_finish_provisioning_request());
        ASSERT_EQ(mIncomingMessage.finish_provisioning_request().node_id(), "node1");

        LOG_DBG() << "Received finish provisioning request: " << mIncomingMessage.DebugString().c_str();

        iamproto::IAMOutgoingMessages mOutgoingMessage;
        mOutgoingMessage.mutable_finish_provisioning_response();

        ASSERT_TRUE(stream->Write(mOutgoingMessage));
    });

    grpc::Status status;

    for (size_t i = 1; i < 4; ++i) {
        auto steamHandler = GetNodeController()->GetNodeStreamHandler("node1");
        if (!steamHandler) {
            LOG_ERR() << "Node stream handler not found: nodeID = node1";

            std::this_thread::sleep_for(std::chrono::milliseconds(100 * i));

            continue;
        }

        status = steamHandler->FinishProvisioning(&request, &response, std::chrono::seconds(1));

        if (status.ok()) {
            break;
        }
    }

    stream->WritesDone();

    ASSERT_TRUE(status.ok()) << status.error_message();
}

TEST_F(NodeControllerTest, DeprovisionSucceeds)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    stream->Write(mOutgoingMessage);

    iamproto::DeprovisionRequest  request;
    iamproto::DeprovisionResponse response;

    request.set_node_id("node1");

    auto async = std::async(std::launch::async, [&]() {
        ASSERT_TRUE(stream->Read(&mIncomingMessage));
        ASSERT_TRUE(mIncomingMessage.has_deprovision_request());
        ASSERT_EQ(mIncomingMessage.deprovision_request().node_id(), "node1");

        LOG_DBG() << "Received finish provisioning request: " << mIncomingMessage.DebugString().c_str();

        iamproto::IAMOutgoingMessages mOutgoingMessage;
        mOutgoingMessage.mutable_deprovision_response();

        ASSERT_TRUE(stream->Write(mOutgoingMessage));
    });

    grpc::Status status;

    for (size_t i = 1; i < 4; ++i) {
        auto steamHandler = GetNodeController()->GetNodeStreamHandler("node1");
        if (!steamHandler) {
            LOG_ERR() << "Node stream handler not found: nodeID = node1";

            std::this_thread::sleep_for(std::chrono::milliseconds(100 * i));

            continue;
        }

        status = steamHandler->Deprovision(&request, &response, std::chrono::seconds(1));

        if (status.ok()) {
            break;
        }
    }

    stream->WritesDone();

    ASSERT_TRUE(status.ok()) << status.error_message();
}

TEST_F(NodeControllerTest, PauseNodeSucceeds)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    stream->Write(mOutgoingMessage);

    iamproto::PauseNodeRequest  request;
    iamproto::PauseNodeResponse response;

    request.set_node_id("node1");

    auto async = std::async(std::launch::async, [&]() {
        ASSERT_TRUE(stream->Read(&mIncomingMessage));
        ASSERT_TRUE(mIncomingMessage.has_pause_node_request());
        ASSERT_EQ(mIncomingMessage.pause_node_request().node_id(), "node1");

        LOG_DBG() << "Received finish provisioning request: " << mIncomingMessage.DebugString().c_str();

        iamproto::IAMOutgoingMessages mOutgoingMessage;
        mOutgoingMessage.mutable_pause_node_response();

        ASSERT_TRUE(stream->Write(mOutgoingMessage));
    });

    grpc::Status status;

    for (size_t i = 1; i < 4; ++i) {
        auto steamHandler = GetNodeController()->GetNodeStreamHandler("node1");
        if (!steamHandler) {
            LOG_ERR() << "Node stream handler not found: nodeID = node1";

            std::this_thread::sleep_for(std::chrono::milliseconds(100 * i));

            continue;
        }

        status = steamHandler->PauseNode(&request, &response, std::chrono::seconds(1));

        if (status.ok()) {
            break;
        }
    }

    stream->WritesDone();

    ASSERT_TRUE(status.ok()) << status.error_message();
}

TEST_F(NodeControllerTest, ResumeNodeSucceeds)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    stream->Write(mOutgoingMessage);

    iamproto::ResumeNodeRequest  request;
    iamproto::ResumeNodeResponse response;

    request.set_node_id("node1");

    auto async = std::async(std::launch::async, [&]() {
        ASSERT_TRUE(stream->Read(&mIncomingMessage));
        ASSERT_TRUE(mIncomingMessage.has_resume_node_request());
        ASSERT_EQ(mIncomingMessage.resume_node_request().node_id(), "node1");

        LOG_DBG() << "Received finish provisioning request: " << mIncomingMessage.DebugString().c_str();

        iamproto::IAMOutgoingMessages mOutgoingMessage;
        mOutgoingMessage.mutable_resume_node_response();

        ASSERT_TRUE(stream->Write(mOutgoingMessage));
    });

    grpc::Status status;

    for (size_t i = 1; i < 4; ++i) {
        auto steamHandler = GetNodeController()->GetNodeStreamHandler("node1");
        if (!steamHandler) {
            LOG_ERR() << "Node stream handler not found: nodeID = node1";

            std::this_thread::sleep_for(std::chrono::milliseconds(100 * i));

            continue;
        }

        status = steamHandler->ResumeNode(&request, &response, std::chrono::seconds(1));

        if (status.ok()) {
            break;
        }
    }

    stream->WritesDone();

    ASSERT_TRUE(status.ok()) << status.error_message();
}

TEST_F(NodeControllerTest, CreateKeySucceeds)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    stream->Write(mOutgoingMessage);

    iamproto::CreateKeyRequest  request;
    iamproto::CreateKeyResponse response;

    request.set_node_id("node1");

    auto async = std::async(std::launch::async, [&]() {
        ASSERT_TRUE(stream->Read(&mIncomingMessage));
        ASSERT_TRUE(mIncomingMessage.has_create_key_request());
        ASSERT_EQ(mIncomingMessage.create_key_request().node_id(), "node1");

        LOG_DBG() << "Received finish provisioning request: " << mIncomingMessage.DebugString().c_str();

        iamproto::IAMOutgoingMessages mOutgoingMessage;
        mOutgoingMessage.mutable_create_key_response();

        ASSERT_TRUE(stream->Write(mOutgoingMessage));
    });

    grpc::Status status;

    for (size_t i = 1; i < 4; ++i) {
        auto steamHandler = GetNodeController()->GetNodeStreamHandler("node1");
        if (!steamHandler) {
            LOG_ERR() << "Node stream handler not found: nodeID = node1";

            std::this_thread::sleep_for(std::chrono::milliseconds(100 * i));

            continue;
        }

        status = steamHandler->CreateKey(&request, &response, std::chrono::seconds(1));

        if (status.ok()) {
            break;
        }
    }

    stream->WritesDone();

    ASSERT_TRUE(status.ok()) << status.error_message();
}

TEST_F(NodeControllerTest, ApplyCertSucceeds)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    stream->Write(mOutgoingMessage);

    iamproto::ApplyCertRequest  request;
    iamproto::ApplyCertResponse response;

    request.set_node_id("node1");

    auto async = std::async(std::launch::async, [&]() {
        ASSERT_TRUE(stream->Read(&mIncomingMessage));
        ASSERT_TRUE(mIncomingMessage.has_apply_cert_request());
        ASSERT_EQ(mIncomingMessage.apply_cert_request().node_id(), "node1");

        LOG_DBG() << "Received finish provisioning request: " << mIncomingMessage.DebugString().c_str();

        iamproto::IAMOutgoingMessages mOutgoingMessage;
        mOutgoingMessage.mutable_apply_cert_response();

        ASSERT_TRUE(stream->Write(mOutgoingMessage));
    });

    grpc::Status status;

    for (size_t i = 1; i < 4; ++i) {
        auto steamHandler = GetNodeController()->GetNodeStreamHandler("node1");
        if (!steamHandler) {
            LOG_ERR() << "Node stream handler not found: nodeID = node1";

            std::this_thread::sleep_for(std::chrono::milliseconds(100 * i));

            continue;
        }

        status = steamHandler->ApplyCert(&request, &response, std::chrono::seconds(1));

        if (status.ok()) {
            break;
        }
    }

    stream->WritesDone();

    ASSERT_TRUE(status.ok()) << status.error_message();
}

TEST_F(NodeControllerTest, UpdateRootCertsSucceeds)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    mOutgoingMessage.mutable_node_info()->set_node_id("node1");
    mOutgoingMessage.mutable_node_info()->set_state(cProvisionedState.ToString().CStr());

    stream->Write(mOutgoingMessage);

    iamproto::UpdateRootCertsRequest  request;
    iamproto::UpdateRootCertsResponse response;

    request.set_node_id("node1");

    auto async = std::async(std::launch::async, [&]() {
        ASSERT_TRUE(stream->Read(&mIncomingMessage));
        ASSERT_TRUE(mIncomingMessage.has_update_root_certs_request());
        ASSERT_EQ(mIncomingMessage.update_root_certs_request().node_id(), "node1");

        LOG_DBG() << "Received update root certs request"
                  << Log::Field("message", mIncomingMessage.DebugString().c_str());

        iamproto::IAMOutgoingMessages mOutgoingMessage;
        mOutgoingMessage.mutable_update_root_certs_response();

        ASSERT_TRUE(stream->Write(mOutgoingMessage));
    });

    grpc::Status status;

    for (size_t i = 1; i < 4; ++i) {
        auto steamHandler = GetNodeController()->GetNodeStreamHandler("node1");
        if (!steamHandler) {
            LOG_ERR() << "Node stream handler not found" << Log::Field("nodeID", "node1");

            std::this_thread::sleep_for(std::chrono::milliseconds(100 * i));

            continue;
        }

        status = steamHandler->UpdateRootCerts(&request, &response, std::chrono::seconds(1));

        if (status.ok()) {
            break;
        }
    }

    stream->WritesDone();

    ASSERT_TRUE(status.ok()) << status.error_message();
}

TEST_F(NodeControllerTest, GetCertKeyStorageIDsSucceeds)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    RegisterNodeAndWait(*stream, "node1");

    auto handler = GetNodeController()->GetNodeStreamHandler("node1");
    ASSERT_NE(handler, nullptr);

    auto async = std::async(std::launch::async, [&]() {
        iamproto::IAMIncomingMessages incoming;

        ASSERT_TRUE(stream->Read(&incoming));
        ASSERT_TRUE(incoming.has_get_cert_key_storage_ids_request());
        EXPECT_EQ(incoming.get_cert_key_storage_ids_request().node_id(), "node1");

        iamproto::IAMOutgoingMessages outgoing;

        outgoing.mutable_cert_key_storage_ids_response()->add_storage_ids("iam");
        outgoing.mutable_cert_key_storage_ids_response()->add_storage_ids("sm");

        ASSERT_TRUE(stream->Write(outgoing));
    });

    iamproto::GetCertKeyStorageIDsRequest request;
    iamproto::CertKeyStorageIDs           response;

    request.set_node_id("node1");

    auto status = handler->GetCertKeyStorageIDs(&request, &response, cResponseTimeout);

    async.wait();
    stream->WritesDone();

    ASSERT_TRUE(status.ok()) << status.error_message();
    ASSERT_EQ(response.storage_ids_size(), 2);
    EXPECT_EQ(response.storage_ids(0), "iam");
    EXPECT_EQ(response.storage_ids(1), "sm");
}

TEST_F(NodeControllerTest, GetRootCertsFingerprintsSucceeds)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    RegisterNodeAndWait(*stream, "node1");

    auto handler = GetNodeController()->GetNodeStreamHandler("node1");
    ASSERT_NE(handler, nullptr);

    auto async = std::async(std::launch::async, [&]() {
        iamproto::IAMIncomingMessages incoming;

        ASSERT_TRUE(stream->Read(&incoming));
        ASSERT_TRUE(incoming.has_get_root_certs_fingerprints_request());
        EXPECT_EQ(incoming.get_root_certs_fingerprints_request().node_id(), "node1");

        iamproto::IAMOutgoingMessages outgoing;

        outgoing.mutable_get_root_certs_fingerprints_response()->set_node_id("node1");
        outgoing.mutable_get_root_certs_fingerprints_response()->add_cert_fingerprints("fingerprint1");

        ASSERT_TRUE(stream->Write(outgoing));
    });

    iamproto::GetRootCertsFingerprintsRequest request;
    iamproto::RootCertsFingerprints           response;

    request.set_node_id("node1");

    auto status = handler->GetRootCertsFingerprints(&request, &response, cResponseTimeout);

    async.wait();
    stream->WritesDone();

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.node_id(), "node1");
    ASSERT_EQ(response.cert_fingerprints_size(), 1);
    EXPECT_EQ(response.cert_fingerprints(0), "fingerprint1");
}

TEST_F(NodeControllerTest, RequestFailsOnClosedHandler)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    RegisterNodeAndWait(*stream, "node1");

    auto handler = GetNodeController()->GetNodeStreamHandler("node1");
    ASSERT_NE(handler, nullptr);

    GetNodeController()->Close();

    EXPECT_EQ(GetNodeController()->GetNodeStreamHandler("node1"), nullptr);

    iamproto::GetRootCertsFingerprintsRequest request;
    iamproto::RootCertsFingerprints           response;

    EXPECT_FALSE(handler->GetRootCertsFingerprints(&request, &response, cResponseTimeout).ok());

    iamproto::IAMIncomingMessages incoming;

    EXPECT_FALSE(stream->Read(&incoming));
    EXPECT_FALSE(stream->Finish().ok());
}

TEST_F(NodeControllerTest, RegisterNodeFailsOnClosedController)
{
    GetNodeController()->Close();

    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    stream->WritesDone();

    EXPECT_EQ(stream->Finish().error_code(), grpc::StatusCode::CANCELLED);
}

TEST_F(NodeControllerTest, DuplicatedResponseFailsStream)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    RegisterNodeAndWait(*stream, "node1");

    auto handler = GetNodeController()->GetNodeStreamHandler("node1");
    ASSERT_NE(handler, nullptr);

    auto async = std::async(std::launch::async, [&]() {
        iamproto::IAMIncomingMessages incoming;

        ASSERT_TRUE(stream->Read(&incoming));
        ASSERT_TRUE(incoming.has_pause_node_request());

        iamproto::IAMOutgoingMessages outgoing;

        outgoing.mutable_pause_node_response();

        // The second response for the same request satisfies the promise twice.
        ASSERT_TRUE(stream->Write(outgoing));
        ASSERT_TRUE(stream->Write(outgoing));
    });

    iamproto::PauseNodeRequest  request;
    iamproto::PauseNodeResponse response;

    auto status = handler->PauseNode(&request, &response, cResponseTimeout);

    async.wait();

    ASSERT_TRUE(status.ok()) << status.error_message();

    stream->WritesDone();

    iamproto::IAMIncomingMessages incoming;

    while (stream->Read(&incoming)) { }

    EXPECT_FALSE(stream->Finish().ok());
}

TEST_F(NodeControllerTest, SameNodeIDRelinksToNewStream)
{
    grpc::ClientContext context2;

    auto stream1 = CreateRegisterNodeClientStream();
    ASSERT_NE(stream1, nullptr) << "Failed to create client stream";

    RegisterNodeAndWait(*stream1, "node1");

    auto handler1 = GetNodeController()->GetNodeStreamHandler("node1");
    ASSERT_NE(handler1, nullptr);

    auto stream2 = mClientStub->RegisterNode(&context2);
    ASSERT_NE(stream2, nullptr) << "Failed to create client stream";

    RegisterNodeAndWait(*stream2, "node1");

    auto handler2 = GetNodeController()->GetNodeStreamHandler("node1");
    ASSERT_NE(handler2, nullptr);
    EXPECT_NE(handler1, handler2);

    auto async = std::async(std::launch::async, [&]() {
        iamproto::IAMIncomingMessages incoming;

        ASSERT_TRUE(stream2->Read(&incoming));
        ASSERT_TRUE(incoming.has_pause_node_request());

        iamproto::IAMOutgoingMessages outgoing;

        outgoing.mutable_pause_node_response();

        ASSERT_TRUE(stream2->Write(outgoing));
    });

    iamproto::PauseNodeRequest  request;
    iamproto::PauseNodeResponse response;

    auto status = handler2->PauseNode(&request, &response, cResponseTimeout);

    async.wait();

    EXPECT_TRUE(status.ok()) << status.error_message();

    stream1->WritesDone();
    stream2->WritesDone();
}

TEST_F(NodeControllerTest, UnprovisionedNodeIsUnlinkedOnProtectedStream)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    RegisterNodeAndWait(*stream, "node1");

    auto handler = GetNodeController()->GetNodeStreamHandler("node1");
    ASSERT_NE(handler, nullptr);

    EXPECT_CALL(mServer.GetNodeManager(), SetNodeInfo).Times(0);

    auto async = std::async(std::launch::async, [&]() {
        iamproto::IAMIncomingMessages incoming;

        ASSERT_TRUE(stream->Read(&incoming));
        ASSERT_TRUE(incoming.has_pause_node_request());

        // Node info is processed before the response, so it is handled when the request completes.
        ASSERT_TRUE(
            stream->Write(CreateNodeInfoMessage("node1", NodeState(NodeStateEnum::eUnprovisioned).ToString().CStr())));

        iamproto::IAMOutgoingMessages outgoing;

        outgoing.mutable_pause_node_response();

        ASSERT_TRUE(stream->Write(outgoing));
    });

    iamproto::PauseNodeRequest  request;
    iamproto::PauseNodeResponse response;

    auto status = handler->PauseNode(&request, &response, cResponseTimeout);

    async.wait();

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(GetNodeController()->GetNodeStreamHandler("node1"), nullptr);

    stream->WritesDone();
}

TEST_F(NodeControllerTest, InvalidNodeStateFailsStream)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    EXPECT_CALL(mServer.GetNodeManager(), SetNodeInfo).Times(0);

    EXPECT_FALSE(FinishWithNodeInfo(*stream, CreateNodeInfoMessage("node1", "invalid-state")).ok());
    EXPECT_EQ(GetNodeController()->GetNodeStreamHandler("node1"), nullptr);
}

TEST_F(NodeControllerTest, SetNodeInfoErrorFailsStream)
{
    auto stream = CreateRegisterNodeClientStream();
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    EXPECT_CALL(mServer.GetNodeManager(), SetNodeInfo).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_FALSE(FinishWithNodeInfo(*stream, CreateNodeInfoMessage("node1", cProvisionedState.ToString().CStr())).ok());
    EXPECT_EQ(GetNodeController()->GetNodeStreamHandler("node1"), nullptr);
}

} // namespace aos::iam::iamserver
