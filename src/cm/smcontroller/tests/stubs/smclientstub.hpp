/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_CM_SMCONTROLLER_TESTS_STUBS_SMCLIENTSTUB_HPP_
#define AOS_CM_SMCONTROLLER_TESTS_STUBS_SMCLIENTSTUB_HPP_

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <grpcpp/create_channel.h>
#include <grpcpp/security/credentials.h>

#include <core/common/tools/error.hpp>
#include <core/common/tools/optional.hpp>
#include <core/common/types/common.hpp>

#include <servicemanager/v5/network.grpc.pb.h>
#include <servicemanager/v5/servicemanager.grpc.pb.h>

namespace aos::cm::smcontroller {

/**
 * SM client stub for testing purposes.
 */
class SMClientStub {
public:
    SMClientStub()
        : mRunning {false}
    {
    }

    ~SMClientStub() { Stop(); }

    Error Init(const std::string& nodeID)
    {
        mNodeID = nodeID;

        return ErrorEnum::eNone;
    }

    Error Start(const std::string& url)
    {
        std::lock_guard lock {mMutex};

        if (mRunning) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "already running"));
        }

        auto channelCreds = grpc::InsecureChannelCredentials();
        auto channel      = grpc::CreateChannel(url, channelCreds);

        if (!channel) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "failed to create channel"));
        }

        mStub        = servicemanager::v5::SMService::NewStub(channel);
        mNetworkStub = servicemanager::v5::NetworkService::NewStub(channel);

        if (!mStub || !mNetworkStub) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "failed to create stub"));
        }

        mContext = std::make_unique<grpc::ClientContext>();
        // Server may be restarting: wait until it is ready instead of failing immediately.
        mContext->set_wait_for_ready(true);

        mStream = mStub->RegisterSM(mContext.get());
        if (!mStream) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "failed to register SM"));
        }

        mRunning    = true;
        mReadThread = std::thread {[this]() { ReadLoop(); }};

        return ErrorEnum::eNone;
    }

    Error Stop()
    {
        {
            std::lock_guard lock {mMutex};

            if (!mRunning) {
                return ErrorEnum::eNone;
            }

            mRunning = false;

            if (mContext) {
                mContext->TryCancel();
            }

            if (mNetworkUpdateCtx) {
                mNetworkUpdateCtx->TryCancel();
            }

            if (mStream) {
                mStream->WritesDone();
                mStream->Finish();
            }
        }

        if (mReadThread.joinable()) {
            mReadThread.join();
        }

        if (mNetworkUpdateThread.joinable()) {
            mNetworkUpdateThread.join();
        }

        return ErrorEnum::eNone;
    }

    Error SubscribeInstanceNetworkUpdates()
    {
        std::lock_guard lock {mMutex};

        if (!mNetworkStub) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "network stub not available"));
        }

        mNetworkUpdateCtx = std::make_unique<grpc::ClientContext>();

        mNetworkUpdateThread = std::thread([this]() {
            servicemanager::v5::SubscribeInstanceNetworkUpdatesRequest request;
            request.set_node_id(mNodeID);

            auto reader = mNetworkStub->SubscribeInstanceNetworkUpdates(mNetworkUpdateCtx.get(), request);

            servicemanager::v5::InstanceNetworkUpdateNotification notification;

            while (reader->Read(&notification)) {
                if (notification.has_pending_firewall_update()) {
                    std::lock_guard lock {mMutex};
                    mReceivedUpdates.push_back(notification.pending_firewall_update());
                    mNetworkUpdateCV.notify_all();
                }

                if (notification.has_unit_networks_update()) {
                    std::lock_guard lock {mMutex};
                    mReceivedUnitNetworksUpdates.push_back(notification.unit_networks_update());
                    mNetworkUpdateCV.notify_all();
                }
            }
        });

        return ErrorEnum::eNone;
    }

    Error WaitPendingFirewallUpdate(std::chrono::seconds timeout = std::chrono::seconds(5))
    {
        std::unique_lock lock {mMutex};

        if (!mNetworkUpdateCV.wait_for(lock, timeout, [this]() { return !mReceivedUpdates.empty(); })) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eTimeout, "timeout waiting for pending firewall update"));
        }

        return ErrorEnum::eNone;
    }

    const std::vector<servicemanager::v5::PendingFirewallUpdate>& GetReceivedUpdates() const
    {
        return mReceivedUpdates;
    }

    Error WaitUnitNetworksUpdate(std::chrono::seconds timeout = std::chrono::seconds(5))
    {
        std::unique_lock lock {mMutex};

        if (!mNetworkUpdateCV.wait_for(lock, timeout, [this]() { return !mReceivedUnitNetworksUpdates.empty(); })) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eTimeout, "timeout waiting for unit networks update"));
        }

        return ErrorEnum::eNone;
    }

    const std::vector<servicemanager::v5::UnitNetworksUpdate>& GetReceivedUnitNetworksUpdates() const
    {
        return mReceivedUnitNetworksUpdates;
    }

    Error WaitNodeInstancesStatus(
        servicemanager::v5::NodeInstancesStatus& status, std::chrono::seconds timeout = std::chrono::seconds(5))
    {
        std::unique_lock lock {mMutex};

        if (!mStatusCV.wait_for(lock, timeout, [this]() { return !mReceivedNodeInstancesStatuses.empty(); })) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eTimeout, "timeout waiting for node instances status"));
        }

        status = mReceivedNodeInstancesStatuses.front();
        mReceivedNodeInstancesStatuses.erase(mReceivedNodeInstancesStatuses.begin());

        return ErrorEnum::eNone;
    }

    Error WaitInstanceStatus(
        servicemanager::v5::InstanceStatus& status, std::chrono::seconds timeout = std::chrono::seconds(5))
    {
        std::unique_lock lock {mMutex};

        if (!mStatusCV.wait_for(lock, timeout, [this]() { return !mReceivedInstanceStatuses.empty(); })) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eTimeout, "timeout waiting for instance status"));
        }

        status = mReceivedInstanceStatuses.front();
        mReceivedInstanceStatuses.erase(mReceivedInstanceStatuses.begin());

        return ErrorEnum::eNone;
    }

    // Messages sent on connect before the SM info, as SM sends its node instances statuses.
    void SetConnectMessages(const std::vector<servicemanager::v5::SMOutgoingMessages>& messages)
    {
        std::lock_guard lock {mMutex};

        mConnectMessages = messages;
    }

    void SendOutgoingMessage(const servicemanager::v5::SMOutgoingMessages& msg)
    {
        std::lock_guard lock {mMutex};

        if (mStream) {
            mStream->Write(msg);
        }
    }

    Error GetNodeNetworkParams(const std::string& networkID, const std::string& nodeID,
        servicemanager::v5::GetNodeNetworkParamsResponse& response)
    {
        std::lock_guard lock {mMutex};

        if (!mNetworkStub) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "network stub not available"));
        }

        servicemanager::v5::GetNodeNetworkParamsRequest request;
        request.set_network_id(networkID);
        request.set_node_id(nodeID);

        grpc::ClientContext context;
        auto                status = mNetworkStub->GetNodeNetworkParams(&context, request, &response);

        if (!status.ok()) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, status.error_message().c_str()));
        }

        return ErrorEnum::eNone;
    }

    Error AllocateInstanceNetwork(const InstanceIdent& instance, const std::string& networkID,
        const std::string& nodeID, servicemanager::v5::AllocateInstanceNetworkResponse& response)
    {
        std::lock_guard lock {mMutex};

        if (!mNetworkStub) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "network stub not available"));
        }

        servicemanager::v5::AllocateInstanceNetworkRequest request;
        request.mutable_instance()->set_item_id(instance.mItemID.CStr());
        request.mutable_instance()->set_subject_id(instance.mSubjectID.CStr());
        request.mutable_instance()->set_instance(instance.mInstance);
        request.set_network_id(networkID);
        request.set_node_id(nodeID);

        grpc::ClientContext context;
        auto                status = mNetworkStub->AllocateInstanceNetwork(&context, request, &response);

        if (!status.ok()) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, status.error_message().c_str()));
        }

        return ErrorEnum::eNone;
    }

    Error ReleaseInstanceNetwork(const InstanceIdent& instance, const std::string& nodeID,
        servicemanager::v5::ReleaseInstanceNetworkResponse& response)
    {
        std::lock_guard lock {mMutex};

        if (!mNetworkStub) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "network stub not available"));
        }

        servicemanager::v5::ReleaseInstanceNetworkRequest request;
        request.mutable_instance()->set_item_id(instance.mItemID.CStr());
        request.mutable_instance()->set_subject_id(instance.mSubjectID.CStr());
        request.mutable_instance()->set_instance(instance.mInstance);
        request.set_node_id(nodeID);

        grpc::ClientContext context;
        auto                status = mNetworkStub->ReleaseInstanceNetwork(&context, request, &response);

        if (!status.ok()) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, status.error_message().c_str()));
        }

        return ErrorEnum::eNone;
    }

    Error ReleaseNodeNetwork(const std::string& networkID, const std::string& nodeID,
        servicemanager::v5::ReleaseNodeNetworkResponse& response)
    {
        std::lock_guard lock {mMutex};

        if (!mNetworkStub) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "network stub not available"));
        }

        servicemanager::v5::ReleaseNodeNetworkRequest request;
        request.set_network_id(networkID);
        request.set_node_id(nodeID);

        grpc::ClientContext context;
        auto                status = mNetworkStub->ReleaseNodeNetwork(&context, request, &response);

        if (!status.ok()) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, status.error_message().c_str()));
        }

        return ErrorEnum::eNone;
    }

    Error SyncNetworkState(const servicemanager::v5::SyncNetworkStateRequest& request,
        servicemanager::v5::SyncNetworkStateResponse&                         response)
    {
        std::lock_guard lock {mMutex};

        if (!mNetworkStub) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "network stub not available"));
        }

        grpc::ClientContext context;
        auto                status = mNetworkStub->SyncNetworkState(&context, request, &response);

        if (!status.ok()) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, status.error_message().c_str()));
        }

        return ErrorEnum::eNone;
    }

    /**
     * Sets state reported in node config status responses.
     *
     * @param state state.
     */
    void SetNodeConfigState(const std::string& state)
    {
        std::lock_guard lock {mMutex};

        mNodeConfigState = state;
    }

    /**
     * Sets instance state reported in the node statuses sent on run instances requests.
     *
     * @param state state.
     */
    void SetRunInstancesState(const std::string& state)
    {
        std::lock_guard lock {mMutex};

        mRunInstancesState = state;
    }

    /**
     * Sets error reported in run instances responses.
     *
     * @param err error.
     */
    void SetRunInstancesError(const Error& err)
    {
        std::lock_guard lock {mMutex};

        mRunInstancesError = err;
    }

    Error SendInstanceStatus(const InstanceIdent& instanceIdent, InstanceState state)
    {
        std::lock_guard lock {mMutex};

        if (!mStream) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "stream not available"));
        }

        servicemanager::v5::SMOutgoingMessages outMsg;
        auto*                                  instanceStatus = outMsg.mutable_instance_status();

        instanceStatus->mutable_instance()->set_item_id(instanceIdent.mItemID.CStr());
        instanceStatus->mutable_instance()->set_subject_id(instanceIdent.mSubjectID.CStr());
        instanceStatus->mutable_instance()->set_instance(instanceIdent.mInstance);
        instanceStatus->set_state(state.ToString().CStr());
        instanceStatus->set_node_id(mNodeID);

        if (!mStream->Write(outMsg)) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "failed to write instance status"));
        }

        return ErrorEnum::eNone;
    }

    Error SendInstantMonitoring(const InstanceIdent& instanceIdent)
    {
        std::lock_guard lock {mMutex};

        if (!mStream) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "stream not available"));
        }

        servicemanager::v5::SMOutgoingMessages outMsg;
        auto*                                  monitoring = outMsg.mutable_instant_monitoring();

        monitoring->mutable_node_monitoring()->set_cpu(75);
        monitoring->mutable_node_monitoring()->set_ram(2048);

        auto* instanceMonitoring = monitoring->add_instances_monitoring();

        instanceMonitoring->mutable_instance()->set_item_id(instanceIdent.mItemID.CStr());
        instanceMonitoring->mutable_instance()->set_subject_id(instanceIdent.mSubjectID.CStr());
        instanceMonitoring->mutable_instance()->set_instance(instanceIdent.mInstance);
        instanceMonitoring->mutable_monitoring_data()->set_cpu(80);
        instanceMonitoring->mutable_monitoring_data()->set_ram(1536);

        if (!mStream->Write(outMsg)) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "failed to write instant monitoring"));
        }

        return ErrorEnum::eNone;
    }

    Error WaitCloudConnection()
    {
        std::unique_lock lock {mMutex};

        bool received
            = mCloudConnectionCV.wait_for(lock, std::chrono::seconds(1), [this]() { return mCloudStatus.HasValue(); });

        if (!received) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eTimeout, "wait cloud connection timeout"));
        }

        return ErrorEnum::eNone;
    }

    void ResetCloudStatus()
    {
        std::lock_guard lock {mMutex};

        mCloudStatus.Reset();
    }

    bool IsCloudConnected() const
    {
        std::lock_guard lock {mMutex};

        return mCloudStatus.HasValue() && mCloudStatus.GetValue();
    }

    Error SendSystemAlert(const std::string& message)
    {
        std::lock_guard lock {mMutex};

        if (!mStream) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "stream not available"));
        }

        servicemanager::v5::SMOutgoingMessages outMsg;

        auto* alert = outMsg.mutable_alert();
        alert->mutable_system_alert()->set_message(message);

        if (!mStream->Write(outMsg)) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "failed to write system alert"));
        }

        return ErrorEnum::eNone;
    }

    Error GetBlobsInfo(const std::string& digest, servicemanager::v5::BlobInfo& blobInfo)
    {
        std::lock_guard lock {mMutex};

        if (!mStub) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "stub not available"));
        }

        servicemanager::v5::BlobsInfoRequest request;

        request.set_digest(digest);

        grpc::ClientContext context;
        auto                status = mStub->GetBlobsInfo(&context, request, &blobInfo);

        if (!status.ok()) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, status.error_message().c_str()));
        }

        return ErrorEnum::eNone;
    }

private:
    Error SendSMInfo()
    {
        std::lock_guard lock {mMutex};

        servicemanager::v5::SMOutgoingMessages outMsg;

        auto* smInfo = outMsg.mutable_sm_info();
        smInfo->set_node_id(mNodeID);

        if (!mStream) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "stream not available"));
        }

        if (!mStream->Write(outMsg)) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "failed to write SM info"));
        }

        return ErrorEnum::eNone;
    }

    void ProcessCheckNodeConfig(const servicemanager::v5::CheckNodeConfig& checkConfig)
    {
        if (!mStream) {
            return;
        }

        servicemanager::v5::SMOutgoingMessages outMsg;
        auto*                                  status = outMsg.mutable_node_config_status();

        status->set_version(checkConfig.version());
        status->set_state("active");

        mStream->Write(outMsg);
    }

    void ProcessSetNodeConfig(const servicemanager::v5::SetNodeConfig& setConfig)
    {
        if (!mStream) {
            return;
        }

        (void)setConfig;

        servicemanager::v5::SMOutgoingMessages outMsg;
        auto*                                  status = outMsg.mutable_node_config_status();

        status->set_version(setConfig.version());
        status->set_state("active");

        mStream->Write(outMsg);
    }

    void ProcessGetNodeConfigStatus()
    {
        if (!mStream) {
            return;
        }

        servicemanager::v5::SMOutgoingMessages outMsg;
        auto*                                  status = outMsg.mutable_node_config_status();

        status->set_version("1.0.0");
        status->set_state(mNodeConfigState);

        mStream->Write(outMsg);
    }

    void ProcessSystemLogRequest(const servicemanager::v5::SystemLogRequest& request)
    {
        if (!mStream) {
            return;
        }

        for (uint64_t part = 0; part < 2; ++part) {
            servicemanager::v5::SMOutgoingMessages outMsg;
            auto*                                  pushLog = outMsg.mutable_log();

            pushLog->set_correlation_id(request.correlation_id());
            pushLog->set_part(part);
            pushLog->set_part_count(2);
            pushLog->set_data("log data part " + std::to_string(part));
            pushLog->set_status("ok");

            mStream->Write(outMsg);
        }
    }

    void ProcessInstanceLogRequest(const servicemanager::v5::InstanceLogRequest& request)
    {
        if (!mStream) {
            return;
        }

        for (uint64_t part = 0; part < 2; ++part) {
            servicemanager::v5::SMOutgoingMessages outMsg;
            auto*                                  pushLog = outMsg.mutable_log();

            pushLog->set_correlation_id(request.correlation_id());
            pushLog->set_part(part);
            pushLog->set_part_count(2);
            pushLog->set_data("log data part " + std::to_string(part));
            pushLog->set_status("ok");

            mStream->Write(outMsg);
        }
    }

    void ProcessInstanceCrashLogRequest(const servicemanager::v5::InstanceCrashLogRequest& request)
    {
        if (!mStream) {
            return;
        }

        for (uint64_t part = 0; part < 2; ++part) {
            servicemanager::v5::SMOutgoingMessages outMsg;
            auto*                                  pushLog = outMsg.mutable_log();

            pushLog->set_correlation_id(request.correlation_id());
            pushLog->set_part(part);
            pushLog->set_part_count(2);
            pushLog->set_data("log data part " + std::to_string(part));
            pushLog->set_status("ok");

            mStream->Write(outMsg);
        }
    }

    void ProcessRunInstancesRequest(const servicemanager::v5::RunInstancesRequest& request)
    {
        if (!mStream) {
            return;
        }

        servicemanager::v5::SMOutgoingMessages responseMsg;
        servicemanager::v5::SMOutgoingMessages statusMsg;

        auto* nodeStatus = statusMsg.mutable_node_instances_status();

        nodeStatus->set_node_id(mNodeID);

        for (const auto& instance : request.instances()) {
            servicemanager::v5::InstanceStatus instanceStatus;

            instanceStatus.mutable_instance()->CopyFrom(instance.instance());
            instanceStatus.set_runtime_id(instance.runtime_id());
            instanceStatus.set_manifest_digest(instance.manifest_digest());
            instanceStatus.set_state(mRunInstancesState);

            nodeStatus->add_instances()->CopyFrom(instanceStatus);
        }

        responseMsg.mutable_run_instances_response()->mutable_error()->set_aos_code(
            static_cast<int32_t>(mRunInstancesError.Value()));

        // As SM does, report the new node statuses before the response, which carries only the error.
        mStream->Write(statusMsg);
        mStream->Write(responseMsg);
    }

    void ProcessGetAverageMonitoring()
    {
        if (!mStream) {
            return;
        }

        servicemanager::v5::SMOutgoingMessages outMsg;
        auto*                                  monitoring = outMsg.mutable_average_monitoring();

        monitoring->mutable_node_monitoring()->set_cpu(50);
        monitoring->mutable_node_monitoring()->set_ram(1024);

        mStream->Write(outMsg);
    }

    void ProcessConnectionStatus(const servicemanager::v5::ConnectionStatus& connectionStatus)
    {
        mCloudStatus.SetValue(connectionStatus.cloud_status());
        mCloudConnectionCV.notify_one();
    }

    void ReadLoop()
    {
        {
            std::lock_guard lock {mMutex};

            for (const auto& msg : mConnectMessages) {
                mStream->Write(msg);
            }
        }

        SendSMInfo();

        while (true) {
            servicemanager::v5::SMIncomingMessages msg;

            if (!mStream || !mStream->Read(&msg)) {
                break;
            }

            {
                std::lock_guard lock {mMutex};

                if (!mRunning) {
                    break;
                }

                if (msg.has_check_node_config()) {
                    ProcessCheckNodeConfig(msg.check_node_config());
                }

                if (msg.has_set_node_config()) {
                    ProcessSetNodeConfig(msg.set_node_config());
                }

                if (msg.has_get_node_config_status()) {
                    ProcessGetNodeConfigStatus();
                }

                if (msg.has_system_log_request()) {
                    ProcessSystemLogRequest(msg.system_log_request());
                }

                if (msg.has_instance_log_request()) {
                    ProcessInstanceLogRequest(msg.instance_log_request());
                }

                if (msg.has_instance_crash_log_request()) {
                    ProcessInstanceCrashLogRequest(msg.instance_crash_log_request());
                }

                if (msg.has_run_instances_request()) {
                    ProcessRunInstancesRequest(msg.run_instances_request());
                }

                if (msg.has_get_average_monitoring()) {
                    ProcessGetAverageMonitoring();
                }

                if (msg.has_connection_status()) {
                    ProcessConnectionStatus(msg.connection_status());
                }

                if (msg.has_node_instances_status()) {
                    mReceivedNodeInstancesStatuses.push_back(msg.node_instances_status());
                    mStatusCV.notify_all();
                }

                if (msg.has_instance_status()) {
                    mReceivedInstanceStatuses.push_back(msg.instance_status());
                    mStatusCV.notify_all();
                }
            }
        }
    }

    std::string                                               mNodeID;
    std::vector<servicemanager::v5::SMOutgoingMessages>       mConnectMessages;
    std::string                                               mNodeConfigState {"installed"};
    std::string                                               mRunInstancesState {"activating"};
    Error                                                     mRunInstancesError;
    std::atomic<bool>                                         mRunning;
    std::thread                                               mReadThread;
    std::thread                                               mNetworkUpdateThread;
    mutable std::mutex                                        mMutex;
    std::unique_ptr<servicemanager::v5::SMService::Stub>      mStub;
    std::unique_ptr<servicemanager::v5::NetworkService::Stub> mNetworkStub;
    std::unique_ptr<grpc::ClientContext>                      mContext;
    std::unique_ptr<grpc::ClientContext>                      mNetworkUpdateCtx;
    std::unique_ptr<
        grpc::ClientReaderWriter<servicemanager::v5::SMOutgoingMessages, servicemanager::v5::SMIncomingMessages>>
        mStream;

    Optional<servicemanager::v5::ConnectionEnum>           mCloudStatus;
    std::condition_variable                                mCloudConnectionCV;
    std::condition_variable                                mNetworkUpdateCV;
    std::vector<servicemanager::v5::PendingFirewallUpdate> mReceivedUpdates;
    std::vector<servicemanager::v5::UnitNetworksUpdate>    mReceivedUnitNetworksUpdates;
    std::condition_variable                                mStatusCV;
    std::vector<servicemanager::v5::NodeInstancesStatus>   mReceivedNodeInstancesStatuses;
    std::vector<servicemanager::v5::InstanceStatus>        mReceivedInstanceStatuses;
};

} // namespace aos::cm::smcontroller

#endif
