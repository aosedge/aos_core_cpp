/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <common/cloudprotocol/blobs.hpp>

using namespace testing;

namespace aos::common::cloudprotocol {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CloudProtocolBlobs : public Test {
public:
    void SetUp() override { tests::utils::InitLog(); }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CloudProtocolBlobs, BlobURLsRequest)
{
    constexpr auto cExpectedMessage = R"({"messageType":"requestBlobUrls","correlationId":"id",)"
                                      R"("digests":[)"
                                      R"("sha256:3c3a4604a545cdc127456d94e421cd355bca5b528f4a9c1905b15da2eb4a4c6b",)"
                                      R"("sha256:1c3a4604a545cdc127456d94e421cd355bca5b528f4a9c1905b15da2eb4a4c6b"]})";

    auto request            = std::make_unique<BlobURLsRequest>();
    request->mCorrelationID = "id";
    request->mDigests.EmplaceBack("sha256:3c3a4604a545cdc127456d94e421cd355bca5b528f4a9c1905b15da2eb4a4c6b");
    request->mDigests.EmplaceBack("sha256:1c3a4604a545cdc127456d94e421cd355bca5b528f4a9c1905b15da2eb4a4c6b");

    auto json = Poco::makeShared<Poco::JSON::Object>(Poco::JSON_PRESERVE_KEY_ORDER);

    auto err = ToJSON(*request, *json);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(common::utils::Stringify(json), cExpectedMessage);
}

TEST_F(CloudProtocolBlobs, BlobURLsInfo)
{
    constexpr auto cJSON = R"({
        "messageType": "blobUrls",
        "correlationId": "id",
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
                    "blockIv": "MTYgYnl0ZXMgaXYgIHN0cg==",
                    "blockKey": "MTYgYnl0ZXMga2V5IHN0cg=="
                },
                "signInfo": {
                    "chainName": "chainName",
                    "alg": "RSA/SHA256",
                    "value": "ZGVyAGNlcnRpZmljYXRlAGV4YW1wbGUA",
                    "trustedTimestamp": "2023-10-01T12:00:00Z",
                    "ocspValues": [
                        "ocspValue1",
                        "ocspValue2"
                    ]
                }
            }
        ]
    })";

    auto info = std::make_unique<BlobURLsInfo>();

    auto [jsonVar, err] = common::utils::ParseJson(cJSON);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    auto wrapper = common::utils::CaseInsensitiveObjectWrapper(jsonVar);

    err = FromJSON(wrapper, *info);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_STREQ(info->mCorrelationID.CStr(), "id");
    ASSERT_EQ(info->mItems.Size(), 1);

    const auto& image = info->mItems[0];

    EXPECT_STREQ(image.mURLs[0].CStr(), "http://example.com/image1.bin");
    EXPECT_STREQ(image.mURLs[1].CStr(), "http://backup.example.com/image1.bin");

    StaticArray<uint8_t, crypto::cSHA256Size> expectedSHA256;

    err = String("36f028580bb02cc8272a9a020f4200e346e276ae664e45ee80745574e2f5ab80").HexToByteArray(expectedSHA256);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(image.mSHA256, expectedSHA256);
    EXPECT_EQ(image.mSize, 1000);

    ASSERT_TRUE(image.mDecryptInfo.HasValue());
    EXPECT_STREQ(image.mDecryptInfo->mBlockAlg.CStr(), "AES256/CBC/pkcs7");
    EXPECT_EQ(image.mDecryptInfo->mBlockIV.Size(), 16);
    EXPECT_EQ(image.mDecryptInfo->mBlockIV, String("16 bytes iv  str").AsByteArray());

    EXPECT_EQ(image.mDecryptInfo->mBlockKey, String("16 bytes key str").AsByteArray());
    EXPECT_EQ(image.mDecryptInfo->mBlockKey.Size(), 16);

    ASSERT_TRUE(image.mSignInfo.HasValue());
    EXPECT_STREQ(image.mSignInfo->mChainName.CStr(), "chainName");
    EXPECT_STREQ(image.mSignInfo->mAlg.CStr(), "RSA/SHA256");
    constexpr const char cExpectedSignValue[] = "der\0certificate\0example";
    static_assert(sizeof(cExpectedSignValue) == 24);
    EXPECT_EQ(image.mSignInfo->mValue, String(cExpectedSignValue, sizeof(cExpectedSignValue)).AsByteArray());
    EXPECT_EQ(image.mSignInfo->mTrustedTimestamp, Time::UTC("2023-10-01T12:00:00Z").mValue);
    ASSERT_EQ(image.mSignInfo->mOCSPValues.Size(), 2);
    EXPECT_STREQ(image.mSignInfo->mOCSPValues[0].CStr(), "ocspValue1");
    EXPECT_STREQ(image.mSignInfo->mOCSPValues[1].CStr(), "ocspValue2");
}

TEST_F(CloudProtocolBlobs, BlobURLsInfoFromJSONErrors)
{
    const std::string cLong(100000, 'x');

    auto parse = [](const std::string& body) {
        auto [jsonVar, parseErr] = common::utils::ParseJson(body);
        EXPECT_TRUE(parseErr.IsNone()) << body;

        auto info = std::make_unique<BlobURLsInfo>();

        return FromJSON(common::utils::CaseInsensitiveObjectWrapper(jsonVar), *info);
    };

    EXPECT_FALSE(parse(R"({"correlationId":")" + cLong + R"(","items":[]})").IsNone());

    // SignInfo without trusted timestamp.
    EXPECT_FALSE(parse(R"({"correlationId":"id","items":[{"digest":"sha256:1","urls":["u"],"sha256":"00","size":1,)"
                       R"("signInfo":{"chainName":"c","alg":"a","value":"AA==","ocspValues":[]}}]})")
                     .IsNone());

    // Too many items.
    std::string items = R"({"correlationId":"id","items":[)";

    for (int i = 0; i < 1000; ++i) {
        items += R"({"digest":"sha256:1","urls":["u"],"sha256":"00","size":1},)";
    }

    items.back() = ']';

    EXPECT_FALSE(parse(items + "}").IsNone());
}

} // namespace aos::common::cloudprotocol
