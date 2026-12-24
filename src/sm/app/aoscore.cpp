/*
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <core/common/tools/logger.hpp>

#include <common/utils/exception.hpp>
#include <common/version/version.hpp>
#include <sm/config/config.hpp>

#include "aoscore.hpp"

namespace aos::sm::app {

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

void AosCore::Init(const std::string& configFile)
{
    auto err = mLogger.Init();
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize logger");

    LOG_INF() << "Init SM" << Log::Field("version", AOS_CORE_CPP_VERSION);
    LOG_DBG() << "Aos core size" << Log::Field("size", sizeof(AosCore));

    // Initialize Aos modules

    err = config::ParseConfig(configFile.empty() ? cDefaultConfigFile : configFile, mConfig);
    AOS_ERROR_CHECK_AND_THROW(err, "can't parse config");

    // Initialize crypto provider

    err = mCryptoProvider.Init(mAllocator);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize crypto provider");

    // Initialize PKCS11 manager

    err = mPKCS11Manager.Init(mAllocator);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize PKCS11 manager");

    // Initialize cert loader

    err = mCertLoader.Init(mAllocator, mCryptoProvider, mPKCS11Manager);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize cert loader");

    // Initialize TLS credentials

    err = mTLSCredentials.Init(mIAMClient, mCertLoader, mCryptoProvider);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize TLS credentials");

    // Initialize IAM client

    err = mIAMClient.Init(mConfig.mIAMProtectedServerURL, mConfig.mIAMClientConfig.mIAMPublicServerURL,
        mConfig.mCertStorage, mTLSCredentials, "sm");
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize IAM client");

    auto nodeInfo = std::make_unique<NodeInfo>();

    err = mIAMClient.GetCurrentNodeInfo(*nodeInfo);
    AOS_ERROR_CHECK_AND_THROW(err, "can't get node info");

    // Initialize resource manager

    err = mResourceManager.Init({mConfig.mResourcesConfigFile.c_str()});
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize resource manager");

    // Initialize database

    err = mDatabase.Init(mConfig.mWorkingDir, mConfig.mMigration);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize database");

    // Initialize network manager

    err = mNetworkInterfaceManager.Init(mCryptoProvider);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize network interface manager");

    err = mNamespaceManager.Init(mNetworkInterfaceManager);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize namespace manager");

    err = mFirewall.Init(mNFTables);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize firewall");

    err = mBridgeNetwork.Init(mNetworkInterfaceManager);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize bridge network");

    err = mBandwidth.Init(mTC, mNetworkInterfaceManager, mNetworkInterfaceManager);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize bandwidth");

    err = mDNSName.Init(mConfig.mWorkingDir + "/dns", mProcessSpawner);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize DNS name");

    err = mTrafficMonitor.Init(mDatabase, mNFTables);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize traffic monitor");

    err = mNetworkManager.Init(mAllocator, mDatabase, mBridgeNetwork, mFirewall, mBandwidth, mDNSName, mTrafficMonitor,
        mNamespaceManager, mNetworkInterfaceManager, mCryptoProvider, mNetworkInterfaceManager, mSMClient,
        nodeInfo->mNodeID.CStr());
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize network manager");

    // Initialize node monitoring provider

    err = mNodeMonitoringProvider.Init(mIAMClient, mNetworkManager);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize node monitoring provider");

    // Initialize file info provider

    err = mFileInfoProvider.Init(mAllocator, mCryptoProvider);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize file info provider");

    // Initialize runtimes

    err = mRuntimes.Init(mConfig.mLauncher, mIAMClient, mImageManager, mNetworkManager, mIAMClient, mResourceManager,
        mOCISpec, mLauncher, mSystemdConn, mInstanceIDProvider, mDatabase, mFileInfoProvider);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize runtimes");

    auto runtimes = std::make_unique<StaticArray<launcher::RuntimeItf*, cMaxNumNodeRuntimes>>();

    err = mRuntimes.GetRuntimes(*runtimes);
    AOS_ERROR_CHECK_AND_THROW(err, "can't get runtimes");

    // Initialize images space allocator

    err = mImagesSpaceAllocator.Init(mAllocator, mConfig.mImageManager.mImagePath, mPlatformFS,
        mConfig.mImageManager.mPartLimit, &mImageManager.GetItemRemover());
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize images space allocator");

    // Initialize downloader

    err = mDownloader.Init(mConfig.mSMClientConfig.mCertStorage, mIAMClient, mCertLoader, mCryptoProvider);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize downloader");

    // Initialize image handler
    err = mImageHandler.Init();
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize image handler");

    // Initialize image manager

    err = mImageManager.Init(mConfig.mImageManager, mSMClient, mDatabase, mImagesSpaceAllocator, mDownloader,
        mImageHandler, mFileInfoProvider, mOCISpec, mPlatformFS, mAllocator);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize image manager");

    // Initialize launcher

    err = mLauncher.Init(mAllocator, *runtimes, mImageManager, mImageManager, mStatusHandler, mIAMClient, mDatabase,
        mOCISpec, mImageManager, mSMClient, mNetworkManager, mInstanceIDProvider, mResourceManager);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize launcher");

    // Initialize node config handler

    err = mNodeConfigHandler.Init(mAllocator, {mConfig.mNodeConfigFile.c_str()}, mJSONProvider);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize node config handler");

    // Initialize monitoring

    err = mMonitoring.Init(mAllocator, mConfig.mMonitoring, mNodeConfigHandler, mIAMClient, mSMClient, mSMClient,
        mNodeMonitoringProvider, &mLauncher);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize monitoring");

    // Initialize logprovider

    err = mLogProvider.Init(mConfig.mLogging, mRuntimes.GetContainerRuntime(), mSMClient);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize logprovider");

    // Initialize SM client

    err = mSMClient.Init(mConfig.mSMClientConfig, nodeInfo->mNodeID.CStr(), mTLSCredentials, mIAMClient, mLauncher,
        mResourceManager, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mNetworkManager);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize SM client");

    // Initialize status handler

    err = mStatusHandler.Init(mAllocator, mIAMClient, mSMClient, mSMClient);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize status handler");

    // Initialize journalalerts

    err = mJournalAlerts.Init(mConfig.mJournalAlerts, mDatabase, mSMClient);
    AOS_ERROR_CHECK_AND_THROW(err, "can't initialize journalalerts");
}

void AosCore::Start()
{
    auto err = mNetworkManager.Start();
    AOS_ERROR_CHECK_AND_THROW(err, "can't start network manager");

    mCleanupManager.AddCleanup([this]() {
        if (auto err = mNetworkManager.Stop(); !err.IsNone()) {
            LOG_ERR() << "Can't stop network manager: err=" << err;
        }
    });

    err = mImageManager.Start();
    AOS_ERROR_CHECK_AND_THROW(err, "can't start image manager");

    mCleanupManager.AddCleanup([this]() {
        if (auto err = mImageManager.Stop(); !err.IsNone()) {
            LOG_ERR() << "Can't stop image manager: err=" << err;
        }
    });

    err = mLauncher.Start();
    AOS_ERROR_CHECK_AND_THROW(err, "can't start launcher");

    mCleanupManager.AddCleanup([this]() {
        if (auto err = mLauncher.Stop(); !err.IsNone()) {
            LOG_ERR() << "Can't stop launcher: err=" << err;
        }
    });

    err = mNodeMonitoringProvider.Start();
    AOS_ERROR_CHECK_AND_THROW(err, "can't start node monitoring provider");

    mCleanupManager.AddCleanup([this]() {
        if (auto err = mNodeMonitoringProvider.Stop(); !err.IsNone()) {
            LOG_ERR() << "Can't stop node monitoring provider: err=" << err;
        }
    });

    err = mMonitoring.Start();
    AOS_ERROR_CHECK_AND_THROW(err, "can't start monitoring");

    mCleanupManager.AddCleanup([this]() {
        if (auto err = mMonitoring.Stop(); !err.IsNone()) {
            LOG_ERR() << "Can't stop monitoring: err=" << err;
        }
    });

    err = mLogProvider.Start();
    AOS_ERROR_CHECK_AND_THROW(err, "can't start logprovider");

    mCleanupManager.AddCleanup([this]() {
        if (auto err = mLogProvider.Stop(); !err.IsNone()) {
            LOG_ERR() << "Can't stop logprovider: err=" << err;
        }
    });

    err = mJournalAlerts.Start();
    AOS_ERROR_CHECK_AND_THROW(err, "can't start journalalerts");

    mCleanupManager.AddCleanup([this]() {
        if (auto err = mJournalAlerts.Stop(); !err.IsNone()) {
            LOG_ERR() << "Can't stop journalalerts: err=" << err;
        }
    });

    // Status handler subscribes to SM client connection: it should be started before SM client to not miss the first
    // OnConnect.
    err = mStatusHandler.Start();
    AOS_ERROR_CHECK_AND_THROW(err, "can't start status handler");

    mCleanupManager.AddCleanup([this]() {
        if (auto err = mStatusHandler.Stop(); !err.IsNone()) {
            LOG_ERR() << "Can't stop status handler" << Log::Field(err);
        }
    });

    // ConnectListener must be subscribed before Start() to not miss the first OnConnect.
    err = mSMClient.SubscribeListener(mNetworkManager);
    AOS_ERROR_CHECK_AND_THROW(err, "can't subscribe connect listener");

    err = mSMClient.Start();
    AOS_ERROR_CHECK_AND_THROW(err, "can't start SM client");

    mCleanupManager.AddCleanup([this]() {
        if (auto err = mSMClient.Stop(); !err.IsNone()) {
            LOG_ERR() << "Can't stop SM client: err=" << err;
        }

        if (auto err = mSMClient.UnsubscribeListener(mNetworkManager); !err.IsNone()) {
            LOG_ERR() << "Can't unsubscribe connect listener" << Log::Field(err);
        }
    });
}

void AosCore::Stop()
{
    mCleanupManager.ExecuteCleanups();
}

void AosCore::SetLogBackend(common::logger::Logger::Backend backend)
{
    mLogger.SetBackend(backend);
}

void AosCore::SetLogLevel(const LogLevel& level)
{
    mLogger.SetLogLevel(level);
}

} // namespace aos::sm::app
