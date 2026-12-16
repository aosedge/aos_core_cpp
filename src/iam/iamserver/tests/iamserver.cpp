/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef OPENSSL_SUPPRESS_DEPRECATED
// Suppress deprecated warnings from OpenSSL to use ENGINE_* functions
#define OPENSSL_SUPPRESS_DEPRECATED
#endif

#include <cstring>
#include <filesystem>
#include <future>
#include <mutex>

#include <gmock/gmock.h>
#include <openssl/engine.h>

#include <core/common/crypto/certloader.hpp>
#include <core/common/crypto/cryptoprovider.hpp>
#include <core/common/tests/crypto/softhsmenv.hpp>
#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/mocks/identprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/common/tools/fs.hpp>
#include <core/common/tools/heapallocator.hpp>
#include <core/iam/certhandler/certhandler.hpp>
#include <core/iam/certhandler/certmodules/pkcs11/pkcs11.hpp>
#include <core/iam/tests/mocks/currentnodemock.hpp>
#include <core/iam/tests/mocks/nodemanagermock.hpp>
#include <core/iam/tests/mocks/permhandlermock.hpp>
#include <core/iam/tests/mocks/provisionmanagermock.hpp>

#include <common/utils/cryptohelper.hpp>
#include <common/utils/grpchelper.hpp>
#include <iam/database/database.hpp>
#include <iam/iamserver/iamserver.hpp>

#include "stubs/storagestub.hpp"

using namespace testing;

namespace aos::iam::iamserver {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

constexpr auto cTestDir = "iamserver_test_tmp";

std::string GetMigrationSourceDir()
{
    return std::filesystem::canonical(std::filesystem::path(__FILE__).parent_path() / "../../database/migration")
        .string();
}

/**
 * Waits for a log message containing the given text.
 */
class LogWaiter {
public:
    explicit LogWaiter(const std::string& text)
    {
        std::lock_guard lock {sMutex};

        sText    = text;
        sPromise = std::promise<void>();
        sFuture  = sPromise.get_future();
        sWaiting = true;

        Log::SetCallback(&LogWaiter::Callback);
    }

    ~LogWaiter()
    {
        tests::utils::InitLog();

        std::lock_guard lock {sMutex};

        sWaiting = false;
    }

    bool Wait(std::chrono::seconds timeout) { return sFuture.wait_for(timeout) == std::future_status::ready; }

private:
    static void Callback(const String& moduleName, LogLevel level, const String& message)
    {
        static const char* const sLevelStrings[] = {"DBG", "INF", "WRN", "ERR"};

        std::lock_guard lock {sMutex};

        std::cout << sLevelStrings[static_cast<size_t>(level.GetValue())] << " | " << moduleName.CStr() << " | "
                  << message.CStr() << std::endl;

        if (sWaiting && std::strstr(message.CStr(), sText.c_str()) != nullptr) {
            sWaiting = false;
            sPromise.set_value();
        }
    }

    static inline std::mutex         sMutex;
    static inline std::string        sText;
    static inline std::promise<void> sPromise;
    static inline std::future<void>  sFuture;
    static inline bool               sWaiting = false;
};

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class IAMServerTest : public Test {
protected:
    // Default parameters
    static constexpr auto cPIN                 = "admin";
    static constexpr auto cLabel               = "iam-server-test-slot";
    static constexpr auto cMaxModulesCount     = 3;
    static constexpr auto cSystemID            = "system-id";
    static constexpr auto cUnitModel           = "unit-model";
    static constexpr auto cProvisioningModeOn  = true;
    static constexpr auto cProvisioningModeOff = false;

    IAMServerTest()
        : mCertHandler(mAllocator)
    {
    }

    void RegisterPKCS11Module(const String& name, crypto::KeyType keyType = crypto::KeyTypeEnum::eRSA,
        certhandler::CertModuleTypeEnum certModuleType = certhandler::CertModuleTypeEnum::eCertKeyPair);

    template <typename T>
    std::unique_ptr<typename T::Stub> CreateCustomStub(const std::string& url, const bool insecure = false)
    {
        std::shared_ptr<grpc::ChannelCredentials> tlsChannelCreds;

        if (insecure) {
            tlsChannelCreds = grpc::InsecureChannelCredentials();
        } else {
            auto [rootCertsPem, err] = common::utils::LoadRootCertificates(mCertHandler, mCertLoader, mCryptoProvider);
            if (!err.IsNone()) {
                return nullptr;
            }

            tlsChannelCreds = common::utils::GetTLSClientCredentials(rootCertsPem);
        }

        if (tlsChannelCreds == nullptr) {
            return nullptr;
        }

        auto channel = grpc::CreateCustomChannel(url, tlsChannelCreds, common::utils::CreateGRPCChannelArguments());
        if (channel == nullptr) {
            return nullptr;
        }

        return T::NewStub(channel);
    }

    HeapAllocator mAllocator;

    IAMServer               mServer;
    CertInfo                mClientInfo;
    CertInfo                mServerInfo;
    config::IAMServerConfig mServerConfig;
    config::IAMClientConfig mClientConfig;
    database::Database      mDatabase;

    certhandler::CertHandler      mCertHandler;
    crypto::DefaultCryptoProvider mCryptoProvider;
    crypto::CertLoader            mCertLoader;

    // mocks
    iamclient::IdentProviderMock           mIdentProvider;
    permhandler::PermHandlerMock           mPermHandler;
    currentnode::CurrentNodeHandlerMock    mCurrentNodeHandler;
    nodemanager::NodeManagerMock           mNodeManager;
    iamclient::CertProviderMock            mCertProvider;
    provisionmanager::ProvisionManagerMock mProvisionManager;

protected:
    static aos::NodeInfo GetNodeInfo();

private:
    void SetUp() override;
    void TearDown() override;

    // CertHandler function
    certhandler::ModuleConfig       GetCertModuleConfig(crypto::KeyType keyType,
              certhandler::CertModuleTypeEnum certModuleType = certhandler::CertModuleTypeEnum::eCertKeyPair);
    certhandler::PKCS11ModuleConfig GetPKCS11ModuleConfig();
    void ApplyCertificate(const String& storageID, const String& subject, const String& intermKeyPath,
        const String& intermCertPath, uint64_t serial, CertInfo& certInfo);
    void ApplyRootCertificates();

    config::IAMServerConfig GetServerConfig();
    config::IAMClientConfig GetClientConfig();

    test::SoftHSMEnv                                         mSOFTHSMEnv;
    certhandler::StorageStub                                 mStorage;
    StaticArray<certhandler::PKCS11Module, cMaxModulesCount> mPKCS11Modules;
    StaticArray<certhandler::CertModule, cMaxModulesCount>   mCertModules;
};

void IAMServerTest::SetUp()
{
    tests::utils::InitLog();

    ASSERT_TRUE(mCryptoProvider.Init(mAllocator).IsNone());
    ASSERT_TRUE(mSOFTHSMEnv
                    .Init(mAllocator, "", "certhandler-integration-tests", SOFTHSM_BASE_IAM_DIR "/softhsm2.conf",
                        SOFTHSM_BASE_IAM_DIR "/tokens", SOFTHSM2_LIB)
                    .IsNone());
    ASSERT_TRUE(mCertLoader.Init(mAllocator, mCryptoProvider, mSOFTHSMEnv.GetManager()).IsNone());

    RegisterPKCS11Module("client");
    ASSERT_TRUE(mCertHandler.SetOwner("client", cPIN).IsNone());

    RegisterPKCS11Module("server");
    RegisterPKCS11Module("rootcerts", crypto::KeyTypeEnum::eRSA, certhandler::CertModuleTypeEnum::eRootCerts);

    ApplyCertificate("client", "client", CERTIFICATES_IAM_DIR "/client_int.key", CERTIFICATES_IAM_DIR "/client_int.cer",
        0x3333444, mClientInfo);
    ApplyCertificate("server", "localhost", CERTIFICATES_IAM_DIR "/server_int.key",
        CERTIFICATES_IAM_DIR "/server_int.cer", 0x3333333, mServerInfo);
    ApplyRootCertificates();

    std::filesystem::remove_all(cTestDir);

    mServerConfig = GetServerConfig();
    mClientConfig = GetClientConfig();

    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo).WillRepeatedly(Invoke([&](NodeInfo& nodeInfo) {
        nodeInfo.mNodeID   = "node0";
        nodeInfo.mNodeType = GetNodeInfo().mNodeType;
        nodeInfo.mAttrs.PushBack({"MainNode", ""});

        LOG_DBG() << "CurrentNodeHandler::GetCurrentNodeInfo: " << nodeInfo.mNodeID.CStr() << ", "
                  << nodeInfo.mNodeType.CStr();

        return ErrorEnum::eNone;
    }));
}

void IAMServerTest::TearDown()
{
    std::filesystem::remove_all(cTestDir);

    if (auto engine = ENGINE_by_id("pkcs11"); engine != nullptr) {
        // Clear the PKCS#11 engine cache like slots/sessions
        ENGINE_get_finish_function(engine)(engine);
    }

    fs::ClearDir(SOFTHSM_BASE_IAM_DIR "/tokens");
}

void IAMServerTest::RegisterPKCS11Module(
    const String& name, crypto::KeyType keyType, certhandler::CertModuleTypeEnum certModuleType)
{
    ASSERT_TRUE(mPKCS11Modules.EmplaceBack().IsNone());
    ASSERT_TRUE(mCertModules.EmplaceBack().IsNone());
    auto& pkcs11Module = mPKCS11Modules.Back();
    auto& certModule   = mCertModules.Back();
    ASSERT_TRUE(pkcs11Module.Init(mAllocator, name, GetPKCS11ModuleConfig(), mSOFTHSMEnv.GetManager(), mCryptoProvider)
                    .IsNone());
    ASSERT_TRUE(certModule
                    .Init(mAllocator, name, GetCertModuleConfig(keyType, certModuleType), mCryptoProvider, pkcs11Module,
                        mStorage)
                    .IsNone());
    ASSERT_TRUE(mCertHandler.RegisterModule(certModule).IsNone());
}

config::IAMServerConfig IAMServerTest::GetServerConfig()
{
    config::IAMServerConfig config;

    config.mCertStorage               = "server";
    config.mIAMPublicServerURL        = "localhost:8088";
    config.mIAMProtectedServerURL     = "localhost:8089";
    config.mFinishProvisioningCmdArgs = config.mDiskEncryptionCmdArgs = {};

    return config;
}

config::IAMClientConfig IAMServerTest::GetClientConfig()
{
    config::IAMClientConfig config;

    config.mCertStorage               = "client";
    config.mMainIAMPublicServerURL    = "localhost:8088";
    config.mMainIAMProtectedServerURL = "localhost:8089";
    config.mFinishProvisioningCmdArgs = config.mDiskEncryptionCmdArgs = {};

    return config;
}

NodeInfo IAMServerTest::GetNodeInfo()
{
    NodeInfo nodeInfo;

    nodeInfo.mNodeType = "iam-node-type";

    return nodeInfo;
}

certhandler::ModuleConfig IAMServerTest::GetCertModuleConfig(
    crypto::KeyType keyType, certhandler::CertModuleTypeEnum certModuleType)
{
    certhandler::ModuleConfig config;

    config.mKeyType = keyType;
    config.mMaxCertificates
        = certModuleType == certhandler::CertModuleTypeEnum::eRootCerts ? 2 * crypto::cMaxNumRootCerts : 2;
    config.mExtendedKeyUsage.EmplaceBack(certhandler::ExtendedKeyUsageEnum::eClientAuth);
    config.mAlternativeNames.EmplaceBack("epam.com");
    config.mAlternativeNames.EmplaceBack("www.epam.com");
    config.mSkipValidation = false;
    config.mCertType       = certModuleType;

    return config;
}

certhandler::PKCS11ModuleConfig IAMServerTest::GetPKCS11ModuleConfig()
{
    certhandler::PKCS11ModuleConfig config;

    config.mLibrary         = SOFTHSM2_LIB;
    config.mSlotID          = mSOFTHSMEnv.GetSlotID();
    config.mUserPINPath     = CERTIFICATES_IAM_DIR "/pin.txt";
    config.mModulePathInURL = true;

    return config;
}

void IAMServerTest::ApplyCertificate(const String& storageID, const String& subject, const String& intermKeyPath,
    const String& intermCertPath, uint64_t serial, CertInfo& certInfo)
{
    StaticString<crypto::cCSRPEMLen> csr;
    ASSERT_TRUE(mCertHandler.CreateKey(storageID, subject, cPIN, csr).IsNone());

    // create certificate from CSR, CA priv key, CA cert
    StaticString<crypto::cPrivKeyPEMLen> intermKey;
    ASSERT_TRUE(fs::ReadFileToString(intermKeyPath, intermKey).IsNone());

    StaticString<crypto::cCertPEMLen> intermCert;
    ASSERT_TRUE(fs::ReadFileToString(intermCertPath, intermCert).IsNone());

    auto                              serialArr = Array<uint8_t>(reinterpret_cast<uint8_t*>(&serial), sizeof(serial));
    StaticString<crypto::cCertPEMLen> clientCertChain;

    ASSERT_TRUE(mCryptoProvider.CreateClientCert(csr, intermKey, intermCert, serialArr, clientCertChain).IsNone());

    // add intermediate cert to the chain
    clientCertChain.Append(intermCert);

    // add CA certificate to the chain
    StaticString<crypto::cCertPEMLen> caCert;

    ASSERT_TRUE(fs::ReadFileToString(CERTIFICATES_IAM_DIR "/ca.cer", caCert).IsNone());
    clientCertChain.Append(caCert);

    // apply client certificate
    ASSERT_TRUE(mCertHandler.ApplyCertificate(storageID, clientCertChain, certInfo).IsNone());
    EXPECT_EQ(certInfo.mSerial, serialArr);
}

void IAMServerTest::ApplyRootCertificates()
{
    StaticString<crypto::cCertPEMLen>                   caCert;
    StaticArray<StaticString<crypto::cCertPEMLen>, 1>   pemCerts;
    StaticArray<CertInfo, certhandler::cCertsPerModule> resCerts;

    ASSERT_TRUE(fs::ReadFileToString(CERTIFICATES_IAM_DIR "/ca.cer", caCert).IsNone());
    ASSERT_TRUE(pemCerts.PushBack(caCert).IsNone());
    ASSERT_TRUE(mCertHandler.UpdateRootCerts(pemCerts, resCerts).IsNone());
    ASSERT_FALSE(resCerts.IsEmpty());
}

/***********************************************************************************************************************
 * IAMServer tests
 **********************************************************************************************************************/

TEST_F(IAMServerTest, InitFailsOnHandlersInit)
{
    // public message handler initialization fails
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(mNodeManager, SetNodeInfo).Times(0);

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
}

TEST_F(IAMServerTest, InitWithInsecureChannelsSucceeds)
{
    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_TRUE(mServer.Start().IsNone());
    ASSERT_TRUE(mServer.Stop().IsNone());
}

TEST_F(IAMServerTest, InitWithSecureChannelsSucceeds)
{
    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOff);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_TRUE(mServer.Start().IsNone());
    ASSERT_TRUE(mServer.Stop().IsNone());
}

TEST_F(IAMServerTest, InitWithSecureChannelsFails)
{
    mServerConfig.mCertStorage = "unknown";

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOff);
    ASSERT_FALSE(err.IsNone());
}

TEST_F(IAMServerTest, OnNodeInfoChange)
{
    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_TRUE(mServer.Start().IsNone());

    NodeInfo nodeInfo;

    ASSERT_NO_THROW(mServer.OnNodeInfoChanged(nodeInfo));
    ASSERT_TRUE(mServer.Stop().IsNone());
}

TEST_F(IAMServerTest, PublicIdentityServiceIsNotImplementedOnSecondaryNode)
{
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo).WillRepeatedly(Invoke([&](NodeInfo& nodeInfo) {
        nodeInfo.mNodeID   = "node0";
        nodeInfo.mNodeType = GetNodeInfo().mNodeType;

        return ErrorEnum::eNone;
    }));

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_TRUE(mServer.Start().IsNone());

    auto stub = CreateCustomStub<iamproto::IAMPublicIdentityService>(
        mServerConfig.mIAMProtectedServerURL, cProvisioningModeOn);

    EXPECT_NE(stub, nullptr) << "Failed to create a stub";

    grpc::ClientContext  context;
    iamproto::SystemInfo response;

    auto status = stub->GetSystemInfo(&context, {}, &response);

    EXPECT_EQ(status.error_code(), grpc::StatusCode::UNIMPLEMENTED)
        << "IAMPublicIdentityService must be unimplemented: code = " << status.error_code()
        << ", message = " << status.error_message();

    ASSERT_TRUE(mServer.Stop().IsNone());
}

TEST_F(IAMServerTest, PublicNodesServiceIsNotImplementedOnSecondaryNode)
{
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo).WillRepeatedly(Invoke([&](NodeInfo& nodeInfo) {
        nodeInfo.mNodeID   = "node0";
        nodeInfo.mNodeType = GetNodeInfo().mNodeType;

        return ErrorEnum::eNone;
    }));

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_TRUE(mServer.Start().IsNone());

    auto stub
        = CreateCustomStub<iamproto::IAMPublicNodesService>(mServerConfig.mIAMProtectedServerURL, cProvisioningModeOn);

    EXPECT_NE(stub, nullptr) << "Failed to create a stub";

    grpc::ClientContext context;
    iamproto::NodesID   response;

    auto status = stub->GetAllNodeIDs(&context, {}, &response);

    EXPECT_EQ(status.error_code(), grpc::StatusCode::UNIMPLEMENTED)
        << "IAMPublicNodesService must be unimplemented: code = " << status.error_code()
        << ", message = " << status.error_message();

    ASSERT_TRUE(mServer.Stop().IsNone());
}

TEST_F(IAMServerTest, CertificateServiceIsNotImplementedOnSecondaryNode)
{
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo).WillRepeatedly(Invoke([&](NodeInfo& nodeInfo) {
        nodeInfo.mNodeID   = "node0";
        nodeInfo.mNodeType = GetNodeInfo().mNodeType;

        return ErrorEnum::eNone;
    }));

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_TRUE(mServer.Start().IsNone());
    auto stub
        = CreateCustomStub<iamproto::IAMCertificateService>(mServerConfig.mIAMProtectedServerURL, cProvisioningModeOn);

    EXPECT_NE(stub, nullptr) << "Failed to create a stub";

    grpc::ClientContext         context;
    iamproto::CreateKeyRequest  request;
    iamproto::CreateKeyResponse response;

    auto status = stub->CreateKey(&context, request, &response);

    EXPECT_EQ(status.error_code(), grpc::StatusCode::UNIMPLEMENTED)
        << "IAMCertificateService must be unimplemented: code = " << status.error_code()
        << ", message = " << status.error_message();

    ASSERT_TRUE(mServer.Stop().IsNone());
}

TEST_F(IAMServerTest, ProvisioningServiceIsNotImplementedOnSecondaryNode)
{
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo).WillRepeatedly(Invoke([&](NodeInfo& nodeInfo) {
        nodeInfo.mNodeID   = "node0";
        nodeInfo.mNodeType = GetNodeInfo().mNodeType;

        return ErrorEnum::eNone;
    }));

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_TRUE(mServer.Start().IsNone());

    auto stub
        = CreateCustomStub<iamproto::IAMProvisioningService>(mServerConfig.mIAMProtectedServerURL, cProvisioningModeOn);

    EXPECT_NE(stub, nullptr) << "Failed to create a stub";

    grpc::ClientContext                   context;
    iamproto::GetCertKeyStorageIDsRequest request;
    iamproto::CertKeyStorageIDs           response;

    auto status = stub->GetCertKeyStorageIDs(&context, request, &response);

    EXPECT_EQ(status.error_code(), grpc::StatusCode::UNIMPLEMENTED)
        << "IAMProvisioningService must be unimplemented: code = " << status.error_code()
        << ", message = " << status.error_message();

    ASSERT_TRUE(mServer.Stop().IsNone());
}

TEST_F(IAMServerTest, NodesServiceIsNotImplementedOnSecondaryNode)
{
    EXPECT_CALL(mCurrentNodeHandler, GetCurrentNodeInfo).WillRepeatedly(Invoke([&](NodeInfo& nodeInfo) {
        nodeInfo.mNodeID   = "node0";
        nodeInfo.mNodeType = GetNodeInfo().mNodeType;

        return ErrorEnum::eNone;
    }));

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_TRUE(mServer.Start().IsNone());

    auto stub = CreateCustomStub<iamproto::IAMNodesService>(mServerConfig.mIAMProtectedServerURL, cProvisioningModeOn);

    EXPECT_NE(stub, nullptr) << "Failed to create a stub";

    grpc::ClientContext         context;
    iamproto::PauseNodeRequest  request;
    iamproto::PauseNodeResponse response;

    auto status = stub->PauseNode(&context, request, &response);

    EXPECT_EQ(status.error_code(), grpc::StatusCode::UNIMPLEMENTED)
        << "IAMNodesService must be unimplemented: code = " << status.error_code()
        << ", message = " << status.error_message();

    ASSERT_TRUE(mServer.Stop().IsNone());
}

/***********************************************************************************************************************
 * Provisioning callbacks tests
 **********************************************************************************************************************/

TEST_F(IAMServerTest, ProvisioningCallbacksWithoutCommandsSucceed)
{
    mServerConfig.mStartProvisioningCmdArgs  = {};
    mServerConfig.mFinishProvisioningCmdArgs = {};
    mServerConfig.mDeprovisionCmdArgs        = {};
    mServerConfig.mDiskEncryptionCmdArgs     = {};

    config::DatabaseConfig dbConfig;

    dbConfig.mWorkingDir          = (std::filesystem::path(cTestDir) / "db").string();
    dbConfig.mMigrationPath       = GetMigrationSourceDir();
    dbConfig.mMergedMigrationPath = (std::filesystem::path(cTestDir) / "merged-migration").string();

    {
        auto dbErr = mDatabase.Init(dbConfig, true);
        ASSERT_TRUE(dbErr.IsNone()) << dbErr.Message();
    }

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(mServer.OnStartProvisioning(cPIN).IsNone());
    EXPECT_TRUE(mServer.OnEncryptDisk(cPIN).IsNone());
    EXPECT_TRUE(mServer.OnFinishProvisioning(cPIN).IsNone());
    EXPECT_TRUE(mServer.OnDeprovision(cPIN).IsNone());

    // finish provisioning saves the in-memory database to the working dir
    EXPECT_TRUE(std::filesystem::exists(std::filesystem::path(dbConfig.mWorkingDir) / "iamanager.db"));
}

TEST_F(IAMServerTest, ProvisioningCallbacksRunCommands)
{
    const auto markerDir = std::filesystem::absolute(cTestDir);

    std::filesystem::create_directories(markerDir);

    auto touch = [&markerDir](const std::string& name) {
        return std::vector<std::string> {"/bin/sh", "-c", "touch " + (markerDir / name).string()};
    };

    mServerConfig.mStartProvisioningCmdArgs  = touch("start");
    mServerConfig.mFinishProvisioningCmdArgs = touch("finish");
    mServerConfig.mDeprovisionCmdArgs        = touch("deprovision");
    mServerConfig.mDiskEncryptionCmdArgs     = touch("encrypt");

    config::DatabaseConfig dbConfig;

    dbConfig.mWorkingDir          = (markerDir / "db").string();
    dbConfig.mMigrationPath       = GetMigrationSourceDir();
    dbConfig.mMergedMigrationPath = (markerDir / "merged-migration").string();

    {
        auto dbErr = mDatabase.Init(dbConfig, true);
        ASSERT_TRUE(dbErr.IsNone()) << dbErr.Message();
    }

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(mServer.OnStartProvisioning(cPIN).IsNone());
    EXPECT_TRUE(mServer.OnEncryptDisk(cPIN).IsNone());
    EXPECT_TRUE(mServer.OnFinishProvisioning(cPIN).IsNone());
    EXPECT_TRUE(mServer.OnDeprovision(cPIN).IsNone());

    for (const auto& name : {"start", "finish", "deprovision", "encrypt"}) {
        EXPECT_TRUE(std::filesystem::exists(markerDir / name)) << name;
    }
}

TEST_F(IAMServerTest, ProvisioningCallbacksFailOnCommandError)
{
    const std::vector<std::string> cFailCmd = {"/bin/sh", "-c", "exit 1"};

    mServerConfig.mStartProvisioningCmdArgs  = cFailCmd;
    mServerConfig.mFinishProvisioningCmdArgs = cFailCmd;
    mServerConfig.mDeprovisionCmdArgs        = cFailCmd;
    mServerConfig.mDiskEncryptionCmdArgs     = cFailCmd;

    config::DatabaseConfig dbConfig;

    dbConfig.mWorkingDir          = (std::filesystem::path(cTestDir) / "db").string();
    dbConfig.mMigrationPath       = GetMigrationSourceDir();
    dbConfig.mMergedMigrationPath = (std::filesystem::path(cTestDir) / "merged-migration").string();

    {
        auto dbErr = mDatabase.Init(dbConfig, true);
        ASSERT_TRUE(dbErr.IsNone()) << dbErr.Message();
    }

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_FALSE(mServer.OnStartProvisioning(cPIN).IsNone());
    EXPECT_FALSE(mServer.OnEncryptDisk(cPIN).IsNone());
    EXPECT_FALSE(mServer.OnFinishProvisioning(cPIN).IsNone());
    EXPECT_FALSE(mServer.OnDeprovision(cPIN).IsNone());
}

TEST_F(IAMServerTest, FinishProvisioningFailsOnDatabaseSave)
{
    mServerConfig.mFinishProvisioningCmdArgs = {"/bin/sh", "-c", "exit 0"};

    // database is not initialized
    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(mServer.OnFinishProvisioning(cPIN).Is(ErrorEnum::eWrongState));
}

/***********************************************************************************************************************
 * Init error tests
 **********************************************************************************************************************/

TEST_F(IAMServerTest, InitFailsOnGetSystemInfo)
{
    EXPECT_CALL(mIdentProvider, GetSystemInfo).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(mNodeManager, SetNodeInfo).Times(0);

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
}

TEST_F(IAMServerTest, InitFailsOnSetNodeInfo)
{
    EXPECT_CALL(mNodeManager, SetNodeInfo).WillOnce(Invoke([](const NodeInfo& info) {
        EXPECT_EQ(info.mNodeID, "node0");
        EXPECT_TRUE(info.mIsConnected);

        return ErrorEnum::eFailed;
    }));

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
}

TEST_F(IAMServerTest, InitFailsOnSubscribeListener)
{
    EXPECT_CALL(mNodeManager, SubscribeListener).WillOnce(Return(ErrorEnum::eFailed));

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
}

TEST_F(IAMServerTest, StartTwiceAndAddressWithoutHost)
{
    mServerConfig.mIAMPublicServerURL    = ":8392";
    mServerConfig.mIAMProtectedServerURL = ":8393";

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_TRUE(mServer.Start().IsNone());
    EXPECT_TRUE(mServer.Start().IsNone());

    auto stub = CreateCustomStub<iamanager::IAMVersionService>("localhost:8392", true);
    ASSERT_NE(stub, nullptr);

    grpc::ClientContext   context;
    iamanager::APIVersion response;

    auto status = stub->GetAPIVersion(&context, {}, &response);

    EXPECT_TRUE(status.ok()) << status.error_message();

    ASSERT_TRUE(mServer.Stop().IsNone());
    EXPECT_TRUE(mServer.Stop().IsNone());
}

/***********************************************************************************************************************
 * Notification tests
 **********************************************************************************************************************/

TEST_F(IAMServerTest, SubjectsChangedIsSentToSubscribers)
{
    mServerConfig.mIAMPublicServerURL    = "localhost:8394";
    mServerConfig.mIAMProtectedServerURL = "localhost:8395";

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOn);
    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_TRUE(mServer.Start().IsNone());

    StaticArray<StaticString<cIDLen>, 2> subjects;

    ASSERT_TRUE(subjects.PushBack("subject1").IsNone());
    ASSERT_TRUE(subjects.PushBack("subject2").IsNone());

    // The last notification is kept and sent to new subscribers.
    static_cast<aos::iamclient::SubjectsListenerItf&>(mServer).SubjectsChanged(subjects);

    auto stub = CreateCustomStub<iamproto::IAMPublicIdentityService>(mServerConfig.mIAMPublicServerURL, true);
    ASSERT_NE(stub, nullptr);

    grpc::ClientContext context;
    iamproto::Subjects  response;

    auto reader = stub->SubscribeSubjectsChanged(&context, {});

    ASSERT_TRUE(reader->Read(&response));
    ASSERT_EQ(response.subjects_size(), 2);
    EXPECT_EQ(response.subjects(0), "subject1");
    EXPECT_EQ(response.subjects(1), "subject2");

    ASSERT_TRUE(mServer.Stop().IsNone());

    EXPECT_FALSE(reader->Read(&response));
}

TEST_F(IAMServerTest, CertChangeRestartsServer)
{
    mServerConfig.mIAMPublicServerURL    = "localhost:8396";
    mServerConfig.mIAMProtectedServerURL = "localhost:8397";

    auto err = mServer.Init(mServerConfig, mCertHandler, mIdentProvider, mPermHandler, mCertLoader, mCryptoProvider,
        mCurrentNodeHandler, mNodeManager, mCertProvider, mProvisionManager, mDatabase, cProvisioningModeOff);
    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_TRUE(mServer.Start().IsNone());

    {
        // The server is restarted asynchronously after root certificates are changed: wait for the protected server
        // to be recreated. The restart is completed before the server is destroyed.
        LogWaiter waiter("Create protected server");

        StaticString<crypto::cCertPEMLen>                   rootCert;
        StaticArray<StaticString<crypto::cCertPEMLen>, 1>   pemCerts;
        StaticArray<CertInfo, certhandler::cCertsPerModule> certInfos;

        ASSERT_TRUE(fs::ReadFileToString(CERTIFICATES_IAM_DIR "/client_int.cer", rootCert).IsNone());
        ASSERT_TRUE(pemCerts.PushBack(rootCert).IsNone());
        ASSERT_TRUE(mCertHandler.UpdateRootCerts(pemCerts, certInfos).IsNone());

        ASSERT_TRUE(waiter.Wait(std::chrono::seconds(10)));
    }
}

} // namespace aos::iam::iamserver
