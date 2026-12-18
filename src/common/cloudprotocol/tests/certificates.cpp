/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <common/cloudprotocol/certificates.hpp>

using namespace testing;

namespace aos::common::cloudprotocol {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CloudProtocolCertificates : public Test {
public:
    void SetUp() override { tests::utils::InitLog(); }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CloudProtocolCertificates, RenewCertsNotification)
{
    constexpr auto cJSON = R"({
        "messageType": "renewCertificatesNotification",
        "correlationId": "id",
        "certificates": [
            {
                "type": "iam",
                "node": {
                    "codename": "node1"
                },
                "serial": "serial_1"
            },
            {
                "type": "offline",
                "node": {
                    "codename": "node2"
                },
                "serial": "serial_2",
                "validTill": "2024-01-31T12:00:00.000000Z"
            },
            {
                "type": "cm",
                "node": {
                    "codename": "node3"
                },
                "serial": ""
            }
        ],
        "unitSecrets": {
            "version": "v1.0.0",
            "nodes": [
                {
                    "node": {
                        "codename": "node1"
                    },
                    "secret": "secret_1"
                },
                {
                    "node": {
                        "codename": "node2"
                    },
                    "secret": "secret_2"
                }
            ]
        }
    })";

    auto parsedNotification = std::make_unique<RenewCertsNotification>();

    auto [jsonVar, err] = common::utils::ParseJson(cJSON);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    auto wrapper = common::utils::CaseInsensitiveObjectWrapper(jsonVar);

    err = FromJSON(wrapper, *parsedNotification);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(parsedNotification->mCorrelationID, "id");

    ASSERT_EQ(parsedNotification->mCertificates.Size(), 3);
    ASSERT_EQ(parsedNotification->mUnitSecrets.mNodes.Size(), 2);
    ASSERT_EQ(parsedNotification->mUnitSecrets.mVersion, "v1.0.0");

    EXPECT_EQ(parsedNotification->mCertificates[0].mType, CertTypeEnum::eIAM);
    EXPECT_EQ(parsedNotification->mCertificates[0].mNodeID, "node1");
    EXPECT_EQ(parsedNotification->mCertificates[0].mSerial, "serial_1");
    EXPECT_FALSE(parsedNotification->mCertificates[0].mValidTill.HasValue());

    EXPECT_EQ(parsedNotification->mCertificates[1].mType, CertTypeEnum::eOffline);
    EXPECT_EQ(parsedNotification->mCertificates[1].mNodeID, "node2");
    EXPECT_EQ(parsedNotification->mCertificates[1].mSerial, "serial_2");
    ASSERT_TRUE(parsedNotification->mCertificates[1].mValidTill.HasValue());
    EXPECT_STREQ(
        parsedNotification->mCertificates[1].mValidTill->ToUTCString().mValue.CStr(), "2024-01-31T12:00:00.000000Z");

    EXPECT_EQ(parsedNotification->mCertificates[2].mType, CertTypeEnum::eCM);
    EXPECT_EQ(parsedNotification->mCertificates[2].mNodeID, "node3");
    EXPECT_EQ(parsedNotification->mCertificates[2].mSerial, "");
    EXPECT_FALSE(parsedNotification->mCertificates[2].mValidTill.HasValue());

    EXPECT_EQ(parsedNotification->mUnitSecrets.mNodes[0].mNodeID, "node1");
    EXPECT_EQ(parsedNotification->mUnitSecrets.mNodes[0].mSecret, "secret_1");
    EXPECT_EQ(parsedNotification->mUnitSecrets.mNodes[1].mNodeID, "node2");
    EXPECT_EQ(parsedNotification->mUnitSecrets.mNodes[1].mSecret, "secret_2");
}

TEST_F(CloudProtocolCertificates, IssuedUnitCerts)
{
    constexpr auto cJSON = R"({
        "messageType": "issuedUnitCertificates",
        "correlationId": "id",
        "certificates": [
            {
                "type": "iam",
                "node": {
                    "codename": "node1"
                },
                "certificateChain": "cert_chain_1"
            },
            {
                "type": "offline",
                "node": {
                    "codename": "node2"
                },
                "certificateChain": "cert_chain_2"
            },
            {
                "type": "cm",
                "node": {
                    "codename": "node3"
                },
                "certificateChain": ""
            }
        ]
    })";

    auto parsedCertificates = std::make_unique<IssuedUnitCerts>();

    auto [jsonVar, err] = common::utils::ParseJson(cJSON);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    auto wrapper = common::utils::CaseInsensitiveObjectWrapper(jsonVar);

    err = FromJSON(wrapper, *parsedCertificates);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(parsedCertificates->mCorrelationID, "id");

    ASSERT_EQ(parsedCertificates->mCertificates.Size(), 3);

    EXPECT_EQ(parsedCertificates->mCertificates[0].mType, CertTypeEnum::eIAM);
    EXPECT_EQ(parsedCertificates->mCertificates[0].mNodeID, "node1");
    EXPECT_EQ(parsedCertificates->mCertificates[0].mCertificateChain, "cert_chain_1");

    EXPECT_EQ(parsedCertificates->mCertificates[1].mType, CertTypeEnum::eOffline);
    EXPECT_EQ(parsedCertificates->mCertificates[1].mNodeID, "node2");
    EXPECT_EQ(parsedCertificates->mCertificates[1].mCertificateChain, "cert_chain_2");

    EXPECT_EQ(parsedCertificates->mCertificates[2].mType, CertTypeEnum::eCM);
    EXPECT_EQ(parsedCertificates->mCertificates[2].mNodeID, "node3");
    EXPECT_EQ(parsedCertificates->mCertificates[2].mCertificateChain, "");
}

TEST_F(CloudProtocolCertificates, IssueUnitCerts)
{
    constexpr auto cJSON = R"({"messageType":"issueUnitCertificates","correlationId":"id","requests":[)"
                           R"({"type":"iam","node":{"codename":"node1"},"csr":"csr_1"},)"
                           R"({"type":"offline","node":{"codename":"node2"},"csr":"csr_2"}]})";

    auto unitCerts = std::make_unique<IssueUnitCerts>();
    unitCerts->mCorrelationID.Assign("id");

    unitCerts->mRequests.EmplaceBack();
    unitCerts->mRequests.Back().mType   = CertTypeEnum::eIAM;
    unitCerts->mRequests.Back().mNodeID = "node1";
    unitCerts->mRequests.Back().mCSR    = "csr_1";

    unitCerts->mRequests.EmplaceBack();
    unitCerts->mRequests.Back().mType   = CertTypeEnum::eOffline;
    unitCerts->mRequests.Back().mNodeID = "node2";
    unitCerts->mRequests.Back().mCSR    = "csr_2";

    auto json = Poco::makeShared<Poco::JSON::Object>(Poco::JSON_PRESERVE_KEY_ORDER);

    auto err = ToJSON(*unitCerts, *json);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(common::utils::Stringify(json), cJSON);
}

TEST_F(CloudProtocolCertificates, InstallUnitCertsConfirmation)
{
    constexpr auto cJSON
        = R"({"messageType":"installUnitCertificatesConfirmation","correlationId":"id","certificates":[)"
          R"({"type":"iam","node":{"codename":"node1"},"serial":"serial_1",)"
          R"("errorInfo":{"aosCode":1,"exitCode":0,"message":"error_msg"}},)"
          R"({"type":"offline","node":{"codename":"node2"},"serial":"serial_2"}]})";

    auto certsConfirmation = std::make_unique<InstallUnitCertsConfirmation>();
    certsConfirmation->mCorrelationID.Assign("id");

    certsConfirmation->mCertificates.EmplaceBack();
    certsConfirmation->mCertificates.Back().mType   = CertTypeEnum::eIAM;
    certsConfirmation->mCertificates.Back().mNodeID = "node1";
    certsConfirmation->mCertificates.Back().mSerial = "serial_1";
    certsConfirmation->mCertificates.Back().mError  = Error(ErrorEnum::eFailed, "error_msg");

    certsConfirmation->mCertificates.EmplaceBack();
    certsConfirmation->mCertificates.Back().mType   = CertTypeEnum::eOffline;
    certsConfirmation->mCertificates.Back().mNodeID = "node2";
    certsConfirmation->mCertificates.Back().mSerial = "serial_2";

    auto json = Poco::makeShared<Poco::JSON::Object>(Poco::JSON_PRESERVE_KEY_ORDER);

    auto err = ToJSON(*certsConfirmation, *json);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(common::utils::Stringify(json), cJSON);
}

TEST_F(CloudProtocolCertificates, DesiredUnitRootCertificates)
{
    constexpr auto cJSON = R"({
        "messageType": "desiredUnitRootCertificates",
        "correlationId": "id",
        "nodeCertificates": [
            {"node": {"codename": "node1"}, "certificates": ["cert1", "cert2"]},
            {"node": {"codename": "node2"}, "certificates": []}
        ]
    })";

    auto parsed = std::make_unique<DesiredUnitRootCertificates>();

    auto [jsonVar, err] = common::utils::ParseJson(cJSON);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = FromJSON(common::utils::CaseInsensitiveObjectWrapper(jsonVar), *parsed);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(parsed->mCorrelationID, "id");
    ASSERT_EQ(parsed->mNodeCertificates.Size(), 2);
    EXPECT_EQ(parsed->mNodeCertificates[0].mNodeID, "node1");
    ASSERT_EQ(parsed->mNodeCertificates[0].mCertificates.Size(), 2);
    EXPECT_EQ(parsed->mNodeCertificates[0].mCertificates[0], "cert1");
    EXPECT_EQ(parsed->mNodeCertificates[0].mCertificates[1], "cert2");
    EXPECT_EQ(parsed->mNodeCertificates[1].mNodeID, "node2");
    EXPECT_EQ(parsed->mNodeCertificates[1].mCertificates.Size(), 0);
}

TEST_F(CloudProtocolCertificates, UnitRootCertificatesToJSON)
{
    constexpr auto cJSON = R"({"messageType":"unitRootCertificates","correlationId":"id","isPartial":true,)"
                           R"("nodeCertificates":[{"node":{"codename":"node1"},"sha256Fingerprints":["fp1","fp2"]},)"
                           R"({"node":{"codename":"node2"},"sha256Fingerprints":[]}]})";

    auto certs = std::make_unique<UnitRootCertificates>();

    certs->mCorrelationID = "id";
    certs->mIsPartial     = true;

    certs->mNodeCertificates.EmplaceBack();
    certs->mNodeCertificates.Back().mNodeID = "node1";
    certs->mNodeCertificates.Back().mSHA256Fingerprints.PushBack("fp1");
    certs->mNodeCertificates.Back().mSHA256Fingerprints.PushBack("fp2");

    certs->mNodeCertificates.EmplaceBack();
    certs->mNodeCertificates.Back().mNodeID = "node2";

    auto json = Poco::makeShared<Poco::JSON::Object>(Poco::JSON_PRESERVE_KEY_ORDER);

    auto err = ToJSON(*certs, *json);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(common::utils::Stringify(json), cJSON);
}

TEST_F(CloudProtocolCertificates, FromJSONErrors)
{
    const std::string cHeader = R"("messageType":"x","correlationId":"id")";
    const std::string cLong(100000, 'x');

    auto parse = [&](const std::string& body, auto& result) {
        auto [jsonVar, err] = common::utils::ParseJson("{" + body + "}");
        EXPECT_TRUE(err.IsNone());

        return FromJSON(common::utils::CaseInsensitiveObjectWrapper(jsonVar), result);
    };

    // RenewCertsNotification
    const std::vector<std::string> renewBodies = {
        // no unitSecrets
        R"("certificates":[])",
        // bad cert type
        R"("unitSecrets":{"version":"v"},"certificates":[{"type":"bad","node":{"codename":"n"},"serial":"s"}])",
        // missing node
        R"("unitSecrets":{"version":"v"},"certificates":[{"type":"iam","serial":"s"}])",
        // node without codename
        R"("unitSecrets":{"version":"v"},"certificates":[{"type":"iam","node":{},"serial":"s"}])",
        // codename too long
        R"("unitSecrets":{"version":"v"},"certificates":[{"type":"iam","node":{"codename":")" + cLong
            + R"("},"serial":"s"}])",
        // serial too long
        R"("unitSecrets":{"version":"v"},"certificates":[{"type":"iam","node":{"codename":"n"},"serial":")" + cLong
            + R"("}])",
        // bad validTill
        R"("unitSecrets":{"version":"v"},"certificates":[{"type":"iam","node":{"codename":"n"},"serial":"s",)"
        R"("validTill":"bad-time"}])",
        // version too long
        R"("unitSecrets":{"version":")" + cLong + R"("})",
        // secret node missing node tag
        R"("unitSecrets":{"version":"v","nodes":[{"secret":"s"}]})",
        // secret node without codename
        R"("unitSecrets":{"version":"v","nodes":[{"node":{},"secret":"s"}]})",
        // secret node codename too long
        R"("unitSecrets":{"version":"v","nodes":[{"node":{"codename":")" + cLong + R"("},"secret":"s"}]})",
        // secret too long
        R"("unitSecrets":{"version":"v","nodes":[{"node":{"codename":"n"},"secret":")" + cLong + R"("}]})",
    };

    for (const auto& body : renewBodies) {
        auto result = std::make_unique<RenewCertsNotification>();

        EXPECT_FALSE(parse(cHeader + "," + body, *result).IsNone()) << body.substr(0, 200);
    }

    // IssuedUnitCerts
    const std::vector<std::string> issuedBodies = {
        R"("certificates":[{"type":"iam","node":{"codename":"n"},"certificateChain":")" + cLong + R"("}])",
    };

    for (const auto& body : issuedBodies) {
        auto result = std::make_unique<IssuedUnitCerts>();

        EXPECT_FALSE(parse(cHeader + "," + body, *result).IsNone()) << body.substr(0, 200);
    }

    // DesiredUnitRootCertificates
    const std::vector<std::string> desiredBodies = {
        R"("nodeCertificates":[{"certificates":[]}])",
        R"("nodeCertificates":[{"node":{},"certificates":[]}])",
        R"("nodeCertificates":[{"node":{"codename":")" + cLong + R"("},"certificates":[]}])",
        R"("nodeCertificates":[{"node":{"codename":"n"},"certificates":[")" + cLong + R"("]}])",
    };

    for (const auto& body : desiredBodies) {
        auto result = std::make_unique<DesiredUnitRootCertificates>();

        EXPECT_FALSE(parse(cHeader + "," + body, *result).IsNone()) << body.substr(0, 200);
    }

    // Too many array elements.
    std::string manyCerts = R"("nodeCertificates":[)";

    for (int i = 0; i < 1000; ++i) {
        manyCerts += R"({"node":{"codename":"n"},"certificates":[]},)";
    }

    manyCerts.back() = ']';

    auto desired = std::make_unique<DesiredUnitRootCertificates>();

    EXPECT_FALSE(parse(cHeader + "," + manyCerts, *desired).IsNone());

    std::string manyIssued = R"("certificates":[)";

    for (int i = 0; i < 1000; ++i) {
        manyIssued += R"({"type":"iam","node":{"codename":"n"},"certificateChain":"c"},)";
    }

    manyIssued.back() = ']';

    auto issued = std::make_unique<IssuedUnitCerts>();

    EXPECT_FALSE(parse(cHeader + "," + manyIssued, *issued).IsNone());
}

} // namespace aos::common::cloudprotocol
