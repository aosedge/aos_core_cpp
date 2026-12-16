/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <memory>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <common/iamclient/tests/mocks/tlscredentialsmock.hpp>
#include <common/iamclient/tests/stubs/iampubliccertservicestub.hpp>
#include <core/common/tests/utils/log.hpp>
#include <sm/iamclient/iamclient.hpp>

using namespace testing;

namespace aos::sm::iamclient {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

namespace {

constexpr auto cPublicServerURL    = "localhost:8310";
constexpr auto cProtectedServerURL = "localhost:8311";
constexpr auto cCertStorage        = "smStorage";
constexpr auto cStorageID          = "online";

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class SMIAMClientTest : public Test {
protected:
    void SetUp() override
    {
        tests::utils::InitLog();

        mStub   = std::make_unique<IAMPublicCertServiceStub>(cPublicServerURL);
        mClient = std::make_unique<IAMClient>();

        EXPECT_CALL(mTLSCredentials, GetMTLSClientCredentials(_)).WillRepeatedly(Invoke([this](const String& storage) {
            EXPECT_STREQ(storage.CStr(), cCertStorage);

            return ++mMTLSCalls == mFailMTLSCall ? MakeCredentialsError() : MakeInsecureCredentials();
        }));
        EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials()).WillRepeatedly(Invoke([this] {
            ++mTLSCalls;

            return MakeInsecureCredentials();
        }));
    }

    void TearDown() override
    {
        // Client has to be closed before the server it is subscribed to.
        mClient.reset();
        mStub.reset();
    }

    Error Init(bool insecure, const char* storageID = cStorageID)
    {
        return mClient->Init(cProtectedServerURL, cPublicServerURL, cCertStorage, mTLSCredentials, storageID, insecure);
    }

    std::unique_ptr<IAMPublicCertServiceStub> mStub;
    std::unique_ptr<IAMClient>                mClient;
    TLSCredentialsMock                        mTLSCredentials;

    // Number of the GetMTLSClientCredentials call that fails (0 - no failures).
    size_t mFailMTLSCall {};
    size_t mMTLSCalls {};
    size_t mTLSCalls {};
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(SMIAMClientTest, InitInsecureSubscribesToCertChanges)
{
    ASSERT_EQ(Init(true), ErrorEnum::eNone);

    EXPECT_TRUE(mStub->WaitForConnection(cStorageID));
    EXPECT_TRUE(mStub->WaitForRootCertsConnection());

    // Permissions service does not need mTLS credentials in insecure mode.
    EXPECT_EQ(mMTLSCalls, 0);
    EXPECT_EQ(mTLSCalls, 0);
}

TEST_F(SMIAMClientTest, InitSecureRequestsMTLSCredentialsForPermissionsService)
{
    ASSERT_EQ(Init(false), ErrorEnum::eNone);

    EXPECT_EQ(mMTLSCalls, 1);
    EXPECT_TRUE(mStub->WaitForConnection(cStorageID));
}

TEST_F(SMIAMClientTest, InitWithEmptyStorageIDSubscribesToRootCertsOnly)
{
    ASSERT_EQ(Init(true, ""), ErrorEnum::eNone);

    EXPECT_TRUE(mStub->WaitForRootCertsConnection());
    EXPECT_FALSE(mStub->WaitForConnection(cStorageID, std::chrono::seconds(0)));
}

TEST_F(SMIAMClientTest, InitFailsIfPermissionsServiceFails)
{
    mFailMTLSCall = 1;

    EXPECT_TRUE(Init(false).Is(ErrorEnum::eFailed));
    EXPECT_EQ(mMTLSCalls, 1);
}

TEST_F(SMIAMClientTest, ReconnectClientReconnectsAllServices)
{
    ASSERT_EQ(Init(false), ErrorEnum::eNone);
    ASSERT_TRUE(mStub->WaitForConnection(cStorageID));

    EXPECT_EQ(mClient->ReconnectClient(), ErrorEnum::eNone);

    // Permissions service is reconnected with fresh credentials, active subscriptions are restored.
    EXPECT_EQ(mMTLSCalls, 2);
    EXPECT_TRUE(mStub->WaitForSubscriptionCount(2));
}

TEST_F(SMIAMClientTest, ReconnectClientFailsIfPermissionsServiceFails)
{
    ASSERT_EQ(Init(false), ErrorEnum::eNone);

    mFailMTLSCall = 2;

    EXPECT_TRUE(mClient->ReconnectClient().Is(ErrorEnum::eFailed));
    EXPECT_EQ(mMTLSCalls, 2);
}

TEST_F(SMIAMClientTest, DestructorUnsubscribesFromCertChanges)
{
    ASSERT_EQ(Init(true), ErrorEnum::eNone);
    ASSERT_TRUE(mStub->WaitForConnection(cStorageID));
    ASSERT_TRUE(mStub->WaitForRootCertsConnection());

    mClient.reset();

    // Server shutdown in TearDown does not hang: all subscription streams are closed by the client.
    SUCCEED();
}

} // namespace aos::sm::iamclient
