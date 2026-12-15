/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_CM_SMCONTROLLER_SMHANDLER_HPP_
#define AOS_CM_SMCONTROLLER_SMHANDLER_HPP_

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <queue>
#include <thread>

#include <servicemanager/v5/servicemanager.grpc.pb.h>

#include <common/utils/syncmessagesender.hpp>
#include <core/cm/alerts/itf/receiver.hpp>
#include <core/cm/launcher/itf/instancestatusreceiver.hpp>
#include <core/cm/launcher/itf/sender.hpp>
#include <core/cm/monitoring/itf/receiver.hpp>
#include <core/cm/nodeinfoprovider/itf/sminforeceiver.hpp>
#include <core/cm/smcontroller/itf/sender.hpp>
#include <core/common/types/envvars.hpp>
#include <core/common/types/instance.hpp>
#include <core/common/types/log.hpp>
#include <core/common/types/network.hpp>
#include <core/common/types/unitconfig.hpp>

namespace aos::cm::smcontroller {

/**
 * Message structure for synchronous communication.
 */
struct Message {
    servicemanager::v5::SMOutgoingMessages* mOutputMessage;
    std::condition_variable                 mCondVar;
    std::mutex                              mMutex;
    bool                                    mResponseReceived {};
};

/**
 * Node connection status listener interface.
 */
class NodeConnectionStatusListenerItf {
public:
    virtual ~NodeConnectionStatusListenerItf() = default;

    /**
     * Called when SM client of the node connects.
     *
     * @param nodeID node identifier.
     */
    virtual void OnNodeConnected(const String& nodeID) = 0;

    /**
     * Called when SM client of the node disconnects.
     *
     * @param nodeID node identifier.
     */
    virtual void OnNodeDisconnected(const String& nodeID) = 0;
};

/**
 * Handles communication with a specific Service Manager on a node.
 */
class SMHandler {
public:
    /**
     * Constructor.
     *
     * @param context grpc server context.
     * @param stream grpc stream.
     * @param alertsReceiver alerts receiver.
     * @param logSender log sender.
     * @param envVarsStatusSender environment variables status sender.
     * @param monitoringReceiver monitoring receiver.
     * @param instanceStatusReceiver instance status receiver.
     * @param smInfoReceiver SM info receiver.
     */
    SMHandler(grpc::ServerContext* context,
        grpc::ServerReaderWriter<servicemanager::v5::SMIncomingMessages, servicemanager::v5::SMOutgoingMessages>*
                             stream,
        alerts::ReceiverItf& alertsReceiver, SenderItf& logSender, launcher::SenderItf& envVarsStatusSender,
        monitoring::ReceiverItf& monitoringReceiver, launcher::InstanceStatusReceiverItf& instanceStatusReceiver,
        nodeinfoprovider::SMInfoReceiverItf& smInfoReceiver, NodeConnectionStatusListenerItf& connStatusListener);

    /**
     * Starts handling the node communication.
     */
    void Start();

    /**
     * Blocks until the node communication is stopped.
     */
    void Wait();

    /**
     * Stops handling the node communication.
     */
    void Stop();

    /**
     * Get the Node ID.
     *
     * @return String.
     */
    String GetNodeID() const { return mNodeID; } // NOSONAR cpp:S5912 - String serves as a view over StaticString

    /**
     * Gets node config status.
     *
     * @param status node config status.
     * @return Error code.
     */
    Error GetNodeConfigStatus(NodeConfigStatus& status);

    /**
     * Checks node config.
     *
     * @param config node config.
     * @return Error code.
     */
    Error CheckNodeConfig(const NodeConfig& config);

    /**
     * Updates node config.
     *
     * @param config node config.
     * @return Error code.
     */
    Error UpdateNodeConfig(const NodeConfig& config);

    /**
     * Requests log.
     *
     * @param log log request.
     * @return Error code.
     */
    Error RequestLog(const aos::RequestLog& log);

    /**
     * Runs the desired set of instances on the node and waits for the initial instances statuses.
     *
     * @param instances desired instances.
     * @param[out] statuses initial instances statuses.
     * @return Error code.
     */
    Error RunInstances(const Array<aos::InstanceInfo>& instances, Array<InstanceStatus>& statuses);

    /**
     * Gets average monitoring data.
     *
     * @param monitoring average monitoring data.
     * @return Error code.
     */
    Error GetAverageMonitoring(aos::monitoring::NodeMonitoringData& monitoring);

    /**
     * Sends instance status of other node.
     *
     * @param status instance status.
     * @return Error code.
     */
    Error SendInstanceStatus(const InstanceStatus& status);

    /**
     * Sends instances statuses of other nodes.
     *
     * @param statuses instances statuses.
     * @return Error code.
     */
    Error SendOtherNodesInstancesStatuses(const Array<InstanceStatus>& statuses);

    /**
     * Handles cloud connected event.
     */
    void OnConnect();

    /**
     * Handles cloud disconnected event.
     */
    void OnDisconnect();

    /**
     * Sends cloud connection status.
     *
     * @param connected connection status.
     */
    void SendCloudConnectionStatus(bool connected);

private:
    static constexpr auto cResponseTime = std::chrono::seconds(5);
    // Only the requests which don't change SM are retried: a late response may complete a later request.
    static constexpr auto cReadRequestRetry = 3;

    Error SendMessage(const servicemanager::v5::SMIncomingMessages& message);

    void ReadMessages();
    void ProcessMessages();

    Error ProcessSMInfo(const servicemanager::v5::SMInfo& smInfo);
    Error ProcessInstanceStatus(const servicemanager::v5::InstanceStatus& status);
    Error ProcessNodeInstancesStatus(const servicemanager::v5::NodeInstancesStatus& status);
    Error ProcessLogData(const servicemanager::v5::LogData& logData);
    Error ProcessInstantMonitoring(const servicemanager::v5::InstantMonitoring& monitoring);
    Error ProcessAlert(const servicemanager::v5::Alert& alert);

    grpc::ServerContext* mContext {};
    grpc::ServerReaderWriter<servicemanager::v5::SMIncomingMessages, servicemanager::v5::SMOutgoingMessages>*
        mStream {};
    common::utils::SyncMessageSender<servicemanager::v5::SMIncomingMessages, servicemanager::v5::SMOutgoingMessages>
        mSyncMessageSender;

    alerts::ReceiverItf*                 mAlertsReceiver {};
    SenderItf*                           mLogSender {};
    launcher::SenderItf*                 mEnvVarsStatusSender {};
    monitoring::ReceiverItf*             mMonitoringReceiver {};
    launcher::InstanceStatusReceiverItf* mInstanceStatusReceiver {};
    nodeinfoprovider::SMInfoReceiverItf* mSMInfoReceiver {};
    NodeConnectionStatusListenerItf*     mConnStatusListener {};

    std::mutex                                         mMutex;
    std::mutex                                         mWriteMutex;
    std::condition_variable                            mCondVar;
    std::thread                                        mReadThread;
    std::thread                                        mMessageThread;
    bool                                               mStopProcessing {};
    std::queue<servicemanager::v5::SMOutgoingMessages> mMessageQueue;

    StaticString<cIDLen> mNodeID;
};

} // namespace aos::cm::smcontroller

#endif
