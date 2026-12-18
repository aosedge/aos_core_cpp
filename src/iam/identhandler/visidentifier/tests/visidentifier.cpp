/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024s EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <future>

#include <gmock/gmock.h>

#include <core/common/crypto/cryptoprovider.hpp>
#include <core/common/tests/mocks/identprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/common/tools/heapallocator.hpp>

#include <iam/identhandler/visidentifier/pocowsclient.hpp>
#include <iam/identhandler/visidentifier/visidentifier.hpp>
#include <iam/identhandler/visidentifier/vismessage.hpp>
#include <iam/identhandler/visidentifier/wsexception.hpp>

#include "mocks/wsclientmock.hpp"

using namespace testing;

namespace aos::iam::visidentifier {

namespace {

constexpr auto cUnitModel = "unitModel";
constexpr auto cVersion   = "1.0.0";

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

class TestVISIdentifier : public VISIdentifier {

public:
    void           SetWSClient(WSClientItfPtr wsClient) { VISIdentifier::SetWSClient(wsClient); }
    WSClientItfPtr GetWSClient() { return VISIdentifier::GetWSClient(); }
    void           HandleSubscription(const std::string& message) { return VISIdentifier::HandleSubscription(message); }
    void           WaitUntilConnected() { VISIdentifier::WaitUntilConnected(); }

    MOCK_METHOD(Error, InitWSClient, (const config::IdentifierConfig&), (override));
};

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class VisidentifierTest : public testing::Test {
protected:
    const std::string                       cTestSubscriptionId {"1234-4321"};
    const config::VISIdentifierModuleParams cVISConfig {"vis-service", "ca-path", 1};

    HeapAllocator mAllocator;

    WSClientEvent                                  mWSClientEvent;
    iamclient::SubjectsListenerMock                mVISSubjectsListenerMock;
    std::unique_ptr<crypto::DefaultCryptoProvider> mCryptoProvider;
    WSClientMockPtr                                mWSClientItfMockPtr {std::make_shared<StrictMock<WSClientMock>>()};
    TestVISIdentifier                              mVisIdentifier;
    config::IdentifierConfig                       mConfig;

    // This method is called before any test cases in the test suite
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        Poco::JSON::Object::Ptr object = new Poco::JSON::Object();

        object->set("VISServer", cVISConfig.mVISServer);
        object->set("caCertFile", cVISConfig.mCaCertFile);
        object->set("webSocketTimeout", std::to_string(cVISConfig.mWebSocketTimeout.Seconds()));

        mConfig.mParams = object;

        mVisIdentifier.SetWSClient(mWSClientItfMockPtr);
        mVisIdentifier.SubscribeListener(mVISSubjectsListenerMock);

        mCryptoProvider = std::make_unique<crypto::DefaultCryptoProvider>();
        ASSERT_TRUE(mCryptoProvider->Init(mAllocator).IsNone()) << "Failed to initialize crypto provider";
    }

    void ExpectStopSucceeded()
    {
        if (mVisIdentifier.GetWSClient() != nullptr) {
            ExpectUnsubscribeAllIsSent();

            // ws closed
            EXPECT_CALL(*mWSClientItfMockPtr, Close).WillOnce(Invoke([this] {
                mWSClientEvent.Set(WSClientEvent::EventEnum::CLOSED, "mock closed");
            }));
        }

        mVisIdentifier.Stop();
    }

    void ExpectSubscribeSucceeded()
    {
        EXPECT_CALL(*mWSClientItfMockPtr, GenerateRequestID).Times(1);
        EXPECT_CALL(*mWSClientItfMockPtr, SendRequest)
            .Times(1)
            .WillOnce(
                Invoke([this](const std::string&, const WSClientItf::ByteArray& message) -> WSClientItf::ByteArray {
                    try {
                        const VISMessage request(std::string {message.cbegin(), message.cend()});

                        EXPECT_TRUE(request.Is(VISAction::EnumType::eSubscribe)) << request.ToString();

                        VISMessage subscribeResponse(VISActionEnum::eSubscribe);

                        subscribeResponse.SetKeyValue("requestId", "request-id");
                        subscribeResponse.SetKeyValue("subscriptionId", cTestSubscriptionId);

                        const auto str = subscribeResponse.ToString();

                        return {str.cbegin(), str.cend()};
                    } catch (...) {
                        return {};
                    }
                }));
    }

    void ExpectStartSucceeded()
    {
        mVisIdentifier.SetWSClient(mWSClientItfMockPtr);

        ExpectSubscribeSucceeded();
        EXPECT_CALL(*mWSClientItfMockPtr, Connect).Times(1);
        EXPECT_CALL(mVisIdentifier, InitWSClient).WillOnce(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mWSClientItfMockPtr, WaitForEvent).WillOnce(Invoke([this]() { return mWSClientEvent.Wait(); }));

        ASSERT_TRUE(mVisIdentifier.Init(mConfig, *mCryptoProvider).IsNone());

        ASSERT_TRUE(mVisIdentifier.Start().IsNone());

        mVisIdentifier.WaitUntilConnected();
    }

    static std::string CreateResponse(const Poco::Dynamic::Var& value, const std::string& action = "get")
    {
        Poco::JSON::Object response;

        response.set("action", action);
        response.set("requestId", "test-request-id");
        response.set("timestamp", 0);
        response.set("value", value);

        std::ostringstream jsonStream;
        Poco::JSON::Stringifier::stringify(response, jsonStream);

        return jsonStream.str();
    }

    static Poco::JSON::Array::Ptr CreateArray(size_t size)
    {
        Poco::JSON::Array::Ptr array = new Poco::JSON::Array();

        for (size_t i = 0; i < size; ++i) {
            array->add(std::to_string(i));
        }

        return array;
    }

    void ExpectGetRequest(const std::string& response)
    {
        EXPECT_CALL(*mWSClientItfMockPtr, GenerateRequestID).Times(1);
        EXPECT_CALL(*mWSClientItfMockPtr, SendRequest)
            .WillOnce(Invoke([response](const std::string&, const WSClientItf::ByteArray&) -> WSClientItf::ByteArray {
                return {response.cbegin(), response.cend()};
            }));
    }

    void ExpectConnectWithoutWaitingForEvent(std::promise<void>& promise)
    {
        EXPECT_CALL(mVisIdentifier, InitWSClient).WillOnce(Return(ErrorEnum::eNone));

        EXPECT_CALL(*mWSClientItfMockPtr, Connect).WillOnce(Invoke([&promise] {
            promise.set_value();

            throw std::runtime_error("mock");
        }));
    }

    void ExpectUnsubscribeAllIsSent()
    {
        EXPECT_CALL(*mWSClientItfMockPtr, GenerateRequestID).Times(1);
        EXPECT_CALL(*mWSClientItfMockPtr, AsyncSendMessage)
            .Times(1)
            .WillOnce(Invoke([&](const WSClientItf::ByteArray& message) {
                try {
                    VISMessage visMessage(std::string {message.cbegin(), message.cend()});

                    ASSERT_TRUE(visMessage.Is(VISAction::EnumType::eUnsubscribeAll));
                } catch (...) {
                    FAIL() << "exception was not expected";
                }
            }));
    }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(VisidentifierTest, InitFailsOnEmptyConfig)
{
    VISIdentifier identifier;

    ASSERT_TRUE(identifier.Init(config::IdentifierConfig {}, *mCryptoProvider).IsNone());

    EXPECT_FALSE(identifier.Start().IsNone());
}

TEST_F(VisidentifierTest, SubscriptionNotificationReceivedAndObserverIsNotified)
{
    ExpectStartSucceeded();

    StaticArray<StaticString<cIDLen>, 3> subjects;

    EXPECT_CALL(mVISSubjectsListenerMock, SubjectsChanged)
        .Times(1)
        .WillOnce(Invoke([&subjects](const auto& newSubjects) {
            subjects = newSubjects;

            return ErrorEnum::eNone;
        }));

    const std::string cSubscriptionNotificationJson
        = R"({"action":"subscription","subscriptionId":"1234-4321","value":[11,12,13], "timestamp": 0})";

    mVisIdentifier.HandleSubscription(cSubscriptionNotificationJson);

    EXPECT_EQ(subjects.Size(), 3);

    // Observer is notified only if subscription json contains new value
    for (size_t i {0}; i < 3; ++i) {
        EXPECT_CALL(mVISSubjectsListenerMock, SubjectsChanged).Times(0);
        mVisIdentifier.HandleSubscription(cSubscriptionNotificationJson);
    }

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, SubscriptionNotificationNestedJsonReceivedAndObserverIsNotified)
{
    ExpectStartSucceeded();

    StaticArray<StaticString<cIDLen>, 3> subjects;

    EXPECT_CALL(mVISSubjectsListenerMock, SubjectsChanged)
        .Times(1)
        .WillOnce(Invoke([&subjects](const auto& newSubjects) {
            subjects = newSubjects;

            return ErrorEnum::eNone;
        }));

    const std::string cSubscriptionNotificationJson
        = R"({"action":"subscription","subscriptionId":"1234-4321","value":{"Attribute.Aos.Subjects": [11,12,13]},
        "timestamp": 0})";

    mVisIdentifier.HandleSubscription(cSubscriptionNotificationJson);

    EXPECT_EQ(subjects.Size(), 3);

    // Observer is notified only if subscription json contains new value
    for (size_t i {0}; i < 3; ++i) {
        EXPECT_CALL(mVISSubjectsListenerMock, SubjectsChanged).Times(0);
        mVisIdentifier.HandleSubscription(cSubscriptionNotificationJson);
    }

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, SubscriptionNotificationReceivedUnknownSubscriptionId)
{
    ExpectStartSucceeded();

    EXPECT_CALL(mVISSubjectsListenerMock, SubjectsChanged).Times(0);

    mVisIdentifier.HandleSubscription(
        R"({"action":"subscription","subscriptionId":"unknown-subscriptionId","value":[11,12,13], "timestamp": 0})");

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, SubscriptionNotificationReceivedInvalidPayload)
{
    ExpectStartSucceeded();

    EXPECT_CALL(mVISSubjectsListenerMock, SubjectsChanged).Times(0);

    ASSERT_NO_THROW(mVisIdentifier.HandleSubscription(R"({cActionTagName})"));

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, SubscriptionNotificationValueExceedsMaxLimit)
{
    ExpectStartSucceeded();

    EXPECT_CALL(mVISSubjectsListenerMock, SubjectsChanged).Times(0);

    Poco::JSON::Object notification;

    notification.set("action", "subscription");
    notification.set("timestamp", 0);
    notification.set("subscriptionId", cTestSubscriptionId);
    notification.set("value", std::vector<std::string>(cMaxNumSubjects + 1, "test"));

    std::ostringstream jsonStream;
    Poco::JSON::Stringifier::stringify(notification, jsonStream);

    ASSERT_NO_THROW(mVisIdentifier.HandleSubscription(jsonStream.str()));

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, ReconnectOnFailSendFrame)
{
    EXPECT_CALL(mVisIdentifier, InitWSClient).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mWSClientItfMockPtr, Disconnect).Times(1);
    EXPECT_CALL(*mWSClientItfMockPtr, Connect).Times(2);

    EXPECT_CALL(*mWSClientItfMockPtr, WaitForEvent).WillOnce(Invoke([this]() { return mWSClientEvent.Wait(); }));

    EXPECT_CALL(*mWSClientItfMockPtr, GenerateRequestID).Times(2);
    EXPECT_CALL(*mWSClientItfMockPtr, SendRequest)
        .Times(2)
        .WillOnce(Invoke([](const std::string&, const WSClientItf::ByteArray&) -> WSClientItf::ByteArray {
            throw WSException("mock");
        }))
        .WillOnce(Invoke([this](const std::string&, const WSClientItf::ByteArray&) -> WSClientItf::ByteArray {
            VISMessage message(VISActionEnum::eSubscribe);

            message.SetKeyValue("requestId", "id");
            message.SetKeyValue("subscriptionId", cTestSubscriptionId);
            message.SetKeyValue("path", "p");

            const auto str = message.ToString();

            return {str.cbegin(), str.cend()};
        }));

    EXPECT_TRUE(mVisIdentifier.Init(mConfig, *mCryptoProvider).IsNone());
    EXPECT_TRUE(mVisIdentifier.Start().IsNone());

    mVisIdentifier.WaitUntilConnected();

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetUnitModelInfoSucceeds)
{
    ExpectStartSucceeded();

    EXPECT_CALL(*mWSClientItfMockPtr, GenerateRequestID).Times(1);
    EXPECT_CALL(*mWSClientItfMockPtr, SendRequest)
        .WillOnce(Invoke([&](const std::string&, const WSClientItf::ByteArray&) -> WSClientItf::ByteArray {
            Poco::JSON::Object response;

            response.set("action", "get");
            response.set("requestId", "requestId");
            response.set("timestamp", 0);
            response.set("value", std::string(cUnitModel).append(";").append(cVersion));

            std::ostringstream jsonStream;
            Poco::JSON::Stringifier::stringify(response, jsonStream);

            const auto str = jsonStream.str();

            return {str.cbegin(), str.cend()};
        }));

    UnitModelInfo unitModelInfo;

    auto err = mVisIdentifier.GetUnitModelInfo(unitModelInfo);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    EXPECT_STREQ(unitModelInfo.mUnitModel.CStr(), cUnitModel);
    EXPECT_STREQ(unitModelInfo.mVersion.CStr(), cVersion);

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetUnitModelInfoRequestFailed)
{
    ExpectStartSucceeded();

    EXPECT_CALL(*mWSClientItfMockPtr, GenerateRequestID).Times(1);
    EXPECT_CALL(*mWSClientItfMockPtr, SendRequest)
        .WillOnce(Invoke([](const std::string&, const WSClientItf::ByteArray&) -> WSClientItf::ByteArray {
            throw WSException("mock");
        }));

    UnitModelInfo unitModelInfo;

    const auto err = mVisIdentifier.GetUnitModelInfo(unitModelInfo);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetUnitModelInfoUnitModelExceedsMaxSize)
{
    ExpectStartSucceeded();

    EXPECT_CALL(*mWSClientItfMockPtr, GenerateRequestID).Times(1);
    EXPECT_CALL(*mWSClientItfMockPtr, SendRequest)
        .WillOnce(Invoke([](const std::string&, const WSClientItf::ByteArray&) -> WSClientItf::ByteArray {
            Poco::JSON::Object response;

            response.set("action", "get");
            response.set("requestId", "test-requestId");
            response.set("timestamp", 0);
            response.set("value", std::string(cIDLen + 1, '1'));

            std::ostringstream jsonStream;
            Poco::JSON::Stringifier::stringify(response, jsonStream);

            const auto str = jsonStream.str();

            return {str.cbegin(), str.cend()};
        }));

    UnitModelInfo unitModelInfo;

    const auto err = mVisIdentifier.GetUnitModelInfo(unitModelInfo);

    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << err.Message();
    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetSubjectsRequestFailed)
{
    ExpectStartSucceeded();

    EXPECT_CALL(*mWSClientItfMockPtr, GenerateRequestID).Times(1);
    EXPECT_CALL(*mWSClientItfMockPtr, SendRequest)
        .WillOnce(Invoke([](const std::string&, const WSClientItf::ByteArray&) -> WSClientItf::ByteArray {
            throw WSException("mock");
        }));

    StaticArray<StaticString<cIDLen>, cMaxNumSubjects> subjects;

    const auto err = mVisIdentifier.GetSubjects(subjects);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_TRUE(subjects.IsEmpty());

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetUnitModelInfoIsCached)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse(std::string(cUnitModel).append(";").append(cVersion)));

    UnitModelInfo unitModelInfo;

    ASSERT_TRUE(mVisIdentifier.GetUnitModelInfo(unitModelInfo).IsNone());

    // The second call must not send any request: the mock is strict and expects exactly one.
    UnitModelInfo cachedInfo;

    auto err = mVisIdentifier.GetUnitModelInfo(cachedInfo);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_STREQ(cachedInfo.mUnitModel.CStr(), cUnitModel);
    EXPECT_STREQ(cachedInfo.mVersion.CStr(), cVersion);

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetUnitModelInfoFromNestedValue)
{
    ExpectStartSucceeded();

    Poco::JSON::Object::Ptr value = new Poco::JSON::Object();
    value->set("Attribute.Aos.UnitModel", std::string(cUnitModel).append(";").append(cVersion));

    ExpectGetRequest(CreateResponse(value));

    UnitModelInfo unitModelInfo;

    auto err = mVisIdentifier.GetUnitModelInfo(unitModelInfo);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_STREQ(unitModelInfo.mUnitModel.CStr(), cUnitModel);
    EXPECT_STREQ(unitModelInfo.mVersion.CStr(), cVersion);

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetUnitModelInfoFailsOnUnexpectedAction)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse("unitModel;1.0.0", "subscribe"));

    UnitModelInfo unitModelInfo;

    EXPECT_TRUE(mVisIdentifier.GetUnitModelInfo(unitModelInfo).Is(ErrorEnum::eFailed));

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetUnitModelInfoFailsOnEmptyUnitModel)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse(""));

    UnitModelInfo unitModelInfo;

    EXPECT_TRUE(mVisIdentifier.GetUnitModelInfo(unitModelInfo).Is(ErrorEnum::eFailed));

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetUnitModelInfoFailsOnUnitModelWithoutVersion)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse("unitModelWithoutVersion"));

    UnitModelInfo unitModelInfo;

    EXPECT_TRUE(mVisIdentifier.GetUnitModelInfo(unitModelInfo).Is(ErrorEnum::eFailed));

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetUnitModelInfoFailsOnVersionExceedsMaxSize)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse(std::string("unitModel;") + std::string(cIDLen + 1, '1')));

    UnitModelInfo unitModelInfo;

    EXPECT_TRUE(mVisIdentifier.GetUnitModelInfo(unitModelInfo).Is(ErrorEnum::eNoMemory));

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetSubjectsSucceeds)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse(CreateArray(3)));

    StaticArray<StaticString<cIDLen>, cMaxNumSubjects> subjects;

    auto err = mVisIdentifier.GetSubjects(subjects);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_EQ(subjects.Size(), 3);
    EXPECT_STREQ(subjects[0].CStr(), "0");
    EXPECT_STREQ(subjects[1].CStr(), "1");
    EXPECT_STREQ(subjects[2].CStr(), "2");

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetSubjectsFromNestedValue)
{
    ExpectStartSucceeded();

    Poco::JSON::Object::Ptr value = new Poco::JSON::Object();
    value->set("Attribute.Aos.Subjects", CreateArray(2));

    ExpectGetRequest(CreateResponse(value));

    StaticArray<StaticString<cIDLen>, cMaxNumSubjects> subjects;

    auto err = mVisIdentifier.GetSubjects(subjects);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(subjects.Size(), 2);

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetSubjectsDoesNotSendRequestIfCached)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse(CreateArray(3)));

    StaticArray<StaticString<cIDLen>, cMaxNumSubjects> subjects;

    ASSERT_TRUE(mVisIdentifier.GetSubjects(subjects).IsNone());

    // The second call must not send any request: the mock is strict and expects exactly one.
    StaticArray<StaticString<cIDLen>, cMaxNumSubjects> cachedSubjects;

    auto err = mVisIdentifier.GetSubjects(cachedSubjects);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetSubjectsFailsOnUnexpectedAction)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse(CreateArray(1), "subscribe"));

    StaticArray<StaticString<cIDLen>, cMaxNumSubjects> subjects;

    EXPECT_TRUE(mVisIdentifier.GetSubjects(subjects).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(subjects.IsEmpty());

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetSubjectsFailsIfValueIsNotArray)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse("not-an-array"));

    StaticArray<StaticString<cIDLen>, cMaxNumSubjects> subjects;

    EXPECT_FALSE(mVisIdentifier.GetSubjects(subjects).IsNone());
    EXPECT_TRUE(subjects.IsEmpty());

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetSubjectsFailsIfSubjectsExceedMaxLimit)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse(CreateArray(cMaxNumSubjects + 1)));

    StaticArray<StaticString<cIDLen>, cMaxNumSubjects + 1> subjects;

    EXPECT_TRUE(mVisIdentifier.GetSubjects(subjects).Is(ErrorEnum::eNoMemory));
    EXPECT_TRUE(subjects.IsEmpty());

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, GetSubjectsFailsIfResultArrayIsTooSmall)
{
    ExpectStartSucceeded();
    ExpectGetRequest(CreateResponse(CreateArray(3)));

    StaticArray<StaticString<cIDLen>, 1> subjects;

    EXPECT_TRUE(mVisIdentifier.GetSubjects(subjects).Is(ErrorEnum::eNoMemory));

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, SubscriptionNotificationWithoutSubscriptionIdIsIgnored)
{
    ExpectStartSucceeded();

    EXPECT_CALL(mVISSubjectsListenerMock, SubjectsChanged).Times(0);

    mVisIdentifier.HandleSubscription(
        R"({"action":"subscription","subscriptionId":"","value":[11,12,13], "timestamp": 0})");
    mVisIdentifier.HandleSubscription(R"({"action":"subscription","value":[11,12,13], "timestamp": 0})");

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, UnexpectedActionNotificationIsIgnored)
{
    ExpectStartSucceeded();

    EXPECT_CALL(mVISSubjectsListenerMock, SubjectsChanged).Times(0);

    mVisIdentifier.HandleSubscription(
        R"({"action":"get","subscriptionId":"1234-4321","value":[11,12,13], "timestamp": 0})");
    mVisIdentifier.HandleSubscription(R"({"subscriptionId":"1234-4321","value":[11,12,13]})");

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, SubscriptionNotificationWithNonArrayValueIsIgnored)
{
    ExpectStartSucceeded();

    EXPECT_CALL(mVISSubjectsListenerMock, SubjectsChanged).Times(0);

    mVisIdentifier.HandleSubscription(
        R"({"action":"subscription","subscriptionId":"1234-4321","value":5, "timestamp": 0})");

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, StopSucceedsIfUnsubscribeAllRequestFails)
{
    ExpectStartSucceeded();

    EXPECT_CALL(*mWSClientItfMockPtr, GenerateRequestID).Times(1);
    EXPECT_CALL(*mWSClientItfMockPtr, AsyncSendMessage).WillOnce(Invoke([](const WSClientItf::ByteArray&) {
        throw WSException("mock");
    }));
    EXPECT_CALL(*mWSClientItfMockPtr, Close).WillOnce(Invoke([this] {
        mWSClientEvent.Set(WSClientEvent::EventEnum::CLOSED, "mock closed");
    }));

    EXPECT_TRUE(mVisIdentifier.Stop().IsNone());
}

TEST_F(VisidentifierTest, StopSucceedsIfCloseFails)
{
    ExpectUnsubscribeAllIsSent();

    EXPECT_CALL(*mWSClientItfMockPtr, Close).WillOnce(Invoke([] { throw std::runtime_error("mock"); }));

    EXPECT_TRUE(mVisIdentifier.Stop().IsNone());
}

TEST_F(VisidentifierTest, StopWithoutClientSucceeds)
{
    VISIdentifier identifier;

    EXPECT_TRUE(identifier.Stop().IsNone());
}

TEST_F(VisidentifierTest, ReconnectsAfterClientFailedEvent)
{
    std::promise<void> disconnected;

    ExpectSubscribeSucceeded();

    EXPECT_CALL(mVisIdentifier, InitWSClient).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mWSClientItfMockPtr, Connect).Times(1);
    EXPECT_CALL(*mWSClientItfMockPtr, WaitForEvent)
        .WillOnce(Return(WSClientEvent::Details {WSClientEvent::EventEnum::FAILED, "mock failure"}));
    EXPECT_CALL(*mWSClientItfMockPtr, Disconnect).WillOnce(Invoke([&disconnected] { disconnected.set_value(); }));

    ASSERT_TRUE(mVisIdentifier.Init(mConfig, *mCryptoProvider).IsNone());
    ASSERT_TRUE(mVisIdentifier.Start().IsNone());

    ASSERT_EQ(disconnected.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, ReconnectsAfterUnexpectedConnectException)
{
    std::promise<void> connectCalled;

    ExpectConnectWithoutWaitingForEvent(connectCalled);

    ASSERT_TRUE(mVisIdentifier.Init(mConfig, *mCryptoProvider).IsNone());
    ASSERT_TRUE(mVisIdentifier.Start().IsNone());

    ASSERT_EQ(connectCalled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    ExpectStopSucceeded();
}

TEST_F(VisidentifierTest, StartFailsIfWSClientInitFails)
{
    EXPECT_CALL(mVisIdentifier, InitWSClient).WillOnce(Return(ErrorEnum::eFailed));

    ASSERT_TRUE(mVisIdentifier.Init(mConfig, *mCryptoProvider).IsNone());

    EXPECT_TRUE(mVisIdentifier.Start().Is(ErrorEnum::eFailed));
}

} // namespace aos::iam::visidentifier
