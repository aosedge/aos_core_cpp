/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <grpcpp/grpcpp.h>

#include <core/common/tools/logger.hpp>

#include <common/pbconvert/common.hpp>
#include <common/utils/exception.hpp>
#include <common/utils/grpchelper.hpp>

#include "publicnodeservice.hpp"

namespace aos::common::iamclient {

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

PublicNodesService::~PublicNodesService()
{
    if (auto err = PublicNodesService::Stop(); !err.IsNone()) {
        LOG_ERR() << "Failed to stop public nodes service" << Log::Field(err);
    }

    if (mSubscriptionManager) {
        mSubscriptionManager->Close();
    }
}

Error PublicNodesService::Init(const std::string& iamServerURL, TLSCredentialsItf& tlsCredentials,
    bool insecureConnection, bool publicServer, const std::string& certStorage) // NOSONAR cpp:S6009 - stored in member
{
    LOG_DBG() << "Init public nodes service" << Log::Field("iamServerURL", iamServerURL.c_str())
              << Log::Field("publicServer", publicServer) << Log::Field("insecureConnection", insecureConnection);

    std::lock_guard lock {mMutex};

    mTLSCredentials     = &tlsCredentials;
    mIAMPublicServerURL = iamServerURL;
    mInsecureConnection = insecureConnection;
    mPublicServer       = publicServer;
    mCertStorage        = certStorage;

    if (auto err = CreateCredentials(); !err.IsNone()) {
        return err;
    }

    mActiveCredentialIdx = 0;

    return RebuildStub();
}

Error PublicNodesService::Reconnect()
{
    std::lock_guard lock {mMutex};

    LOG_INF() << "Reconnect public nodes service";

    if (auto err = CreateCredentials(); !err.IsNone()) {
        return err;
    }

    mActiveCredentialIdx = 0;

    if (auto err = RebuildStub(); !err.IsNone()) {
        return err;
    }

    if (mRegisterNodeCtx) {
        mRegisterNodeCtx->TryCancel();
    }

    return ErrorEnum::eNone;
}

Error PublicNodesService::GetAllNodeIDs(Array<StaticString<cIDLen>>& ids) const
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Get all node IDs";

    auto ctx = std::make_unique<grpc::ClientContext>();
    ctx->set_deadline(std::chrono::system_clock::now() + cServiceTimeout);

    google::protobuf::Empty request;
    iamanager::v7::NodesID  response;

    if (auto status = mStub->GetAllNodeIDs(ctx.get(), request, &response); !status.ok()) {
        return Error(ErrorEnum::eRuntime, status.error_message().c_str());
    }

    for (const auto& nodeID : response.ids()) {
        if (auto err = ids.EmplaceBack(nodeID.c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    LOG_DBG() << "Node IDs received" << Log::Field("count", ids.Size());

    return ErrorEnum::eNone;
}

Error PublicNodesService::GetNodeInfo(const String& nodeID, NodeInfo& nodeInfo) const
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Get node info" << Log::Field("nodeID", nodeID);

    auto ctx = std::make_unique<grpc::ClientContext>();
    ctx->set_deadline(std::chrono::system_clock::now() + cServiceTimeout);

    iamanager::v7::GetNodeInfoRequest request;
    iamanager::v7::NodeInfo           response;

    request.set_node_id(nodeID.CStr());

    if (auto status = mStub->GetNodeInfo(ctx.get(), request, &response); !status.ok()) {
        return Error(ErrorEnum::eRuntime, status.error_message().c_str());
    }

    if (auto err = pbconvert::ConvertToAos(response, nodeInfo); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    LOG_DBG() << "Node info received" << Log::Field("nodeID", nodeInfo.mNodeID)
              << Log::Field("nodeType", nodeInfo.mNodeType);

    return ErrorEnum::eNone;
}

Error PublicNodesService::SubscribeListener(aos::iamclient::NodeInfoListenerItf& listener)
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Subscribe to node info changed";

    if (!mSubscriptionManager) {
        google::protobuf::Empty request;

        auto convertFunc
            = [](const iamanager::v7::NodeInfo& proto, NodeInfo& aos) { return pbconvert::ConvertToAos(proto, aos); };

        auto notifyFunc = [](aos::iamclient::NodeInfoListenerItf& listener, const NodeInfo& nodeInfo) {
            listener.OnNodeInfoChanged(nodeInfo);
        };

        mSubscriptionManager = std::make_unique<NodeInfoSubscriptionManager>(mStub.get(), request,
            &iamanager::v7::IAMPublicNodesService::Stub::SubscribeNodeChanged, convertFunc, notifyFunc,
            "NodeSubscription");
    }

    return mSubscriptionManager->Subscribe(listener);
}

Error PublicNodesService::UnsubscribeListener(aos::iamclient::NodeInfoListenerItf& listener)
{
    std::lock_guard lock {mMutex};

    if (!mSubscriptionManager) {
        return ErrorEnum::eNone;
    }

    LOG_DBG() << "Unsubscribe from node info changed";

    if (mSubscriptionManager->Unsubscribe(listener)) {
        mSubscriptionManager.reset();
    }

    return ErrorEnum::eNone;
}

Error PublicNodesService::Start()
{
    std::lock_guard lock {mMutex};

    LOG_INF() << "Start node registration";

    if (mStart) {
        return ErrorEnum::eNone;
    }

    mStart            = true;
    mStop             = false;
    mConnectionThread = std::thread(&PublicNodesService::ConnectionLoop, this);

    return ErrorEnum::eNone;
}

Error PublicNodesService::Stop()
{
    {
        std::lock_guard lock {mMutex};

        LOG_INF() << "Stop node registration";

        if (!mStart) {
            return ErrorEnum::eNone;
        }

        mStop  = true;
        mStart = false;

        if (mRegisterNodeCtx) {
            mRegisterNodeCtx->TryCancel();
        }
    }

    mCV.notify_all();

    if (mConnectionThread.joinable()) {
        mConnectionThread.join();
    }

    return ErrorEnum::eNone;
}

Error PublicNodesService::SendMessage(const iamanager::v7::IAMOutgoingMessages& message)
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Send message";

    if (!mStream || !mConnected || mStop) {
        return Error(ErrorEnum::eCanceled, "stream is not connected");
    }

    if (!mStream->Write(message)) {
        return Error(ErrorEnum::eRuntime, "failed to write message");
    }

    return ErrorEnum::eNone;
}

/***********************************************************************************************************************
 * Private
 **********************************************************************************************************************/

void PublicNodesService::ConnectionLoop()
{
    LOG_DBG() << "Connection loop started";

    while (!mStop) {
        if (const auto err = RegisterNode(); !err.IsNone()) {
            LOG_ERR() << "Failed to register node" << Log::Field(err);

            std::lock_guard lock {mMutex};

            SwitchCredential();
        }

        std::unique_lock lock {mMutex};

        LOG_WRN() << "Connection failed" << Log::Field("retryingInSec", cReconnectInterval.count());

        (void)mCV.wait_for(lock, cReconnectInterval, [this]() { return mStop.load(); });
    }

    LOG_DBG() << "Connection loop stopped";
}

Error PublicNodesService::RegisterNode()
{
    std::shared_ptr<grpc::Channel> channel;

    {
        std::lock_guard lock {mMutex};

        LOG_DBG() << "Registering node" << Log::Field("credentialIdx", mActiveCredentialIdx);

        if (mStop) {
            return ErrorEnum::eNone;
        }

        if (mCredentials.empty() || mActiveCredentialIdx >= mCredentials.size()) {
            return Error(ErrorEnum::eRuntime, "no credentials configured");
        }

        channel = grpc::CreateCustomChannel(
            mIAMPublicServerURL, mCredentials[mActiveCredentialIdx], common::utils::CreateGRPCChannelArguments());
    }

    if (!common::utils::WaitForChannelReady(channel, cConnectTimeout, [this]() { return mStop.load(); })) {
        return Error(ErrorEnum::eRuntime, "channel handshake failed, timed out or cancelled");
    }

    {
        std::lock_guard lock {mMutex};

        if (mStop) {
            return ErrorEnum::eNone;
        }

        ReplaceStub(iamanager::v7::IAMPublicNodesService::NewStub(channel));

        mRegisterNodeCtx = std::make_unique<grpc::ClientContext>();

        if (mStream = mStub->RegisterNode(mRegisterNodeCtx.get()); !mStream) {
            return Error(ErrorEnum::eRuntime, "failed to create stream");
        }

        mConnected = true;

        LOG_INF() << "Node registration stream established";
    }

    OnConnected();

    if (auto err = HandleIncomingMessage(); !err.IsNone()) {
        LOG_WRN() << "Handling incoming messages stopped" << Log::Field(err);
    }

    {
        std::lock_guard lock {mMutex};

        mConnected = false;
    }

    OnDisconnected();

    return ErrorEnum::eNone;
}

Error PublicNodesService::ReceiveMessage([[maybe_unused]] const iamanager::v7::IAMIncomingMessages&
        msg) // virtual function should be override in inherit classes
{
    return ErrorEnum::eNotSupported;
}

void PublicNodesService::OnConnected()
{
    // Default implementation does nothing: derived classes override it to handle connection.
}

void PublicNodesService::OnDisconnected()
{
    // Default implementation does nothing: derived classes override it to handle disconnection.
}

Error PublicNodesService::HandleIncomingMessage()
{
    iamanager::v7::IAMIncomingMessages incomingMsg;

    while (true) {
        if (!mStream->Read(&incomingMsg)) {
            LOG_WRN() << "Failed to read message or stream closed";

            return ErrorEnum::eFailed;
        }

        if (auto err = ReceiveMessage(incomingMsg); !err.IsNone()) {
            return err;
        }
    }
}

Error PublicNodesService::CreateCredentials()
{
    mCredentials.clear();

    // In insecure mode the main IAM may already be operational and serving a secure listener,
    // so insecure becomes the first attempt and the matching secure credential is added as a
    // graceful fallback. In secure-only mode the secure credential is required.
    if (mInsecureConnection) {
        mCredentials.push_back(grpc::InsecureChannelCredentials());
    }

    auto [secureCredentials, err] = mPublicServer ? mTLSCredentials->GetTLSClientCredentials()
                                                  : mTLSCredentials->GetMTLSClientCredentials(mCertStorage.c_str());

    if (err.IsNone()) {
        mCredentials.push_back(secureCredentials);
    } else if (!mInsecureConnection) {
        return err;
    } else {
        LOG_WRN() << (mPublicServer ? "TLS" : "mTLS") << " fallback unavailable, using insecure only"
                  << Log::Field(err);
    }

    return ErrorEnum::eNone;
}

Error PublicNodesService::RebuildStub()
{
    if (mCredentials.empty() || mActiveCredentialIdx >= mCredentials.size()) {
        return Error(ErrorEnum::eRuntime, "no credentials configured");
    }

    ReplaceStub(iamanager::v7::IAMPublicNodesService::NewStub(grpc::CreateCustomChannel(
        mIAMPublicServerURL, mCredentials[mActiveCredentialIdx], common::utils::CreateGRPCChannelArguments())));

    return ErrorEnum::eNone;
}

void PublicNodesService::ReplaceStub(std::unique_ptr<iamanager::v7::IAMPublicNodesService::Stub> stub)
{
    // Subscription threads use the old stub until they are reconnected: release it only after that.
    if (mSubscriptionManager) {
        mSubscriptionManager->Reconnect(stub.get());
    }

    mStub = std::move(stub);
}

void PublicNodesService::SwitchCredential()
{
    if (mCredentials.size() > 1) {
        AdvanceCredential();

        if (auto rebuildErr = RebuildStub(); !rebuildErr.IsNone()) {
            LOG_ERR() << "Failed to rebuild stub" << Log::Field(rebuildErr);
        }
    }
}

void PublicNodesService::AdvanceCredential()
{
    if (mCredentials.size() <= 1) {
        return;
    }

    mActiveCredentialIdx = (mActiveCredentialIdx + 1) % mCredentials.size();

    LOG_INF() << "Advance credential" << Log::Field("credentialIdx", mActiveCredentialIdx);
}

} // namespace aos::common::iamclient
