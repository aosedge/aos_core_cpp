/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <array>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <common/cloudprotocol/state.hpp>

using namespace testing;

namespace aos::common::cloudprotocol {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

StaticArray<uint8_t, crypto::cSHA256Size> ToByteArray(const String& str)
{
    StaticArray<uint8_t, crypto::cSHA256Size> result;

    auto err = str.HexToByteArray(result);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    return result;
}

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CloudProtocolState : public Test {
public:
    void SetUp() override { tests::utils::InitLog(); }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CloudProtocolState, StateAcceptance)
{
    const auto cJSON = R"({
        "item": {
            "id": "item1"
        },
        "subject": {
            "id": "subject1"
        },
        "correlationId": "correlation1",
        "instance": "10",
        "version": "1.0.0",
        "checksum": "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
        "result": "accepted",
        "reason": "All good"
    })";

    auto [jsonVar, err] = common::utils::ParseJson(cJSON);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    auto wrapper = common::utils::CaseInsensitiveObjectWrapper(jsonVar);

    auto state = std::make_unique<StateAcceptance>();

    err = FromJSON(wrapper, *state);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(state->mCorrelationID, "correlation1");
    EXPECT_EQ(state->mItemID, "item1");
    EXPECT_EQ(state->mSubjectID, "subject1");
    EXPECT_EQ(state->mInstance, 10);
    EXPECT_STREQ(state->mVersion.CStr(), "1.0.0");
    EXPECT_EQ(state->mChecksum, ToByteArray("9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08"));
    EXPECT_EQ(state->mResult.GetValue(), StateResultEnum::eAccepted);
    EXPECT_STREQ(state->mReason.CStr(), "All good");
}

TEST_F(CloudProtocolState, UpdateState)
{
    const auto cJSON = R"({
        "item": {
            "id": "item1"
        },
        "subject": {
            "id": "subject1"
        },
        "correlationId": "correlation1",
        "instance": "10",
        "version": "1.0.0",
        "stateChecksum": "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
        "state": "test"
    })";

    auto [jsonVar, err] = common::utils::ParseJson(cJSON);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    auto wrapper = common::utils::CaseInsensitiveObjectWrapper(jsonVar);

    auto state = std::make_unique<UpdateState>();

    err = FromJSON(wrapper, *state);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(state->mCorrelationID, "correlation1");
    EXPECT_EQ(state->mItemID, "item1");
    EXPECT_EQ(state->mSubjectID, "subject1");
    EXPECT_EQ(state->mInstance, 10);
    EXPECT_STREQ(state->mVersion.CStr(), "1.0.0");
    EXPECT_STREQ(state->mState.CStr(), "test");
    EXPECT_EQ(state->mChecksum, ToByteArray("9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08"));
}

TEST_F(CloudProtocolState, UpdateStateWithoutVersion)
{
    const auto cJSON = R"({
        "item": {
            "id": "item1"
        },
        "subject": {
            "id": "subject1"
        },
        "correlationId": "correlation1",
        "instance": "10",
        "stateChecksum": "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
        "state": "test"
    })";

    auto [jsonVar, err] = common::utils::ParseJson(cJSON);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    auto wrapper = common::utils::CaseInsensitiveObjectWrapper(jsonVar);

    auto state = std::make_unique<UpdateState>();

    err = FromJSON(wrapper, *state);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(state->mItemID, "item1");
    EXPECT_TRUE(state->mVersion.IsEmpty());
}

TEST_F(CloudProtocolState, NewState)
{
    const auto cExpectedJSON
        = R"({"messageType":"newState","correlationId":"correlation1","item":{"id":"item1"},"subject":{"id":"subject1"},)"
          R"("instance":10,"version":"1.0.0","stateChecksum":"9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",)"
          R"("state":"test"})";

    auto state            = std::make_unique<NewState>();
    state->mCorrelationID = "correlation1";
    state->mItemID        = "item1";
    state->mSubjectID     = "subject1";
    state->mInstance      = 10;
    state->mVersion       = "1.0.0";
    state->mChecksum      = ToByteArray("9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08");
    state->mState         = "test";

    auto json = Poco::makeShared<Poco::JSON::Object>(Poco::JSON_PRESERVE_KEY_ORDER);

    auto err = ToJSON(*state, *json);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(common::utils::Stringify(json), cExpectedJSON);
}

TEST_F(CloudProtocolState, StateRequest)
{
    const auto cExpectedJSON
        = R"({"messageType":"stateRequest","correlationId":"correlation1","item":{"id":"item1"},"subject":{"id":"subject1"},)"
          R"("instance":10,"version":"1.0.0","default":true})";

    auto state            = std::make_unique<StateRequest>();
    state->mCorrelationID = "correlation1";
    state->mItemID        = "item1";
    state->mSubjectID     = "subject1";
    state->mInstance      = 10;
    state->mVersion       = "1.0.0";
    state->mDefault       = true;

    auto json = Poco::makeShared<Poco::JSON::Object>(Poco::JSON_PRESERVE_KEY_ORDER);

    auto err = ToJSON(*state, *json);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(common::utils::Stringify(json), cExpectedJSON);
}

TEST_F(CloudProtocolState, FromJSONErrors)
{
    const std::string cLong(100000, 'x');

    auto build = [](const std::string& corr, const std::string& version, const std::string& checksumKey,
                     const std::string& checksum, const std::string& extraKey, const std::string& extraValue) {
        return R"({"item":{"id":"item1"},"subject":{"id":"subject1"},"instance":"10","correlationId":")" + corr
            + R"(","version":")" + version + R"(",")" + checksumKey + R"(":")" + checksum + R"(",")" + extraKey
            + R"(":")" + extraValue + R"(","reason":"r"})";
    };

    const std::string cChecksum = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";

    auto parseAcceptance = [](const std::string& body) {
        auto [jsonVar, parseErr] = common::utils::ParseJson(body);
        EXPECT_TRUE(parseErr.IsNone()) << body;

        auto state = std::make_unique<StateAcceptance>();

        return FromJSON(common::utils::CaseInsensitiveObjectWrapper(jsonVar), *state);
    };

    auto parseUpdate = [](const std::string& body) {
        auto [jsonVar, parseErr] = common::utils::ParseJson(body);
        EXPECT_TRUE(parseErr.IsNone()) << body;

        auto state = std::make_unique<UpdateState>();

        return FromJSON(common::utils::CaseInsensitiveObjectWrapper(jsonVar), *state);
    };

    // Valid baselines.
    EXPECT_TRUE(parseAcceptance(build("c", "1.0.0", "checksum", cChecksum, "result", "accepted")).IsNone());
    EXPECT_TRUE(parseUpdate(build("c", "1.0.0", "stateChecksum", cChecksum, "state", "state")).IsNone());

    // StateAcceptance failures.
    EXPECT_FALSE(parseAcceptance("{}").IsNone());
    EXPECT_FALSE(parseAcceptance(build("c", cLong, "checksum", cChecksum, "result", "accepted")).IsNone());
    EXPECT_FALSE(parseAcceptance(build(cLong, "1", "checksum", cChecksum, "result", "accepted")).IsNone());
    EXPECT_FALSE(parseAcceptance(build("c", "1", "checksum", "zz", "result", "accepted")).IsNone());
    EXPECT_FALSE(parseAcceptance(build("c", "1", "checksum", cChecksum, "result", "bad")).IsNone());
    EXPECT_FALSE(
        parseAcceptance(R"({"item":{"id":"i"},"subject":{"id":"s"},"instance":"1","correlationId":"c","checksum":")"
            + cChecksum + R"(","result":"accepted","reason":")" + cLong + R"("})")
            .IsNone());

    // UpdateState failures.
    EXPECT_FALSE(parseUpdate("{}").IsNone());
    EXPECT_FALSE(parseUpdate(build("c", cLong, "stateChecksum", cChecksum, "state", "state")).IsNone());
    EXPECT_FALSE(parseUpdate(build(cLong, "1", "stateChecksum", cChecksum, "state", "state")).IsNone());
    EXPECT_FALSE(parseUpdate(build("c", "1", "stateChecksum", "zz", "state", "state")).IsNone());
    EXPECT_FALSE(parseUpdate(build("c", "1", "stateChecksum", cChecksum, "state", cLong)).IsNone());
}

} // namespace aos::common::cloudprotocol
