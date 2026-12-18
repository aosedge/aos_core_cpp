/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_IAM_IAMSERVER_PROTECTEDMESSAGEHANDLER_HPP_
#define AOS_IAM_IAMSERVER_PROTECTEDMESSAGEHANDLER_HPP_

#include <array>
#include <chrono>
#include <string>

#include <grpcpp/server_builder.h>

#include <core/common/crypto/itf/certloader.hpp>
#include <core/common/iamclient/itf/identprovider.hpp>
#include <core/iam/certhandler/certhandler.hpp>
#include <core/iam/permhandler/itf/permhandler.hpp>
#include <core/iam/provisionmanager/provisionmanager.hpp>

#include <iamanager/v7/iamanager.grpc.pb.h>

#include <iam/config/config.hpp>

#include "nodecontroller.hpp"
#include "publicmessagehandler.hpp"

namespace aos::iam::iamserver {

/**
 * Protected message handler. Responsible for handling protected IAM services.
 */
class ProtectedMessageHandler :
    // public services
    public PublicMessageHandler,
    // protected services
    private iamproto::IAMNodesService::Service,
    private iamproto::IAMProvisioningService::Service,
    private iamproto::IAMCertificateService::Service,
    private iamproto::IAMPermissionsService::Service {
public:
    /**
     * Initializes protected message handler instance.
     *
     * @param nodeController node controller.
     * @param identProvider identification provider.
     * @param permHandler permission handler.
     * @param currentNodeHandler current node handler.
     * @param nodeManager node manager.
     * @param certProvider certificate provider.
     * @param provisionManager provision manager.
     * @param certLoader certificate loader.
     * @param provisioningMode flag indicating whether provisioning mode is active.
     */
    Error Init(NodeController& nodeController, aos::iamclient::IdentProviderItf& identProvider, // NOSONAR cpp:S1242
        iam::permhandler::PermHandlerItf& permHandler, iam::currentnode::CurrentNodeHandlerItf& currentNodeHandler,
        iam::nodemanager::NodeManagerItf& nodeManager, aos::iamclient::CertProviderItf& certProvider,
        iam::provisionmanager::ProvisionManagerItf& provisionManager, crypto::CertLoaderItf& certLoader,
        bool provisioningMode);

    /**
     * Registers grpc services.
     *
     * @param builder server builder.
     */
    // cppcheck-suppress duplInheritedMember
    void RegisterServices(grpc::ServerBuilder& builder); // NOSONAR cpp:S1242 - extends the public handler

    // iamclient::NodeInfoListenerItf interface
    using PublicMessageHandler::OnNodeInfoChanged;

    // identhandler::SubjectsObserverItf interface
    using PublicMessageHandler::SubjectsChanged;

    /**
     * Closes protected message handler.
     */
    // cppcheck-suppress duplInheritedMember
    void Close(); // NOSONAR cpp:S1242 - extends the public handler

private:
    static constexpr auto cDefaultTimeout      = std::chrono::minutes(1);
    static constexpr auto cProvisioningTimeout = std::chrono::minutes(5);

    Error CheckProvisioningAllowed();

    template <typename R>
    grpc::Status ForwardRequest(R request)
    {
        static const Error cForwardNotSupportedError
            = {ErrorEnum::eNotSupported, "forwarding requests to other nodes is not supported on secondary node"};

        if (!GetNodeInfo().IsMainNode()) {
            return common::pbconvert::ConvertAosErrorToGrpcStatus(cForwardNotSupportedError);
        }

        return RequestWithRetry(request);
    }

    // IAMPublicNodesService interface
    grpc::Status RegisterNode(grpc::ServerContext*                                              context,
        grpc::ServerReaderWriter<iamproto::IAMIncomingMessages, iamproto::IAMOutgoingMessages>* stream) override;

    // IAMNodesService interface
    grpc::Status PauseNode(grpc::ServerContext* context, const iamproto::PauseNodeRequest* request,
        iamproto::PauseNodeResponse* response) override;
    grpc::Status ResumeNode(grpc::ServerContext* context, const iamproto::ResumeNodeRequest* request,
        iamproto::ResumeNodeResponse* response) override;

    // IAMProvisioningService interface
    grpc::Status GetCertKeyStorageIDs(grpc::ServerContext* context,
        const iamproto::GetCertKeyStorageIDsRequest* request, iamproto::CertKeyStorageIDs* response) override;
    grpc::Status StartProvisioning(grpc::ServerContext* context, const iamproto::StartProvisioningRequest* request,
        iamproto::StartProvisioningResponse* response) override;
    grpc::Status FinishProvisioning(grpc::ServerContext* context, const iamproto::FinishProvisioningRequest* request,
        iamproto::FinishProvisioningResponse* response) override;
    grpc::Status Deprovision(grpc::ServerContext* context, const iamproto::DeprovisionRequest* request,
        iamproto::DeprovisionResponse* response) override;

    // IAMCertificateService interface
    grpc::Status UpdateRootCerts(grpc::ServerContext* context, const iamproto::UpdateRootCertsRequest* request,
        iamproto::UpdateRootCertsResponse* response) override;
    grpc::Status GetRootCertsFingerprints(grpc::ServerContext* context,
        const iamproto::GetRootCertsFingerprintsRequest* request, iamproto::RootCertsFingerprints* response) override;
    grpc::Status CreateKey(grpc::ServerContext* context, const iamproto::CreateKeyRequest* request,
        iamproto::CreateKeyResponse* response) override;
    grpc::Status ApplyCert(grpc::ServerContext* context, const iamproto::ApplyCertRequest* request,
        iamproto::ApplyCertResponse* response) override;

    // IAMPermissionsService interface
    grpc::Status RegisterInstance(grpc::ServerContext* context, const iamproto::RegisterInstanceRequest* request,
        iamproto::RegisterInstanceResponse* response) override;
    grpc::Status UnregisterInstance(grpc::ServerContext* context, const iamproto::UnregisterInstanceRequest* request,
        google::protobuf::Empty* response) override;

    iam::provisionmanager::ProvisionManagerItf* mProvisionManager = nullptr;
    crypto::CertLoaderItf*                      mCertLoader       = nullptr;
    bool                                        mProvisioningMode = false;
};

} // namespace aos::iam::iamserver

#endif
