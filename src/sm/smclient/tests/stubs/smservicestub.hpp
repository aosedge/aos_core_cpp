/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_SM_SMCLIENT_TESTS_STUBS_SMSERVICESTUB_HPP_
#define AOS_SM_SMCLIENT_TESTS_STUBS_SMSERVICESTUB_HPP_

#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <gmock/gmock.h>
#include <grpcpp/server_builder.h>

#include <common/utils/grpchelper.hpp>

#include <servicemanager/v5/network.grpc.pb.h>
#include <servicemanager/v5/servicemanager.grpc.pb.h>

namespace smproto = servicemanager::v5;

/**
 * Test stub for SMService v5.
 */
class SMServiceStub final : public smproto::SMService::Service, public smproto::NetworkService::Service {
public:
    SMServiceStub(const std::string& url) { mServer = CreateServer(url, grpc::InsecureServerCredentials()); }

    ~SMServiceStub() { Shutdown(); }

    /**
     * Cancels active streams and shuts the server down, so that clients see the server as unavailable.
     */
    void Shutdown()
    {
        {
            std::lock_guard lock {mLock};

            // Calls that are started but not yet registered in the stub check this flag and finish on their own.
            mShutdown = true;

            if (mCtx) {
                mCtx->TryCancel();
            }

            if (mNetworkUpdateContext) {
                mNetworkUpdateContext->TryCancel();
            }

            mCV.notify_all();
        }

        if (mServer) {
            mServer->Shutdown();
        }
    }

    grpc::Status RegisterSM(grpc::ServerContext*                                            context,
        grpc::ServerReaderWriter<smproto::SMIncomingMessages, smproto::SMOutgoingMessages>* stream) override
    {
        {
            std::lock_guard lock {mLock};

            if (mShutdown) {
                return grpc::Status::CANCELLED;
            }

            mStream     = stream;
            mCtx        = context;
            mRegistered = true;
            mCV.notify_all();
        }

        smproto::SMOutgoingMessages msg;

        while (stream->Read(&msg)) {
            if (msg.has_sm_info()) {
                std::lock_guard lock {mLock};

                OnSMInfo(msg.sm_info());
                mSMInfoReceived = true;
                mCV.notify_all();
            } else if (msg.has_node_instances_status()) {
                std::lock_guard lock {mLock};

                OnNodeInstancesStatus(msg.node_instances_status());
                mNodeInstancesStatusReceived = true;
                mCV.notify_all();
            } else if (msg.has_instance_status()) {
                std::lock_guard lock {mLock};

                OnInstanceStatus(msg.instance_status());
                mInstanceStatusReceived = true;
                mCV.notify_all();
            } else if (msg.has_instant_monitoring()) {
                std::lock_guard lock {mLock};

                OnInstantMonitoring(msg.instant_monitoring());
                mInstantMonitoringReceived = true;
                mCV.notify_all();
            } else if (msg.has_alert()) {
                std::lock_guard lock {mLock};

                OnAlert(msg.alert());
                mAlertReceived = true;
                mCV.notify_all();
            } else if (msg.has_node_config_status()) {
                std::lock_guard lock {mLock};

                OnNodeConfigStatus(msg.node_config_status());
                mNodeConfigStatusReceived = true;
                mCV.notify_all();
            } else if (msg.has_run_instances_response()) {
                std::lock_guard lock {mLock};

                OnRunInstancesResponse(msg.run_instances_response());
                mRunInstancesResponseReceived = true;
                mCV.notify_all();
            } else if (msg.has_average_monitoring()) {
                std::lock_guard lock {mLock};

                OnAverageMonitoring(msg.average_monitoring());
                mAverageMonitoringReceived = true;
                mCV.notify_all();
            } else if (msg.has_log()) {
                std::lock_guard lock {mLock};

                OnLogData(msg.log());
                mLogDataReceived = true;
                mCV.notify_all();
            }
        }

        std::lock_guard lock {mLock};

        // A reconnected client may already have registered a new stream.
        if (mStream == stream) {
            mStream = nullptr;
            mCtx    = nullptr;
        }

        return grpc::Status::OK;
    }

    grpc::Status GetBlobsInfo(
        grpc::ServerContext* context, const smproto::BlobsInfoRequest* request, smproto::BlobInfo* response) override
    {
        (void)context;

        if (request->digest() == cMissingBlobDigest) {
            response->mutable_error()->set_aos_code(static_cast<int32_t>(aos::ErrorEnum::eNotFound));
            response->mutable_error()->set_message("blob not found");

            return grpc::Status::OK;
        }

        if (request->digest() == cInvalidBlobDigest) {
            // SHA256 longer than the Aos blob info can hold.
            response->set_sha256(std::string(cInvalidSHA256Len, '\x01'));

            return grpc::Status::OK;
        }

        response->add_urls("http://example.com/blobs/" + request->digest());
        response->add_urls("http://mirror.example.com/blobs/" + request->digest());
        response->set_sha256(std::string("\x01\x02\x03\x04", 4));
        response->set_size(1024);

        return grpc::Status::OK;
    }

    static constexpr auto cMissingBlobDigest = "sha256:missing";
    static constexpr auto cInvalidBlobDigest = "sha256:invalid";
    static constexpr auto cInvalidSHA256Len  = 128;

    grpc::Status GetNodeNetworkParams(grpc::ServerContext*, const smproto::GetNodeNetworkParamsRequest* request,
        smproto::GetNodeNetworkParamsResponse* response) override
    {
        return OnGetNodeNetworkParams(request, response);
    }

    grpc::Status AllocateInstanceNetwork(grpc::ServerContext*, const smproto::AllocateInstanceNetworkRequest* request,
        smproto::AllocateInstanceNetworkResponse* response) override
    {
        return OnAllocateInstanceNetwork(request, response);
    }

    grpc::Status ReleaseInstanceNetwork(grpc::ServerContext*, const smproto::ReleaseInstanceNetworkRequest* request,
        smproto::ReleaseInstanceNetworkResponse* response) override
    {
        return OnReleaseInstanceNetwork(request, response);
    }

    grpc::Status ReleaseNodeNetwork(grpc::ServerContext*, const smproto::ReleaseNodeNetworkRequest* request,
        smproto::ReleaseNodeNetworkResponse* response) override
    {
        return OnReleaseNodeNetwork(request, response);
    }

    grpc::Status SyncNetworkState(grpc::ServerContext*, const smproto::SyncNetworkStateRequest* request,
        smproto::SyncNetworkStateResponse* response) override
    {
        return OnSyncNetworkState(request, response);
    }

    grpc::Status SubscribeInstanceNetworkUpdates(grpc::ServerContext* context,
        const smproto::SubscribeInstanceNetworkUpdatesRequest*,
        grpc::ServerWriter<smproto::InstanceNetworkUpdateNotification>* writer) override
    {
        {
            std::lock_guard lock {mLock};
            mNetworkUpdateWriter     = writer;
            mNetworkUpdateContext    = context;
            mNetworkUpdateSubscribed = true;
            mCV.notify_all();
        }

        std::unique_lock lock {mLock};
        while (!context->IsCancelled() && !mShutdown) {
            mCV.wait_for(lock, std::chrono::milliseconds(100));
        }

        mNetworkUpdateWriter  = nullptr;
        mNetworkUpdateContext = nullptr;

        return grpc::Status::OK;
    }

    void SendPendingFirewallUpdate(const smproto::PendingFirewallUpdate& update)
    {
        std::lock_guard lock {mLock};

        if (mNetworkUpdateWriter) {
            smproto::InstanceNetworkUpdateNotification notification;
            *notification.mutable_pending_firewall_update() = update;
            mNetworkUpdateWriter->Write(notification);
        }
    }

    void SendUnitNetworksUpdate(const smproto::UnitNetworksUpdate& update)
    {
        std::lock_guard lock {mLock};

        if (mNetworkUpdateWriter) {
            smproto::InstanceNetworkUpdateNotification notification;
            *notification.mutable_unit_networks_update() = update;
            mNetworkUpdateWriter->Write(notification);
        }
    }

    bool WaitNetworkUpdateSubscribed(std::chrono::seconds timeout = std::chrono::seconds(5))
    {
        std::unique_lock lock {mLock};
        return mCV.wait_for(lock, timeout, [this]() { return mNetworkUpdateSubscribed; });
    }

    MOCK_METHOD(grpc::Status, OnGetNodeNetworkParams,
        (const smproto::GetNodeNetworkParamsRequest*, smproto::GetNodeNetworkParamsResponse*));
    MOCK_METHOD(grpc::Status, OnAllocateInstanceNetwork,
        (const smproto::AllocateInstanceNetworkRequest*, smproto::AllocateInstanceNetworkResponse*));
    MOCK_METHOD(grpc::Status, OnReleaseInstanceNetwork,
        (const smproto::ReleaseInstanceNetworkRequest*, smproto::ReleaseInstanceNetworkResponse*));
    MOCK_METHOD(grpc::Status, OnReleaseNodeNetwork,
        (const smproto::ReleaseNodeNetworkRequest*, smproto::ReleaseNodeNetworkResponse*));
    MOCK_METHOD(grpc::Status, OnSyncNetworkState,
        (const smproto::SyncNetworkStateRequest*, smproto::SyncNetworkStateResponse*));

    MOCK_METHOD(void, OnSMInfo, (const smproto::SMInfo&));
    MOCK_METHOD(void, OnNodeInstancesStatus, (const smproto::NodeInstancesStatus&));
    MOCK_METHOD(void, OnInstanceStatus, (const smproto::InstanceStatus&));
    MOCK_METHOD(void, OnInstantMonitoring, (const smproto::InstantMonitoring&));
    MOCK_METHOD(void, OnAlert, (const smproto::Alert&));
    MOCK_METHOD(void, OnNodeConfigStatus, (const smproto::NodeConfigStatus&));
    MOCK_METHOD(void, OnRunInstancesResponse, (const smproto::RunInstancesResponse&));
    MOCK_METHOD(void, OnAverageMonitoring, (const smproto::AverageMonitoring&));
    MOCK_METHOD(void, OnLogData, (const smproto::LogData&));

    void SendEmptyMessage() { Write(smproto::SMIncomingMessages {}); }

    void SendNodeInstancesStatus(const smproto::NodeInstancesStatus& status)
    {
        smproto::SMIncomingMessages msg;

        *msg.mutable_node_instances_status() = status;

        Write(msg);
    }

    void SendInstanceStatus(const smproto::InstanceStatus& status)
    {
        smproto::SMIncomingMessages msg;

        *msg.mutable_instance_status() = status;

        Write(msg);
    }

    void SendRunInstancesRequest(const smproto::RunInstancesRequest& request)
    {
        smproto::SMIncomingMessages msg;

        *msg.mutable_run_instances_request() = request;

        Write(msg);
    }

    void SendGetNodeConfigStatus()
    {
        smproto::SMIncomingMessages msg;
        msg.mutable_get_node_config_status();
        Write(msg);
    }

    void SendCheckNodeConfig(const std::string& nodeConfig, const std::string& version)
    {
        smproto::SMIncomingMessages msg;
        auto*                       checkConfig = msg.mutable_check_node_config();
        checkConfig->set_node_config(nodeConfig);
        checkConfig->set_version(version);
        Write(msg);
    }

    void SendSetNodeConfig(const std::string& nodeConfig, const std::string& version)
    {
        smproto::SMIncomingMessages msg;
        auto*                       setConfig = msg.mutable_set_node_config();
        setConfig->set_node_config(nodeConfig);
        setConfig->set_version(version);
        Write(msg);
    }

    void SendRunInstancesRequest(const std::vector<smproto::InstanceInfo>& instances)
    {
        smproto::SMIncomingMessages msg;
        auto*                       request = msg.mutable_run_instances_request();

        for (const auto& instance : instances) {
            *request->add_instances() = instance;
        }

        Write(msg);
    }

    void SendSystemLogRequest(const std::string& correlationId)
    {
        smproto::SMIncomingMessages msg;
        auto*                       request = msg.mutable_system_log_request();
        request->set_correlation_id(correlationId);
        Write(msg);
    }

    void SendInstanceLogRequest(const std::string& correlationId, const std::string& serviceId)
    {
        smproto::SMIncomingMessages msg;
        auto*                       request = msg.mutable_instance_log_request();
        request->set_correlation_id(correlationId);
        request->mutable_filter()->set_item_id(serviceId);
        Write(msg);
    }

    void SendInstanceCrashLogRequest(const std::string& correlationId, const std::string& serviceId)
    {
        smproto::SMIncomingMessages msg;
        auto*                       request = msg.mutable_instance_crash_log_request();
        request->set_correlation_id(correlationId);
        request->mutable_filter()->set_item_id(serviceId);
        Write(msg);
    }

    void SendGetAverageMonitoring()
    {
        smproto::SMIncomingMessages msg;
        msg.mutable_get_average_monitoring();
        Write(msg);
    }

    void SendConnectionStatus(smproto::ConnectionEnum status)
    {
        smproto::SMIncomingMessages msg;
        msg.mutable_connection_status()->set_cloud_status(status);
        Write(msg);
    }

    bool WaitRegistered(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        auto received = mCV.wait_for(lock, timeout, [this] { return mRegistered; });
        mRegistered   = false;

        return received;
    }

    bool WaitSMInfo(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        auto received   = mCV.wait_for(lock, timeout, [this] { return mSMInfoReceived; });
        mSMInfoReceived = false;

        return received;
    }

    bool WaitNodeInstancesStatus(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        auto received                = mCV.wait_for(lock, timeout, [this] { return mNodeInstancesStatusReceived; });
        mNodeInstancesStatusReceived = false;

        return received;
    }

    bool WaitInstanceStatus(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        auto received           = mCV.wait_for(lock, timeout, [this] { return mInstanceStatusReceived; });
        mInstanceStatusReceived = false;

        return received;
    }

    bool WaitInstantMonitoring(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        auto received              = mCV.wait_for(lock, timeout, [this] { return mInstantMonitoringReceived; });
        mInstantMonitoringReceived = false;

        return received;
    }

    bool WaitAlert(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        auto received  = mCV.wait_for(lock, timeout, [this] { return mAlertReceived; });
        mAlertReceived = false;

        return received;
    }

    bool WaitNodeConfigStatus(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        auto received             = mCV.wait_for(lock, timeout, [this] { return mNodeConfigStatusReceived; });
        mNodeConfigStatusReceived = false;

        return received;
    }

    bool WaitRunInstancesResponse(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        auto received                 = mCV.wait_for(lock, timeout, [this] { return mRunInstancesResponseReceived; });
        mRunInstancesResponseReceived = false;

        return received;
    }

    bool WaitAverageMonitoring(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        auto received              = mCV.wait_for(lock, timeout, [this] { return mAverageMonitoringReceived; });
        mAverageMonitoringReceived = false;

        return received;
    }

    bool WaitLogData(const std::chrono::seconds& timeout = std::chrono::seconds(4))
    {
        std::unique_lock lock {mLock};

        auto received    = mCV.wait_for(lock, timeout, [this] { return mLogDataReceived; });
        mLogDataReceived = false;

        return received;
    }

private:
    void Write(const smproto::SMIncomingMessages& msg)
    {
        std::lock_guard lock {mLock};

        if (mStream) {
            mStream->Write(msg);
        }
    }

    std::unique_ptr<grpc::Server> CreateServer(
        const std::string& addr, const std::shared_ptr<grpc::ServerCredentials>& credentials)
    {
        grpc::ServerBuilder builder;

        aos::common::utils::SetGRPCServerOptions(builder);

        builder.AddListeningPort(addr, credentials);
        builder.RegisterService(static_cast<smproto::SMService::Service*>(this));
        builder.RegisterService(static_cast<smproto::NetworkService::Service*>(this));

        return builder.BuildAndStart();
    }

    grpc::ServerReaderWriter<smproto::SMIncomingMessages, smproto::SMOutgoingMessages>* mStream {};
    grpc::ServerContext*                                                                mCtx {};

    std::mutex              mLock;
    std::condition_variable mCV;

    bool                          mShutdown {};
    bool                          mRegistered {};
    bool                          mSMInfoReceived {};
    bool                          mNodeInstancesStatusReceived {};
    bool                          mInstanceStatusReceived {};
    bool                          mInstantMonitoringReceived {};
    bool                          mAlertReceived {};
    bool                          mNodeConfigStatusReceived {};
    bool                          mRunInstancesResponseReceived {};
    bool                          mAverageMonitoringReceived {};
    bool                          mLogDataReceived {};
    std::unique_ptr<grpc::Server> mServer;

    grpc::ServerWriter<smproto::InstanceNetworkUpdateNotification>* mNetworkUpdateWriter {};
    grpc::ServerContext*                                            mNetworkUpdateContext {};
    bool                                                            mNetworkUpdateSubscribed {};
};

#endif
