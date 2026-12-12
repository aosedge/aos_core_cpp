/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_IAM_IAMSERVER_IAMSERVER_HPP_
#define AOS_IAM_IAMSERVER_IAMSERVER_HPP_

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include <grpcpp/server_builder.h>

#include <core/common/crypto/itf/certloader.hpp>
#include <core/common/iamclient/itf/certprovider.hpp>
#include <core/common/iamclient/itf/identprovider.hpp>
#include <core/iam/certhandler/certhandler.hpp>
#include <core/iam/permhandler/itf/permhandler.hpp>
#include <core/iam/provisionmanager/provisionmanager.hpp>

#include <iamanager/v7/iamanager.grpc.pb.h>

#include <iam/config/config.hpp>
#include <iam/database/database.hpp>

#include "protectedmessagehandler.hpp"
#include "publicmessagehandler.hpp"

namespace aos::iam::iamserver {

/**
 * IAM GRPC server
 */
class IAMServer : public aos::iamclient::NodeInfoListenerItf,
                  public aos::iamclient::SubjectsListenerItf,
                  public provisionmanager::ProvisionManagerCallbackItf,
                  private aos::iamclient::CertKeyListenerItf {
public:
    /**
     * Constructor.
     */
    IAMServer() = default;

    /**
     * Initializes IAM server instance.
     *
     * @param config server configuration.
     * @param certHandler certificate handler.
     * @param identProvider identification provider.
     * @param permHandler permission handler.
     * @param certProvider certificate provider.
     * @param certLoader certificate loader.
     * @param currentNodeHandler current node handler.
     * @param nodeManager node manager.
     * @param cryptoProvider crypto provider.
     * @param provisionManager provision manager.
     * @param database IAM database.
     * @param provisioningMode flag indicating whether provisioning mode is active.
     */
    Error Init(const config::IAMServerConfig& config, certhandler::CertHandlerItf& certHandler,
        aos::iamclient::IdentProviderItf& identProvider, permhandler::PermHandlerItf& permHandler,
        crypto::CertLoaderItf& certLoader, crypto::x509::ProviderItf& cryptoProvider,
        currentnode::CurrentNodeHandlerItf& currentNodeHandler, nodemanager::NodeManagerItf& nodeManager,
        aos::iamclient::CertProviderItf& certProvider, provisionmanager::ProvisionManagerItf& provisionManager,
        database::Database& database, bool provisioningMode);

    /**
     * Starts IAM server.
     *
     * @returns Error.
     */
    Error Start();

    /**
     * Stops IAM server.
     *
     * @returns Error.
     */
    Error Stop();

    /**
     * Called when provisioning starts.
     *
     * @param password password.
     * @returns Error.
     */
    Error OnStartProvisioning(const String& password) override;

    /**
     * Called when provisioning finishes.
     *
     * @param password password.
     * @returns Error.
     */
    Error OnFinishProvisioning(const String& password) override;

    /**
     * Called on deprovisioning.
     *
     * @param password password.
     * @returns Error.
     */
    Error OnDeprovision(const String& password) override;

    /**
     * Called on disk encryption.
     *
     * @param password password.
     * @returns Error.
     */
    Error OnEncryptDisk(const String& password) override;

    /**
     * Node info change notification.
     *
     * @param info node info.
     */
    void OnNodeInfoChanged(const NodeInfo& info) override;

private:
    // identhandler::SubjectsObserverItf interface
    void SubjectsChanged(const Array<StaticString<cIDLen>>& subjects) override;

    // certhandler::CertReceiverItf interface
    void OnCertKeyChanged(const CertInfo& info) override;

    // creating routines
    void CreatePublicServer(const std::string& addr, const std::shared_ptr<grpc::ServerCredentials>& credentials);
    void CreateProtectedServer(const std::string& addr, const std::shared_ptr<grpc::ServerCredentials>& credentials);

    config::IAMServerConfig      mConfig         = {};
    crypto::CertLoaderItf*       mCertLoader     = nullptr;
    crypto::x509::ProviderItf*   mCryptoProvider = nullptr;
    certhandler::CertHandlerItf* mCertHandler    = nullptr;
    database::Database*          mDatabase       = nullptr;

    NodeController                           mNodeController;
    PublicMessageHandler                     mPublicMessageHandler;
    ProtectedMessageHandler                  mProtectedMessageHandler;
    std::unique_ptr<grpc::Server>            mPublicServer;
    std::unique_ptr<grpc::Server>            mProtectedServer;
    std::shared_ptr<grpc::ServerCredentials> mPublicCred;
    std::shared_ptr<grpc::ServerCredentials> mProtectedCred;

    std::atomic<bool> mIsStarted = false;
    std::future<void> mCertChangedResult;

    bool mProvisioningMode {};

    std::atomic_bool mIsProvisioningInProgress {false};
};

} // namespace aos::iam::iamserver

#endif
