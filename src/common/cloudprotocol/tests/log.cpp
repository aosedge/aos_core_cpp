/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <common/cloudprotocol/log.hpp>

using namespace testing;

namespace aos::common::cloudprotocol {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CloudProtocolLog : public Test {
public:
    void SetUp() override { tests::utils::InitLog(); }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CloudProtocolLog, RequestLog)
{
    constexpr auto cJSON = R"({
        "messageType": "requestLog",
        "correlationId": "logID",
        "logType": "systemLog",
        "filter": {
            "from": "2024-01-01T12:00:00.000000Z",
            "till": "2024-01-31T12:00:00.000000Z",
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
            "instance": 1,
            "version": "1.0.0"
        }
    })";

    auto requestLog = std::make_unique<RequestLog>();

    auto [jsonVar, err] = common::utils::ParseJson(cJSON);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    common::utils::CaseInsensitiveObjectWrapper jsonWrapper(jsonVar);

    err = FromJSON(jsonWrapper, *requestLog);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(requestLog->mCorrelationID, "logID");
    EXPECT_EQ(requestLog->mLogType.GetValue(), LogTypeEnum::eSystemLog);
    EXPECT_STREQ(requestLog->mFilter.mFrom->ToUTCString().mValue.CStr(), "2024-01-01T12:00:00.000000Z");
    EXPECT_STREQ(requestLog->mFilter.mTill->ToUTCString().mValue.CStr(), "2024-01-31T12:00:00.000000Z");

    ASSERT_EQ(requestLog->mFilter.mNodes.Size(), 2);
    EXPECT_STREQ(requestLog->mFilter.mNodes[0].CStr(), "node1");
    EXPECT_STREQ(requestLog->mFilter.mNodes[1].CStr(), "node2");

    EXPECT_STREQ(requestLog->mFilter.mItemID->CStr(), "itemID");
    EXPECT_STREQ(requestLog->mFilter.mSubjectID->CStr(), "subjectID");
    EXPECT_EQ(requestLog->mFilter.mInstance.GetValue(), 1);
    EXPECT_STREQ(requestLog->mFilter.mVersion->CStr(), "1.0.0");
}

TEST_F(CloudProtocolLog, PushLog)
{
    constexpr auto cJSON = R"({"messageType":"pushLog","correlationId":"logID","node":{"codename":"nodeID"},)"
                           R"("part":1,"partsCount":10,"content":"bG9nIGNvbnRlbnQ=","status":"error",)"
                           R"("errorInfo":{"aosCode":1,"exitCode":0,"message":""}})";

    auto pushLog = std::make_unique<PushLog>();

    pushLog->mCorrelationID = "logID";
    pushLog->mNodeID        = "nodeID";
    pushLog->mPart          = 1;
    pushLog->mPartsCount    = 10;
    pushLog->mContent       = "log content";
    pushLog->mStatus        = LogStatusEnum::eError;
    pushLog->mError         = ErrorEnum::eFailed;

    auto json = Poco::makeShared<Poco::JSON::Object>(Poco::JSON_PRESERVE_KEY_ORDER);

    auto err = ToJSON(*pushLog, *json);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(common::utils::Stringify(json), cJSON);
}

TEST_F(CloudProtocolLog, RequestLogWithUploadOptions)
{
    constexpr auto cJSON = R"({
        "messageType": "requestLog",
        "correlationId": "logID",
        "logType": "crashLog",
        "filter": {},
        "uploadOptions": {
            "type": "https",
            "url": "https://example.com/upload",
            "bearerToken": "token",
            "bearerTokenTtl": "2024-01-31T12:00:00.000000Z"
        }
    })";

    auto requestLog = std::make_unique<RequestLog>();

    auto [jsonVar, err] = common::utils::ParseJson(cJSON);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = FromJSON(common::utils::CaseInsensitiveObjectWrapper(jsonVar), *requestLog);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(requestLog->mLogType.GetValue(), LogTypeEnum::eCrashLog);
    EXPECT_FALSE(requestLog->mFilter.mFrom.HasValue());
    EXPECT_FALSE(requestLog->mFilter.mTill.HasValue());
    EXPECT_EQ(requestLog->mFilter.mNodes.Size(), 0);

    ASSERT_TRUE(requestLog->mUploadOptions.HasValue());
    EXPECT_EQ(requestLog->mUploadOptions->mType.GetValue(), LogUploadTypeEnum::eHTTPS);
    EXPECT_EQ(requestLog->mUploadOptions->mURL, "https://example.com/upload");
    EXPECT_EQ(requestLog->mUploadOptions->mBearerToken, "token");
    ASSERT_TRUE(requestLog->mUploadOptions->mBearerTokenTTL.HasValue());
    EXPECT_STREQ(
        requestLog->mUploadOptions->mBearerTokenTTL->ToUTCString().mValue.CStr(), "2024-01-31T12:00:00.000000Z");
}

TEST_F(CloudProtocolLog, RequestLogFromJSONErrors)
{

    auto parse = [](const std::string& body, auto& result) {
        auto [jsonVar, parseErr] = common::utils::ParseJson(body);
        EXPECT_TRUE(parseErr.IsNone()) << body;

        return FromJSON(common::utils::CaseInsensitiveObjectWrapper(jsonVar), result);
    };

    const std::string cLong(100000, 'x');
    const std::string cHead = R"({"correlationId":"id","logType":"systemLog",)";

    const std::vector<std::string> cases = {
        R"({})",
        R"({"correlationId":"id","logType":"bad","filter":{}})",
        R"({"correlationId":"id"})",
        cHead + R"("unrelated":{}})",
        cHead + R"("filter":{"from":"bad"}})",
        cHead + R"("filter":{"till":"bad"}})",
        cHead + R"("filter":{"nodeIds":[{}]}})",
        cHead + R"("filter":{"nodeIds":[{"codename":")" + cLong + R"("}]}})",
        cHead + R"("filter":{"instance":"bad"}})",
        cHead + R"("filter":{},"uploadOptions":{"type":"bad","url":"u","bearerToken":"t"}})",
        cHead + R"("filter":{},"uploadOptions":{"type":"https","url":")" + cLong + R"(","bearerToken":"t"}})",
        cHead + R"("filter":{},"uploadOptions":{"type":"https","url":"u","bearerToken":")" + cLong + R"("}})",
        cHead + R"("filter":{},"uploadOptions":{"type":"https","url":"u","bearerToken":"t","bearerTokenTtl":"bad"}})",
        R"({"correlationId":")" + cLong + R"(","logType":"systemLog","filter":{}})",
    };

    for (const auto& body : cases) {
        auto requestLog = std::make_unique<RequestLog>();

        EXPECT_FALSE(parse(body, *requestLog).IsNone()) << body.substr(0, 200);
    }

    // Too many nodes in the filter.
    std::string manyNodes = cHead + R"("filter":{"nodeIds":[)";

    for (int i = 0; i < 1000; ++i) {
        manyNodes += R"({"codename":"n"},)";
    }

    manyNodes.back() = ']';
    manyNodes += "}}";

    auto requestLog = std::make_unique<RequestLog>();

    EXPECT_FALSE(parse(manyNodes, *requestLog).IsNone());
}

TEST_F(CloudProtocolLog, PushLogWithoutError)
{
    auto pushLog = std::make_unique<PushLog>();

    pushLog->mCorrelationID = "logID";
    pushLog->mNodeID        = "nodeID";
    pushLog->mStatus        = LogStatusEnum::eOK;

    auto json = Poco::makeShared<Poco::JSON::Object>(Poco::JSON_PRESERVE_KEY_ORDER);

    auto err = ToJSON(*pushLog, *json);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_FALSE(json->has("errorInfo"));
    EXPECT_EQ(json->getValue<std::string>("status"), "ok");
}

} // namespace aos::common::cloudprotocol
