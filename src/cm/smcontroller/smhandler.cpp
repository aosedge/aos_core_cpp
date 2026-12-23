/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <algorithm>

#include <core/common/tools/logger.hpp>

#include <common/pbconvert/sm.hpp>
#include <common/utils/exception.hpp>

#include "smhandler.hpp"

namespace aos::cm::smcontroller {

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

SMHandler::SMHandler(grpc::ServerContext*                                                                     context,
    grpc::ServerReaderWriter<servicemanager::v5::SMIncomingMessages, servicemanager::v5::SMOutgoingMessages>* stream,
    alerts::ReceiverItf& alertsReceiver, SenderItf& logSender, launcher::SenderItf& envVarsStatusSender,
    monitoring::ReceiverItf& monitoringReceiver, launcher::InstanceStatusReceiverItf& instanceStatusReceiver,
    aos::statushandler::HandlerItf& statusHandler, nodeinfoprovider::SMInfoReceiverItf& smInfoReceiver,
    NodeConnectionStatusListenerItf& connStatusListener)
    : mContext(context)
    , mStream(stream)
    , mAlertsReceiver(&alertsReceiver)
    , mLogSender(&logSender)
    , mEnvVarsStatusSender(&envVarsStatusSender)
    , mMonitoringReceiver(&monitoringReceiver)
    , mInstanceStatusReceiver(&instanceStatusReceiver)
    , mStatusHandler(&statusHandler)
    , mSMInfoReceiver(&smInfoReceiver)
    , mConnStatusListener(&connStatusListener)
{
}

void SMHandler::Start()
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Start SM handler";

    mStopProcessing = false;

    mSyncMessageSender.Init(mStream, mWriteMutex, cResponseTime);
    mSyncMessageSender.RegisterResponseHandler(
        [](const servicemanager::v5::SMOutgoingMessages& msg) { return msg.has_node_config_status(); },
        [](const servicemanager::v5::SMOutgoingMessages& src, servicemanager::v5::SMOutgoingMessages& dst) {
            dst.mutable_node_config_status()->CopyFrom(src.node_config_status());
        });
    mSyncMessageSender.RegisterResponseHandler(
        [](const servicemanager::v5::SMOutgoingMessages& msg) { return msg.has_average_monitoring(); },
        [](const servicemanager::v5::SMOutgoingMessages& src, servicemanager::v5::SMOutgoingMessages& dst) {
            dst.mutable_average_monitoring()->CopyFrom(src.average_monitoring());
        });
    mSyncMessageSender.RegisterResponseHandler(
        [](const servicemanager::v5::SMOutgoingMessages& msg) { return msg.has_run_instances_response(); },
        [](const servicemanager::v5::SMOutgoingMessages& src, servicemanager::v5::SMOutgoingMessages& dst) {
            dst.mutable_run_instances_response()->CopyFrom(src.run_instances_response());
        });

    mReadThread    = std::thread([this]() { ReadMessages(); });
    mMessageThread = std::thread([this]() { ProcessMessages(); });
}

void SMHandler::Wait()
{
    LOG_DBG() << "Wait SM handler";

    if (mReadThread.joinable()) {
        mReadThread.join();
    }

    if (mMessageThread.joinable()) {
        mMessageThread.join();
    }
}

void SMHandler::Stop()
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Stop SM handler";

    mStopProcessing = true;

    if (mContext) {
        mContext->TryCancel();
    }

    mCondVar.notify_one();
}

Error SMHandler::GetNodeConfigStatus(NodeConfigStatus& status)
{
    LOG_DBG() << "Get node configuration status" << Log::Field("nodeID", GetNodeID());

    servicemanager::v5::SMIncomingMessages inMsg;
    servicemanager::v5::SMOutgoingMessages outMsg;

    // Create a get_node_config_status request in the incoming message
    (void)inMsg.mutable_get_node_config_status();

    const auto* nodeConfigStatus = outMsg.mutable_node_config_status();

    if (auto err = mSyncMessageSender.SendSync(inMsg, outMsg); !err.IsNone()) {
        return err;
    }

    if (auto err = common::pbconvert::ConvertFromProto(*nodeConfigStatus, status); !err.IsNone()) {
        return err;
    }

    return ErrorEnum::eNone;
}

Error SMHandler::CheckNodeConfig(const NodeConfig& config)
{
    LOG_DBG() << "Check node config for node" << Log::Field("nodeID", GetNodeID());

    servicemanager::v5::SMIncomingMessages inMsg;
    servicemanager::v5::SMOutgoingMessages outMsg;

    auto* checkNodeConfig = inMsg.mutable_check_node_config();
    if (auto err = common::pbconvert::ConvertToProto(config, *checkNodeConfig); !err.IsNone()) {
        return err;
    }

    const auto* nodeConfigStatus = outMsg.mutable_node_config_status();

    if (auto err = mSyncMessageSender.SendSync(inMsg, outMsg); !err.IsNone()) {
        return err;
    }

    return common::pbconvert::ConvertFromProto(nodeConfigStatus->error());
}

Error SMHandler::UpdateNodeConfig(const NodeConfig& config)
{
    LOG_DBG() << "Update node config for node" << Log::Field("nodeID", GetNodeID());

    servicemanager::v5::SMIncomingMessages inMsg;
    servicemanager::v5::SMOutgoingMessages outMsg;

    auto* setNodeConfig = inMsg.mutable_set_node_config();
    if (auto err = common::pbconvert::ConvertToProto(config, *setNodeConfig); !err.IsNone()) {
        return err;
    }

    const auto* nodeConfigStatus = outMsg.mutable_node_config_status();

    if (auto err = mSyncMessageSender.SendSync(inMsg, outMsg); !err.IsNone()) {
        return err;
    }

    return common::pbconvert::ConvertFromProto(nodeConfigStatus->error());
}

Error SMHandler::RequestLog(const aos::RequestLog& log)
{
    LOG_DBG() << "Request log" << Log::Field("correlationId", log.mCorrelationID) << Log::Field("nodeID", GetNodeID());

    servicemanager::v5::SMIncomingMessages inMsg;
    servicemanager::v5::SMOutgoingMessages outMsg;

    switch (log.mLogType.GetValue()) {
    case LogTypeEnum::eSystemLog: {
        auto* systemLogRequest = inMsg.mutable_system_log_request();
        if (auto err = common::pbconvert::ConvertToProto(log, *systemLogRequest); !err.IsNone()) {
            return err;
        }

        break;
    }

    case LogTypeEnum::eInstanceLog: {
        auto* instanceLogRequest = inMsg.mutable_instance_log_request();
        if (auto err = common::pbconvert::ConvertToProto(log, *instanceLogRequest); !err.IsNone()) {
            return err;
        }

        break;
    }

    case LogTypeEnum::eCrashLog: {
        auto* instanceCrashLogRequest = inMsg.mutable_instance_crash_log_request();
        if (auto err = common::pbconvert::ConvertToProto(log, *instanceCrashLogRequest); !err.IsNone()) {
            return err;
        }

        break;
    }

    default:
        return AOS_ERROR_WRAP(Error(ErrorEnum::eNotSupported, "unknown log type"));
    }

    if (auto err = SendMessage(inMsg); !err.IsNone()) {
        return err;
    }

    return ErrorEnum::eNone;
}

/***********************************************************************************************************************
 * Private
 **********************************************************************************************************************/

void SMHandler::ReadMessages()
{
    try {
        servicemanager::v5::SMOutgoingMessages outgoingMsg;

        while (mStream->Read(&outgoingMsg)) {
            if (auto err = mSyncMessageSender.ProcessResponse(outgoingMsg); err.HasValue()) {
                if (!err->IsNone()) {
                    LOG_ERR() << "Failed to process response" << Log::Field("nodeID", GetNodeID())
                              << Log::Field(AOS_ERROR_WRAP(*err));
                }
            } else {
                std::lock_guard lock {mMutex};

                mMessageQueue.push(outgoingMsg);
                mCondVar.notify_one();
            }
        }
    } catch (const std::exception& e) {
        LOG_ERR() << "Handle incoming messages failed" << Log::Field(AOS_ERROR_WRAP(common::utils::ToAosError(e)));
    }

    mConnStatusListener->OnNodeDisconnected(GetNodeID());

    std::lock_guard lock {mMutex};

    mStopProcessing = true;
    mCondVar.notify_one();
}

void SMHandler::ProcessMessages()
{
    while (true) {
        try {
            std::unique_lock lock {mMutex};

            mCondVar.wait(lock, [this]() { return mStopProcessing || !mMessageQueue.empty(); });

            if (mStopProcessing) {
                break;
            }

            Error err;
            auto  outgoingMsg = mMessageQueue.front();

            mMessageQueue.pop();

            // Process message without holding the lock to allow sending new messages in parallel

            lock.unlock(); // NOSONAR cpp:S8473 - message is processed without the lock

            if (outgoingMsg.has_sm_info()) {
                err = ProcessSMInfo(outgoingMsg.sm_info());
            } else if (outgoingMsg.has_instance_status()) {
                err = ProcessInstanceStatus(outgoingMsg.instance_status());
            } else if (outgoingMsg.has_node_instances_status()) {
                err = ProcessNodeInstancesStatus(outgoingMsg.node_instances_status());
            } else if (outgoingMsg.has_log()) {
                err = ProcessLogData(outgoingMsg.log());
            } else if (outgoingMsg.has_instant_monitoring()) {
                err = ProcessInstantMonitoring(outgoingMsg.instant_monitoring());
            } else if (outgoingMsg.has_alert()) {
                err = ProcessAlert(outgoingMsg.alert());
            } else {
                LOG_WRN() << "Unknown message type received";
            }

            if (!err.IsNone()) {
                LOG_ERR() << "Failed to process message" << Log::Field("nodeID", GetNodeID()) << Log::Field(err);
            }
        } catch (const std::exception& e) {
            LOG_ERR() << "Process message failed" << Log::Field("nodeID", GetNodeID())
                      << Log::Field(AOS_ERROR_WRAP(common::utils::ToAosError(e)));
        }
    }
}

Error SMHandler::SendMessage(const servicemanager::v5::SMIncomingMessages& message)
{
    std::lock_guard lock {mWriteMutex};

    if (!mStream->Write(message)) {
        return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "failed to send message"));
    }

    return ErrorEnum::eNone;
}

Error SMHandler::ProcessSMInfo(const servicemanager::v5::SMInfo& smInfo)
{
    LOG_DBG() << "Process SM info" << Log::Field("nodeID", smInfo.node_id().c_str());

    auto aosSMInfo = std::make_unique<aos::cm::nodeinfoprovider::SMInfo>();

    if (auto err = common::pbconvert::ConvertFromProto(smInfo, *aosSMInfo); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (mNodeID.IsEmpty()) {
        mNodeID = aosSMInfo->mNodeID;

        mConnStatusListener->OnNodeConnected(GetNodeID());
    }

    if (auto err = mSMInfoReceiver->OnSMInfoReceived(*aosSMInfo); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    return ErrorEnum::eNone;
}

Error SMHandler::ProcessInstanceStatus(const servicemanager::v5::InstanceStatus& status)
{
    LOG_DBG() << "Process instance status" << Log::Field("nodeID", status.node_id().c_str());

    auto instanceStatus = std::make_unique<InstanceStatus>();

    // SM sends its statuses before the SM info, so the node ID is taken from the message, not from the connection.
    if (auto err = common::pbconvert::ConvertFromProto(status, status.node_id().c_str(), *instanceStatus);
        !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    Error firstErr;

    if (auto err = mStatusHandler->SetInstanceStatus(*instanceStatus); !err.IsNone()) {
        firstErr = AOS_ERROR_WRAP(err);
    }

    if (auto err = mInstanceStatusReceiver->OnInstanceStatusReceived(*instanceStatus);
        !err.IsNone() && firstErr.IsNone()) {
        firstErr = AOS_ERROR_WRAP(err);
    }

    return firstErr;
}

Error SMHandler::ProcessNodeInstancesStatus(const servicemanager::v5::NodeInstancesStatus& status)
{
    const auto* nodeID = status.node_id().c_str();

    LOG_DBG() << "Process node instances status" << Log::Field("nodeID", nodeID);

    // SM sends its statuses before the SM info, so the node ID is taken from the message, not from the connection.
    auto statuses = std::make_unique<StaticArray<InstanceStatus, cMaxNumInstances>>();

    for (const auto& grpcInstanceStatus : status.instances()) {
        if (auto err = statuses->EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = common::pbconvert::ConvertFromProto(grpcInstanceStatus, nodeID, statuses->Back());
            !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    Error firstErr;

    if (auto err = mStatusHandler->SetNodeInstancesStatuses(nodeID, *statuses); !err.IsNone()) {
        firstErr = AOS_ERROR_WRAP(err);
    }

    if (auto err = mInstanceStatusReceiver->OnNodeInstancesStatusesReceived(nodeID, *statuses);
        !err.IsNone() && firstErr.IsNone()) {
        firstErr = AOS_ERROR_WRAP(err);
    }

    return firstErr;
}

Error SMHandler::ProcessLogData(const servicemanager::v5::LogData& logData)
{
    LOG_DBG() << "Process log data" << Log::Field("nodeID", GetNodeID())
              << Log::Field("correlationId", logData.correlation_id().c_str()) << Log::Field("part", logData.part())
              << Log::Field("partCount", logData.part_count());

    auto pushLog = std::make_unique<PushLog>();

    if (auto err = common::pbconvert::ConvertFromProto(logData, GetNodeID(), *pushLog); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = mLogSender->SendLog(*pushLog); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    return ErrorEnum::eNone;
}

Error SMHandler::ProcessInstantMonitoring(const servicemanager::v5::InstantMonitoring& monitoring)
{
    LOG_DBG() << "Process instant monitoring" << Log::Field("nodeID", GetNodeID());

    auto nodeMonitoringData = std::make_unique<aos::monitoring::NodeMonitoringData>();

    if (auto err = common::pbconvert::ConvertFromProto(monitoring, GetNodeID(), *nodeMonitoringData); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = mMonitoringReceiver->OnMonitoringReceived(*nodeMonitoringData); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    return ErrorEnum::eNone;
}

Error SMHandler::ProcessAlert(const servicemanager::v5::Alert& alert)
{
    LOG_DBG() << "Process alert" << Log::Field("nodeID", GetNodeID());

    if (mAlertsReceiver) {
        auto aosAlert = std::make_unique<AlertVariant>();

        if (auto err = common::pbconvert::ConvertFromProto(alert, GetNodeID(), *aosAlert); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = mAlertsReceiver->OnAlertReceived(*aosAlert); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    return ErrorEnum::eNone;
}

Error SMHandler::RunInstances(const Array<aos::InstanceInfo>& instances, Array<InstanceStatus>& statuses)
{
    LOG_DBG() << "Run instances for node" << Log::Field("nodeID", GetNodeID())
              << Log::Field("numInstances", instances.Size());

    servicemanager::v5::SMIncomingMessages inMsg;
    servicemanager::v5::SMOutgoingMessages outMsg;

    if (auto err = common::pbconvert::ConvertToProto(instances, *inMsg.mutable_run_instances_request());
        !err.IsNone()) {
        return err;
    }

    const auto* response = outMsg.mutable_run_instances_response();

    if (auto err = mSyncMessageSender.SendSync(inMsg, outMsg); !err.IsNone()) {
        return err;
    }

    statuses.Clear();

    if (auto err = common::pbconvert::ConvertFromProto(*response, GetNodeID(), statuses); !err.IsNone()) {
        return err;
    }

    return ErrorEnum::eNone;
}

Error SMHandler::GetAverageMonitoring(aos::monitoring::NodeMonitoringData& monitoring)
{
    LOG_DBG() << "Get average monitoring data for node" << Log::Field("nodeID", GetNodeID());

    servicemanager::v5::SMIncomingMessages inMsg;
    servicemanager::v5::SMOutgoingMessages outMsg;

    (void)inMsg.mutable_get_average_monitoring();
    const auto* averageMonitoring = outMsg.mutable_average_monitoring();

    if (auto err = mSyncMessageSender.SendSync(inMsg, outMsg); !err.IsNone()) {
        return err;
    }

    if (auto err = common::pbconvert::ConvertFromProto(*averageMonitoring, GetNodeID(), monitoring); !err.IsNone()) {
        return err;
    }

    return ErrorEnum::eNone;
}

Error SMHandler::SendNodeInstancesStatuses(const String& nodeID, const Array<InstanceStatus>& statuses)
{
    LOG_DBG() << "Send node instances statuses" << Log::Field("targetNodeID", GetNodeID())
              << Log::Field("nodeID", nodeID) << Log::Field("count", statuses.Size());

    servicemanager::v5::SMIncomingMessages inMsg;
    auto&                                  nodeStatus = *inMsg.mutable_node_instances_status();

    nodeStatus.set_node_id(nodeID.CStr());

    for (const auto& status : statuses) {
        common::pbconvert::ConvertToProto(status, *nodeStatus.add_instances());
    }

    return SendMessage(inMsg);
}

Error SMHandler::SendInstanceStatus(const InstanceStatus& status)
{
    LOG_DBG() << "Send instance status" << Log::Field("targetNodeID", GetNodeID())
              << Log::Field("instance", static_cast<const InstanceIdent&>(status))
              << Log::Field("nodeID", status.mNodeID);

    servicemanager::v5::SMIncomingMessages inMsg;
    auto&                                  instanceStatus = *inMsg.mutable_instance_status();

    common::pbconvert::ConvertToProto(status, instanceStatus);
    instanceStatus.set_node_id(status.mNodeID.CStr());

    return SendMessage(inMsg);
}

void SMHandler::OnConnect()
{
    SendCloudConnectionStatus(true);
}

void SMHandler::OnDisconnect()
{
    SendCloudConnectionStatus(false);
}

void SMHandler::SendCloudConnectionStatus(bool connected)
{
    LOG_DBG() << "Send cloud status" << Log::Field("connected", connected);

    servicemanager::v5::SMIncomingMessages inMsg;
    auto*                                  connectionStatus = inMsg.mutable_connection_status();
    connectionStatus->set_cloud_status(connected ? servicemanager::v5::CONNECTED : servicemanager::v5::DISCONNECTED);

    if (auto err = SendMessage(inMsg); !err.IsNone()) {
        LOG_ERR() << "Failed to send connection status" << Log::Field(err);
    }
}

} // namespace aos::cm::smcontroller
