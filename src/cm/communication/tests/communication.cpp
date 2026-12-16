/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <atomic>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <regex>
#include <thread>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <core/cm/tests/mocks/rootcertsmock.hpp>
#include <core/common/crypto/certloader.hpp>
#include <core/common/crypto/cryptoprovider.hpp>
#include <core/common/tests/crypto/softhsmenv.hpp>
#include <core/common/tests/mocks/certhandlermock.hpp>
#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/mocks/currentnodeinfoprovidermock.hpp>
#include <core/common/tests/mocks/identprovidermock.hpp>
#include <core/common/tests/mocks/provisioningmock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>
#include <core/common/tools/fs.hpp>
#include <core/common/tools/heapallocator.hpp>
#include <core/common/types/state.hpp>
#include <core/iam/certhandler/certmodules/pkcs11/pkcs11.hpp>

#include <common/cloudprotocol/servicediscovery.hpp>
#include <common/tests/stubs/storagestub.hpp>
#include <common/utils/cryptohelper.hpp>
#include <common/utils/pkcs11helper.hpp>

#include <cm/communication/communication.hpp>

#include "mocks/launchermock.hpp"
#include "mocks/smcontrollermock.hpp"
#include "mocks/storagestatemock.hpp"
#include "mocks/updatemanagermock.hpp"
#include "stubs/certprovider.hpp"
#include "stubs/connectionsubscriber.hpp"
#include "stubs/httpserver.hpp"

using namespace testing;

namespace aos::cm::communication {

namespace {

/***********************************************************************************************************************
 * Constants
 **********************************************************************************************************************/

constexpr auto cConnectedEvent      = true;
constexpr auto cDisconnectedEvent   = false;
constexpr auto cDiscoveryServerPort = 3344;
constexpr auto cDiscoveryServerURL  = "https://localhost:3344";
constexpr auto cWebSocketServiceURL = "wss://localhost:3345";
constexpr auto cCloudServerPort     = 3345;
constexpr auto cCertificate         = "online";
constexpr auto cTestDir             = "/tmp/aos_test/cm_communication";
constexpr auto cMessageTxn          = "fb6e8461-2601-4f9a-8957-7ab4e52f304c";
constexpr auto cMessageHeader       = R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)";

/***********************************************************************************************************************
 * Mocks
 **********************************************************************************************************************/

class UUIDItfStub : public crypto::UUIDItf {
public:
    void SetUUID(const uuid::UUID& uuid)
    {
        std::lock_guard lock {mMutex};

        mUUIDs.push_back(uuid);
    }

    void SetUUID(const String& uuidStr)
    {
        std::lock_guard lock {mMutex};

        auto result = uuid::StringToUUID(uuidStr);
        AOS_ERROR_CHECK_AND_THROW(result.mError, "Failed to convert string to UUID");

        mUUIDs.push_back(result.mValue);
    }

    RetWithError<uuid::UUID> CreateUUIDv4()
    {
        std::lock_guard lock {mMutex};

        if (mUUIDs.empty()) {
            return RetWithError<uuid::UUID>({}, ErrorEnum::eFailed);
        }

        if (mUUIDs.size() == 1) {
            return RetWithError<uuid::UUID>(mUUIDs[0], ErrorEnum::eNone);
        }

        const auto uuid = mUUIDs[0];
        mUUIDs.erase(mUUIDs.begin());

        return RetWithError<uuid::UUID>(uuid, ErrorEnum::eNone);
    }

    RetWithError<uuid::UUID> CreateUUIDv5(const uuid::UUID&, const Array<uint8_t>&)
    {
        return RetWithError<uuid::UUID>({}, ErrorEnum::eNotSupported);
    }

private:
    std::mutex              mMutex;
    std::vector<uuid::UUID> mUUIDs;
};

std::string CreateDiscoveryResponse(
    const std::vector<std::string>& connectionInfo = {cWebSocketServiceURL}, size_t nextRequestDelayMs = 30)
{
    auto responseJSON = Poco::makeShared<Poco::JSON::Object>();

    responseJSON->set("nextRequestDelay", nextRequestDelayMs);

    auto connectionInfoArray = Poco::makeShared<Poco::JSON::Array>();
    for (const auto& info : connectionInfo) {
        connectionInfoArray->add(info);
    }

    responseJSON->set("connectionInfo", connectionInfoArray);

    return common::utils::Stringify(*responseJSON);
}

std::string CreateCloudMessage(const std::string& txn, const std::string& data)
{
    return R"({"header":{"version":7,"systemId":"test_system_id","txn":")" + txn + R"("},"data":)" + data + "}";
}

std::regex CreateAckRegex(const std::string& txn)
{
    return std::regex(std::string(cMessageHeader) + R"("txn":")" + txn + R"("\},"data":\{"messageType":"ack"\}\}$)");
}

std::string ReadFile(const std::string& path)
{
    std::ifstream file(path);

    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CMCommunicationTest : public Test {
public:
    CMCommunicationTest()
        : mCertHandler(mAllocator)
    {
    }

    static void SetUpTestSuite() { Poco::Net::initializeSSL(); }

    static void TearDownTestSuite() { Poco::Net::uninitializeSSL(); }

    void SetUp() override
    {
        tests::utils::InitLog();

        std::filesystem::remove_all(cTestDir);

        mConfig.mServiceDiscoveryURL      = cDiscoveryServerURL;
        mConfig.mCloudResponseWaitTimeout = Time::cSeconds * 5;

        EXPECT_CALL(mIdentProviderMock, GetSystemInfo).WillRepeatedly(Invoke([this](SystemInfo& info) {
            info.mSystemID = mSystemID;
            return ErrorEnum::eNone;
        }));

        auto err = mCryptoProvider.Init(mAllocator);

        ASSERT_TRUE(err.IsNone()) << "Failed to initialize crypto provider: " << tests::utils::ErrorToStr(err);

        err = mSOFTHSMEnv.Init(mAllocator, "", "certhandler-integration-tests", SOFTHSM_BASE_CM_DIR "/softhsm2.conf",
            SOFTHSM_BASE_CM_DIR "/tokens", SOFTHSM2_LIB);
        ASSERT_TRUE(err.IsNone()) << "Failed to initialize SOFTHSM environment: " << tests::utils::ErrorToStr(err);

        err = mCertLoader.Init(mAllocator, mCryptoProvider, mSOFTHSMEnv.GetManager());
        ASSERT_TRUE(err.IsNone()) << "Failed to initialize certificate loader: " << tests::utils::ErrorToStr(err);

        RegisterPKCS11Module(cCertificate);
        ASSERT_TRUE(mCertHandler.SetOwner(cCertificate, cPIN).IsNone());

        RegisterPKCS11Module("server");

        ApplyCertificate(cCertificate, cCertificate, CERTIFICATES_CM_DIR "/client_int.key",
            CERTIFICATES_CM_DIR "/client_int.cer", 0x3333444, mClientInfo);
        ApplyCertificate("server", "localhost", CERTIFICATES_CM_DIR "/server_int.key",
            CERTIFICATES_CM_DIR "/server_int.cer", 0x3333333, mServerInfo);

        CertInfo certInfo;
        mCertHandler.GetCertKey(cCertificate, {}, {}, certInfo);
        auto [keyURI, errPkcs] = common::utils::CreatePKCS11URL(certInfo.mKeyURL);
        EXPECT_EQ(errPkcs, ErrorEnum::eNone);

        auto [certPEM, err2] = common::utils::LoadPEMCertificates(certInfo.mCertURL, mCertLoader, mCryptoProvider);
        EXPECT_EQ(err2, ErrorEnum::eNone);
        (void)certPEM;

        mCertProviderStub.SetRootCerts({"file://" CERTIFICATES_CM_DIR "/ca.cer"});

        err = mCryptoHelper.Init(
            mAllocator, mCertProviderStub, mCryptoProvider, mCertLoader, mConfig.mServiceDiscoveryURL.c_str());
        ASSERT_TRUE(err.IsNone()) << "Failed to initialize crypto helper: " << tests::utils::ErrorToStr(err);

        StartHTTPServer();
    }

    void TearDown() override
    {
        StopHTTPServer();

        WebSocketRequestHandler::SetIgnoreCloseFrame(false);
        UnauthorizedRequestHandler::SetRejectWebSocket(false);

        std::filesystem::remove_all(cTestDir);
    }

    void StartHTTPServer()
    {
        ASSERT_NO_THROW(mDiscoverySendMessages.Push(CreateDiscoveryResponse()));

        mCloudServer.emplace(
            cCloudServerPort, cServerKey, cServerCert, cCA, mCloudReceivedMessages, mCloudSendMessageQueue);
        mCloudServer->Start();

        mDiscoveryServer.emplace(
            cDiscoveryServerPort, cServerKey, cServerCert, cCA, mDiscoveryReceivedMessages, mDiscoverySendMessages);
        mDiscoveryServer->Start();

        std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    void StopHTTPServer()
    {
        auto stopHTTP = std::async(std::launch::async, [this] {
            if (mDiscoveryServer) {
                mDiscoveryServer->Stop();
            }
        });

        auto stopCloud = std::async(std::launch::async, [this] {
            if (mCloudServer) {
                mCloudServer->Stop();
            }
        });
    }

    void InitAndSubscribe()
    {
        EXPECT_CALL(mCurrentNodeInfoProviderMock, GetCurrentNodeInfo).WillRepeatedly(Invoke([this](NodeInfo& info) {
            info.mNodeID = mNodeID;

            return ErrorEnum::eNone;
        }));

        auto err = mCommunication.Init(mConfig, mCurrentNodeInfoProviderMock, mIdentProviderMock, mCertProviderStub,
            mCertLoader, mCryptoProvider, mCryptoHelper, mUUIDProvider, mUpdateManagerMock, mStateHandlerMock,
            mLogProviderMock, mEnvVarHandlerMock, mCertHandlerMock, mProvisioningMock, mRootCertsMock);
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

        err = mCommunication.SubscribeListener(mConnectionSubscriberStub);
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    }

    void StartAndWaitConnected()
    {
        auto err = mCommunication.Start();
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

        err = mConnectionSubscriberStub.WaitEvent(cConnectedEvent);
        EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    }

    void SubscribeAndWaitConnected()
    {
        InitAndSubscribe();
        StartAndWaitConnected();
    }

    iam::certhandler::PKCS11ModuleConfig GetPKCS11ModuleConfig()
    {
        iam::certhandler::PKCS11ModuleConfig config;

        config.mLibrary         = SOFTHSM2_LIB;
        config.mSlotID          = mSOFTHSMEnv.GetSlotID();
        config.mUserPINPath     = CERTIFICATES_CM_DIR "/pin.txt";
        config.mModulePathInURL = true;

        return config;
    }

    iam::certhandler::ModuleConfig GetCertModuleConfig(crypto::KeyType keyType)
    {
        iam::certhandler::ModuleConfig config;

        config.mKeyType         = keyType;
        config.mMaxCertificates = 2;
        config.mExtendedKeyUsage.EmplaceBack(iam::certhandler::ExtendedKeyUsageEnum::eClientAuth);
        config.mAlternativeNames.EmplaceBack("epam.com");
        config.mAlternativeNames.EmplaceBack("www.epam.com");
        config.mSkipValidation = false;

        return config;
    }

    void RegisterPKCS11Module(const String& name, crypto::KeyType keyType = crypto::KeyTypeEnum::eRSA)
    {
        ASSERT_TRUE(mPKCS11Modules.EmplaceBack().IsNone());
        ASSERT_TRUE(mCertModules.EmplaceBack().IsNone());
        auto& pkcs11Module = mPKCS11Modules.Back();
        auto& certModule   = mCertModules.Back();
        ASSERT_TRUE(
            pkcs11Module.Init(mAllocator, name, GetPKCS11ModuleConfig(), mSOFTHSMEnv.GetManager(), mCryptoProvider)
                .IsNone());
        ASSERT_TRUE(
            certModule.Init(mAllocator, name, GetCertModuleConfig(keyType), mCryptoProvider, pkcs11Module, mStorage)
                .IsNone());
        ASSERT_TRUE(mCertHandler.RegisterModule(certModule).IsNone());
    }

    void ApplyCertificate(const String& storageID, const String& subject, const String& intermKeyPath,
        const String& intermCertPath, uint64_t serial, CertInfo& certInfo)
    {
        StaticString<crypto::cCSRPEMLen> csr;
        ASSERT_TRUE(mCertHandler.CreateKey(storageID, subject, cPIN, csr).IsNone());

        // create certificate from CSR, CA priv key, CA cert
        StaticString<crypto::cPrivKeyPEMLen> intermKey;
        ASSERT_TRUE(fs::ReadFileToString(intermKeyPath, intermKey).IsNone());

        StaticString<crypto::cCertPEMLen> intermCert;
        ASSERT_TRUE(fs::ReadFileToString(intermCertPath, intermCert).IsNone());

        auto serialArr = Array<uint8_t>(reinterpret_cast<uint8_t*>(&serial), sizeof(serial));
        StaticString<crypto::cCertPEMLen> clientCertChain;

        ASSERT_TRUE(mCryptoProvider.CreateClientCert(csr, intermKey, intermCert, serialArr, clientCertChain).IsNone());

        // add intermediate cert to the chain
        clientCertChain.Append(intermCert);

        // add CA certificate to the chain
        StaticString<crypto::cCertPEMLen> caCert;

        ASSERT_TRUE(fs::ReadFileToString(CERTIFICATES_CM_DIR "/ca.cer", caCert).IsNone());
        clientCertChain.Append(caCert);

        // apply client certificate
        auto err = mCertHandler.ApplyCertificate(storageID, clientCertChain, certInfo);
        ASSERT_TRUE(err.IsNone()) << "Failed to apply certificate: " << tests::utils::ErrorToStr(err);
        EXPECT_EQ(certInfo.mSerial, serialArr);
    }

protected:
    static constexpr auto cMaxModulesCount = 3;
    static constexpr auto cPIN             = "admin";
    static constexpr auto cLabel           = "cm-communication-test-slot";
    static constexpr auto cServerKey       = CERTIFICATES_CM_DIR "/server_int.key";
    static constexpr auto cServerCert      = CERTIFICATES_CM_DIR "/server_int.cer";
    static constexpr auto cCA              = CERTIFICATES_CM_DIR "/ca.cer";

    HeapAllocator mAllocator;

    MessageQueue mDiscoveryReceivedMessages;
    MessageQueue mDiscoverySendMessages;

    MessageQueue mCloudReceivedMessages;
    MessageQueue mCloudSendMessageQueue;

    StaticString<cIDLen>                   mSystemID = "test_system_id";
    StaticString<cIDLen>                   mNodeID   = "node0";
    config::Config                         mConfig;
    ConnectionSubscriberStub               mConnectionSubscriberStub;
    iamclient::CurrentNodeInfoProviderMock mCurrentNodeInfoProviderMock;
    iamclient::IdentProviderMock           mIdentProviderMock;
    updatemanager::UpdateManagerMock       mUpdateManagerMock;
    storagestate::StateHandlerMock         mStateHandlerMock;
    smcontroller::LogProviderMock          mLogProviderMock;
    launcher::EnvVarHandlerMock            mEnvVarHandlerMock;
    iamclient::CertHandlerMock             mCertHandlerMock;
    iamclient::ProvisioningMock            mProvisioningMock;
    rootcerts::RootCertsMock               mRootCertsMock;

    std::optional<HTTPServer>     mDiscoveryServer;
    std::optional<HTTPServer>     mCloudServer;
    iam::certhandler::CertHandler mCertHandler;
    CertInfo                      mClientInfo;
    CertInfo                      mServerInfo;
    crypto::DefaultCryptoProvider mCryptoProvider;
    crypto::CryptoHelper          mCryptoHelper;
    UUIDItfStub                   mUUIDProvider;
    iamclient::CertProviderStub   mCertProviderStub {mCertHandler};
    crypto::CertLoader            mCertLoader;
    Communication                 mCommunication;

    test::SoftHSMEnv                                              mSOFTHSMEnv;
    iam::certhandler::StorageStub                                 mStorage;
    StaticArray<iam::certhandler::PKCS11Module, cMaxModulesCount> mPKCS11Modules;
    StaticArray<iam::certhandler::CertModule, cMaxModulesCount>   mCertModules;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CMCommunicationTest, ConnectionSucceedsOnValidURLInDiscoveryResponse)
{
    mDiscoverySendMessages.Clear();

    ASSERT_NO_THROW(mDiscoverySendMessages.Push(
        CreateDiscoveryResponse({"not a valid URL", "https://localhost:22", cDiscoveryServerURL})));

    SubscribeAndWaitConnected();

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, Reconnect)
{
    SubscribeAndWaitConnected();

    StopHTTPServer();

    auto err = mConnectionSubscriberStub.WaitEvent(cDisconnectedEvent, std::chrono::seconds(15));
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    StartHTTPServer();

    err = mConnectionSubscriberStub.WaitEvent(cConnectedEvent);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mConnectionSubscriberStub.WaitEvent(cDisconnectedEvent);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mCommunication.UnsubscribeListener(mConnectionSubscriberStub);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, ReconnectOnSendFailure)
{
    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    // Keep the send queue busy across the disconnect/reconnect cycle below, so that HandleSendQueue and
    // HandleConnection contend for mMutex concurrently. This guards against a regression where Disconnect() is
    // called while the caller already holds mMutex (self-deadlock on the non-recursive mutex).

    std::atomic_bool   sending {true};
    std::promise<void> firstMessageSent;

    std::thread sender([this, &sending, &firstMessageSent] {
        Alerts alerts;
        bool   firstSent = false;

        while (sending) {
            mCommunication.SendAlerts(alerts);

            if (!firstSent) {
                firstSent = true;
                firstMessageSent.set_value();
            }

            // Paced by waiting on the actual round trip rather than an arbitrary delay; once disconnected this
            // simply times out and retries, still driving the loop.
            mCloudReceivedMessages.Pop(std::chrono::milliseconds(20));
        }
    });

    // Guarantees sender is stopped and joined on every exit path from this point on, including an ASSERT_*
    // failure below returning early: an unjoined joinable std::thread calls std::terminate() on destruction.
    struct StopSender {
        std::atomic_bool& sending;
        std::thread&      thread;

        ~StopSender()
        {
            sending = false;

            if (thread.joinable()) {
                thread.join();
            }
        }
    } stopSender {sending, sender};

    ASSERT_EQ(firstMessageSent.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    StopHTTPServer();

    auto err = mConnectionSubscriberStub.WaitEvent(cDisconnectedEvent, std::chrono::seconds(15));
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    sending = false;
    sender.join();

    StartHTTPServer();

    err = mConnectionSubscriberStub.WaitEvent(cConnectedEvent);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mConnectionSubscriberStub.WaitEvent(cDisconnectedEvent);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, OnDisconnectIsNotCalledUnderCommunicationLock)
{
    // Subscriber takes its own mutex in OnDisconnect(), as the alerts module does. While OnDisconnect() waits for
    // that mutex, sending to the cloud must not be blocked: otherwise a subscriber that sends under its own mutex
    // (alerts timer -> SendAlerts()) deadlocks with OnDisconnect().
    class LockingSubscriber : public cloudconnection::ConnectionListenerItf {
    public:
        void OnConnect() override { }

        void OnDisconnect() override
        {
            if (!mEntered.exchange(true)) {
                mEnteredPromise.set_value();
            }

            std::lock_guard lock {mMutex};
        }

        std::mutex         mMutex;
        std::atomic_bool   mEntered {};
        std::promise<void> mEnteredPromise;
    } subscriber;

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto err = mCommunication.SubscribeListener(subscriber);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    std::unique_lock subscriberLock {subscriber.mMutex};

    // Release the subscriber and unsubscribe on every exit path: subscriber is a local object.
    struct Cleanup {
        Communication&                          communication;
        cloudconnection::ConnectionListenerItf& listener;
        std::unique_lock<std::mutex>&           lock;

        ~Cleanup()
        {
            if (lock.owns_lock()) {
                lock.unlock();
            }

            communication.UnsubscribeListener(listener);
        }
    } cleanup {mCommunication, subscriber, subscriberLock};

    StopHTTPServer();

    ASSERT_EQ(subscriber.mEnteredPromise.get_future().wait_for(std::chrono::seconds(15)), std::future_status::ready);

    auto send = std::async(std::launch::async, [this] {
        auto alerts = std::make_unique<Alerts>();

        return mCommunication.SendAlerts(*alerts);
    });

    const auto status = send.wait_for(std::chrono::seconds(5));

    subscriberLock.unlock();

    EXPECT_EQ(status, std::future_status::ready) << "Sending is blocked while OnDisconnect() is in progress";

    err = send.get();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mConnectionSubscriberStub.WaitEvent(cDisconnectedEvent, std::chrono::seconds(15));
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    StartHTTPServer();

    err = mConnectionSubscriberStub.WaitEvent(cConnectedEvent, std::chrono::seconds(30));
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, NoDeadlockWhenSubscriberSendsDuringConnectionLoss)
{
    // Reproduces EPMPAOS-7707: a sender thread holds the subscriber mutex while sending to the cloud (alerts timer),
    // and the subscriber takes the same mutex in OnDisconnect(). Losing the connection while the sender is active
    // must not deadlock. OnDisconnect() waits with a timeout to report the deadlock instead of hanging the test.
    class SendingSubscriber : public cloudconnection::ConnectionListenerItf {
    public:
        void OnConnect() override { }

        void OnDisconnect() override
        {
            mDisconnectCount++;

            std::unique_lock lock {mMutex, std::defer_lock};

            if (!lock.try_lock_for(std::chrono::seconds(5))) {
                mDeadlock = true;
            }
        }

        std::timed_mutex mMutex;
        std::atomic_bool mDeadlock {};
        std::atomic_int  mDisconnectCount {};
    } subscriber;

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto err = mCommunication.SubscribeListener(subscriber);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    std::atomic_bool sending {true};

    std::thread sender([this, &sending, &subscriber] {
        auto alerts = std::make_unique<Alerts>();

        while (sending) {
            {
                std::lock_guard lock {subscriber.mMutex};

                mCommunication.SendAlerts(*alerts);
            }

            mCloudReceivedMessages.Pop(std::chrono::milliseconds(20));
        }
    });

    // Stop the sender and unsubscribe on every exit path: both refer to local objects.
    struct Cleanup {
        Communication&                          communication;
        cloudconnection::ConnectionListenerItf& listener;
        std::atomic_bool&                       sending;
        std::thread&                            thread;

        ~Cleanup()
        {
            sending = false;

            if (thread.joinable()) {
                thread.join();
            }

            communication.UnsubscribeListener(listener);
        }
    } cleanup {mCommunication, subscriber, sending, sender};

    StopHTTPServer();

    err = mConnectionSubscriberStub.WaitEvent(cDisconnectedEvent, std::chrono::seconds(15));
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    StartHTTPServer();

    err = mConnectionSubscriberStub.WaitEvent(cConnectedEvent, std::chrono::seconds(30));
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    sending = false;
    sender.join();

    EXPECT_FALSE(subscriber.mDeadlock) << "OnDisconnect() is called under the Communication lock";
    EXPECT_EQ(subscriber.mDisconnectCount, 1) << "OnDisconnect() must be called once per lost connection";

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, SubscribeUnsubscribe)
{
    SubscribeAndWaitConnected();

    auto err = mCommunication.SubscribeListener(mConnectionSubscriberStub);
    ASSERT_TRUE(err.Is(ErrorEnum::eAlreadyExist)) << tests::utils::ErrorToStr(err);

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mConnectionSubscriberStub.WaitEvent(cDisconnectedEvent);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mCommunication.UnsubscribeListener(mConnectionSubscriberStub);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mCommunication.UnsubscribeListener(mConnectionSubscriberStub);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, MessageIsRecentIfAckNotReceived)
{
    mConfig.mCloudResponseWaitTimeout = Time::cMilliseconds * 500;

    const auto cExpectedMessage
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"alerts","correlationId":"id","items":\[\]\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto alerts            = std::make_unique<Alerts>();
    alerts->mCorrelationID = "id";

    auto err = mCommunication.SendAlerts(*alerts);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    for (size_t i = 0; i < 4; ++i) {
        const auto message = mCloudReceivedMessages.Pop().value_or("");
        EXPECT_TRUE(std::regex_match(message, cExpectedMessage))
            << "Message does not match expected regex: " << message;
    }

    const auto message
        = mCloudReceivedMessages.Pop(std::chrono::milliseconds(mConfig.mCloudResponseWaitTimeout.Milliseconds()));
    EXPECT_FALSE(message.has_value()) << "No more messages expected, but received: " << message.value();

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, SendAlerts)
{
    const auto cExpectedMessage
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"alerts","correlationId":"id","items":\[\]\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto alerts            = std::make_unique<Alerts>();
    alerts->mCorrelationID = "id";

    auto err = mCommunication.SendAlerts(*alerts);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(std::regex_match(mCloudReceivedMessages.Pop().value_or(""), cExpectedMessage));

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, SendOverrideEnvsStatuses)
{
    const auto cExpectedMessage
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"overrideEnvVarsStatus","statuses":\[\]\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto statuses = std::make_unique<OverrideEnvVarsStatuses>();

    auto err = mCommunication.SendOverrideEnvsStatuses(*statuses);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(std::regex_match(mCloudReceivedMessages.Pop().value_or(""), cExpectedMessage));

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, HandleStartProvisioning)
{
    constexpr auto cMessage                           = R"({
        "header": {
            "version": 7,
            "systemId": "test_system_id",
            "createdAt": "2026-05-07T05:44:11.061622Z",
            "txn": "txnUD"
        },
        "data": {
            "correlationId": "2a05b9cc-32fb-41b6-a099-0fca3bb39ce2",
            "messageType": "startProvisioningRequest",
            "node": {
                "type": "node",
                "codename": "nodeID"
            },
            "password": "Passw0rd!"
        }
    })";
    const auto     cExpectedStartProvisioningResponse = std::regex(
        R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
            R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
            R"("data":\{"messageType":"startProvisioningResponse","correlationId":"2a05b9cc-32fb-41b6-a099-0fca3bb39ce2",)"
            R"("node":\{"codename":"nodeID"\},"csrs":\[\{"type":"cm","csr":"cm"\},\{"type":"iam","csr":"iam"\}\]\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    std::promise<void> messageHandled;

    EXPECT_CALL(mProvisioningMock, StartProvisioning)
        .WillOnce(Invoke([&messageHandled](const auto& nodeID, const auto& password) {
            EXPECT_STREQ(nodeID.CStr(), "nodeID");
            EXPECT_STREQ(password.CStr(), "Passw0rd!");

            messageHandled.set_value();
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(mProvisioningMock, GetCertKeyStorageIDs).WillOnce(Invoke([](const auto& nodeID, auto& storageIDs) {
        EXPECT_STREQ(nodeID.CStr(), "nodeID");

        storageIDs.EmplaceBack("cm");
        storageIDs.EmplaceBack("iam");
        return ErrorEnum::eNone;
    }));

    for (const auto& storageID : {"cm", "iam"}) {
        EXPECT_CALL(mCertHandlerMock, CreateKey(String("nodeID"), String(storageID), _, String("Passw0rd!"), _))
            .WillOnce(DoAll(SetArgReferee<4>(String {storageID}), Return(ErrorEnum::eNone)));
    }

    mCloudSendMessageQueue.Push(cMessage);

    EXPECT_EQ(messageHandled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    EXPECT_TRUE(mCloudReceivedMessages.Pop().has_value()) << "Ack message expected, but not received";

    const auto cReceivedStartProvisioningResponse = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedStartProvisioningResponse, cExpectedStartProvisioningResponse))
        << "Received message: " << cReceivedStartProvisioningResponse;

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, HandleFinishProvisioning)
{
    constexpr auto cMessage                            = R"({
        "header": {
            "version": 7,
            "systemId": "test_system_id",
            "createdAt": "2026-05-07T05:44:11.061622Z",
            "txn": "txnUD"
        },
        "data": {
            "correlationId": "2a05b9cc-32fb-41b6-a099-0fca3bb39ce2",
            "messageType": "finishProvisioningRequest",
            "node": {
                "type": "node",
                "codename": "nodeID"
            },
            "certificates": [
                {
                    "type": "iam",
                    "chain": "iamChain"
                },
                {
                    "type": "sm",
                    "chain": "smChain"
                }
            ],
            "password": "Passw0rd!"
        }
    })";
    const auto     cExpectedFinishProvisioningResponse = std::regex(
        R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
            R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
            R"("data":\{"messageType":"finishProvisioningResponse","correlationId":"2a05b9cc-32fb-41b6-a099-0fca3bb39ce2",)"
            R"("node":\{"codename":"nodeID"\}\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    std::promise<void> messageHandled;

    EXPECT_CALL(mProvisioningMock, FinishProvisioning)
        .WillOnce(Invoke([&messageHandled](const auto& nodeID, const auto& password) {
            EXPECT_STREQ(nodeID.CStr(), "nodeID");
            EXPECT_STREQ(password.CStr(), "Passw0rd!");

            messageHandled.set_value();
            return ErrorEnum::eNone;
        }));

    for (const auto& storageID : {"sm", "iam"}) {
        EXPECT_CALL(mCertHandlerMock, ApplyCert(String("nodeID"), String(storageID), _, _))
            .WillOnce(Return(ErrorEnum::eNone));
    }

    mCloudSendMessageQueue.Push(cMessage);

    EXPECT_EQ(messageHandled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    EXPECT_TRUE(mCloudReceivedMessages.Pop().has_value()) << "Ack message expected, but not received";

    const auto cReceivedFinishProvisioningResponse = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedFinishProvisioningResponse, cExpectedFinishProvisioningResponse))
        << "Received message: " << cReceivedFinishProvisioningResponse;

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, HandleDeprovisioning)
{
    constexpr auto cMessage                        = R"({
        "header": {
            "version": 7,
            "systemId": "test_system_id",
            "createdAt": "2026-05-07T05:44:11.061622Z",
            "txn": "txnUD"
        },
        "data": {
            "correlationId": "2a05b9cc-32fb-41b6-a099-0fca3bb39ce2",
            "messageType": "deprovisioningRequest",
            "node": {
                "type": "node",
                "codename": "nodeID"
            },
            "password": "Passw0rd!"
        }
    })";
    const auto     cExpectedDeprovisioningResponse = std::regex(
        R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
            R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
            R"("data":\{"messageType":"deprovisioningResponse","correlationId":"2a05b9cc-32fb-41b6-a099-0fca3bb39ce2",)"
            R"("node":\{"codename":"nodeID"\}\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    std::promise<void> messageHandled;

    EXPECT_CALL(mProvisioningMock, Deprovision)
        .WillOnce(Invoke([&messageHandled](const auto& nodeID, const auto& password) {
            EXPECT_STREQ(nodeID.CStr(), "nodeID");
            EXPECT_STREQ(password.CStr(), "Passw0rd!");

            messageHandled.set_value();
            return ErrorEnum::eNone;
        }));

    mCloudSendMessageQueue.Push(cMessage);

    EXPECT_EQ(messageHandled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    EXPECT_TRUE(mCloudReceivedMessages.Pop().has_value()) << "Ack message expected, but not received";

    const auto cReceivedDeprovisioningResponse = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedDeprovisioningResponse, cExpectedDeprovisioningResponse))
        << "Received message: " << cReceivedDeprovisioningResponse;

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, GetBlobInfoTimeout)
{
    mConfig.mCloudResponseWaitTimeout = Time::cMilliseconds;

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto blobInfo = std::make_unique<BlobInfo>();

    auto err = mCommunication.GetBlobInfo(
        "sha256:3c3a4604a545cdc127456d94e421cd355bca5b528f4a9c1905b15da2eb4a4c6b", *blobInfo);
    EXPECT_TRUE(err.Is(ErrorEnum::eTimeout)) << tests::utils::ErrorToStr(err);

    // make sure get blobs info message is not sent one more time after timeout

    auto result
        = mCloudSendMessageQueue.Pop(std::chrono::milliseconds(2 * mConfig.mCloudResponseWaitTimeout.Milliseconds()));

    EXPECT_FALSE(result.has_value()) << "No more messages expected, but received: " << result.value();

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, GetBlobInfo)
{
    constexpr auto cRequestCorrelationID = "2a05b9cc-32fb-41b6-a099-0fca3bb39ce2";
    constexpr auto cRequestTxnID         = "fb6e8461-2601-4f9a-8957-7ab4e52f304c";
    constexpr auto cDigest               = "sha256:3c3a4604a545cdc127456d94e421cd355bca5b528f4a9c1905b15da2eb4a4c6b";
    const auto     cExpectedMessage      = std::regex(
        R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                 R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                 R"("data":\{"messageType":"requestBlobUrls","correlationId":"2a05b9cc-32fb-41b6-a099-0fca3bb39ce2",)"
                 R"("digests":\["sha256:3c3a4604a545cdc127456d94e421cd355bca5b528f4a9c1905b15da2eb4a4c6b"\]\}\}$)");
    constexpr auto cCloudAck = R"({
        "header": {
            "version": 7,
            "systemId": "test_system_id",
            "txn": "fb6e8461-2601-4f9a-8957-7ab4e52f304c"
        },
        "data": {
            "messageType": "ack"
        }
    })";
    constexpr auto cResponse = R"({
        "header": {
            "version": 7,
            "systemId": "test_system_id",
            "txn": "f2df3016-de31-46e6-9ce8-9cde4ed7849f"
        },
        "data": {
            "messageType": "blobUrls",
            "correlationId": "2a05b9cc-32fb-41b6-a099-0fca3bb39ce2",
            "items": [
                {
                    "digest": "sha256:3c3a4604a545cdc127456d94e421cd355bca5b528f4a9c1905b15da2eb4a4c6b",
                    "urls": [
                        "http://example.com/image1.bin",
                        "http://backup.example.com/image1.bin"
                    ],
                    "sha256": "36f028580bb02cc8272a9a020f4200e346e276ae664e45ee80745574e2f5ab80",
                    "size": 1000,
                    "decryptInfo": {
                        "blockAlg": "AES256/CBC/pkcs7",
                        "blockIv": "YmxvY2tJdg==",
                        "blockKey": "YmxvY2tLZXk="
                    },
                    "signInfo": {
                        "chainName": "chainName",
                        "alg": "RSA/SHA256",
                        "value": "dmFsdWU=",
                        "trustedTimestamp": "2023-10-01T12:00:00Z",
                        "ocspValues": [
                            "ocspValue1",
                            "ocspValue2"
                        ]
                    }
                }
            ]
        }
    })";
    const auto     cExpectedAckMsg
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"f2df3016-de31-46e6-9ce8-9cde4ed7849f"\},)"
                     R"("data":\{"messageType":"ack"\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cRequestCorrelationID);
    mUUIDProvider.SetUUID(cRequestTxnID);

    auto blobInfo = std::make_unique<BlobInfo>();

    auto future = std::async(
        std::launch::async, [this, &blobInfo]() { return mCommunication.GetBlobInfo(cDigest, *blobInfo); });

    const auto cUrlsRequest = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cUrlsRequest, cExpectedMessage)) << "Received message: " << cUrlsRequest;

    mCloudSendMessageQueue.Push(cCloudAck);
    mCloudSendMessageQueue.Push(cResponse);

    auto err = future.get();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_STREQ(blobInfo->mDigest.CStr(), cDigest);
    EXPECT_EQ(blobInfo->mURLs.Size(), 2);
    EXPECT_EQ(blobInfo->mSize, 1000);

    const auto cAck = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cAck, cExpectedAckMsg)) << "Received message: " << cAck;

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, GetBlobInfoNotFound)
{
    constexpr auto cRequestCorrelationID = "2a05b9cc-32fb-41b6-a099-0fca3bb39ce2";
    constexpr auto cRequestTxnID         = "fb6e8461-2601-4f9a-8957-7ab4e52f304c";
    constexpr auto cDigest               = "sha256:3c3a4604a545cdc127456d94e421cd355bca5b528f4a9c1905b15da2eb4a4c6b";
    constexpr auto cCloudAck             = R"({
        "header": {
            "version": 7,
            "systemId": "test_system_id",
            "txn": "fb6e8461-2601-4f9a-8957-7ab4e52f304c"
        },
        "data": {
            "messageType": "ack"
        }
    })";
    constexpr auto cResponse             = R"({
        "header": {
            "version": 7,
            "systemId": "test_system_id",
            "txn": "f2df3016-de31-46e6-9ce8-9cde4ed7849f"
        },
        "data": {
            "messageType": "blobUrls",
            "correlationId": "2a05b9cc-32fb-41b6-a099-0fca3bb39ce2",
            "items": [
                {
                    "digest": "sha256:0000000000000000000000000000000000000000000000000000000000000000",
                    "urls": [
                        "http://example.com/other.bin"
                    ],
                    "sha256": "36f028580bb02cc8272a9a020f4200e346e276ae664e45ee80745574e2f5ab80",
                    "size": 1000
                }
            ]
        }
    })";

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cRequestCorrelationID);
    mUUIDProvider.SetUUID(cRequestTxnID);

    auto blobInfo = std::make_unique<BlobInfo>();

    auto future = std::async(
        std::launch::async, [this, &blobInfo]() { return mCommunication.GetBlobInfo(cDigest, *blobInfo); });

    EXPECT_TRUE(mCloudReceivedMessages.Pop().has_value()) << "Blob URLs request expected, but not received";

    mCloudSendMessageQueue.Push(cCloudAck);
    mCloudSendMessageQueue.Push(cResponse);

    auto err = future.get();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(mCloudReceivedMessages.Pop().has_value()) << "Ack message expected, but not received";

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, SendMonitoring)
{
    const auto cExpectedMessage
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"monitoringData","nodes":\[\]\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto monitoring = std::make_unique<Monitoring>();

    auto err = mCommunication.SendMonitoring(*monitoring);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(std::regex_match(mCloudReceivedMessages.Pop().value_or(""), cExpectedMessage));

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, SendLog)
{
    const auto cExpectedMessage
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"pushLog","node":\{"codename":""\},)"
                     R"("part":0,"partsCount":0,"content":"","status":"ok"\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto log = std::make_unique<PushLog>();

    auto err = mCommunication.SendLog(*log);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto cReceivedMessage = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedMessage, cExpectedMessage)) << "Received message: " << cReceivedMessage;

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, SendStateRequest)
{
    const auto cExpectedMessage
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"stateRequest","item":\{"id":""\},)"
                     R"("subject":\{"id":""\},"instance":0,"version":"1.0.0","default":false\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto request = std::make_unique<StateRequest>();

    request->mVersion = "1.0.0";

    auto err = mCommunication.SendStateRequest(*request);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto cReceivedMessage = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedMessage, cExpectedMessage)) << "Received message: " << cReceivedMessage;

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, MessageEnqueuedBeforeStartHasSystemID)
{
    const auto cExpectedMessage
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"stateRequest","item":\{"id":""\},)"
                     R"("subject":\{"id":""\},"instance":0,"version":"1.0.0","default":false\}\}$)");

    InitAndSubscribe();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto request = std::make_unique<StateRequest>();

    request->mVersion = "1.0.0";

    // Message is enqueued before Start(), i.e. before the system ID is received from IAM.
    auto err = mCommunication.SendStateRequest(*request);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    StartAndWaitConnected();

    const auto cReceivedMessage = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedMessage, cExpectedMessage)) << "Received message: " << cReceivedMessage;

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, MessageHeaderIsRebuiltOnRetry)
{
    mConfig.mCloudResponseWaitTimeout = Time::cMilliseconds * 500;

    const auto cExpectedMessage
        = std::regex(R"re(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"([^"]+)",)re"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"stateRequest","item":\{"id":""\},)"
                     R"("subject":\{"id":""\},"instance":0,"version":"1.0.0","default":false\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto request = std::make_unique<StateRequest>();

    request->mVersion = "1.0.0";

    auto err = mCommunication.SendStateRequest(*request);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    std::smatch firstMatch, retryMatch;

    const auto cFirstMessage = mCloudReceivedMessages.Pop().value_or("");
    ASSERT_TRUE(std::regex_match(cFirstMessage, firstMatch, cExpectedMessage)) << "Received message: " << cFirstMessage;

    const auto cRetryMessage = mCloudReceivedMessages.Pop().value_or("");
    ASSERT_TRUE(std::regex_match(cRetryMessage, retryMatch, cExpectedMessage)) << "Received message: " << cRetryMessage;

    EXPECT_NE(firstMatch[1].str(), retryMatch[1].str()) << "createdAt is not updated on retry";

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, SendNewState)
{
    const auto cExpectedMessage
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"newState","item":\{"id":""\},)"
                     R"("subject":\{"id":""\},"instance":0,"version":"1.0.0","stateChecksum":"","state":""\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("fb6e8461-2601-4f9a-8957-7ab4e52f304c");

    auto state = std::make_unique<NewState>();

    state->mVersion = "1.0.0";

    auto err = mCommunication.SendNewState(*state);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto cReceivedMessage = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedMessage, cExpectedMessage)) << "Received message: " << cReceivedMessage;

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, ReceiveUpdateStateMessage)
{
    constexpr auto cMessage = R"({
        "header": {
            "systemID": "test_system_id",
            "version": 7,
            "txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"
        },
        "data": {
            "messageType": "updateState",
            "item": {
                "id": "itemID"
            },
            "subject": {
                "id": "subjectID"
            },
            "instance": 0,
            "stateChecksum": "746573745f636865636b73756d",
            "state": "test_state"
        }
    })";

    SubscribeAndWaitConnected();

    std::promise<void> messageHandled;

    EXPECT_CALL(mStateHandlerMock, UpdateState).WillOnce(Invoke([&messageHandled](const UpdateState& state) {
        EXPECT_STREQ(state.mItemID.CStr(), "itemID");
        EXPECT_STREQ(state.mSubjectID.CStr(), "subjectID");
        EXPECT_EQ(state.mInstance, 0);
        EXPECT_STREQ(state.mState.CStr(), "test_state");

        messageHandled.set_value();

        return ErrorEnum::eNone;
    }));

    mCloudSendMessageQueue.Push(cMessage);

    EXPECT_EQ(messageHandled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, ReceiveStateAcceptanceMessage)
{
    constexpr auto cMessage = R"({
        "header": {
            "systemID": "test_system_id",
            "version": 7,
            "txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"
        },
        "data": {
            "messageType": "stateAcceptance",
            "item": {
                "id": "itemID"
            },
            "subject": {
                "id": "subjectID"
            },
            "instance": 0,
            "checksum": "746573745f636865636b73756d",
            "result": "accepted",
            "reason": "test"
        }
    })";

    SubscribeAndWaitConnected();

    std::promise<void> messageHandled;

    EXPECT_CALL(mStateHandlerMock, AcceptState).WillOnce(Invoke([&messageHandled](const StateAcceptance& state) {
        EXPECT_STREQ(state.mItemID.CStr(), "itemID");
        EXPECT_STREQ(state.mSubjectID.CStr(), "subjectID");
        EXPECT_EQ(state.mInstance, 0);
        EXPECT_EQ(state.mResult.GetValue(), StateResultEnum::eAccepted);
        EXPECT_STREQ(state.mReason.CStr(), "test");

        messageHandled.set_value();

        return ErrorEnum::eNone;
    }));

    mCloudSendMessageQueue.Push(cMessage);

    EXPECT_EQ(messageHandled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, ReceiveRenewCertsNotification)
{
    constexpr auto cMessage = R"({
        "header": {
            "systemID": "test_system_id",
            "version": 7,
            "txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"
        },
        "data": {
            "messageType": "renewCertificatesNotification",
            "certificates": [
                {
                    "type": "iam",
                    "node": {
                        "codename": "node0"
                    },
                    "serial": "serial_1"
                },
                {
                    "type": "iam",
                    "node": {
                        "codename": "node1"
                    },
                    "serial": "serial_2"
                }
            ],
            "unitSecrets": {
                "version": "v1.0.0",
                "nodes": [
                    {
                        "node": {
                            "codename": "node0"
                        },
                        "secret": "secret0"
                    },
                    {
                        "node": {
                            "codename": "node1"
                        },
                        "secret": "secret1"
                    }
                ]
            }
        }
    })";
    const auto     cExpectedAckMsg
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"ack"\}\}$)");
    const auto cExpectedIssuedCertsRequestMsg
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"180d54e5-0bac-4d4e-a144-68de544cb3d8"\},)"
                     R"("data":\{"messageType":"issueUnitCertificates","requests":\[)"
                     R"(\{"type":"iam","node":\{"codename":"node0"\},"csr":"csr_result_0"\},)"
                     R"(\{"type":"iam","node":\{"codename":"node1"\},"csr":"csr_result_1"\}]\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("180d54e5-0bac-4d4e-a144-68de544cb3d8");

    size_t                          createKeyRequest = 0;
    std::vector<std::promise<void>> createKeyPromises(2);

    EXPECT_CALL(mCertHandlerMock, CreateKey)
        .Times(2)
        .WillRepeatedly(Invoke([&createKeyPromises, &createKeyRequest](const String& nodeID, const String& storageID,
                                   const String& subject, const String& password, String& csr) {
            EXPECT_STREQ(nodeID.CStr(), std::string("node").append(std::to_string(createKeyRequest)).c_str());
            EXPECT_STREQ(storageID.CStr(), "iam");
            EXPECT_TRUE(subject.IsEmpty());
            EXPECT_STREQ(password.CStr(), std::string("secret").append(std::to_string(createKeyRequest)).c_str());

            csr.Append("csr_result_").Append(std::to_string(createKeyRequest).c_str());

            createKeyPromises[createKeyRequest].set_value();
            ++createKeyRequest;

            return ErrorEnum::eNone;
        }));

    mCloudSendMessageQueue.Push(cMessage);

    for (auto& promise : createKeyPromises) {
        EXPECT_EQ(promise.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    }

    const auto cReceivedAckMsg = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedAckMsg, cExpectedAckMsg)) << "Received message: " << cReceivedAckMsg;

    const auto cReceivedIssuedCertsRequestMsg = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedIssuedCertsRequestMsg, cExpectedIssuedCertsRequestMsg))
        << "Received message: " << cReceivedIssuedCertsRequestMsg;

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, ReceiveIssuedUnitCerts)
{
    constexpr auto cExpectedCertsCount = 6;
    constexpr auto cMessage            = R"({
        "header": {
            "systemID": "test_system_id",
            "version": 7,
            "txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"
        },
        "data": {
            "messageType": "issuedUnitCertificates",
            "certificates": [
                {
                    "type": "iam",
                    "node": {
                        "codename": "node2"
                    },
                    "certificateChain": "chain2"
                },
                {
                    "type": "cm",
                    "node": {
                        "codename": "node2"
                    },
                    "certificateChain": "chain2"
                },
                {
                    "type": "iam",
                    "node": {
                        "codename": "node0"
                    },
                    "certificateChain": "chain0"
                },
                {
                    "type": "cm",
                    "node": {
                        "codename": "node0"
                    },
                    "certificateChain": "chain0"
                },
                {
                    "type": "iam",
                    "node": {
                        "codename": "node1"
                    },
                    "certificateChain": "chain1"
                },
                {
                    "type": "cm",
                    "node": {
                        "codename": "node1"
                    },
                    "certificateChain": "chain1"
                }
            ]
        }
    })";
    const auto     cExpectedAckMsg
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"ack"\}\}$)");
    const auto cExpectedIssuedCertsRequestMsg
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"180d54e5-0bac-4d4e-a144-68de544cb3d8"\},)"
                     R"("data":\{"messageType":"installUnitCertificatesConfirmation","certificates":\[)"
                     R"(\{"type":"cm","node":\{"codename":"node1"\},"serial":"00"\},)"
                     R"(\{"type":"iam","node":\{"codename":"node1"\},"serial":"01"\},)"
                     R"(\{"type":"cm","node":\{"codename":"node2"\},"serial":"02"\},)"
                     R"(\{"type":"iam","node":\{"codename":"node2"\},"serial":"03"\},)"
                     R"(\{"type":"cm","node":\{"codename":"node0"\},"serial":"04"\},)"
                     R"(\{"type":"iam","node":\{"codename":"node0"\},"serial":"05"\}]\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("180d54e5-0bac-4d4e-a144-68de544cb3d8");

    size_t                          applyCertRequest = 0;
    std::vector<std::promise<void>> applyCertPromises(cExpectedCertsCount);

    EXPECT_CALL(mCertHandlerMock, ApplyCert)
        .Times(cExpectedCertsCount)
        .WillRepeatedly(Invoke(
            [&applyCertPromises, &applyCertRequest](const String&, const String&, const String&, CertInfo& certInfo) {
                applyCertPromises[applyCertRequest].set_value();

                certInfo.mSerial.PushBack(static_cast<uint8_t>(applyCertRequest));

                ++applyCertRequest;

                return ErrorEnum::eNone;
            }));

    mCloudSendMessageQueue.Push(cMessage);

    for (auto& promise : applyCertPromises) {
        EXPECT_EQ(promise.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    }

    const auto cReceivedAckMsg = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedAckMsg, cExpectedAckMsg)) << "Received message: " << cReceivedAckMsg;

    const auto cReceivedIssuedCertsRequestMsg = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedIssuedCertsRequestMsg, cExpectedIssuedCertsRequestMsg))
        << "Received message: " << cReceivedIssuedCertsRequestMsg;

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, ReceivedAckIsNotRecent)
{
    mConfig.mCloudResponseWaitTimeout = Time::cMilliseconds;

    constexpr auto cJSON = R"({
        "header": {
            "version": 7,
            "systemId": "test_system_id",
            "txn": "fb6e8461-2601-4f9a-8957-7ab4e52f304c"
        },
        "data": {
            "messageType": "requestLog",
            "correlationId": "logID",
            "logType": "systemLog",
            "filter": {
                "from": "2024-01-01T12:00:00Z",
                "till": "2024-01-31T12:00:00Z",
                "nodeIds": [
                    {
                        "codename": "node1"
                    },
                    {
                        "codename": "node2"
                    }
                ],
                "item": {
                    "id": "itemID"
                },
                "subject": {
                    "id": "subjectID"
                },
                "instance": 1
            }
        }
    })";
    const auto     cExpectedAckMsg
        = std::regex(R"(^\{"header":\{"version":7,"systemId":"test_system_id","createdAt":"[^"]+",)"
                     R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                     R"("data":\{"messageType":"ack"\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID("00008461-2601-4f9a-8957-7ab4e52f304c");

    mCloudSendMessageQueue.Push(cJSON);

    const auto cReceivedMessage = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedMessage, cExpectedAckMsg)) << "Received message: " << cReceivedMessage;

    const auto recievedCloudMessage = mCloudReceivedMessages.Pop(std::chrono::seconds(1));

    EXPECT_FALSE(recievedCloudMessage.has_value())
        << "No more messages expected, but received: " << recievedCloudMessage.value();

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, StopDoesNotWaitForUnansweredCloseFrame)
{
    SubscribeAndWaitConnected();

    WebSocketRequestHandler::SetIgnoreCloseFrame(true);

    const auto start = std::chrono::steady_clock::now();
    auto       stop  = std::async(std::launch::async, [this] { return mCommunication.Stop(); });

    const auto status = stop.wait_for(std::chrono::seconds(15));
    if (status != std::future_status::ready) {
        StopHTTPServer();
    }

    ASSERT_EQ(status, std::future_status::ready) << "Stop() hangs waiting for the close frame answer";
    EXPECT_GE(std::chrono::steady_clock::now() - start, std::chrono::seconds(4));

    auto err = stop.get();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mConnectionSubscriberStub.WaitEvent(cDisconnectedEvent);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, StopDoesNotWaitForReconnectDelay)
{
    ASSERT_TRUE(mDiscoverySendMessages.Pop().has_value());
    mDiscoverySendMessages.Push(CreateDiscoveryResponse({cWebSocketServiceURL}, 60000));

    SubscribeAndWaitConnected();

    StopHTTPServer();

    auto err = mConnectionSubscriberStub.WaitEvent(cDisconnectedEvent, std::chrono::seconds(15));
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    std::this_thread::sleep_for(std::chrono::seconds(1));

    auto stop = std::async(std::launch::async, [this] { return mCommunication.Stop(); });

    ASSERT_EQ(stop.wait_for(std::chrono::seconds(5)), std::future_status::ready)
        << "Stop() waits for the reconnect delay";

    err = stop.get();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, InitFailsOnInvalidServiceDiscoveryURL)
{
    mConfig.mServiceDiscoveryURL = "https://localhost:invalid_port";

    auto err = mCommunication.Init(mConfig, mCurrentNodeInfoProviderMock, mIdentProviderMock, mCertProviderStub,
        mCertLoader, mCryptoProvider, mCryptoHelper, mUUIDProvider, mUpdateManagerMock, mStateHandlerMock,
        mLogProviderMock, mEnvVarHandlerMock, mCertHandlerMock, mProvisioningMock, mRootCertsMock);
    EXPECT_FALSE(err.IsNone());
}

TEST_F(CMCommunicationTest, StartFailsOnSystemInfoError)
{
    InitAndSubscribe();

    EXPECT_CALL(mIdentProviderMock, GetSystemInfo).WillOnce(Return(ErrorEnum::eFailed));

    auto err = mCommunication.Start();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    err = mCommunication.Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eWrongState)) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, StartFailsOnNodeInfoError)
{
    InitAndSubscribe();

    EXPECT_CALL(mCurrentNodeInfoProviderMock, GetCurrentNodeInfo).WillOnce(Return(ErrorEnum::eNotFound));

    auto err = mCommunication.Start();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);

    err = mCommunication.Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eWrongState)) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, StartTwiceReturnsWrongState)
{
    SubscribeAndWaitConnected();

    EXPECT_TRUE(mCommunication.IsConnected());

    auto err = mCommunication.Start();
    EXPECT_TRUE(err.Is(ErrorEnum::eWrongState)) << tests::utils::ErrorToStr(err);

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_FALSE(mCommunication.IsConnected());
}

TEST_F(CMCommunicationTest, SendFailsIfNotStartedOrNoUUID)
{
    InitAndSubscribe();

    // Important messages are enqueued before start, but the txn UUID can't be generated.

    EXPECT_TRUE(mCommunication.SendAlerts(*std::make_unique<Alerts>()).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(
        mCommunication.SendOverrideEnvsStatuses(*std::make_unique<OverrideEnvVarsStatuses>()).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(mCommunication.SendLog(*std::make_unique<PushLog>()).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(mCommunication.SendStateRequest(*std::make_unique<StateRequest>()).Is(ErrorEnum::eFailed));

    auto blobInfo = std::make_unique<BlobInfo>();

    EXPECT_TRUE(mCommunication.GetBlobInfo("sha256:digest", *blobInfo).Is(ErrorEnum::eFailed));

    // Not important messages are rejected before start.

    EXPECT_TRUE(mCommunication.SendMonitoring(*std::make_unique<Monitoring>()).Is(ErrorEnum::eWrongState));
    EXPECT_TRUE(mCommunication.SendNewState(*std::make_unique<NewState>()).Is(ErrorEnum::eWrongState));
    EXPECT_TRUE(mCommunication.SendUnitStatus(*std::make_unique<UnitStatus>()).Is(ErrorEnum::eWrongState));
    EXPECT_TRUE(
        mCommunication.SendUnitRootCertificates(*std::make_unique<UnitRootCertificates>()).Is(ErrorEnum::eWrongState));
}

TEST_F(CMCommunicationTest, SendUnitStatus)
{
    const auto cExpectedMessage = std::regex(std::string(cMessageHeader)
        + R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
          R"("data":\{"messageType":"unitStatus",.*"isDeltaInfo":true.*\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cMessageTxn);

    auto unitStatus          = std::make_unique<UnitStatus>();
    unitStatus->mIsDeltaInfo = true;

    auto err = mCommunication.SendUnitStatus(*unitStatus);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto cReceivedMessage = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedMessage, cExpectedMessage)) << "Received message: " << cReceivedMessage;

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, SendUnitRootCertificates)
{
    const auto cExpectedMessage = std::regex(std::string(cMessageHeader)
        + R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
          R"("data":\{"messageType":"unitRootCertificates","isPartial":true,)"
          R"("nodeCertificates":\[\{"node":\{"codename":"node1"\},"sha256Fingerprints":\["fingerprint"\]\}\]\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cMessageTxn);

    auto certificates        = std::make_unique<UnitRootCertificates>();
    certificates->mIsPartial = true;

    ASSERT_TRUE(certificates->mNodeCertificates.EmplaceBack().IsNone());
    certificates->mNodeCertificates.Back().mNodeID = "node1";
    ASSERT_TRUE(certificates->mNodeCertificates.Back().mSHA256Fingerprints.EmplaceBack("fingerprint").IsNone());

    auto err = mCommunication.SendUnitRootCertificates(*certificates);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto cReceivedMessage = mCloudReceivedMessages.Pop().value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedMessage, cExpectedMessage)) << "Received message: " << cReceivedMessage;

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, ReceivedMessagesAreAckedWhenHandlersFail)
{
    const std::vector<std::pair<std::string, std::string>> cMessages = {
        {"txn-desired-status", R"({"messageType":"desiredStatus","correlationId":"id"})"},
        {"txn-request-log",
            R"({"messageType":"requestLog","correlationId":"logID","logType":"systemLog","filter":{}})"},
        {"txn-override-env-vars", R"({"messageType":"overrideEnvVars","correlationId":"id","items":[]})"},
        {"txn-root-certs", R"({"messageType":"desiredUnitRootCertificates","nodeCertificates":[]})"},
        {"txn-state-acceptance",
            R"({"messageType":"stateAcceptance","item":{"id":"itemID"},"subject":{"id":"subjectID"},)"
            R"("instance":0,"checksum":"00","result":"rejected","reason":"test"})"},
        {"txn-update-state",
            R"({"messageType":"updateState","item":{"id":"itemID"},"subject":{"id":"subjectID"},)"
            R"("instance":0,"stateChecksum":"00","state":"state"})"},
    };

    SubscribeAndWaitConnected();

    std::vector<std::promise<void>> handled(cMessages.size());

    auto setHandled = [&handled](size_t index) {
        return [&handled, index](const auto&) {
            handled[index].set_value();

            return Error(ErrorEnum::eFailed);
        };
    };

    EXPECT_CALL(mUpdateManagerMock, ProcessDesiredStatus).WillOnce(Invoke(setHandled(0)));
    EXPECT_CALL(mLogProviderMock, RequestLog).WillOnce(Invoke([&handled](const RequestLog& log) {
        EXPECT_STREQ(log.mCorrelationID.CStr(), "logID");
        EXPECT_EQ(log.mLogType.GetValue(), LogTypeEnum::eSystemLog);

        handled[1].set_value();

        return Error(ErrorEnum::eFailed);
    }));
    EXPECT_CALL(mEnvVarHandlerMock, OverrideEnvVars).WillOnce(Invoke(setHandled(2)));
    EXPECT_CALL(mRootCertsMock, ProcessDesiredRootCertificates).WillOnce(Invoke(setHandled(3)));
    EXPECT_CALL(mStateHandlerMock, AcceptState).WillOnce(Invoke([&handled](const StateAcceptance& state) {
        EXPECT_EQ(state.mResult.GetValue(), StateResultEnum::eRejected);

        handled[4].set_value();

        return Error(ErrorEnum::eFailed);
    }));
    EXPECT_CALL(mStateHandlerMock, UpdateState).WillOnce(Invoke(setHandled(5)));

    for (const auto& [txn, data] : cMessages) {
        mCloudSendMessageQueue.Push(CreateCloudMessage(txn, data));
    }

    for (auto& promise : handled) {
        EXPECT_EQ(promise.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    }

    // Messages are handled in parallel: collect acks and check each message is acked once.
    std::vector<std::string> acks;

    for (size_t i = 0; i < cMessages.size(); ++i) {
        acks.push_back(mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or(""));
    }

    for (const auto& [txn, data] : cMessages) {
        const auto cRegex = CreateAckRegex(txn);

        EXPECT_EQ(std::count_if(acks.begin(), acks.end(),
                      [&cRegex](const std::string& ack) { return std::regex_match(ack, cRegex); }),
            1)
            << "Ack not received for txn: " << txn;
    }

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, InvalidMessagesAreNotHandled)
{
    constexpr auto cValidTxn = "txn-valid";
    const auto     cMessages = std::vector<std::string> {
        // malformed JSON
        R"({"header": )",
        // missing header
        R"({"data":{"messageType":"desiredStatus"}})",
        // missing data
        R"({"header":{"version":7,"systemId":"test_system_id","txn":"txn-no-data"}})",
        // wrong protocol version
        R"({"header":{"version":6,"systemId":"test_system_id","txn":"txn-version"},)"
            R"("data":{"messageType":"desiredStatus"}})",
        // wrong system ID
        R"({"header":{"version":7,"systemId":"other_system_id","txn":"txn-system-id"},)"
            R"("data":{"messageType":"desiredStatus"}})",
        // unknown message type
        CreateCloudMessage("txn-unknown-type", R"({"messageType":"unknownMessageType"})"),
        // message type which is not expected from the cloud
        CreateCloudMessage("txn-unexpected-type", R"({"messageType":"alerts"})"),
        // invalid content of known message types
        CreateCloudMessage("txn-nack", R"({"messageType":"nack","retryAfter":"invalid"})"),
        CreateCloudMessage("txn-blob-urls", R"({"messageType":"blobUrls","items":"invalid"})"),
        CreateCloudMessage("txn-desired-status", R"({"messageType":"desiredStatus","nodes":"invalid"})"),
        CreateCloudMessage("txn-request-log", R"({"messageType":"requestLog","logType":"systemLog"})"),
        CreateCloudMessage("txn-state-acceptance", R"({"messageType":"stateAcceptance","result":"invalid"})"),
        CreateCloudMessage("txn-update-state", R"({"messageType":"updateState","stateChecksum":"invalid hex"})"),
        CreateCloudMessage("txn-root-certs", R"({"messageType":"desiredUnitRootCertificates","nodeCertificates":1})"),
        CreateCloudMessage("txn-renew", R"({"messageType":"renewCertificatesNotification"})"),
        CreateCloudMessage("txn-issued", R"({"messageType":"issuedUnitCertificates","certificates":1})"),
        CreateCloudMessage("txn-env-vars", R"({"messageType":"overrideEnvVars","items":1})"),
        CreateCloudMessage("txn-start-prov", R"({"messageType":"startProvisioningRequest"})"),
        CreateCloudMessage("txn-finish-prov", R"({"messageType":"finishProvisioningRequest"})"),
        CreateCloudMessage("txn-deprov", R"({"messageType":"deprovisioningRequest"})"),
    };

    SubscribeAndWaitConnected();

    std::promise<void> handled;

    EXPECT_CALL(mUpdateManagerMock, ProcessDesiredStatus).WillOnce(Invoke([&handled](const DesiredStatus&) {
        handled.set_value();

        return ErrorEnum::eNone;
    }));

    for (const auto& message : cMessages) {
        mCloudSendMessageQueue.Push(message);
    }

    mCloudSendMessageQueue.Push(CreateCloudMessage(cValidTxn, R"({"messageType":"desiredStatus"})"));

    ASSERT_EQ(handled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    // Only the valid message is acked.

    const auto cReceivedMessage = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
    EXPECT_TRUE(std::regex_match(cReceivedMessage, CreateAckRegex(cValidTxn)))
        << "Received message: " << cReceivedMessage;

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto cUnexpectedMessage = mCloudReceivedMessages.Pop(std::chrono::milliseconds(100));
    EXPECT_FALSE(cUnexpectedMessage.has_value()) << "Unexpected message: " << cUnexpectedMessage.value();
}

TEST_F(CMCommunicationTest, NackedMessageIsResent)
{
    const auto cExpectedMessage = std::regex(std::string(cMessageHeader)
        + R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
          R"("data":\{"messageType":"alerts","correlationId":"id","items":\[\]\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cMessageTxn);

    auto alerts            = std::make_unique<Alerts>();
    alerts->mCorrelationID = "id";

    auto err = mCommunication.SendAlerts(*alerts);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    auto message = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
    EXPECT_TRUE(std::regex_match(message, cExpectedMessage)) << "Received message: " << message;

    mCloudSendMessageQueue.Push(CreateCloudMessage(cMessageTxn, R"({"messageType":"nack","retryAfter":0})"));

    // The message is resent on nack before the response wait timeout (5 seconds) expires.
    message = mCloudReceivedMessages.Pop(std::chrono::seconds(3)).value_or("");
    EXPECT_TRUE(std::regex_match(message, cExpectedMessage)) << "Received message: " << message;

    mCloudSendMessageQueue.Push(CreateCloudMessage(cMessageTxn, R"({"messageType":"ack"})"));

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, PingIsAnsweredWithPong)
{
    SubscribeAndWaitConnected();

    mCloudSendMessageQueue.Push(cPingRequest);

    const auto cReceivedMessage = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
    EXPECT_EQ(cReceivedMessage, std::string(cPongPrefix) + cPingPayload);

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, CloudMessagesAreLogged)
{
    const auto cLogFile = std::string(cTestDir) + "/log/cloud.log";

    mConfig.mCloudMessageLog = cLogFile;

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cMessageTxn);

    auto err = mCommunication.SendAlerts(*std::make_unique<Alerts>());
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(mCloudReceivedMessages.Pop(std::chrono::seconds(5)).has_value());

    std::promise<void> handled;

    EXPECT_CALL(mUpdateManagerMock, ProcessDesiredStatus).WillOnce(Invoke([&handled](const DesiredStatus&) {
        handled.set_value();

        return ErrorEnum::eNone;
    }));

    mCloudSendMessageQueue.Push(CreateCloudMessage("txn-desired-status", R"({"messageType":"desiredStatus"})"));

    EXPECT_EQ(handled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto cLog = ReadFile(cLogFile);

    EXPECT_TRUE(std::regex_search(cLog, std::regex(R"(TX: \{"header":.*"messageType":"alerts")"))) << "Log: " << cLog;
    EXPECT_TRUE(std::regex_search(cLog, std::regex(R"(RX: \{"header":.*"txn":"txn-desired-status")")))
        << "Log: " << cLog;
}

TEST_F(CMCommunicationTest, ConnectsIfCloudMessageLogCantBeOpened)
{
    ASSERT_TRUE(std::filesystem::create_directories(cTestDir));

    // directory can't be opened as a log file
    mConfig.mCloudMessageLog = cTestDir;

    SubscribeAndWaitConnected();

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(std::filesystem::is_directory(cTestDir));
}

TEST_F(CMCommunicationTest, ConnectsWithOverriddenServiceDiscoveryURL)
{
    mConfig.mOverrideServiceDiscoveryURL = cDiscoveryServerURL;

    SubscribeAndWaitConnected();

    const auto cRequest = mDiscoveryReceivedMessages.Pop().value_or("");
    EXPECT_NE(cRequest.find(R"("systemId":"test_system_id")"), std::string::npos) << "Request: " << cRequest;

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, NotConnectedOnDiscoveryError)
{
    // discovery server answers with no content
    ASSERT_TRUE(mDiscoverySendMessages.Pop().has_value());

    InitAndSubscribe();

    auto err = mCommunication.Start();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto cRequest = mDiscoveryReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
    EXPECT_NE(cRequest.find(R"("systemId":"test_system_id")"), std::string::npos) << "Request: " << cRequest;

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(
        mConnectionSubscriberStub.WaitEvent(cConnectedEvent, std::chrono::milliseconds(0)).Is(ErrorEnum::eTimeout));
    EXPECT_FALSE(mCommunication.IsConnected());
}

TEST_F(CMCommunicationTest, NotConnectedOnEmptyConnectionInfo)
{
    ASSERT_TRUE(mDiscoverySendMessages.Pop().has_value());
    mDiscoverySendMessages.Push(CreateDiscoveryResponse({}));

    InitAndSubscribe();

    auto err = mCommunication.Start();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(mDiscoveryReceivedMessages.Pop(std::chrono::seconds(5)).has_value());

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(
        mConnectionSubscriberStub.WaitEvent(cConnectedEvent, std::chrono::milliseconds(0)).Is(ErrorEnum::eTimeout));
}

TEST_F(CMCommunicationTest, NotConnectedIfCloudRejectsAuthToken)
{
    auto response = Poco::makeShared<Poco::JSON::Object>();

    response->set("nextRequestDelay", 30);
    response->set("authToken", "token");
    response->set("connectionInfo", Poco::makeShared<Poco::JSON::Array>());
    response->getArray("connectionInfo")->add(cWebSocketServiceURL);

    ASSERT_TRUE(mDiscoverySendMessages.Pop().has_value());
    mDiscoverySendMessages.Push(common::utils::Stringify(*response));

    UnauthorizedRequestHandler::SetRejectWebSocket(true);

    InitAndSubscribe();

    auto err = mCommunication.Start();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto cRequest = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
    EXPECT_EQ(cRequest, std::string(cUnauthorizedPrefix) + "Bearer token");

    err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(
        mConnectionSubscriberStub.WaitEvent(cConnectedEvent, std::chrono::milliseconds(0)).Is(ErrorEnum::eTimeout));
}

TEST_F(CMCommunicationTest, StartProvisioningErrors)
{
    const std::string cRequest
        = R"({"correlationId":"%s","messageType":"startProvisioningRequest","node":{"codename":"nodeID"},)"
          R"("password":"Passw0rd!"})";

    auto createRequest = [cRequest](const std::string& correlationID) {
        return std::regex_replace(cRequest, std::regex("%s"), correlationID);
    };

    auto expectErrorResponse = [this](const std::string& correlationID, const std::string& expected) {
        EXPECT_TRUE(mCloudReceivedMessages.Pop(std::chrono::seconds(5)).has_value()) << "Ack expected";

        const auto cResponse = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
        EXPECT_TRUE(std::regex_search(cResponse,
            std::regex(R"("messageType":"startProvisioningResponse","correlationId":")" + correlationID
                + R"(","node":\{"codename":"nodeID"\},"errorInfo":\{.*\},"csrs":\[)" + expected + R"(\]\}\}$)")))
            << "Response: " << cResponse;
    };

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cMessageTxn);

    // start provisioning fails

    EXPECT_CALL(mProvisioningMock, StartProvisioning).WillOnce(Return(ErrorEnum::eFailed));

    mCloudSendMessageQueue.Push(CreateCloudMessage("txn1", createRequest("start-failed")));
    expectErrorResponse("start-failed", "");

    // get storage IDs fails

    EXPECT_CALL(mProvisioningMock, StartProvisioning).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(mProvisioningMock, GetCertKeyStorageIDs).WillOnce(Return(ErrorEnum::eNotFound));

    mCloudSendMessageQueue.Push(CreateCloudMessage("txn2", createRequest("storage-ids-failed")));
    expectErrorResponse("storage-ids-failed", "");

    // unknown cert type

    EXPECT_CALL(mProvisioningMock, GetCertKeyStorageIDs).WillOnce(Invoke([](const auto&, auto& storageIDs) {
        storageIDs.EmplaceBack("invalid");

        return ErrorEnum::eNone;
    }));

    mCloudSendMessageQueue.Push(CreateCloudMessage("txn3", createRequest("unknown-type")));
    expectErrorResponse("unknown-type", R"(\{"type":"[^"]*","csr":""\})");

    // create key fails

    EXPECT_CALL(mProvisioningMock, GetCertKeyStorageIDs).WillOnce(Invoke([](const auto&, auto& storageIDs) {
        storageIDs.EmplaceBack("iam");

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mCertHandlerMock, CreateKey).WillOnce(Return(ErrorEnum::eFailed));

    mCloudSendMessageQueue.Push(CreateCloudMessage("txn4", createRequest("create-key-failed")));
    expectErrorResponse("create-key-failed", R"(\{"type":"iam","csr":""\})");

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, FinishProvisioningErrors)
{
    const std::string cRequest
        = R"({"correlationId":"%s","messageType":"finishProvisioningRequest","node":{"codename":"nodeID"},)"
          R"("certificates":[{"type":"iam","chain":"iamChain"}],"password":"Passw0rd!"})";

    auto createRequest = [cRequest](const std::string& correlationID) {
        return std::regex_replace(cRequest, std::regex("%s"), correlationID);
    };

    auto expectErrorResponse = [this](const std::string& correlationID) {
        EXPECT_TRUE(mCloudReceivedMessages.Pop(std::chrono::seconds(5)).has_value()) << "Ack expected";

        const auto cResponse = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
        EXPECT_TRUE(std::regex_search(cResponse,
            std::regex(R"("messageType":"finishProvisioningResponse","correlationId":")" + correlationID
                + R"(","node":\{"codename":"nodeID"\},"errorInfo":\{.*\}\}\}$)")))
            << "Response: " << cResponse;
    };

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cMessageTxn);

    // apply cert fails

    EXPECT_CALL(mCertHandlerMock, ApplyCert(String("nodeID"), String("iam"), String("iamChain"), _))
        .WillOnce(Return(ErrorEnum::eFailed))
        .WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mProvisioningMock, FinishProvisioning).Times(1).WillOnce(Return(ErrorEnum::eFailed));

    mCloudSendMessageQueue.Push(CreateCloudMessage("txn1", createRequest("apply-failed")));
    expectErrorResponse("apply-failed");

    // finish provisioning fails

    mCloudSendMessageQueue.Push(CreateCloudMessage("txn2", createRequest("finish-failed")));
    expectErrorResponse("finish-failed");

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, DeprovisioningError)
{
    constexpr auto cRequest
        = R"({"correlationId":"deprov-failed","messageType":"deprovisioningRequest","node":{"codename":"nodeID"},)"
          R"("password":"Passw0rd!"})";

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cMessageTxn);

    EXPECT_CALL(mProvisioningMock, Deprovision).WillOnce(Return(ErrorEnum::eFailed));

    mCloudSendMessageQueue.Push(CreateCloudMessage("txn1", cRequest));

    EXPECT_TRUE(mCloudReceivedMessages.Pop(std::chrono::seconds(5)).has_value()) << "Ack expected";

    const auto cResponse = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
    EXPECT_TRUE(std::regex_search(cResponse,
        std::regex(R"("messageType":"deprovisioningResponse","correlationId":"deprov-failed",)"
                   R"("node":\{"codename":"nodeID"\},"errorInfo":\{.*\}\}\}$)")))
        << "Response: " << cResponse;

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(CMCommunicationTest, RenewCertsNotificationErrors)
{
    constexpr auto cCert0 = R"({"type":"iam","node":{"codename":"node0"},"serial":"serial_0"})";
    constexpr auto cCert1 = R"({"type":"iam","node":{"codename":"node1"},"serial":"serial_1"})";
    constexpr auto cSecrets
        = R"("unitSecrets":{"version":"v1.0.0","nodes":[{"node":{"codename":"node0"},"secret":"secret0"}]})";

    const std::vector<std::pair<std::string, std::string>> cMessages = {
        // no certificates to renew
        {"txn-empty",
            std::string(R"({"messageType":"renewCertificatesNotification","certificates":[],)") + cSecrets + "}"},
        // create key fails
        {"txn-create-key",
            std::string(R"({"messageType":"renewCertificatesNotification","certificates":[)") + cCert0 + "]," + cSecrets
                + "}"},
        // no secret for node1
        {"txn-no-secret",
            std::string(R"({"messageType":"renewCertificatesNotification","certificates":[)") + cCert1 + "]," + cSecrets
                + "}"},
    };

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cMessageTxn);

    EXPECT_CALL(mCertHandlerMock, CreateKey(String("node0"), String("iam"), _, String("secret0"), _))
        .WillOnce(Return(ErrorEnum::eFailed));

    for (const auto& [txn, data] : cMessages) {
        mCloudSendMessageQueue.Push(CreateCloudMessage(txn, data));

        // only ack is sent, no issue unit certificates request
        const auto cAck = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
        EXPECT_TRUE(std::regex_match(cAck, CreateAckRegex(txn))) << "Received message: " << cAck;
    }

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const auto cUnexpectedMessage = mCloudReceivedMessages.Pop(std::chrono::milliseconds(100));
    EXPECT_FALSE(cUnexpectedMessage.has_value()) << "Unexpected message: " << cUnexpectedMessage.value();
}

TEST_F(CMCommunicationTest, IssuedUnitCertsErrors)
{
    constexpr auto cIssuedCerts          = R"({"messageType":"issuedUnitCertificates","certificates":[)"
                                           R"({"type":"iam","node":{"codename":"node0"},"certificateChain":"chain"},)"
                                           R"({"type":"sm","node":{"codename":"node1"},"certificateChain":"chain"},)"
                                           R"({"type":"iam","node":{"codename":"node1"},"certificateChain":"chain"},)"
                                           R"({"type":"cm","node":{"codename":"node1"},"certificateChain":"chain"},)"
                                           R"({"type":"cm","node":{"codename":"node0"},"certificateChain":"chain"}]})";
    const auto     cExpectedConfirmation = std::regex(std::string(cMessageHeader)
            + R"("txn":"fb6e8461-2601-4f9a-8957-7ab4e52f304c"\},)"
                  R"("data":\{"messageType":"installUnitCertificatesConfirmation","certificates":\[)"
                  R"(\{"type":"sm","node":\{"codename":"node1"\},"serial":"","errorInfo":\{.*\}\},)"
                  R"(\{"type":"cm","node":\{"codename":"node1"\},"serial":"01"\},)"
                  R"(\{"type":"iam","node":\{"codename":"node1"\},"serial":"02"\},)"
                  R"(\{"type":"cm","node":\{"codename":"node0"\},"serial":"03"\},)"
                  R"(\{"type":"iam","node":\{"codename":"node0"\},"serial":"04"\}\]\}\}$)");

    SubscribeAndWaitConnected();

    mUUIDProvider.SetUUID(cMessageTxn);

    // no certificates: only ack is sent

    mCloudSendMessageQueue.Push(
        CreateCloudMessage("txn-empty", R"({"messageType":"issuedUnitCertificates","certificates":[]})"));

    auto message = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
    EXPECT_TRUE(std::regex_match(message, CreateAckRegex("txn-empty"))) << "Received message: " << message;

    // first apply fails, error is reported in confirmation

    uint8_t applyCount = 0;

    EXPECT_CALL(mCertHandlerMock, ApplyCert)
        .Times(5)
        .WillRepeatedly(Invoke([&applyCount](const String&, const String&, const String&, CertInfo& certInfo) {
            if (applyCount++ == 0) {
                return Error(ErrorEnum::eFailed);
            }

            certInfo.mSerial.PushBack(applyCount - 1);

            return Error(ErrorEnum::eNone);
        }));

    mCloudSendMessageQueue.Push(CreateCloudMessage("txn-certs", cIssuedCerts));

    message = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
    EXPECT_TRUE(std::regex_match(message, CreateAckRegex("txn-certs"))) << "Received message: " << message;

    message = mCloudReceivedMessages.Pop(std::chrono::seconds(5)).value_or("");
    EXPECT_TRUE(std::regex_match(message, cExpectedConfirmation)) << "Received message: " << message;

    auto err = mCommunication.Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

} // namespace aos::cm::communication
