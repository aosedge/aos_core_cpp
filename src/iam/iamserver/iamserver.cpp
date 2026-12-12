/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <algorithm>
#include <fstream>
#include <memory>
#include <numeric>

#include <core/common/crypto/itf/certloader.hpp>
#include <core/common/crypto/itf/crypto.hpp>
#include <core/common/tools/logger.hpp>
#include <core/common/tools/string.hpp>
#include <core/iam/certhandler/certhandler.hpp>

#include <common/utils/cryptohelper.hpp>
#include <common/utils/exception.hpp>
#include <common/utils/exec.hpp>
#include <common/utils/grpchelper.hpp>

#include "iamserver.hpp"

namespace aos::iam::iamserver {

namespace {

/***********************************************************************************************************************
 * Statics
 **********************************************************************************************************************/

std::string CorrectAddress(const std::string& addr)
{
    if (addr.empty()) {
        AOS_ERROR_THROW(ErrorEnum::eInvalidArgument, "bad address");
    }

    if (addr[0] == ':') {
        return "0.0.0.0" + addr;
    }

    return addr;
}

} // namespace

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

Error IAMServer::Init(const config::IAMServerConfig& config, certhandler::CertHandlerItf& certHandler,
    iamclient::IdentProviderItf& identProvider, permhandler::PermHandlerItf& permHandler,
    crypto::CertLoaderItf& certLoader, crypto::x509::ProviderItf& cryptoProvider,
    currentnode::CurrentNodeHandlerItf& currentNodeHandler, nodemanager::NodeManagerItf& nodeManager,
    iamclient::CertProviderItf& certProvider, provisionmanager::ProvisionManagerItf& provisionManager,
    database::Database& database, bool provisioningMode)
{
    LOG_DBG() << "Init IAM server";

    mConfig           = config;
    mDatabase         = &database;
    mCertLoader       = &certLoader;
    mCryptoProvider   = &cryptoProvider;
    mProvisioningMode = provisioningMode;
    mCertHandler      = &certHandler;

    Error err;
    auto  nodeInfo = std::make_unique<NodeInfo>();

    if (err = currentNodeHandler.GetCurrentNodeInfo(*nodeInfo); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (nodeInfo->IsMainNode()) {
        SystemInfo sysInfo;

        if (err = identProvider.GetSystemInfo(sysInfo); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        LOG_INF() << "System info" << Log::Field("systemID", sysInfo.mSystemID)
                  << Log::Field("model", sysInfo.mUnitModel) << Log::Field("version", sysInfo.mVersion);

        nodeInfo->mIsConnected = true;

        if (err = nodeManager.SetNodeInfo(*nodeInfo); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    if (err = mPublicMessageHandler.Init(
            mNodeController, identProvider, permHandler, currentNodeHandler, nodeManager, certProvider);
        !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (err = mProtectedMessageHandler.Init(mNodeController, identProvider, permHandler, currentNodeHandler,
            nodeManager, certProvider, provisionManager, certLoader);
        !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    try {
        if (!mProvisioningMode) {
            auto certInfo = std::make_unique<CertInfo>();

            err = certHandler.GetCertKey(String(mConfig.mCertStorage.c_str()), {}, {}, *certInfo);
            if (!err.IsNone()) {
                return AOS_ERROR_WRAP(err);
            }

            auto [rootCertsPem, rootErr] = common::utils::LoadRootCertificates(certHandler, certLoader, cryptoProvider);
            if (!rootErr.IsNone()) {
                return AOS_ERROR_WRAP(rootErr);
            }

            mPublicCred = grpc::InsecureServerCredentials();
            mProtectedCred
                = common::utils::GetMTLSServerCredentials(*certInfo, rootCertsPem, certLoader, cryptoProvider);
        } else {
            mPublicCred    = grpc::InsecureServerCredentials();
            mProtectedCred = grpc::InsecureServerCredentials();
        }
    } catch (const std::exception& e) {
        return AOS_ERROR_WRAP(common::utils::ToAosError(e));
    }

    if (err = nodeManager.SubscribeListener(static_cast<iamclient::NodeInfoListenerItf&>(*this)); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    return ErrorEnum::eNone;
}

Error IAMServer::Start()
{
    if (mIsStarted) {
        return ErrorEnum::eNone;
    }

    LOG_DBG() << "Start IAM server";

    if (!mProvisioningMode) {
        auto err = common::utils::SubscribeCertChanges(*mCertHandler, String(mConfig.mCertStorage.c_str()), *this);
        if (!err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    mNodeController.Start();

    mPublicMessageHandler.Start();
    mProtectedMessageHandler.Start();

    CreatePublicServer(CorrectAddress(mConfig.mIAMPublicServerURL), mPublicCred);
    CreateProtectedServer(CorrectAddress(mConfig.mIAMProtectedServerURL), mProtectedCred);

    mIsStarted = true;

    return ErrorEnum::eNone;
}

Error IAMServer::Stop()
{
    if (!mIsStarted) {
        return ErrorEnum::eNone;
    }

    LOG_DBG() << "Stop IAM server";

    Error err;

    if (!mProvisioningMode) {
        err = mCertHandler->UnsubscribeListener(*this);
    }

    mNodeController.Close();

    mPublicMessageHandler.Close();
    mProtectedMessageHandler.Close();

    if (mPublicServer) {
        mPublicServer->Shutdown();
        mPublicServer->Wait();
    }

    if (mProtectedServer) {
        mProtectedServer->Shutdown();
        mProtectedServer->Wait();
    }

    mIsStarted = false;

    return err;
}

Error IAMServer::OnStartProvisioning(const String& password)
{
    (void)password;

    if (mIsProvisioningInProgress.exchange(true)) {
        return AOS_ERROR_WRAP(
            Error(ErrorEnum::eFailed, "incomplete provisioning detected, restart aos.target to recover"));
    }

    if (!mConfig.mStartProvisioningCmdArgs.empty()) {
        LOG_INF() << "Process on start provisioning";

        auto [_, err] = common::utils::ExecCommand(mConfig.mStartProvisioningCmdArgs);
        if (!err.IsNone()) {
            mIsProvisioningInProgress.store(false);
            return AOS_ERROR_WRAP(err);
        }
    }

    return ErrorEnum::eNone;
}

Error IAMServer::OnFinishProvisioning(const String& password)
{
    (void)password;

    LOG_INF() << "Save IAM database to encrypted storage";

    if (auto err = mDatabase->Save(); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (!mConfig.mFinishProvisioningCmdArgs.empty()) {
        LOG_INF() << "Process on finish provisioning";

        auto [_, err] = common::utils::ExecCommand(mConfig.mFinishProvisioningCmdArgs);
        if (!err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    // Clear only after provisioning finish hooks succeeded.
    mIsProvisioningInProgress.store(false);

    return ErrorEnum::eNone;
}

Error IAMServer::OnDeprovision(const String& password)
{
    (void)password;

    if (!mConfig.mDeprovisionCmdArgs.empty()) {
        LOG_INF() << "Process on deprovisioning";

        auto [_, err] = common::utils::ExecCommand(mConfig.mDeprovisionCmdArgs);
        if (!err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    // Clear only after deprovision hooks succeeded.
    mIsProvisioningInProgress.store(false);

    return ErrorEnum::eNone;
}

Error IAMServer::OnEncryptDisk(const String& password)
{
    (void)password;

    if (!mConfig.mDiskEncryptionCmdArgs.empty()) {
        LOG_INF() << "Process on encrypt disk";

        auto [_, err] = common::utils::ExecCommand(mConfig.mDiskEncryptionCmdArgs);
        if (!err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    return ErrorEnum::eNone;
}

void IAMServer::OnNodeInfoChanged(const NodeInfo& info)
{
    LOG_DBG() << "Process on node info changed" << Log::Field("nodeID", info.mNodeID)
              << Log::Field("state", info.mState) << Log::Field("connected", info.mIsConnected);

    mPublicMessageHandler.OnNodeInfoChanged(info);
    mProtectedMessageHandler.OnNodeInfoChanged(info);
}

/***********************************************************************************************************************
 * Private
 **********************************************************************************************************************/

void IAMServer::SubjectsChanged(const Array<StaticString<cIDLen>>& subjects)
{
    LOG_INF() << "Subjects changed" << Log::Field("count", subjects.Size());

    mPublicMessageHandler.SubjectsChanged(subjects);
    mProtectedMessageHandler.SubjectsChanged(subjects);
}

void IAMServer::OnCertKeyChanged([[maybe_unused]] const CertInfo& info)
{
    LOG_INF() << "Certificate changed, restart IAM server";

    // Postpone the restart so certificate updates are not blocked, and reload the service certificate
    // after the cert handler releases its lock. Root-certificate notifications do not carry that certificate.
    mCertChangedResult = std::async(std::launch::async, [this]() {
        (void)sleep(1);

        auto certInfo = std::make_unique<CertInfo>();

        if (auto err = mCertHandler->GetCertKey(String(mConfig.mCertStorage.c_str()), {}, {}, *certInfo);
            !err.IsNone()) {
            LOG_ERR() << "Failed to get server certificate" << Log::Field(err);

            return;
        }

        auto [rootCertsPem, rootErr]
            = common::utils::LoadRootCertificates(*mCertHandler, *mCertLoader, *mCryptoProvider);
        if (!rootErr.IsNone()) {
            LOG_ERR() << "Failed to load root certificates" << Log::Field(rootErr);

            return;
        }

        try {
            mPublicCred = grpc::InsecureServerCredentials();
            mProtectedCred
                = common::utils::GetMTLSServerCredentials(*certInfo, rootCertsPem, *mCertLoader, *mCryptoProvider);
        } catch (const std::exception& e) {
            LOG_ERR() << "Failed to create server credentials" << Log::Field(common::utils::ToAosError(e));

            return;
        }

        if (auto err = Stop(); !err.IsNone()) {
            LOG_ERR() << "Failed to stop IAM server" << Log::Field(err);
        }

        if (auto err = Start(); !err.IsNone()) {
            LOG_ERR() << "Failed to start IAM server" << Log::Field(err);
        }
    });
}

void IAMServer::CreatePublicServer(const std::string& addr, const std::shared_ptr<grpc::ServerCredentials>& credentials)
{
    LOG_INF() << "Create public server" << Log::Field("url", addr.c_str());

    grpc::ServerBuilder builder;

    common::utils::SetGRPCServerOptions(builder);

    (void)builder.AddListeningPort(addr, credentials);

    mPublicMessageHandler.RegisterServices(builder);

    mPublicServer = builder.BuildAndStart();
}

void IAMServer::CreateProtectedServer(
    const std::string& addr, const std::shared_ptr<grpc::ServerCredentials>& credentials)
{
    LOG_INF() << "Create protected server" << Log::Field("url", addr.c_str());

    grpc::ServerBuilder builder;

    common::utils::SetGRPCServerOptions(builder);

    (void)builder.AddListeningPort(addr, credentials);

    mProtectedMessageHandler.RegisterServices(builder);

    mProtectedServer = builder.BuildAndStart();
}

} // namespace aos::iam::iamserver
