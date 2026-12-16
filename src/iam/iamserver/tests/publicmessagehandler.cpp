/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <future>
#include <thread>
#include <vector>

#include <gmock/gmock.h>

#include <core/common/crypto/cryptoprovider.hpp>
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
#include <iam/iamserver/publicmessagehandler.hpp>

#include "stubs/storagestub.hpp"

using namespace testing;

namespace aos::iam::iamserver {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

constexpr auto cServerURL = "0.0.0.0:4456";
constexpr auto cSystemID  = "system-id";
constexpr auto cUnitModel = "unit-model";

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

class PublicMessageHandlerTest : public Test {
protected:
    NodeController                mNodeController;
    PublicMessageHandler          mPublicMessageHandler;
    std::unique_ptr<grpc::Server> mPublicServer;

    // mocks
    iamclient::IdentProviderMock           mIdentProvider;
    permhandler::PermHandlerMock           mPermHandler;
    currentnode::CurrentNodeHandlerMock    mCurrentNodeHandler;
    nodemanager::NodeManagerMock           mNodeManager;
    iamclient::CertProviderMock            mCertProvider;
    provisionmanager::ProvisionManagerMock mProvisionManager;

private:
    void SetUp() override;
    void TearDown() override;
};

void PublicMessageHandlerTest::SetUp()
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

    auto err = mPublicMessageHandler.Init(
        mNodeController, mIdentProvider, mPermHandler, mCurrentNodeHandler, mNodeManager, mCertProvider);

    ASSERT_TRUE(err.IsNone()) << "Failed to initialize public message handler: " << err.Message();

    grpc::ServerBuilder builder;

    common::utils::SetGRPCServerOptions(builder);

    builder.AddListeningPort(cServerURL, grpc::InsecureServerCredentials());
    mPublicMessageHandler.RegisterServices(builder);
    mPublicServer = builder.BuildAndStart();
}

void PublicMessageHandlerTest::TearDown()
{
    if (mPublicServer) {
        mPublicServer->Shutdown();
        mPublicServer->Wait();
    }

    mPublicMessageHandler.Close();
}

/***********************************************************************************************************************
 * IAMVersionService tests
 **********************************************************************************************************************/

TEST_F(PublicMessageHandlerTest, GetAPIVersionSucceeds)
{
    auto clientStub = CreateClientStub<iamanager::IAMVersionService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext     context;
    google::protobuf::Empty request;
    iamanager::APIVersion   response;

    const auto status = clientStub->GetAPIVersion(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "GetAPIVersion failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    ASSERT_EQ(response.version(), 7);
}

/***********************************************************************************************************************
 * IAMPublicService tests
 **********************************************************************************************************************/

TEST_F(PublicMessageHandlerTest, GetCurrentNodeInfo)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCurrentNodeService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext     context;
    google::protobuf::Empty request;
    iamproto::NodeInfo      response;

    const auto status = clientStub->GetCurrentNodeInfo(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "GetNodeInfo failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    ASSERT_EQ(response.node_id(), "node0");
    ASSERT_EQ(response.node_type(), "test-type");
}

TEST_F(PublicMessageHandlerTest, SubscribeCurrentNodeChanged)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCurrentNodeService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext     context;
    google::protobuf::Empty request;
    iamproto::NodeInfo      response;

    auto reader = clientStub->SubscribeCurrentNodeChanged(&context, request);

    auto nodeInfoChanged       = std::make_unique<NodeInfo>();
    nodeInfoChanged->mNodeID   = "unknown";
    nodeInfoChanged->mNodeType = "test-type-updated";

    // Node info change notification for another node - should be ignored.
    mPublicMessageHandler.OnNodeInfoChanged(*nodeInfoChanged);

    nodeInfoChanged->mNodeID = "node0";

    // Node info change notification for this node - should be processed.
    mPublicMessageHandler.OnNodeInfoChanged(*nodeInfoChanged);

    ASSERT_NE(reader.get(), nullptr) << "Failed to create stream reader";

    while (reader->Read(&response)) {
        ASSERT_EQ(response.node_id(), "node0");
        ASSERT_EQ(response.node_type(), "test-type-updated");

        break;
    }

    context.TryCancel();

    auto status = reader->Finish();

    ASSERT_EQ(status.error_code(), grpc::StatusCode::CANCELLED)
        << "Stream finish should return CANCELLED code: code = " << status.error_code()
        << ", message = " << status.error_message();
}

/***********************************************************************************************************************
 * IAMPublicCurrentNodeService tests
 **********************************************************************************************************************/

TEST_F(PublicMessageHandlerTest, GetCertSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::GetCertKeyRequest request;
    iamproto::CertKeyInfo       response;

    request.set_issuer("test-issuer");
    request.set_serial("58bdb46d06865f7f");
    request.set_storage_id("test-type");

    CertInfo certInfo;
    certInfo.mKeyURL  = "test-key-url";
    certInfo.mCertURL = "test-cert-url";

    EXPECT_CALL(mCertProvider, GetCertKey)
        .WillOnce(Invoke([&certInfo](const String&, const Array<uint8_t>&, const Array<uint8_t>&, auto& out) {
            out = certInfo;

            return ErrorEnum::eNone;
        }));

    auto status = clientStub->GetCertKey(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "GetCertSucceeds failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.storage_id(), "test-type");
    EXPECT_EQ(response.key_url(), "test-key-url");
    EXPECT_EQ(response.cert_url(), "test-cert-url");
}

TEST_F(PublicMessageHandlerTest, GetCertFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::GetCertKeyRequest request;
    iamproto::CertKeyInfo       response;

    request.set_issuer("test-issuer");
    request.set_serial("58bdb46d06865f7f");
    request.set_storage_id("test-type");

    CertInfo certInfo;
    certInfo.mKeyURL  = "test-key-url";
    certInfo.mCertURL = "test-cert-url";

    EXPECT_CALL(mCertProvider, GetCertKey)
        .WillOnce(Invoke([&certInfo](const String&, const Array<uint8_t>&, const Array<uint8_t>&, auto& out) {
            out = certInfo;

            return ErrorEnum::eFailed;
        }));

    auto status = clientStub->GetCertKey(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

TEST_F(PublicMessageHandlerTest, GetRootCertsSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext      context;
    google::protobuf::Empty  request;
    iamproto::RootCertsInfos response;

    CertInfo certInfo1;
    certInfo1.mCertURL = "test-cert-url1";

    CertInfo certInfo2;
    certInfo2.mCertURL = "test-cert-url2";

    EXPECT_CALL(mCertProvider, GetRootCerts).WillOnce(Invoke([&](Array<CertInfo>& out) {
        out.PushBack(certInfo1);
        out.PushBack(certInfo2);

        return ErrorEnum::eNone;
    }));

    auto status = clientStub->GetRootCerts(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "GetRootCerts failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    ASSERT_EQ(response.root_certs_size(), 2);
    EXPECT_EQ(response.root_certs(0).cert_url(), "test-cert-url1");
    EXPECT_EQ(response.root_certs(1).cert_url(), "test-cert-url2");
}

TEST_F(PublicMessageHandlerTest, GetRootCertsFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext      context;
    google::protobuf::Empty  request;
    iamproto::RootCertsInfos response;

    EXPECT_CALL(mCertProvider, GetRootCerts).WillOnce(Invoke([](Array<CertInfo>&) { return ErrorEnum::eFailed; }));

    auto status = clientStub->GetRootCerts(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

TEST_F(PublicMessageHandlerTest, SubscribeCertsChangedSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                      context;
    iamproto::SubscribeCertKeyChangedRequest request;
    iamanager::v7::CertKeyInfo               response;

    request.set_storage_id("test-type");

    CertInfo certInfo;
    certInfo.mKeyURL  = "test-key-url";
    certInfo.mCertURL = "test-cert-url";

    EXPECT_CALL(mCertProvider, SubscribeCertKeyListener)
        .WillOnce(Invoke([&certInfo](const String&, iamclient::CertKeyListenerItf& listener) {
            listener.OnCertKeyChanged(certInfo);

            return ErrorEnum::eNone;
        }));

    auto reader = clientStub->SubscribeCertKeyChanged(&context, request);

    ASSERT_TRUE(reader->Read(&response));
    EXPECT_EQ(response.storage_id(), request.storage_id());
    EXPECT_EQ(response.key_url(), certInfo.mKeyURL.CStr());
    EXPECT_EQ(response.cert_url(), certInfo.mCertURL.CStr());

    context.TryCancel();

    auto status = reader->Finish();

    ASSERT_EQ(status.error_code(), grpc::StatusCode::CANCELLED)
        << "Stream finish should return CANCELLED code: code = " << status.error_code()
        << ", message = " << status.error_message();
}

TEST_F(PublicMessageHandlerTest, SubscribeCertsChangedFailed)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                      context;
    iamproto::SubscribeCertKeyChangedRequest request;
    iamanager::v7::CertKeyInfo               response;

    request.set_storage_id("test-type");

    EXPECT_CALL(mCertProvider, SubscribeCertKeyListener)
        .WillOnce(Invoke([](const String&, iamclient::CertKeyListenerItf&) { return ErrorEnum::eFailed; }));

    auto reader = clientStub->SubscribeCertKeyChanged(&context, request);

    ASSERT_FALSE(reader->Read(&response));

    context.TryCancel();

    auto status = reader->Finish();

    ASSERT_EQ(status.error_code(), grpc::StatusCode::CANCELLED)
        << "Stream finish should return CANCELLED code: code = " << status.error_code()
        << ", message = " << status.error_message();
}

/***********************************************************************************************************************
 * IAMPublicIdentityService tests
 **********************************************************************************************************************/

TEST_F(PublicMessageHandlerTest, GetSystemInfoSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicIdentityService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext     context;
    google::protobuf::Empty request;
    iamproto::SystemInfo    response;

    auto systemInfo        = std::make_unique<SystemInfo>();
    systemInfo->mSystemID  = cSystemID;
    systemInfo->mUnitModel = cUnitModel;

    EXPECT_CALL(mIdentProvider, GetSystemInfo).WillOnce(DoAll(SetArgReferee<0>(*systemInfo), Return(ErrorEnum::eNone)));

    const auto status = clientStub->GetSystemInfo(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "GetSystemInfo failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    ASSERT_EQ(response.system_id(), cSystemID);
    ASSERT_EQ(response.unit_model(), cUnitModel);
}

TEST_F(PublicMessageHandlerTest, GetSystemInfoFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicIdentityService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext     context;
    google::protobuf::Empty request;
    iamproto::SystemInfo    response;

    auto systemInfo        = std::make_unique<SystemInfo>();
    systemInfo->mSystemID  = cSystemID;
    systemInfo->mUnitModel = cUnitModel;

    EXPECT_CALL(mIdentProvider, GetSystemInfo)
        .WillOnce(DoAll(SetArgReferee<0>(*systemInfo), Return(ErrorEnum::eFailed)));

    const auto status = clientStub->GetSystemInfo(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

TEST_F(PublicMessageHandlerTest, GetSubjectsSucceeds)
{
    StaticArray<StaticString<cIDLen>, 10> subjects;

    auto clientStub = CreateClientStub<iamproto::IAMPublicIdentityService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext     context;
    google::protobuf::Empty request;
    iamproto::Subjects      response;

    EXPECT_CALL(mIdentProvider, GetSubjects).WillOnce(Invoke([&subjects](auto& out) {
        out = subjects;

        return ErrorEnum::eNone;
    }));

    const auto status = clientStub->GetSubjects(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "GetSubjects failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    ASSERT_EQ(response.subjects_size(), subjects.Size());
}

TEST_F(PublicMessageHandlerTest, GetSubjectsFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicIdentityService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext     context;
    google::protobuf::Empty request;
    iamproto::Subjects      response;

    EXPECT_CALL(mIdentProvider, GetSubjects).WillOnce(Return(ErrorEnum::eFailed));

    const auto status = clientStub->GetSubjects(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

TEST_F(PublicMessageHandlerTest, SubscribeSubjectsChanged)
{
    const std::vector<std::string> cSubjects = {"subject1", "subject2", "subject3"};

    auto clientStub = CreateClientStub<iamproto::IAMPublicIdentityService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext     context;
    google::protobuf::Empty request;
    iamproto::Subjects      response;

    const auto clientReader = clientStub->SubscribeSubjectsChanged(&context, request);
    ASSERT_NE(clientReader, nullptr) << "Failed to create client reader";

    StaticArray<StaticString<cIDLen>, 3> newSubjects;
    for (const auto& subject : cSubjects) {
        EXPECT_TRUE(newSubjects.PushBack(subject.c_str()).IsNone());
    }

    std::this_thread::sleep_for(std::chrono::seconds(1));

    mPublicMessageHandler.SubjectsChanged(newSubjects);

    while (clientReader->Read(&response)) {
        ASSERT_EQ(cSubjects.size(), response.subjects_size());
        for (size_t i = 0; i < cSubjects.size(); i++) {
            ASSERT_EQ(cSubjects[i], response.subjects(i));
        }

        break;
    }

    context.TryCancel();

    auto status = clientReader->Finish();

    ASSERT_EQ(status.error_code(), grpc::StatusCode::CANCELLED)
        << "Stream finish should return CANCELLED code: code = " << status.error_code()
        << ", message = " << status.error_message();
}

/***********************************************************************************************************************
 * IAMPublicPermissionsService tests
 **********************************************************************************************************************/

TEST_F(PublicMessageHandlerTest, GetPermissionsSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicPermissionsService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext           context;
    iamproto::PermissionsRequest  request;
    iamproto::PermissionsResponse response;

    EXPECT_CALL(mPermHandler, GetPermissions).WillOnce(Return(ErrorEnum::eNone));

    const auto status = clientStub->GetPermissions(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "GetPermissions failed: code = " << status.error_code()
                             << ", message = " << status.error_message();
}

TEST_F(PublicMessageHandlerTest, GetPermissionsMaxFunctionsSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicPermissionsService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext           context;
    iamproto::PermissionsRequest  request;
    iamproto::PermissionsResponse response;

    EXPECT_CALL(mPermHandler, GetPermissions)
        .WillOnce(Invoke([](const String&, const String&, InstanceIdent&, Array<FunctionPermissions>& out) {
            for (size_t i = 0; i < cFunctionsMaxCount; ++i) {
                const auto function
                    = "Vehicle.CarlaSimulation.ChaosWheel.Row1.Left.LateralSlipAngle" + std::to_string(i);

                if (auto err = out.PushBack({function.c_str(), "r"}); !err.IsNone()) {
                    return err;
                }
            }

            return Error(ErrorEnum::eNone);
        }));

    const auto status = clientStub->GetPermissions(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "GetPermissions failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    ASSERT_EQ(static_cast<size_t>(response.permissions().permissions_size()), cFunctionsMaxCount);
    EXPECT_EQ(
        response.permissions().permissions().at("Vehicle.CarlaSimulation.ChaosWheel.Row1.Left.LateralSlipAngle0"), "r");
}

TEST_F(PublicMessageHandlerTest, GetPermissionsFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicPermissionsService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext           context;
    iamproto::PermissionsRequest  request;
    iamproto::PermissionsResponse response;

    EXPECT_CALL(mPermHandler, GetPermissions).WillOnce(Return(ErrorEnum::eFailed));

    const auto status = clientStub->GetPermissions(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

/***********************************************************************************************************************
 * IAMPublicNodesService tests
 **********************************************************************************************************************/

TEST_F(PublicMessageHandlerTest, GetAllNodeIDsSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    google::protobuf::Empty request;
    iamproto::NodesID       response;
    grpc::ClientContext     context;

    EXPECT_CALL(mNodeManager, GetAllNodeIDs).WillOnce(Return(ErrorEnum::eNone));

    auto status = clientStub->GetAllNodeIDs(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "First GetAllNodeIDs failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    EXPECT_EQ(response.ids_size(), 0);

    StaticArray<StaticString<cIDLen>, cMaxNumNodes> nodeIDs;
    nodeIDs.PushBack("node0");
    nodeIDs.PushBack("node1");

    EXPECT_CALL(mNodeManager, GetAllNodeIDs).WillOnce(Invoke([&nodeIDs](Array<StaticString<cIDLen>>& out) {
        out = nodeIDs;

        return ErrorEnum::eNone;
    }));

    grpc::ClientContext context2;
    status = clientStub->GetAllNodeIDs(&context2, request, &response);

    ASSERT_TRUE(status.ok()) << "Second GetAllNodeIDs failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    ASSERT_EQ(response.ids_size(), nodeIDs.Size());
    for (size_t i = 0; i < nodeIDs.Size(); i++) {
        EXPECT_EQ(String(response.ids(i).c_str()), nodeIDs[i]);
    }
}

TEST_F(PublicMessageHandlerTest, GetAllNodeIDsFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    google::protobuf::Empty request;
    iamproto::NodesID       response;
    grpc::ClientContext     context;

    EXPECT_CALL(mNodeManager, GetAllNodeIDs).WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->GetAllNodeIDs(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

TEST_F(PublicMessageHandlerTest, GetNodeInfoSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    iamproto::GetNodeInfoRequest request;
    iamproto::NodeInfo           response;
    grpc::ClientContext          context;

    request.set_node_id("test-node-id");

    EXPECT_CALL(mNodeManager, GetNodeInfo).WillOnce(Invoke([](const String& nodeID, NodeInfo& nodeInfo) {
        nodeInfo.mNodeID = nodeID;
        nodeInfo.mTitle  = "test-title";

        return ErrorEnum::eNone;
    }));

    auto status = clientStub->GetNodeInfo(&context, request, &response);

    ASSERT_TRUE(status.ok()) << "GetNodeInfo failed: code = " << status.error_code()
                             << ", message = " << status.error_message();

    ASSERT_EQ(response.node_id(), "test-node-id");
    ASSERT_EQ(response.title(), "test-title");
}

TEST_F(PublicMessageHandlerTest, GetNodeInfoFails)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    iamproto::GetNodeInfoRequest request;
    iamproto::NodeInfo           response;
    grpc::ClientContext          context;

    EXPECT_CALL(mNodeManager, GetNodeInfo).WillOnce(Return(ErrorEnum::eFailed));

    auto status = clientStub->GetNodeInfo(&context, request, &response);

    ASSERT_FALSE(status.ok());
}

TEST_F(PublicMessageHandlerTest, SubscribeNodeChanged)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    google::protobuf::Empty request;
    grpc::ClientContext     context;

    auto stream = clientStub->SubscribeNodeChanged(&context, request);
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    std::this_thread::sleep_for(std::chrono::seconds(1));

    NodeInfo nodeInfo;

    nodeInfo.mNodeID = "test-node-id";
    nodeInfo.mTitle  = "test-title";

    mPublicMessageHandler.OnNodeInfoChanged(nodeInfo);

    iamproto::NodeInfo response;
    ASSERT_TRUE(stream->Read(&response));

    EXPECT_EQ(response.node_id(), "test-node-id");
    EXPECT_EQ(response.title(), "test-title");

    context.TryCancel();

    auto status = stream->Finish();

    ASSERT_EQ(status.error_code(), grpc::StatusCode::CANCELLED)
        << status.error_message() << " (" << status.error_code() << ")";

    LOG_DBG() << "SubscribeNodeChanged test finished";
}

/***********************************************************************************************************************
 * Additional tests
 **********************************************************************************************************************/

TEST_F(PublicMessageHandlerTest, InitFailsOnCurrentNodeInfoError)
{
    currentnode::CurrentNodeHandlerMock currentNodeHandler;
    PublicMessageHandler                handler;

    EXPECT_CALL(currentNodeHandler, GetCurrentNodeInfo).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_TRUE(
        handler.Init(mNodeController, mIdentProvider, mPermHandler, currentNodeHandler, mNodeManager, mCertProvider)
            .Is(ErrorEnum::eFailed));
}

TEST_F(PublicMessageHandlerTest, GetCertFailsOnInvalidSerial)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext         context;
    iamproto::GetCertKeyRequest request;
    iamproto::CertKeyInfo       response;

    request.set_serial("not-a-hex");
    request.set_storage_id("test-type");

    EXPECT_CALL(mCertProvider, GetCertKey).Times(0);

    EXPECT_FALSE(clientStub->GetCertKey(&context, request, &response).ok());
}

TEST_F(PublicMessageHandlerTest, SubscribeCertsChangedFailsOnUnsubscribe)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext                      context;
    iamproto::SubscribeCertKeyChangedRequest request;
    iamanager::v7::CertKeyInfo               response;

    request.set_storage_id("test-type");

    CertInfo certInfo;
    certInfo.mCertURL = "test-cert-url";

    EXPECT_CALL(mCertProvider, SubscribeCertKeyListener)
        .WillOnce(Invoke([&certInfo](const String&, iamclient::CertKeyListenerItf& listener) {
            listener.OnCertKeyChanged(certInfo);

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mCertProvider, UnsubscribeListener).WillOnce(Return(ErrorEnum::eFailed));

    auto reader = clientStub->SubscribeCertKeyChanged(&context, request);

    ASSERT_TRUE(reader->Read(&response));
    EXPECT_EQ(response.cert_url(), "test-cert-url");

    // Closing the handler finishes the stream on the server side.
    mPublicMessageHandler.Close();

    EXPECT_FALSE(reader->Read(&response));
    EXPECT_FALSE(reader->Finish().ok());
}

TEST_F(PublicMessageHandlerTest, SubscribeRootCertsChangedSucceeds)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext            context;
    google::protobuf::Empty        request;
    iamanager::v7::RootCertsInfos  response;
    CertInfo                       certInfo;
    iamclient::CertKeyListenerItf* subscribedListener = nullptr;

    certInfo.mCertURL = "root-cert-url";

    EXPECT_CALL(mCertProvider, SubscribeRootCertsListener)
        .WillOnce(Invoke([&](iamclient::CertKeyListenerItf& listener) {
            subscribedListener = &listener;

            listener.OnCertKeyChanged(certInfo);

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mCertProvider, UnsubscribeListener).WillOnce(Invoke([&](iamclient::CertKeyListenerItf& listener) {
        EXPECT_EQ(&listener, subscribedListener);

        return ErrorEnum::eNone;
    }));

    auto reader = clientStub->SubscribeRootCertsChanged(&context, request);

    ASSERT_TRUE(reader->Read(&response));
    ASSERT_EQ(response.root_certs_size(), 1);
    EXPECT_EQ(response.root_certs(0).cert_url(), "root-cert-url");

    // Closing the handler finishes the stream on the server side.
    mPublicMessageHandler.Close();

    EXPECT_FALSE(reader->Read(&response));
    EXPECT_TRUE(reader->Finish().ok());
}

TEST_F(PublicMessageHandlerTest, SubscribeRootCertsChangedFailsOnSubscribe)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext           context;
    google::protobuf::Empty       request;
    iamanager::v7::RootCertsInfos response;

    EXPECT_CALL(mCertProvider, SubscribeRootCertsListener).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(mCertProvider, UnsubscribeListener).Times(0);

    auto reader = clientStub->SubscribeRootCertsChanged(&context, request);

    EXPECT_FALSE(reader->Read(&response));
    EXPECT_FALSE(reader->Finish().ok());
}

TEST_F(PublicMessageHandlerTest, SubscribeRootCertsChangedFailsOnUnsubscribe)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicCertificateService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext           context;
    google::protobuf::Empty       request;
    iamanager::v7::RootCertsInfos response;
    CertInfo                      certInfo;

    EXPECT_CALL(mCertProvider, SubscribeRootCertsListener)
        .WillOnce(Invoke([&certInfo](iamclient::CertKeyListenerItf& listener) {
            listener.OnCertKeyChanged(certInfo);

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mCertProvider, UnsubscribeListener).WillOnce(Return(ErrorEnum::eFailed));

    auto reader = clientStub->SubscribeRootCertsChanged(&context, request);

    ASSERT_TRUE(reader->Read(&response));

    mPublicMessageHandler.Close();

    EXPECT_FALSE(reader->Read(&response));
    EXPECT_FALSE(reader->Finish().ok());
}

TEST_F(PublicMessageHandlerTest, GetSubjectsReturnsSubjects)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicIdentityService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext     context;
    google::protobuf::Empty request;
    iamproto::Subjects      response;

    EXPECT_CALL(mIdentProvider, GetSubjects).WillOnce(Invoke([](Array<StaticString<cIDLen>>& out) {
        EXPECT_TRUE(out.PushBack("subject1").IsNone());
        EXPECT_TRUE(out.PushBack("subject2").IsNone());

        return ErrorEnum::eNone;
    }));

    const auto status = clientStub->GetSubjects(&context, request, &response);

    ASSERT_TRUE(status.ok()) << status.error_message();
    ASSERT_EQ(response.subjects_size(), 2);
    EXPECT_EQ(response.subjects(0), "subject1");
    EXPECT_EQ(response.subjects(1), "subject2");
}

TEST_F(PublicMessageHandlerTest, RegisterNodeAllowsOnlyUnprovisionedNodes)
{
    auto clientStub = CreateClientStub<iamproto::IAMPublicNodesService>();
    ASSERT_NE(clientStub, nullptr) << "Failed to create client stub";

    grpc::ClientContext context;

    auto stream = clientStub->RegisterNode(&context);
    ASSERT_NE(stream, nullptr) << "Failed to create client stream";

    iamproto::IAMOutgoingMessages nodeInfoMessage;

    nodeInfoMessage.mutable_node_info()->set_node_id("node1");
    nodeInfoMessage.mutable_node_info()->set_state(NodeState(NodeStateEnum::eUnprovisioned).ToString().CStr());

    // The second node info is processed after the first one is linked to the stream handler.
    std::promise<void> secondNodeInfoProcessed;

    EXPECT_CALL(mNodeManager, SetNodeInfo)
        .WillOnce(Invoke([](const NodeInfo& info) {
            EXPECT_EQ(info.mNodeID, "node1");
            EXPECT_TRUE(info.mIsConnected);

            return ErrorEnum::eNone;
        }))
        .WillOnce(DoAll(InvokeWithoutArgs([&secondNodeInfoProcessed]() { secondNodeInfoProcessed.set_value(); }),
            Return(ErrorEnum::eNone)));

    ASSERT_TRUE(stream->Write(nodeInfoMessage));
    ASSERT_TRUE(stream->Write(nodeInfoMessage));
    ASSERT_EQ(secondNodeInfoProcessed.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    auto handler = mNodeController.GetNodeStreamHandler("node1");
    ASSERT_NE(handler, nullptr);

    auto async = std::async(std::launch::async, [&]() {
        iamproto::IAMIncomingMessages incoming;

        ASSERT_TRUE(stream->Read(&incoming));
        ASSERT_TRUE(incoming.has_start_provisioning_request());

        // Provisioned node is not allowed on the public stream and gets unlinked before the response is handled.
        auto provisionedMessage = nodeInfoMessage;

        provisionedMessage.mutable_node_info()->set_state(NodeState(NodeStateEnum::eProvisioned).ToString().CStr());

        ASSERT_TRUE(stream->Write(provisionedMessage));

        iamproto::IAMOutgoingMessages outgoing;

        outgoing.mutable_start_provisioning_response();

        ASSERT_TRUE(stream->Write(outgoing));
    });

    iamproto::StartProvisioningRequest  request;
    iamproto::StartProvisioningResponse response;

    auto status = handler->StartProvisioning(&request, &response, std::chrono::seconds(5));

    async.wait();

    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(mNodeController.GetNodeStreamHandler("node1"), nullptr);

    EXPECT_CALL(mNodeManager, SetNodeConnected).WillRepeatedly(Return(ErrorEnum::eNone));

    stream->WritesDone();
}

} // namespace aos::iam::iamserver
