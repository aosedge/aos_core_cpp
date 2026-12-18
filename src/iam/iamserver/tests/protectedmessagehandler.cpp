/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gmock/gmock.h>

#include <core/common/crypto/cryptoprovider.hpp>
#include <core/common/crypto/itf/certloader.hpp>
#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/mocks/identprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/iam/certhandler/certhandler.hpp>
#include <core/iam/certhandler/certmodules/pkcs11/pkcs11.hpp>
#include <core/iam/tests/mocks/currentnodemock.hpp>
#include <core/iam/tests/mocks/nodemanagermock.hpp>
#include <core/iam/tests/mocks/permhandlermock.hpp>
#include <core/iam/tests/mocks/provisionmanagermock.hpp>

#include <common/utils/grpchelper.hpp>
#include <iam/iamserver/protectedmessagehandler.hpp>

#include "stubs/storagestub.hpp"

using namespace testing;

namespace aos::crypto {

class CertLoaderStub : public CertLoaderItf {
public:
    RetWithError<SharedPtr<x509::CertificateChain>> LoadCertsChainByURL(const String& url) override
    {
        (void)url;

        return {SharedPtr<x509::CertificateChain>(), ErrorEnum::eNone};
    }

    RetWithError<SharedPtr<PrivateKeyItf>> LoadPrivKeyByURL(const String& url) override
    {
        (void)url;

        return {SharedPtr<PrivateKeyItf>()};
    }
};

} // namespace aos::crypto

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

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class ProtectedMessageHandlerTest : public Test {
protected:
    void InitServer();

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
    crypto::CertLoaderStub                 mCertLoader;

    bool      mIsMainNode {true};
    bool      mProvisioningMode {false};
    NodeState mNodeState {NodeStateEnum::eUnprovisioned};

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
        nodeInfo.mState    = mNodeState;

        if (mIsMainNode) {
            nodeInfo.mAttrs.PushBack({"MainNode", ""});
        }

        LOG_DBG() << "CurrentNodeHandler::GetCurrentNodeInfo: " << nodeInfo.mNodeID.CStr() << ", "
                  << nodeInfo.mNodeType.CStr();
        return ErrorEnum::eNone;
    }));

    auto err = mServerHandler.Init(mNodeController, mIdentProvider, mPermHandler, mCurrentNodeHandler, mNodeManager,
        mCertProvider, mProvisionManager, mCertLoader, mProvisioningMode);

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
        EXPECT_EQ(state.GetValue(), NodeStateEnum::eAttached);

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
        EXPECT_EQ(state.GetValue(), NodeStateEnum::eAttached);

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

TEST_F(ProtectedMessageHandlerTest, StartProvisioningFailsInWrongState)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    for (const auto state :
        {NodeStateEnum::eProvisioned, NodeStateEnum::eAttached, NodeStateEnum::ePaused, NodeStateEnum::eError}) {
        mNodeState = state;

        grpc::ClientContext                 context;
        iamproto::StartProvisioningRequest  request;
        iamproto::StartProvisioningResponse response;

        request.set_node_id("node0");

        EXPECT_CALL(mProvisionManager, StartProvisioning).Times(0);

        auto status = clientStub->StartProvisioning(&context, request, &response);

        ASSERT_TRUE(status.ok()) << "StartProvisioning failed: code = " << status.error_code()
                                 << ", message = " << status.error_message();

        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eWrongState));
    }
}

TEST_F(ProtectedMessageHandlerTest, FinishProvisioningFailsInWrongState)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    for (const auto state :
        {NodeStateEnum::eProvisioned, NodeStateEnum::eAttached, NodeStateEnum::ePaused, NodeStateEnum::eError}) {
        mNodeState = state;

        grpc::ClientContext                  context;
        iamproto::FinishProvisioningRequest  request;
        iamproto::FinishProvisioningResponse response;

        request.set_node_id("node0");

        EXPECT_CALL(mProvisionManager, FinishProvisioning).Times(0);
        EXPECT_CALL(mCurrentNodeHandler, SetState).Times(0);
        EXPECT_CALL(mNodeManager, SetNodeState).Times(0);

        auto status = clientStub->FinishProvisioning(&context, request, &response);

        ASSERT_TRUE(status.ok()) << "FinishProvisioning failed: code = " << status.error_code()
                                 << ", message = " << status.error_message();

        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eWrongState));
    }
}

TEST_F(ProtectedMessageHandlerTest, FinishProvisioningSetsProvisionedStateWithoutSystemID)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                  context;
    iamproto::FinishProvisioningRequest  request;
    iamproto::FinishProvisioningResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, FinishProvisioning).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mProvisionManager, GetSystemID).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(mNodeManager, SetNodeState).WillOnce(Invoke([](const String& nodeID, NodeState state) {
        EXPECT_EQ(nodeID, "node0");
        EXPECT_EQ(state.GetValue(), NodeStateEnum::eProvisioned);

        return ErrorEnum::eNone;
    }));

    auto status = clientStub->FinishProvisioning(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "FinishProvisioning failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    EXPECT_TRUE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, FinishProvisioningSetsAttachedStateWithSystemID)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                  context;
    iamproto::FinishProvisioningRequest  request;
    iamproto::FinishProvisioningResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, FinishProvisioning).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mProvisionManager, GetSystemID)
        .WillOnce(DoAll(SetArgReferee<0>(StaticString<cIDLen>("system-id")), Return(ErrorEnum::eNone)));

    EXPECT_CALL(mNodeManager, SetNodeState).WillOnce(Invoke([](const String& nodeID, NodeState state) {
        EXPECT_EQ(nodeID, "node0");
        EXPECT_EQ(state.GetValue(), NodeStateEnum::eAttached);

        return ErrorEnum::eNone;
    }));

    auto status = clientStub->FinishProvisioning(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "FinishProvisioning failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    EXPECT_TRUE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, FinishProvisioningFailsOnInconsistentSystemID)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                  context;
    iamproto::FinishProvisioningRequest  request;
    iamproto::FinishProvisioningResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, FinishProvisioning).WillOnce(Return(ErrorEnum::eInvalidArgument));
    EXPECT_CALL(mProvisionManager, GetSystemID).Times(0);
    EXPECT_CALL(mCurrentNodeHandler, SetState).Times(0);
    EXPECT_CALL(mNodeManager, SetNodeState).Times(0);

    auto status = clientStub->FinishProvisioning(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "FinishProvisioning failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eInvalidArgument));
    EXPECT_FALSE(response.error().message().empty());
}

TEST_F(ProtectedMessageHandlerTest, FinishProvisioningGetSystemIDFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                  context;
    iamproto::FinishProvisioningRequest  request;
    iamproto::FinishProvisioningResponse response;

    request.set_node_id("node0");

    EXPECT_CALL(mProvisionManager, FinishProvisioning).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mProvisionManager, GetSystemID).WillOnce(Return(ErrorEnum::eInvalidArgument));
    EXPECT_CALL(mCurrentNodeHandler, SetState).Times(0);
    EXPECT_CALL(mNodeManager, SetNodeState).Times(0);

    auto status = clientStub->FinishProvisioning(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "FinishProvisioning failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eInvalidArgument));
    EXPECT_FALSE(response.error().message().empty());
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
    EXPECT_CALL(mProvisionManager, GetSystemID).Times(0);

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
 * Secondary node tests
 **********************************************************************************************************************/

class SecondaryNodeProvisioningModeTest : public ProtectedMessageHandlerTest {
protected:
    SecondaryNodeProvisioningModeTest()
    {
        mIsMainNode       = false;
        mProvisioningMode = true;
    }
};

class SecondaryNodeNormalModeTest : public ProtectedMessageHandlerTest {
protected:
    SecondaryNodeNormalModeTest()
    {
        mIsMainNode       = false;
        mProvisioningMode = false;
    }
};

TEST_F(SecondaryNodeProvisioningModeTest, ProvisioningSequenceSucceeds)
{
    auto provisioningStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(provisioningStub, nullptr) << "Failed to create client stub";

    auto certificateStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(certificateStub, nullptr) << "Failed to create client stub";

    // GetCertTypes with empty node ID

    {
        grpc::ClientContext                   context;
        iamproto::GetCertKeyStorageIDsRequest request;
        iamproto::CertKeyStorageIDs           response;

        iam::provisionmanager::StorageIDs storageIDs;
        storageIDs.PushBack("type1");

        EXPECT_CALL(mProvisionManager, GetCertKeyStorageIDs)
            .WillOnce(Return(RetWithError<iam::provisionmanager::StorageIDs>(storageIDs, ErrorEnum::eNone)));

        auto status = provisioningStub->GetCertKeyStorageIDs(&context, request, &response);

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.storage_ids_size(), 1);
    }

    // StartProvisioning with own node ID

    {
        grpc::ClientContext                 context;
        iamproto::StartProvisioningRequest  request;
        iamproto::StartProvisioningResponse response;

        request.set_node_id("node0");

        EXPECT_CALL(mProvisionManager, StartProvisioning).WillOnce(Return(ErrorEnum::eNone));

        auto status = provisioningStub->StartProvisioning(&context, request, &response);

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    }

    // CreateKey with empty node ID

    {
        grpc::ClientContext         context;
        iamproto::CreateKeyRequest  request;
        iamproto::CreateKeyResponse response;

        request.set_storage_id("iam");

        EXPECT_CALL(mProvisionManager, CreateKey).WillOnce(Return(ErrorEnum::eNone));

        auto status = certificateStub->CreateKey(&context, request, &response);

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    }

    // ApplyCert with own node ID

    {
        grpc::ClientContext         context;
        iamproto::ApplyCertRequest  request;
        iamproto::ApplyCertResponse response;

        request.set_node_id("node0");
        request.set_storage_id("iam");

        EXPECT_CALL(mProvisionManager, ApplyCert).WillOnce(Return(ErrorEnum::eNone));

        auto status = certificateStub->ApplyCert(&context, request, &response);

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    }

    // FinishProvisioning with own node ID sets node state

    {
        grpc::ClientContext                  context;
        iamproto::FinishProvisioningRequest  request;
        iamproto::FinishProvisioningResponse response;

        request.set_node_id("node0");

        EXPECT_CALL(mProvisionManager, FinishProvisioning).WillOnce(Return(ErrorEnum::eNone));
        EXPECT_CALL(mProvisionManager, GetSystemID).WillOnce(Return(ErrorEnum::eNone));
        EXPECT_CALL(mCurrentNodeHandler, SetState(NodeState(NodeStateEnum::eProvisioned)))
            .WillOnce(Return(ErrorEnum::eNone));
        EXPECT_CALL(mNodeManager, SetNodeState(String("node0"), NodeState(NodeStateEnum::eProvisioned)))
            .WillOnce(Return(ErrorEnum::eNone));

        auto status = provisioningStub->FinishProvisioning(&context, request, &response);

        ASSERT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    }
}

TEST_F(SecondaryNodeProvisioningModeTest, RequestsForOtherNodeFail)
{
    auto provisioningStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(provisioningStub, nullptr) << "Failed to create client stub";

    auto certificateStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(certificateStub, nullptr) << "Failed to create client stub";

    EXPECT_CALL(mProvisionManager, StartProvisioning).Times(0);
    EXPECT_CALL(mProvisionManager, FinishProvisioning).Times(0);
    EXPECT_CALL(mProvisionManager, GetCertKeyStorageIDs).Times(0);
    EXPECT_CALL(mProvisionManager, CreateKey).Times(0);
    EXPECT_CALL(mProvisionManager, ApplyCert).Times(0);
    EXPECT_CALL(mNodeManager, SetNodeState).Times(0);

    const auto start = std::chrono::steady_clock::now();

    {
        grpc::ClientContext                 context;
        iamproto::StartProvisioningRequest  request;
        iamproto::StartProvisioningResponse response;

        request.set_node_id("node1");

        EXPECT_FALSE(provisioningStub->StartProvisioning(&context, request, &response).ok());
    }

    {
        grpc::ClientContext                  context;
        iamproto::FinishProvisioningRequest  request;
        iamproto::FinishProvisioningResponse response;

        request.set_node_id("node1");

        EXPECT_FALSE(provisioningStub->FinishProvisioning(&context, request, &response).ok());
    }

    {
        grpc::ClientContext                   context;
        iamproto::GetCertKeyStorageIDsRequest request;
        iamproto::CertKeyStorageIDs           response;

        request.set_node_id("node1");

        EXPECT_FALSE(provisioningStub->GetCertKeyStorageIDs(&context, request, &response).ok());
    }

    {
        grpc::ClientContext         context;
        iamproto::CreateKeyRequest  request;
        iamproto::CreateKeyResponse response;

        request.set_node_id("node1");

        EXPECT_FALSE(certificateStub->CreateKey(&context, request, &response).ok());
    }

    {
        grpc::ClientContext         context;
        iamproto::ApplyCertRequest  request;
        iamproto::ApplyCertResponse response;

        request.set_node_id("node1");

        EXPECT_FALSE(certificateStub->ApplyCert(&context, request, &response).ok());
    }

    // Requests must fail without waiting for a node stream.
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
}

TEST_F(SecondaryNodeProvisioningModeTest, NodesServiceIsNotRegistered)
{
    auto clientStub = CreateClientStub<iamproto::IAMNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::PauseNodeRequest  request;
    iamproto::PauseNodeResponse response;

    auto status = clientStub->PauseNode(&context, request, &response);

    EXPECT_EQ(status.error_code(), grpc::StatusCode::UNIMPLEMENTED);
}

TEST_F(SecondaryNodeNormalModeTest, ProvisioningAndCertificateServicesAreNotRegistered)
{
    auto provisioningStub = CreateClientStub<iamproto::IAMProvisioningService>();
    ASSERT_NE(provisioningStub, nullptr) << "Failed to create client stub";

    auto certificateStub = CreateClientStub<iamproto::IAMCertificateService>();
    ASSERT_NE(certificateStub, nullptr) << "Failed to create client stub";

    EXPECT_CALL(mProvisionManager, StartProvisioning).Times(0);
    EXPECT_CALL(mProvisionManager, CreateKey).Times(0);

    {
        grpc::ClientContext                 context;
        iamproto::StartProvisioningRequest  request;
        iamproto::StartProvisioningResponse response;

        auto status = provisioningStub->StartProvisioning(&context, request, &response);

        EXPECT_EQ(status.error_code(), grpc::StatusCode::UNIMPLEMENTED);
    }

    {
        grpc::ClientContext         context;
        iamproto::CreateKeyRequest  request;
        iamproto::CreateKeyResponse response;

        auto status = certificateStub->CreateKey(&context, request, &response);

        EXPECT_EQ(status.error_code(), grpc::StatusCode::UNIMPLEMENTED);
    }
}

} // namespace aos::iam::iamserver
