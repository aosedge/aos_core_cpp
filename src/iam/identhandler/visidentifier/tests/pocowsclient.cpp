/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <future>
#include <string>

#include <gmock/gmock.h>

#include <core/common/crypto/cryptoprovider.hpp>
#include <core/common/tests/mocks/identprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/common/tools/heapallocator.hpp>

#include <iam/identhandler/visidentifier/pocowsclient.hpp>
#include <iam/identhandler/visidentifier/visidentifier.hpp>
#include <iam/identhandler/visidentifier/wsexception.hpp>

#include "mocks/uuidprovidermock.hpp"
#include "visserver.hpp"

using namespace testing;

namespace aos::iam::visidentifier {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

const std::string cWebSocketURI("wss://localhost:4566");
const std::string cServerCertPath("certificates/ca.pem");
const std::string cServerKeyPath("certificates/ca.key");
const std::string cClientCertPath {"certificates/client.cer"};

config::IdentifierConfig CreateConfigWithVisParams(const config::VISIdentifierModuleParams& params)
{
    Poco::JSON::Object::Ptr object = new Poco::JSON::Object();

    object->set("VISServer", params.mVISServer);
    object->set("caCertFile", params.mCaCertFile);
    object->set("webSocketTimeout", std::to_string(params.mWebSocketTimeout.Seconds()));

    config::IdentifierConfig cfg;
    cfg.mParams = object;

    return cfg;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class PocoWSClientTests : public Test {
protected:
    static const config::VISIdentifierModuleParams cConfig;

    void SetUp() override
    {
        mCryptoProvider = std::make_unique<crypto::DefaultCryptoProvider>();
        ASSERT_TRUE(mCryptoProvider->Init(mAllocator).IsNone()) << "Failed to initialize crypto provider";

        ASSERT_NO_THROW(mWsClientPtr
            = std::make_shared<PocoWSClient>(cConfig, *mCryptoProvider, WSClientItf::MessageHandlerFunc()));
    }

    // This method is called before any test cases in the test suite
    static void SetUpTestSuite()
    {
        tests::utils::InitLog();

        Poco::Net::initializeSSL();

        VISWebSocketServer::Instance().Start(cServerKeyPath, cServerCertPath, cWebSocketURI);

        ASSERT_TRUE(VISWebSocketServer::Instance().TryWaitServiceStart());
    }

    static void TearDownTestSuite()
    {
        VISWebSocketServer::Instance().Stop();

        Poco::Net::uninitializeSSL();
    }

    HeapAllocator mAllocator;

    std::unique_ptr<crypto::DefaultCryptoProvider> mCryptoProvider;
    std::shared_ptr<PocoWSClient>                  mWsClientPtr;
};

const config::VISIdentifierModuleParams PocoWSClientTests::cConfig {cWebSocketURI, cClientCertPath, 5 * Time::cSeconds};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(PocoWSClientTests, Connect)
{
    ASSERT_NO_THROW(mWsClientPtr->Connect());
    ASSERT_NO_THROW(mWsClientPtr->Connect());
}

TEST_F(PocoWSClientTests, Close)
{
    ASSERT_NO_THROW(mWsClientPtr->Connect());
    ASSERT_NO_THROW(mWsClientPtr->Close());
    ASSERT_NO_THROW(mWsClientPtr->Close());
}

TEST_F(PocoWSClientTests, Disconnect)
{
    ASSERT_NO_THROW(mWsClientPtr->Disconnect());

    ASSERT_NO_THROW(mWsClientPtr->Connect());
    ASSERT_NO_THROW(mWsClientPtr->Disconnect());
}

TEST_F(PocoWSClientTests, GenerateRequestID)
{
    std::string requestId;
    ASSERT_NO_THROW(requestId = mWsClientPtr->GenerateRequestID());
    ASSERT_FALSE(requestId.empty());
}

TEST_F(PocoWSClientTests, AsyncSendMessageSucceeds)
{
    const WSClientItf::ByteArray message = {'t', 'e', 's', 't'};

    ASSERT_NO_THROW(mWsClientPtr->Connect());
    ASSERT_NO_THROW(mWsClientPtr->AsyncSendMessage(message));
}

TEST_F(PocoWSClientTests, AsyncSendMessageNotConnected)
{
    try {
        const WSClientItf::ByteArray message = {'t', 'e', 's', 't'};

        mWsClientPtr->AsyncSendMessage(message);
    } catch (const WSException& e) {
        EXPECT_EQ(e.GetError(), ErrorEnum::eFailed);
    } catch (...) {
        FAIL() << "WSException expected";
    }
}

TEST_F(PocoWSClientTests, AsyncSendMessageFails)
{
    mWsClientPtr->Connect();

    TearDownTestSuite();

    try {
        const WSClientItf::ByteArray message = {'t', 'e', 's', 't'};

        mWsClientPtr->AsyncSendMessage(message);
    } catch (const WSException& e) {
        EXPECT_EQ(e.GetError(), ErrorEnum::eFailed);
    } catch (...) {
        FAIL() << "WSException expected";
    }

    SetUpTestSuite();
}

TEST_F(PocoWSClientTests, VisidentifierGetUnitModelInfo)
{
    VISIdentifier visIdentifier;

    auto config = CreateConfigWithVisParams(cConfig);

    ASSERT_TRUE(visIdentifier.Init(config, *mCryptoProvider).IsNone());
    ASSERT_TRUE(visIdentifier.Start().IsNone());

    const std::string expectedUnitModel {"test-unit-model"};
    const std::string expectedVersion {"1.0.0"};
    VISParams::Instance().Set(
        "Attribute.Aos.UnitModel", std::string(expectedUnitModel).append(";").append(expectedVersion));

    UnitModelInfo unitModelInfo;

    const auto err = visIdentifier.GetUnitModelInfo(unitModelInfo);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    EXPECT_STREQ(unitModelInfo.mUnitModel.CStr(), expectedUnitModel.c_str());
    EXPECT_STREQ(unitModelInfo.mVersion.CStr(), expectedVersion.c_str());

    visIdentifier.Stop();
}

TEST_F(PocoWSClientTests, VisidentifierGetSubjects)
{
    VISIdentifier visIdentifier;

    auto config = CreateConfigWithVisParams(cConfig);

    ASSERT_TRUE(visIdentifier.Init(config, *mCryptoProvider).IsNone());
    ASSERT_TRUE(visIdentifier.Start().IsNone());

    const std::vector<std::string> testSubjects {"1", "2", "3"};
    VISParams::Instance().Set("Attribute.Aos.Subjects", testSubjects);
    StaticArray<StaticString<cIDLen>, 3> expectedSubjects;

    for (const auto& testSubject : testSubjects) {
        expectedSubjects.PushBack(testSubject.c_str());
    }

    StaticArray<StaticString<cIDLen>, 3> receivedSubjects;

    const auto err = visIdentifier.GetSubjects(receivedSubjects);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_EQ(receivedSubjects, expectedSubjects);

    visIdentifier.Stop();
}

TEST_F(PocoWSClientTests, ConnectFailsIfServerIsNotAvailable)
{
    const config::VISIdentifierModuleParams config {"wss://localhost:8405", cClientCertPath, 5 * Time::cSeconds};

    PocoWSClient client(config, *mCryptoProvider, WSClientItf::MessageHandlerFunc());

    try {
        client.Connect();

        FAIL() << "WSException expected";
    } catch (const WSException& e) {
        EXPECT_EQ(e.GetError(), ErrorEnum::eFailed);
    }
}

TEST_F(PocoWSClientTests, GenerateRequestIDFailsIfUUIDProviderFails)
{
    StrictMock<UUIDProviderMock> uuidProvider;

    EXPECT_CALL(uuidProvider, CreateUUIDv4).WillOnce(Return(RetWithError<uuid::UUID>({}, ErrorEnum::eFailed)));

    PocoWSClient client(cConfig, uuidProvider, WSClientItf::MessageHandlerFunc());

    try {
        client.GenerateRequestID();

        FAIL() << "WSException expected";
    } catch (const WSException& e) {
        EXPECT_EQ(e.GetError(), ErrorEnum::eFailed);
    }
}

TEST_F(PocoWSClientTests, AsyncSendMessageIgnoresEmptyMessage)
{
    // Not connected: an empty message is skipped before the connection check.
    ASSERT_NO_THROW(mWsClientPtr->AsyncSendMessage({}));
}

TEST_F(PocoWSClientTests, SendRequestTimeout)
{
    const config::VISIdentifierModuleParams config {cWebSocketURI, cClientCertPath, 100 * Time::cMilliseconds};

    PocoWSClient client(config, *mCryptoProvider, WSClientItf::MessageHandlerFunc());

    ASSERT_NO_THROW(client.Connect());

    // The server answers a message that is not a VIS message with an error that has no request id.
    const WSClientItf::ByteArray message = {'{', '}'};

    try {
        client.SendRequest("test-request-id", message);

        FAIL() << "WSException expected";
    } catch (const WSException& e) {
        EXPECT_EQ(e.GetError(), ErrorEnum::eTimeout);
    }
}

TEST_F(PocoWSClientTests, SendRequestUsesDefaultTimeoutIfNotConfigured)
{
    const config::VISIdentifierModuleParams config {cWebSocketURI, cClientCertPath, Duration {}};

    PocoWSClient client(config, *mCryptoProvider, WSClientItf::MessageHandlerFunc());

    VISParams::Instance().Set("Test.Path", "test-value");

    ASSERT_NO_THROW(client.Connect());

    const auto requestId = client.GenerateRequestID();
    const auto request   = VISMessage(VISActionEnum::eGet, requestId, "Test.Path").ToByteArray();

    WSClientItf::ByteArray response;

    ASSERT_NO_THROW(response = client.SendRequest(requestId, request));

    const VISMessage responseMessage(std::string {response.cbegin(), response.cend()});

    EXPECT_TRUE(responseMessage.Is(VISActionEnum::eGet));
    EXPECT_EQ(responseMessage.GetValue<std::string>(VISMessage::cRequestIdTagName), requestId);
    EXPECT_EQ(responseMessage.GetValue<std::string>(VISMessage::cValueTagName), "test-value");
}

TEST_F(PocoWSClientTests, SubscriptionNotificationIsPassedToHandler)
{
    std::promise<std::string> received;

    PocoWSClient client(
        cConfig, *mCryptoProvider, [&received](const std::string& message) { received.set_value(message); });

    ASSERT_NO_THROW(client.Connect());

    const auto request = VISMessage(VISActionEnum::eGet, "test-request-id", cVISTestSubscriptionPath).ToByteArray();

    ASSERT_NO_THROW(client.AsyncSendMessage(request));

    auto future = received.get_future();

    ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready);

    const VISMessage notification(future.get());

    EXPECT_TRUE(notification.Is(VISActionEnum::eSubscriptionNotification));
    EXPECT_EQ(notification.GetValue<std::string>(VISMessage::cSubscriptionIdTagName), "test-subscription-id");
}

TEST_F(PocoWSClientTests, ResponseWithEmptyRequestIdIsIgnored)
{
    std::atomic<int> handlerCalls {0};

    PocoWSClient client(cConfig, *mCryptoProvider, [&handlerCalls](const std::string&) { handlerCalls++; });

    VISParams::Instance().Set("Test.Path", "test-value");

    ASSERT_NO_THROW(client.Connect());

    // The server echoes unsubscribe all requests: the echo carries an empty request id and must be dropped.
    const std::string echoRequest = R"({"action":"unsubscribeAll","requestId":""})";

    ASSERT_NO_THROW(client.AsyncSendMessage({echoRequest.cbegin(), echoRequest.cend()}));

    // Responses are delivered in order: once the next response arrives the echo has already been processed.
    const auto requestId = client.GenerateRequestID();
    const auto request   = VISMessage(VISActionEnum::eGet, requestId, "Test.Path").ToByteArray();

    ASSERT_NO_THROW(client.SendRequest(requestId, request));

    EXPECT_EQ(handlerCalls.load(), 0);
}

TEST_F(PocoWSClientTests, UnknownExceptionInHandlerStopsReceiving)
{
    PocoWSClient client(cConfig, *mCryptoProvider, [](const std::string&) { throw 42; });

    ASSERT_NO_THROW(client.Connect());

    const auto request = VISMessage(VISActionEnum::eGet, "test-request-id", cVISTestSubscriptionPath).ToByteArray();

    ASSERT_NO_THROW(client.AsyncSendMessage(request));

    EXPECT_EQ(client.WaitForEvent().mCode, WSClientEvent::EventEnum::FAILED);
}

TEST_F(PocoWSClientTests, ServerClosesConnection)
{
    ASSERT_NO_THROW(mWsClientPtr->Connect());

    const auto request = VISMessage(VISActionEnum::eGet, "test-request-id", cVISTestClosePath).ToByteArray();

    ASSERT_NO_THROW(mWsClientPtr->AsyncSendMessage(request));

    const auto event = mWsClientPtr->WaitForEvent();

    EXPECT_EQ(event.mCode, WSClientEvent::EventEnum::FAILED);

    // Once the server has dropped the connection, sending fails with the failed event set.
    bool failed = false;

    for (size_t i = 0; i < 100 && !failed; ++i) {
        try {
            mWsClientPtr->AsyncSendMessage(request);
        } catch (const WSException& e) {
            EXPECT_EQ(e.GetError(), ErrorEnum::eFailed);

            failed = true;
        }
    }

    EXPECT_TRUE(failed);

    // Closing and disconnecting a broken connection must not throw.
    EXPECT_NO_THROW(mWsClientPtr->Disconnect());
    EXPECT_NO_THROW(mWsClientPtr->Close());
}

TEST_F(PocoWSClientTests, CloseOnBrokenConnectionDoesNotThrow)
{
    ASSERT_NO_THROW(mWsClientPtr->Connect());

    const auto request = VISMessage(VISActionEnum::eGet, "test-request-id", cVISTestClosePath).ToByteArray();

    ASSERT_NO_THROW(mWsClientPtr->AsyncSendMessage(request));

    EXPECT_EQ(mWsClientPtr->WaitForEvent().mCode, WSClientEvent::EventEnum::FAILED);

    bool failed = false;

    for (size_t i = 0; i < 100 && !failed; ++i) {
        try {
            mWsClientPtr->AsyncSendMessage(request);
        } catch (const WSException&) {
            failed = true;
        }
    }

    ASSERT_TRUE(failed);

    EXPECT_NO_THROW(mWsClientPtr->Close());
}

} // namespace aos::iam::visidentifier
