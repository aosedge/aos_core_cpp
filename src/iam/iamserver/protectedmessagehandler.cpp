/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <memory>

#include <core/common/crypto/itf/x509.hpp>
#include <core/common/tools/logger.hpp>
#include <core/common/tools/string.hpp>
#include <core/iam/certhandler/certhandler.hpp>

#include <common/pbconvert/common.hpp>
#include <common/pbconvert/iam.hpp>
#include <common/utils/cryptohelper.hpp>

#include "protectedmessagehandler.hpp"

namespace aos::iam::iamserver {

namespace {

/***********************************************************************************************************************
 * Constants
 **********************************************************************************************************************/

const Error cStreamNotFoundError = {ErrorEnum::eNotFound, "stream not found"}; // NOSONAR cpp:M23_388 - error object

} // namespace

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

Error ProtectedMessageHandler::Init(NodeController& nodeController, iamclient::IdentProviderItf& identProvider,
    iam::permhandler::PermHandlerItf& permHandler, iam::currentnode::CurrentNodeHandlerItf& currentNodeHandler,
    iam::nodemanager::NodeManagerItf& nodeManager, iamclient::CertProviderItf& certProvider,
    iam::provisionmanager::ProvisionManagerItf& provisionManager, crypto::CertLoaderItf& certLoader,
    bool provisioningMode)
{
    LOG_DBG() << "Init message handler: handler=protected";

    mProvisionManager = &provisionManager;
    mCertLoader       = &certLoader;
    mProvisioningMode = provisioningMode;

    return PublicMessageHandler::Init(
        nodeController, identProvider, permHandler, currentNodeHandler, nodeManager, certProvider);
}

// cppcheck-suppress duplInheritedMember
void ProtectedMessageHandler::RegisterServices(grpc::ServerBuilder& builder)
{
    LOG_DBG() << "Register services: handler=protected";

    PublicMessageHandler::RegisterServices(builder);

    if (GetPermHandler() != nullptr) {
        (void)builder.RegisterService(static_cast<iamproto::IAMPermissionsService::Service*>(this));
    }

    if (GetNodeInfo().IsMainNode()) {
        (void)builder.RegisterService(static_cast<iamproto::IAMCertificateService::Service*>(this));
        (void)builder.RegisterService(static_cast<iamproto::IAMProvisioningService::Service*>(this));
        (void)builder.RegisterService(static_cast<iamproto::IAMNodesService::Service*>(this));

        return;
    }

    if (mProvisioningMode) {
        LOG_DBG() << "Register provisioning service";

        (void)builder.RegisterService(static_cast<iamproto::IAMCertificateService::Service*>(this));
        (void)builder.RegisterService(static_cast<iamproto::IAMProvisioningService::Service*>(this));
    }
}

// cppcheck-suppress duplInheritedMember
void ProtectedMessageHandler::Close()
{
    LOG_DBG() << "Close message handler: handler=protected";

    PublicMessageHandler::Close();
}

/***********************************************************************************************************************
 * Private
 **********************************************************************************************************************/

Error ProtectedMessageHandler::CheckProvisioningAllowed()
{
    auto nodeInfo = std::make_unique<NodeInfo>();

    if (auto err = GetCurrentNodeHandler()->GetCurrentNodeInfo(*nodeInfo); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (nodeInfo->mState != NodeStateEnum::eUnprovisioned) {
        return AOS_ERROR_WRAP(Error(ErrorEnum::eWrongState, "provisioning is allowed only in unprovisioned state"));
    }

    return ErrorEnum::eNone;
}

/***********************************************************************************************************************
 * IAMPublicNodesService implementation
 **********************************************************************************************************************/

grpc::Status ProtectedMessageHandler::RegisterNode(grpc::ServerContext*                     context,
    grpc::ServerReaderWriter<iamproto::IAMIncomingMessages, iamproto::IAMOutgoingMessages>* stream)
{
    LOG_DBG() << "Process register node: handler=protected";

    return GetNodeController()->HandleRegisterNodeStream(stream, context, GetNodeManager(), false);
}

/***********************************************************************************************************************
 * IAMNodesService implementation
 **********************************************************************************************************************/

grpc::Status ProtectedMessageHandler::PauseNode([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::PauseNodeRequest* request, iamproto::PauseNodeResponse* response)
{
    const auto& nodeID = request->node_id();

    LOG_DBG() << "Process pause node: nodeID=" << nodeID.c_str();

    if (!ProcessOnThisNode(nodeID)) {
        if (auto status = ForwardRequest([&]() {
                auto handler = GetNodeController()->GetNodeStreamHandler(nodeID);
                if (!handler) {
                    return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
                }

                return handler->PauseNode(request, response, cDefaultTimeout);
            });
            !status.ok()) {
            return status;
        }
    }

    if (auto err = SetNodeState(nodeID, NodeStateEnum::ePaused); !err.IsNone()) {
        LOG_ERR() << "Set node state failed: error=" << err;

        common::pbconvert::SetErrorInfo(err, *response);
    }

    return grpc::Status::OK;
}

grpc::Status ProtectedMessageHandler::ResumeNode([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::ResumeNodeRequest* request, iamproto::ResumeNodeResponse* response)
{
    const auto& nodeID = request->node_id();

    LOG_DBG() << "Process resume node: nodeID=" << nodeID.c_str();

    if (!ProcessOnThisNode(nodeID)) {
        if (auto status = ForwardRequest([&]() {
                auto handler = GetNodeController()->GetNodeStreamHandler(nodeID);
                if (!handler) {
                    return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
                }

                return handler->ResumeNode(request, response, cDefaultTimeout);
            });
            !status.ok()) {
            return status;
        }
    }

    if (auto err = SetNodeState(nodeID, NodeStateEnum::eAttached); !err.IsNone()) {
        LOG_ERR() << "Set node state failed: error=" << err;

        common::pbconvert::SetErrorInfo(err, *response);
    }

    return grpc::Status::OK;
}

/***********************************************************************************************************************
 * IAMProvisioningService implementation
 **********************************************************************************************************************/

grpc::Status ProtectedMessageHandler::GetCertKeyStorageIDs([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::GetCertKeyStorageIDsRequest* request, iamproto::CertKeyStorageIDs* response)
{
    const auto& nodeID = request->node_id();

    LOG_DBG() << "Process get cert key storage IDs: nodeID=" << nodeID.c_str();

    if (!ProcessOnThisNode(nodeID)) {
        return ForwardRequest([&]() {
            auto handler = GetNodeController()->GetNodeStreamHandler(nodeID);
            if (!handler) {
                return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
            }

            return handler->GetCertKeyStorageIDs(request, response, cDefaultTimeout);
        });
    }

    Error                             err;
    iam::provisionmanager::StorageIDs storageIDs;

    Tie(storageIDs, err) = mProvisionManager->GetCertKeyStorageIDs();
    if (!err.IsNone()) {
        LOG_ERR() << "Get certificate types error: " << AOS_ERROR_WRAP(err);

        return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
    }

    for (const auto& type : storageIDs) {
        response->add_storage_ids(type.CStr());
    }

    return grpc::Status::OK;
}

grpc::Status ProtectedMessageHandler::StartProvisioning([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::StartProvisioningRequest* request, iamproto::StartProvisioningResponse* response)
{
    const auto& nodeID = request->node_id();

    LOG_DBG() << "Process start provisioning request: nodeID=" << nodeID.c_str();

    if (!ProcessOnThisNode(nodeID)) {
        return ForwardRequest([&]() {
            auto handler = GetNodeController()->GetNodeStreamHandler(nodeID);
            if (!handler) {
                return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
            }

            return handler->StartProvisioning(request, response, cProvisioningTimeout);
        });
    }

    if (auto err = CheckProvisioningAllowed(); !err.IsNone()) {
        LOG_ERR() << "Start provisioning failed" << Log::Field(err);

        common::pbconvert::SetErrorInfo(err, *response);

        return grpc::Status::OK;
    }

    if (auto err = mProvisionManager->StartProvisioning(request->password().c_str()); !err.IsNone()) {
        LOG_ERR() << "Start provisioning error: error=" << err;

        common::pbconvert::SetErrorInfo(err, *response);
    }

    return grpc::Status::OK;
}

grpc::Status ProtectedMessageHandler::FinishProvisioning([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::FinishProvisioningRequest* request, iamproto::FinishProvisioningResponse* response)
{
    const auto& nodeID = request->node_id();

    LOG_DBG() << "Process finish provisioning request: nodeID=" << nodeID.c_str();

    if (!ProcessOnThisNode(nodeID)) {
        return ForwardRequest([&]() {
            auto handler = GetNodeController()->GetNodeStreamHandler(nodeID);
            if (!handler) {
                return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
            }

            return handler->FinishProvisioning(request, response, cProvisioningTimeout);
        });
    }

    if (auto err = CheckProvisioningAllowed(); !err.IsNone()) {
        LOG_ERR() << "Finish provisioning failed" << Log::Field(err);

        common::pbconvert::SetErrorInfo(err, *response);

        return grpc::Status::OK;
    }

    if (auto err = mProvisionManager->FinishProvisioning(request->password().c_str()); !err.IsNone()) {
        LOG_ERR() << "Finish provisioning failed: error=" << err;

        common::pbconvert::SetErrorInfo(err, *response);

        return grpc::Status::OK;
    }

    StaticString<cIDLen> systemID;

    if (auto err = mProvisionManager->GetSystemID(systemID); !err.IsNone()) {
        LOG_ERR() << "Get system ID failed: error=" << err;

        common::pbconvert::SetErrorInfo(err, *response);

        return grpc::Status::OK;
    }

    // Unit membership is defined only by the system ID in the node certificates.
    const NodeState state = systemID.IsEmpty() ? NodeStateEnum::eProvisioned : NodeStateEnum::eAttached;

    LOG_INF() << "Provisioning finished" << Log::Field("nodeID", nodeID.c_str()) << Log::Field("state", state)
              << Log::Field("systemID", systemID);

    if (auto err = SetNodeState(nodeID, state); !err.IsNone()) {
        LOG_ERR() << "Set node state failed: error=" << err;

        common::pbconvert::SetErrorInfo(err, *response);
    }

    return grpc::Status::OK;
}

grpc::Status ProtectedMessageHandler::Deprovision([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::DeprovisionRequest* request, iamproto::DeprovisionResponse* response)
{
    const auto& nodeID = request->node_id();

    LOG_DBG() << "Process deprovision request: nodeID=" << nodeID.c_str();

    if (!ProcessOnThisNode(nodeID)) {
        if (auto status = ForwardRequest([&]() {
                auto handler = GetNodeController()->GetNodeStreamHandler(nodeID);
                if (!handler) {
                    return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
                }

                return handler->Deprovision(request, response, cProvisioningTimeout);
            });
            !status.ok()) {
            return status;
        }
    } else {
        if (auto err = mProvisionManager->Deprovision(request->password().c_str()); !err.IsNone()) {
            LOG_ERR() << "Deprovision failed: error=" << err;

            common::pbconvert::SetErrorInfo(err, *response);

            return grpc::Status::OK;
        }
    }

    if (auto err = SetNodeState(nodeID, NodeStateEnum::eUnprovisioned); !err.IsNone()) {
        LOG_ERR() << "Set node state failed: error=" << err;

        common::pbconvert::SetErrorInfo(err, *response);
    }

    return grpc::Status::OK;
}

/***********************************************************************************************************************
 * IAMCertificateService implementation
 **********************************************************************************************************************/

grpc::Status ProtectedMessageHandler::UpdateRootCerts([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::UpdateRootCertsRequest* request, iamproto::UpdateRootCertsResponse* response)
{
    const auto& nodeID = request->node_id();

    LOG_DBG() << "Process update root certs request" << Log::Field("nodeID", nodeID.c_str())
              << Log::Field("count", request->root_certs_size());

    response->set_node_id(nodeID);

    if (!ProcessOnThisNode(nodeID)) {
        return ForwardRequest([&]() {
            auto handler = GetNodeController()->GetNodeStreamHandler(nodeID);
            if (!handler) {
                return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
            }

            return handler->UpdateRootCerts(request, response, cDefaultTimeout);
        });
    }

    auto pemCerts  = std::make_unique<StaticArray<StaticString<crypto::cCertPEMLen>, certhandler::cCertsPerModule>>();
    auto certInfos = std::make_unique<StaticArray<CertInfo, certhandler::cCertsPerModule>>();

    for (const auto& rootCert : request->root_certs()) {
        if (auto err = pemCerts->EmplaceBack(rootCert.c_str()); !err.IsNone()) {
            LOG_ERR() << "Update root certs failed" << Log::Field(err);

            common::pbconvert::SetErrorInfo(err, *response);

            return grpc::Status::OK;
        }
    }

    if (auto err = mProvisionManager->UpdateRootCerts(*pemCerts, *certInfos); !err.IsNone()) {
        LOG_ERR() << "Update root certs failed" << Log::Field(err);

        common::pbconvert::SetErrorInfo(err, *response);

        return grpc::Status::OK;
    }

    return grpc::Status::OK;
}

grpc::Status ProtectedMessageHandler::GetRootCertsFingerprints([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::GetRootCertsFingerprintsRequest* request, iamproto::RootCertsFingerprints* response)
{
    const auto& nodeID = request->node_id();

    LOG_DBG() << "Process get root cert fingerprints" << Log::Field("nodeID", nodeID.c_str());

    response->set_node_id(nodeID);

    if (!ProcessOnThisNode(nodeID)) {
        return ForwardRequest([&]() {
            auto handler = GetNodeController()->GetNodeStreamHandler(nodeID);
            if (!handler) {
                return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
            }

            return handler->GetRootCertsFingerprints(request, response, cDefaultTimeout);
        });
    }

    auto fingerprints = std::make_unique<StaticArray<SHA256Fingerprint, crypto::cMaxNumRootCerts>>();

    if (auto err = common::utils::GetRootCertsFingerprints(*GetCertProvider(), *mCertLoader, *fingerprints);
        !err.IsNone()) {
        LOG_ERR() << "Get root cert fingerprints failed" << Log::Field(err);

        common::pbconvert::SetErrorInfo(err, *response);

        return grpc::Status::OK;
    }

    for (const auto& fingerprint : *fingerprints) {
        response->add_cert_fingerprints(fingerprint.CStr());
    }

    return grpc::Status::OK;
}

grpc::Status ProtectedMessageHandler::CreateKey([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::CreateKeyRequest* request, iamproto::CreateKeyResponse* response)
{
    const auto& nodeID    = request->node_id();
    const auto  storageID = String(request->storage_id().c_str());

    auto subject = request->subject();

    if (subject.empty()) {
        subject = nodeID;
    }

    LOG_DBG() << "Process create key request" << Log::Field("nodeID", nodeID.c_str())
              << Log::Field("storageID", storageID) << Log::Field("subject", subject.c_str());

    if (!ProcessOnThisNode(nodeID)) {
        return ForwardRequest([&]() {
            auto handler = GetNodeController()->GetNodeStreamHandler(nodeID);
            if (!handler) {
                return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
            }

            iamproto::CreateKeyRequest keyRequest = *request;

            keyRequest.set_subject(subject);

            return handler->CreateKey(&keyRequest, response, cDefaultTimeout);
        });
    }

    const auto password = String(request->password().c_str());
    auto       csr      = std::make_unique<StaticString<crypto::cCSRPEMLen>>();

    if (auto err = mProvisionManager->CreateKey(storageID, subject.c_str(), password, *csr); !err.IsNone()) {
        LOG_ERR() << "Create key failed: error=" << err;

        common::pbconvert::SetErrorInfo(err, *response);

        return grpc::Status::OK;
    }

    response->set_node_id(nodeID);
    response->set_storage_id(storageID.CStr());
    response->set_csr(csr->CStr());

    return grpc::Status::OK;
}

grpc::Status ProtectedMessageHandler::ApplyCert([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::ApplyCertRequest* request, iamproto::ApplyCertResponse* response)
{
    const auto& nodeID    = request->node_id();
    const auto  storageID = String(request->storage_id().c_str());

    LOG_DBG() << "Process apply cert request: nodeID=" << nodeID.c_str() << ", storageID=" << storageID;

    response->set_node_id(nodeID);
    response->mutable_cert_info()->set_storage_id(storageID.CStr());

    if (!ProcessOnThisNode(nodeID)) {
        return ForwardRequest([&]() {
            auto handler = GetNodeController()->GetNodeStreamHandler(nodeID);
            if (!handler) {
                return common::pbconvert::ConvertAosErrorToGrpcStatus(cStreamNotFoundError);
            }

            return handler->ApplyCert(request, response, cDefaultTimeout);
        });
    }

    const auto pemCert  = String(request->cert().c_str());
    auto       certInfo = std::make_unique<CertInfo>();

    if (auto err = mProvisionManager->ApplyCert(storageID, pemCert, *certInfo); !err.IsNone()) {
        LOG_ERR() << "Apply cert failed: error=" << err;

        common::pbconvert::SetErrorInfo(err, *response);

        return grpc::Status::OK;
    }

    Error       err;
    std::string serial;

    Tie(serial, err) = common::pbconvert::ConvertSerialToProto(certInfo->mSerial);
    if (!err.IsNone()) {
        LOG_ERR() << "Convert serial failed: error=" << err;

        common::pbconvert::SetErrorInfo(err, *response);

        return grpc::Status::OK;
    }

    response->mutable_cert_info()->set_cert_url(certInfo->mCertURL.CStr());
    response->mutable_cert_info()->set_serial(serial);

    return grpc::Status::OK;
}

/***********************************************************************************************************************
 * IAMPermissionsService implementation
 **********************************************************************************************************************/

grpc::Status ProtectedMessageHandler::RegisterInstance([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::RegisterInstanceRequest* request, iamproto::RegisterInstanceResponse* response)
{
    Error      err         = ErrorEnum::eNone;
    const auto aosInstance = common::pbconvert::ConvertToAos(request->instance());

    LOG_DBG() << "Process register instance" << Log::Field("itemID", aosInstance.mItemID)
              << Log::Field("subjectID", aosInstance.mSubjectID) << Log::Field("instance", aosInstance.mInstance);

    // Convert permissions
    auto aosPermissions = std::make_unique<StaticArray<FunctionServicePermissions, cMaxNumUpdateItems>>();

    for (const auto& [service, permissions] : request->permissions()) {
        if (err = aosPermissions->EmplaceBack(); !err.IsNone()) {
            LOG_ERR() << "Failed to push back permissions: error=" << err;

            return common::pbconvert::ConvertAosErrorToGrpcStatus(err);
        }

        FunctionServicePermissions& servicePerm = aosPermissions->Back();
        servicePerm.mName                       = service.c_str();

        for (const auto& [key, val] : permissions.permissions()) {
            if (err = servicePerm.mPermissions.PushBack({key.c_str(), val.c_str()}); !err.IsNone()) {
                LOG_ERR() << "Failed to push back permissions: error=" << err;

                return common::pbconvert::ConvertAosErrorToGrpcStatus(err);
            }
        }
    }

    StaticString<uuid::cUUIDLen> secret;

    Tie(secret, err) = GetPermHandler()->RegisterInstance(aosInstance, *aosPermissions);
    if (!err.IsNone()) {
        LOG_ERR() << "Register instance failed: error=" << err;

        return common::pbconvert::ConvertAosErrorToGrpcStatus(err);
    }

    response->set_secret(secret.CStr());

    return grpc::Status::OK;
}

grpc::Status ProtectedMessageHandler::UnregisterInstance([[maybe_unused]] grpc::ServerContext* context,
    const iamproto::UnregisterInstanceRequest* request, [[maybe_unused]] google::protobuf::Empty* response)
{
    const auto instance = common::pbconvert::ConvertToAos(request->instance());

    LOG_DBG() << "Process unregister instance" << Log::Field("serviceID", instance.mItemID)
              << Log::Field("subjectID", instance.mSubjectID) << Log::Field("instance", instance.mInstance);

    if (auto err = GetPermHandler()->UnregisterInstance(instance); !err.IsNone()) {
        LOG_ERR() << "Unregister instance failed: error=" << err;

        return common::pbconvert::ConvertAosErrorToGrpcStatus(err);
    }

    return grpc::Status::OK;
}

} // namespace aos::iam::iamserver
