/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <condition_variable>
#include <mutex>

#include <gtest/gtest.h>

#include <common/iamclient/publiccertservice.hpp>
#include <common/utils/exception.hpp>
#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>

#include "mocks/tlscredentialsmock.hpp"
#include "stubs/iampubliccertservicestub.hpp"

using namespace testing;
using namespace aos::common::iamclient;
using namespace aos::iamclient;

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

namespace {

// Counts listener notifications and allows to wait for the expected amount without sleeping.
class NotificationCounter {
public:
    void Notify()
    {
        {
            std::lock_guard lock {mMutex};

            ++mCount;
        }

        mCV.notify_all();
    }

    bool WaitFor(size_t count, std::chrono::seconds timeout = std::chrono::seconds(5))
    {
        std::unique_lock lock {mMutex};

        return mCV.wait_for(lock, timeout, [this, count] { return mCount >= count; });
    }

private:
    std::mutex              mMutex;
    std::condition_variable mCV;
    size_t                  mCount {};
};

} // namespace

/***********************************************************************************************************************
 * Test Suite
 **********************************************************************************************************************/

class PublicCertServiceTest : public Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        mStub = std::make_unique<IAMPublicCertServiceStub>();

        EXPECT_CALL(mTLSCredentialsMock, GetTLSClientCredentials())
            .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
                grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));

        mService = std::make_unique<PublicCertService>();

        auto err = mService->Init("localhost:8003", mTLSCredentialsMock, true);
        ASSERT_EQ(err, aos::ErrorEnum::eNone);
    }

    void TearDown() override
    {
        mService.reset();
        mStub.reset();
    }

    std::unique_ptr<IAMPublicCertServiceStub> mStub;
    std::unique_ptr<PublicCertService>        mService;
    TLSCredentialsMock                        mTLSCredentialsMock;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(PublicCertServiceTest, GetCert)
{
    mStub->SetCertInfo("test_cert.pem", "test_key.pem");

    aos::CertInfo                                           certInfo;
    aos::StaticArray<uint8_t, aos::crypto::cCertIssuerSize> issuer;
    aos::StaticArray<uint8_t, aos::crypto::cSerialNumSize>  serial;

    auto err = mService->GetCertKey("online", issuer, serial, certInfo);

    EXPECT_EQ(err, aos::ErrorEnum::eNone);
    EXPECT_STREQ(certInfo.mCertURL.CStr(), "test_cert.pem");
    EXPECT_STREQ(certInfo.mKeyURL.CStr(), "test_key.pem");
    EXPECT_STREQ(mStub->GetRequestedStorageID().c_str(), "online");
}

TEST_F(PublicCertServiceTest, GetRootCerts)
{
    mStub->AddAllCert("cert1.pem", "key1.pem");
    mStub->AddAllCert("cert2.pem", "key2.pem");

    aos::StaticArray<aos::CertInfo, 4> certInfos;

    auto err = mService->GetRootCerts(certInfos);

    EXPECT_EQ(err, aos::ErrorEnum::eNone);
    ASSERT_EQ(certInfos.Size(), 2);
    EXPECT_STREQ(certInfos[0].mCertURL.CStr(), "cert1.pem");
    EXPECT_STREQ(certInfos[1].mCertURL.CStr(), "cert2.pem");
}

TEST_F(PublicCertServiceTest, SubscribeCertChanged)
{
    CertListenerMock listener;

    auto err = mService->SubscribeCertKeyListener("online", listener);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    ASSERT_TRUE(mStub->WaitForConnection("online"));

    EXPECT_CALL(listener, OnCertKeyChanged(_)).WillOnce(Invoke([](const aos::CertInfo& certInfo) {
        EXPECT_STREQ(certInfo.mCertURL.CStr(), "updated_cert.pem");
        EXPECT_STREQ(certInfo.mKeyURL.CStr(), "updated_key.pem");
    }));

    ASSERT_TRUE(mStub->SendCertChanged("online", "updated_cert.pem", "updated_key.pem"));

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::cerr << "unsibscribe before" << std::endl;
    err = mService->UnsubscribeListener(listener);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);
    std::cerr << "unsibscribe after" << std::endl;
}

TEST_F(PublicCertServiceTest, SubscribeMultipleListeners)
{
    CertListenerMock listener1;
    CertListenerMock listener2;

    auto err = mService->SubscribeCertKeyListener("online", listener1);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    err = mService->SubscribeCertKeyListener("online", listener2);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    ASSERT_TRUE(mStub->WaitForConnection("online"));

    EXPECT_CALL(listener1, OnCertKeyChanged(_)).Times(1);
    EXPECT_CALL(listener2, OnCertKeyChanged(_)).Times(1);

    ASSERT_TRUE(mStub->SendCertChanged("online", "cert.pem", "key.pem"));

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    err = mService->UnsubscribeListener(listener1);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    EXPECT_CALL(listener1, OnCertKeyChanged(_)).Times(0);
    EXPECT_CALL(listener2, OnCertKeyChanged(_)).Times(1);

    ASSERT_TRUE(mStub->SendCertChanged("online", "cert2.pem", "key2.pem"));

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    err = mService->UnsubscribeListener(listener2);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);
}

TEST_F(PublicCertServiceTest, SubscribeDifferentStorageIDs)
{
    CertListenerMock onlineListener;
    CertListenerMock offlineListener;

    auto err = mService->SubscribeCertKeyListener("online", onlineListener);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    err = mService->SubscribeCertKeyListener("offline", offlineListener);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    ASSERT_TRUE(mStub->WaitForConnection("online"));
    ASSERT_TRUE(mStub->WaitForConnection("offline"));

    EXPECT_CALL(onlineListener, OnCertKeyChanged(_)).Times(1);
    EXPECT_CALL(offlineListener, OnCertKeyChanged(_)).Times(0);

    ASSERT_TRUE(mStub->SendCertChanged("online", "online_cert.pem", "online_key.pem"));

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    err = mService->UnsubscribeListener(onlineListener);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    err = mService->UnsubscribeListener(offlineListener);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);
}

TEST_F(PublicCertServiceTest, Reconnect)
{
    CertListenerMock listener;

    auto err = mService->SubscribeCertKeyListener("online", listener);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    ASSERT_TRUE(mStub->WaitForConnection("online"));

    EXPECT_CALL(listener, OnCertKeyChanged(_)).WillOnce(Invoke([](const aos::CertInfo& certInfo) {
        EXPECT_STREQ(certInfo.mCertURL.CStr(), "before_reconnect.pem");
        EXPECT_STREQ(certInfo.mKeyURL.CStr(), "before_key.pem");
    }));

    ASSERT_TRUE(mStub->SendCertChanged("online", "before_reconnect.pem", "before_key.pem"));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    err = mService->Reconnect();
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    // Wait for subscription to re-establish after reconnect
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    ASSERT_TRUE(mStub->WaitForConnection("online"));

    EXPECT_CALL(listener, OnCertKeyChanged(_)).WillOnce(Invoke([](const aos::CertInfo& certInfo) {
        EXPECT_STREQ(certInfo.mCertURL.CStr(), "after_reconnect.pem");
        EXPECT_STREQ(certInfo.mKeyURL.CStr(), "after_key.pem");
    }));

    ASSERT_TRUE(mStub->SendCertChanged("online", "after_reconnect.pem", "after_key.pem"));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    err = mService->UnsubscribeListener(listener);
    EXPECT_EQ(err, aos::ErrorEnum::eNone);
}

TEST_F(PublicCertServiceTest, GetCertWithError)
{
    mStub->SetStatus(grpc::Status(grpc::StatusCode::INTERNAL, "get cert failed"));

    aos::CertInfo                                           certInfo;
    aos::StaticArray<uint8_t, aos::crypto::cCertIssuerSize> issuer;
    aos::StaticArray<uint8_t, aos::crypto::cSerialNumSize>  serial;

    auto err = mService->GetCertKey("online", issuer, serial, certInfo);

    EXPECT_TRUE(err.Is(aos::ErrorEnum::eRuntime));
    EXPECT_STREQ(err.Message(), "get cert failed");
}

TEST_F(PublicCertServiceTest, GetCertFailsOnTooLongSerial)
{
    aos::CertInfo                                              certInfo;
    aos::StaticArray<uint8_t, aos::crypto::cCertIssuerSize>    issuer;
    aos::StaticArray<uint8_t, aos::crypto::cSerialNumSize * 2> serial;

    for (size_t i = 0; i < serial.MaxSize(); i++) {
        ASSERT_TRUE(serial.PushBack(0xAB).IsNone());
    }

    auto err = mService->GetCertKey("online", issuer, serial, certInfo);

    EXPECT_FALSE(err.IsNone());
}

TEST_F(PublicCertServiceTest, GetRootCertsWithError)
{
    mStub->SetStatus(grpc::Status(grpc::StatusCode::INTERNAL, "get root certs failed"));

    aos::StaticArray<aos::CertInfo, 4> certInfos;

    auto err = mService->GetRootCerts(certInfos);

    EXPECT_TRUE(err.Is(aos::ErrorEnum::eRuntime));
    EXPECT_STREQ(err.Message(), "get root certs failed");
    EXPECT_TRUE(certInfos.IsEmpty());
}

TEST_F(PublicCertServiceTest, GetRootCertsFailsIfResultArrayIsTooSmall)
{
    mStub->AddAllCert("cert1.pem", "key1.pem");
    mStub->AddAllCert("cert2.pem", "key2.pem");

    aos::StaticArray<aos::CertInfo, 1> certInfos;

    EXPECT_TRUE(mService->GetRootCerts(certInfos).Is(aos::ErrorEnum::eNoMemory));
}

TEST_F(PublicCertServiceTest, SubscribeRootCertsChanged)
{
    CertListenerMock    listener;
    NotificationCounter counter;

    std::vector<std::string> received;
    std::mutex               receivedMutex;

    EXPECT_CALL(listener, OnCertKeyChanged(_)).WillRepeatedly(Invoke([&](const aos::CertInfo& certInfo) {
        {
            std::lock_guard lock {receivedMutex};

            received.push_back(certInfo.mCertURL.CStr());
        }

        counter.Notify();
    }));

    ASSERT_EQ(mService->SubscribeRootCertsListener(listener), aos::ErrorEnum::eNone);
    ASSERT_TRUE(mStub->WaitForRootCertsConnection());

    ASSERT_TRUE(mStub->SendRootCertsChanged({"root1.pem", "root2.pem"}));
    ASSERT_TRUE(counter.WaitFor(2));

    EXPECT_EQ(mService->UnsubscribeListener(listener), aos::ErrorEnum::eNone);

    std::lock_guard lock {receivedMutex};

    EXPECT_THAT(received, ElementsAre("root1.pem", "root2.pem"));
}

TEST_F(PublicCertServiceTest, SubscribeRootCertsMultipleListeners)
{
    CertListenerMock    listener1;
    CertListenerMock    listener2;
    NotificationCounter counter;

    EXPECT_CALL(listener1, OnCertKeyChanged(_)).WillRepeatedly(Invoke([&counter](const aos::CertInfo&) {
        counter.Notify();
    }));
    EXPECT_CALL(listener2, OnCertKeyChanged(_)).Times(0);

    ASSERT_EQ(mService->SubscribeRootCertsListener(listener1), aos::ErrorEnum::eNone);
    ASSERT_EQ(mService->SubscribeRootCertsListener(listener2), aos::ErrorEnum::eNone);
    ASSERT_TRUE(mStub->WaitForRootCertsConnection());

    // Subscription stays active while at least one listener is left.
    ASSERT_EQ(mService->UnsubscribeListener(listener2), aos::ErrorEnum::eNone);

    ASSERT_TRUE(mStub->SendRootCertsChanged({"root.pem"}));
    ASSERT_TRUE(counter.WaitFor(1));

    EXPECT_EQ(mService->UnsubscribeListener(listener1), aos::ErrorEnum::eNone);
}

TEST_F(PublicCertServiceTest, SubscribeSameListenerTwiceFails)
{
    CertListenerMock listener;

    ASSERT_EQ(mService->SubscribeCertKeyListener("online", listener), aos::ErrorEnum::eNone);
    EXPECT_TRUE(mService->SubscribeCertKeyListener("online", listener).Is(aos::ErrorEnum::eAlreadyExist));

    ASSERT_EQ(mService->SubscribeRootCertsListener(listener), aos::ErrorEnum::eNone);
    EXPECT_TRUE(mService->SubscribeRootCertsListener(listener).Is(aos::ErrorEnum::eAlreadyExist));

    EXPECT_EQ(mService->UnsubscribeListener(listener), aos::ErrorEnum::eNone);
}

TEST_F(PublicCertServiceTest, UnsubscribeUnknownListener)
{
    CertListenerMock subscribed;
    CertListenerMock unknown;

    ASSERT_EQ(mService->SubscribeCertKeyListener("online", subscribed), aos::ErrorEnum::eNone);
    ASSERT_EQ(mService->SubscribeRootCertsListener(subscribed), aos::ErrorEnum::eNone);
    ASSERT_TRUE(mStub->WaitForConnection("online"));
    ASSERT_TRUE(mStub->WaitForRootCertsConnection());

    EXPECT_EQ(mService->UnsubscribeListener(unknown), aos::ErrorEnum::eNone);

    // Subscriptions of the other listener are kept.
    NotificationCounter counter;

    EXPECT_CALL(subscribed, OnCertKeyChanged(_)).WillOnce(Invoke([&counter](const aos::CertInfo&) {
        counter.Notify();
    }));

    ASSERT_TRUE(mStub->SendCertChanged("online", "cert.pem", "key.pem"));
    ASSERT_TRUE(counter.WaitFor(1));

    EXPECT_EQ(mService->UnsubscribeListener(subscribed), aos::ErrorEnum::eNone);
}

TEST_F(PublicCertServiceTest, DestructorClosesActiveSubscriptions)
{
    CertListenerMock listener;

    ASSERT_EQ(mService->SubscribeCertKeyListener("online", listener), aos::ErrorEnum::eNone);
    ASSERT_EQ(mService->SubscribeRootCertsListener(listener), aos::ErrorEnum::eNone);
    ASSERT_TRUE(mStub->WaitForConnection("online"));
    ASSERT_TRUE(mStub->WaitForRootCertsConnection());

    EXPECT_CALL(listener, OnCertKeyChanged(_)).Times(0);

    mService.reset();
}

TEST_F(PublicCertServiceTest, ReconnectResubscribesCertKeyAndRootCerts)
{
    CertListenerMock    listener;
    NotificationCounter counter;

    EXPECT_CALL(listener, OnCertKeyChanged(_)).WillRepeatedly(Invoke([&counter](const aos::CertInfo&) {
        counter.Notify();
    }));

    ASSERT_EQ(mService->SubscribeCertKeyListener("online", listener), aos::ErrorEnum::eNone);
    ASSERT_EQ(mService->SubscribeRootCertsListener(listener), aos::ErrorEnum::eNone);
    ASSERT_TRUE(mStub->WaitForSubscriptionCount(1));
    ASSERT_TRUE(mStub->WaitForRootCertsConnection());

    ASSERT_EQ(mService->Reconnect(), aos::ErrorEnum::eNone);

    ASSERT_TRUE(mStub->WaitForSubscriptionCount(2));

    ASSERT_TRUE(mStub->SendCertChanged("online", "after.pem", "after_key.pem"));
    ASSERT_TRUE(counter.WaitFor(1));

    EXPECT_EQ(mService->UnsubscribeListener(listener), aos::ErrorEnum::eNone);
}

TEST_F(PublicCertServiceTest, InitWithTLSCredentials)
{
    TLSCredentialsMock tlsCredentials;

    EXPECT_CALL(tlsCredentials, GetTLSClientCredentials()).WillOnce(Invoke(&MakeInsecureCredentials));

    PublicCertService service;

    ASSERT_EQ(service.Init("localhost:8003", tlsCredentials, false), aos::ErrorEnum::eNone);

    mStub->SetCertInfo("secure_cert.pem", "secure_key.pem");

    aos::CertInfo                                           certInfo;
    aos::StaticArray<uint8_t, aos::crypto::cCertIssuerSize> issuer;
    aos::StaticArray<uint8_t, aos::crypto::cSerialNumSize>  serial;

    EXPECT_EQ(service.GetCertKey("online", issuer, serial, certInfo), aos::ErrorEnum::eNone);
    EXPECT_STREQ(certInfo.mCertURL.CStr(), "secure_cert.pem");
}

TEST_F(PublicCertServiceTest, InitFailsOnTLSCredentialsError)
{
    TLSCredentialsMock tlsCredentials;

    EXPECT_CALL(tlsCredentials, GetTLSClientCredentials()).WillOnce(Invoke(&MakeCredentialsError));

    PublicCertService service;

    EXPECT_TRUE(service.Init("localhost:8003", tlsCredentials, false).Is(aos::ErrorEnum::eFailed));
}

TEST_F(PublicCertServiceTest, ReconnectWithTLSCredentials)
{
    TLSCredentialsMock tlsCredentials;

    EXPECT_CALL(tlsCredentials, GetTLSClientCredentials())
        .WillOnce(Invoke(&MakeInsecureCredentials))
        .WillOnce(Invoke(&MakeInsecureCredentials))
        .WillOnce(Invoke(&MakeCredentialsError));

    PublicCertService service;

    ASSERT_EQ(service.Init("localhost:8003", tlsCredentials, false), aos::ErrorEnum::eNone);

    EXPECT_EQ(service.Reconnect(), aos::ErrorEnum::eNone);
    EXPECT_TRUE(service.Reconnect().Is(aos::ErrorEnum::eFailed));
}
