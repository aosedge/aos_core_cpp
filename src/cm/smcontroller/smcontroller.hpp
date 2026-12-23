/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_CM_SMCONTROLLER_SMCONTROLLER_HPP_
#define AOS_CM_SMCONTROLLER_SMCONTROLLER_HPP_

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <unordered_map>

#include <grpcpp/server.h>
#include <servicemanager/v5/network.grpc.pb.h>
#include <servicemanager/v5/servicemanager.grpc.pb.h>

#include <core/cm/launcher/itf/envvarhandler.hpp>
#include <core/cm/launcher/itf/instancerunner.hpp>
#include <core/cm/launcher/itf/monitoringprovider.hpp>
#include <core/cm/nodeinfoprovider/itf/sminforeceiver.hpp>
#include <core/cm/smcontroller/itf/logprovider.hpp>
#include <core/cm/smcontroller/itf/smcontroller.hpp>
#include <core/cm/statushandler/itf/sender.hpp>
#include <core/cm/unitconfig/itf/nodeconfighandler.hpp>
#include <core/common/cloudconnection/itf/cloudconnection.hpp>
#include <core/common/crypto/itf/certloader.hpp>
#include <core/common/iamclient/itf/certprovider.hpp>
#include <core/common/imagemanager/itf/blobinfoprovider.hpp>
#include <core/common/networkmanager/itf/networkprovider.hpp>
#include <core/common/networkmanager/itf/pendingupdatehandler.hpp>
#include <core/common/tools/timer.hpp>

#include <cm/networkmanager/itf/updatesubscriptionlistener.hpp>

#include "config.hpp"
#include "smhandler.hpp"

namespace aos::cm::smcontroller {

/**
 * Service Manager Controller.
 */
class SMController : public SMControllerItf,
                     public aos::networkmanager::PendingUpdateHandlerItf,
                     public cm::statushandler::SenderItf,
                     private cloudconnection::ConnectionListenerItf,
                     private NodeConnectionStatusListenerItf,
                     private aos::iamclient::CertKeyListenerItf,
                     private servicemanager::v5::SMService::Service,
                     private servicemanager::v5::NetworkService::Service {
public:
    /**
     * Initializes the SM controller.
     *
     * @param config configuration.
     * @param cloudConnection cloud connection.
     * @param certProvider certificate provider.
     * @param certLoader certificate loader.
     * @param cryptoProvider crypto provider.
     * @param blobInfoProvider blob info provider.
     * @param alertsReceiver alerts receiver.
     * @param logSender log sender.
     * @param envVarsStatusSender env vars status sender.
     * @param monitoringReceiver monitoring receiver.
     * @param instanceStatusReceiver instance status receiver.
     * @param statusHandler instances status handler.
     * @param smInfoReceiver SM info receiver.
     * @param networkProvider network provider.
     * @param updateSubscriptionListener network update subscription listener.
     * @param insecureConn true if insecure connection is used.
     * @return Error.
     */
    Error Init(const Config& config, cloudconnection::CloudConnectionItf& cloudConnection,
        aos::iamclient::CertProviderItf& certProvider, crypto::CertLoaderItf& certLoader,
        crypto::x509::ProviderItf& cryptoProvider, common::imagemanager::BlobInfoProviderItf& blobInfoProvider,
        alerts::ReceiverItf& alertsReceiver, smcontroller::SenderItf& logSender,
        launcher::SenderItf& envVarsStatusSender, monitoring::ReceiverItf& monitoringReceiver,
        launcher::InstanceStatusReceiverItf& instanceStatusReceiver, aos::statushandler::HandlerItf& statusHandler,
        nodeinfoprovider::SMInfoReceiverItf& smInfoReceiver, aos::networkmanager::NetworkProviderItf& networkProvider,
        cm::networkmanager::UpdateSubscriptionListenerItf& updateSubscriptionListener, bool insecureConn = false);

    /**
     * Starts the SM controller.
     *
     * @return Error.
     */
    Error Start();

    /**
     * Stops the SM controller.
     *
     * @return Error.
     */
    Error Stop();

    //
    // NodeConfigHandlerItf interface methods
    //

    /**
     * Checks node config.
     *
     * @param nodeID Node ID.
     * @param config Node config.
     * @return Error.
     */
    Error CheckNodeConfig(const String& nodeID, const NodeConfig& config) override;

    /**
     * Updates node config.
     *
     * @param nodeID Node ID.
     * @param config Node config.
     * @return Error.
     */
    Error UpdateNodeConfig(const String& nodeID, const NodeConfig& config) override;

    /**
     * Returns node config status.
     *
     * @param nodeID Node ID.
     * @param status Node config status.
     * @return Error.
     */
    Error GetNodeConfigStatus(const String& nodeID, NodeConfigStatus& status) override;

    //
    // LogProviderItf interface methods
    //

    /**
     * Requests log.
     *
     * @param log log request.
     * @return Error.
     */
    Error RequestLog(const aos::RequestLog& log) override;

    //
    // InstanceRunnerItf interface methods
    //

    /**
     * Runs the desired set of instances on specified node.
     *
     * @param nodeID Node ID.
     * @param instances desired node instances.
     * @param[out] statuses initial instances statuses.
     * @return Error.
     */
    Error RunInstances(
        const String& nodeID, const Array<aos::InstanceInfo>& instances, Array<InstanceStatus>& statuses) override;

    //
    // MonitoringProviderItf interface methods
    //

    /**
     * Returns monitoring data for a node.
     *
     * @param nodeID Node ID.
     * @param monitoring Monitoring data.
     * @return Error.
     */
    Error GetAverageMonitoring(const String& nodeID, aos::monitoring::NodeMonitoringData& monitoring) override;

    //
    // PendingUpdateHandlerItf interface methods
    //

    /**
     * Called when pending firewall rules are resolved for an instance.
     *
     * @param nodeID node ID where the instance resides.
     * @param update pending firewall update.
     */
    void OnPendingFirewallUpdate(
        const String& nodeID, const aos::networkmanager::PendingFirewallUpdate& update) override;

    /**
     * Called when the set of networks of the unit changes and the node must be notified.
     *
     * @param nodeID node ID to notify.
     * @param networkIDs IDs of the unit networks.
     */
    void OnUnitNetworksUpdate(const String& nodeID, const Array<StaticString<cIDLen>>& networkIDs) override;

    //
    // cm::statushandler::SenderItf interface methods
    //

    /**
     * Sends instance status to the specified node.
     *
     * @param targetNodeID node ID to send the status to.
     * @param status instance status.
     * @return Error.
     */
    Error SendInstanceStatus(const String& targetNodeID, const InstanceStatus& status) override;

    /**
     * Sends instances statuses of a node to the specified node.
     *
     * @param targetNodeID node ID to send the statuses to.
     * @param nodeID node ID the statuses belong to, empty for the list of unassigned instances.
     * @param statuses instances statuses.
     * @return Error.
     */
    Error SendNodeInstancesStatuses(
        const String& targetNodeID, const String& nodeID, const Array<InstanceStatus>& statuses) override;

private:
    static constexpr Duration cReconnectRetryTimeout = Time::cSeconds * 10;

    //
    // ConnectionListenerItf interface methods
    //

    void OnConnect() override;
    void OnDisconnect() override;

    //
    // SMService::Service GRPC service methods
    //

    grpc::Status RegisterSM(grpc::ServerContext* context,
        grpc::ServerReaderWriter<servicemanager::v5::SMIncomingMessages, servicemanager::v5::SMOutgoingMessages>*
            stream) override;

    grpc::Status GetBlobsInfo(grpc::ServerContext* context, const servicemanager::v5::BlobsInfoRequest* request,
        servicemanager::v5::BlobInfo* response) override;

    //
    // NetworkService::Service GRPC service methods
    //

    grpc::Status GetNodeNetworkParams(grpc::ServerContext*     context,
        const servicemanager::v5::GetNodeNetworkParamsRequest* request,
        servicemanager::v5::GetNodeNetworkParamsResponse*      response) override;

    grpc::Status AllocateInstanceNetwork(grpc::ServerContext*     context,
        const servicemanager::v5::AllocateInstanceNetworkRequest* request,
        servicemanager::v5::AllocateInstanceNetworkResponse*      response) override;

    grpc::Status ReleaseInstanceNetwork(grpc::ServerContext*     context,
        const servicemanager::v5::ReleaseInstanceNetworkRequest* request,
        servicemanager::v5::ReleaseInstanceNetworkResponse*      response) override;

    grpc::Status ReleaseNodeNetwork(grpc::ServerContext*     context,
        const servicemanager::v5::ReleaseNodeNetworkRequest* request,
        servicemanager::v5::ReleaseNodeNetworkResponse*      response) override;

    grpc::Status SubscribeInstanceNetworkUpdates(grpc::ServerContext*              context,
        const servicemanager::v5::SubscribeInstanceNetworkUpdatesRequest*          request,
        grpc::ServerWriter<servicemanager::v5::InstanceNetworkUpdateNotification>* writer) override;

    grpc::Status SyncNetworkState(grpc::ServerContext*     context,
        const servicemanager::v5::SyncNetworkStateRequest* request,
        servicemanager::v5::SyncNetworkStateResponse*      response) override;

    // iamclient::CertKeyListenerItf interface
    void OnCertKeyChanged(const CertInfo& info) override;

    // NodeConnectionStatusListenerItf interface
    void OnNodeConnected(const String& nodeID) override;
    void OnNodeDisconnected(const String& nodeID) override;

    static constexpr auto cStreamPollInterval  = std::chrono::seconds(1);
    static constexpr auto cServerShutdownDelay = std::chrono::seconds(5);

    SMHandler*                 FindNode(const String& nodeID);
    std::shared_ptr<SMHandler> FindLastNodeHandler(const String& nodeID);

    Error                     CreateServerCredentials();
    RetWithError<std::string> CorrectAddress(const std::string& addr) const;
    Error                     StartServer();
    Error                     StopServer();
    Error                     RestartServer();
    void                      ScheduleRestart();
    void                      OnRestartTimer();

    Config                                             mConfig {};
    cloudconnection::CloudConnectionItf*               mCloudConnection {};
    crypto::CertLoaderItf*                             mCertLoader {};
    crypto::x509::ProviderItf*                         mCryptoProvider {};
    aos::iamclient::CertProviderItf*                   mCertProvider {};
    common::imagemanager::BlobInfoProviderItf*         mBlobInfoProvider {};
    alerts::ReceiverItf*                               mAlertsReceiver {};
    smcontroller::SenderItf*                           mLogSender {};
    launcher::SenderItf*                               mEnvVarsStatusSender {};
    monitoring::ReceiverItf*                           mMonitoringReceiver {};
    launcher::InstanceStatusReceiverItf*               mInstanceStatusReceiver {};
    aos::statushandler::HandlerItf*                    mStatusHandler {};
    nodeinfoprovider::SMInfoReceiverItf*               mSMInfoReceiver {};
    aos::networkmanager::NetworkProviderItf*           mNetworkProvider {};
    cm::networkmanager::UpdateSubscriptionListenerItf* mUpdateSubscriptionListener {};
    bool                                               mInsecureConn {};

    std::unique_ptr<grpc::Server>            mServer;
    std::mutex                               mMutex;
    std::condition_variable                  mAllNodesDisconnectedCV;
    std::shared_ptr<grpc::ServerCredentials> mCredentials;

    std::vector<std::shared_ptr<SMHandler>> mSMHandlers;

    aos::Timer mReconnectTimer {};

    // Stream writers for SubscribeInstanceNetworkUpdates per nodeID
    struct NetworkUpdateStream {
        grpc::ServerContext*                                                       mContext {};
        grpc::ServerWriter<servicemanager::v5::InstanceNetworkUpdateNotification>* mWriter {};
    };

    std::mutex                                           mSubscriptionMutex;
    std::mutex                                           mStreamMutex;
    std::condition_variable                              mStreamCV;
    std::unordered_map<std::string, NetworkUpdateStream> mNetworkUpdateStreams;
};

} // namespace aos::cm::smcontroller

#endif
