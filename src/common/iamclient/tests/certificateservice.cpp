/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <common/iamclient/certificateservice.hpp>
#include <common/utils/exception.hpp>
#include <core/common/tests/utils/log.hpp>

#include "mocks/tlscredentialsmock.hpp"
#include "stubs/iamcertificateservicestub.hpp"

using namespace testing;
using namespace aos::common::iamclient;

/***********************************************************************************************************************
 * Test Suite
 **********************************************************************************************************************/

class CertificateServiceTest : public Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        mStub = std::make_unique<IAMCertificateServiceStub>();

        EXPECT_CALL(mTLSCredentialsMock, GetMTLSClientCredentials(_))
            .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
                grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));

        mService = std::make_unique<CertificateService>();

        auto err = mService->Init("localhost:8009", "testStorage", mTLSCredentialsMock, true);
        ASSERT_EQ(err, aos::ErrorEnum::eNone);
    }

    void TearDown() override
    {
        mService.reset();
        mStub.reset();
    }

    std::unique_ptr<IAMCertificateServiceStub> mStub;
    std::unique_ptr<CertificateService>        mService;
    TLSCredentialsMock                         mTLSCredentialsMock;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CertificateServiceTest, CreateKey)
{
    mStub->SetCSR("-----BEGIN CERTIFICATE REQUEST-----\ntest_csr\n-----END CERTIFICATE REQUEST-----");

    aos::StaticString<1024> csr;

    auto err = mService->CreateKey("node1", "online", "CN=test", "password123", csr);

    EXPECT_EQ(err, aos::ErrorEnum::eNone);
    EXPECT_STREQ(csr.CStr(), "-----BEGIN CERTIFICATE REQUEST-----\ntest_csr\n-----END CERTIFICATE REQUEST-----");
    EXPECT_STREQ(mStub->GetLastNodeID().c_str(), "node1");
    EXPECT_STREQ(mStub->GetLastStorageID().c_str(), "online");
    EXPECT_STREQ(mStub->GetLastSubject().c_str(), "CN=test");
    EXPECT_STREQ(mStub->GetLastPassword().c_str(), "password123");
}

TEST_F(CertificateServiceTest, CreateKeyWithError)
{
    mStub->SetError(1, "Key creation failed");

    aos::StaticString<1024> csr;

    auto err = mService->CreateKey("node1", "online", "CN=test", "password123", csr);

    EXPECT_NE(err, aos::ErrorEnum::eNone);
    EXPECT_EQ(err.Code(), 1);
    EXPECT_STREQ(err.Message(), "Key creation failed");
}

TEST_F(CertificateServiceTest, ApplyCert)
{
    mStub->SetCertInfo("file:///path/to/cert.pem", "file:///path/to/key.pem");

    aos::CertInfo certInfo;

    auto err = mService->ApplyCert(
        "node2", "offline", "-----BEGIN CERTIFICATE-----\ntest_cert\n-----END CERTIFICATE-----", certInfo);

    EXPECT_EQ(err, aos::ErrorEnum::eNone);
    EXPECT_STREQ(certInfo.mCertURL.CStr(), "file:///path/to/cert.pem");
    EXPECT_STREQ(certInfo.mKeyURL.CStr(), "file:///path/to/key.pem");
    EXPECT_STREQ(mStub->GetLastNodeID().c_str(), "node2");
    EXPECT_STREQ(mStub->GetLastStorageID().c_str(), "offline");
    EXPECT_STREQ(mStub->GetLastPemCert().c_str(), "-----BEGIN CERTIFICATE-----\ntest_cert\n-----END CERTIFICATE-----");
}

TEST_F(CertificateServiceTest, ApplyCertWithError)
{
    mStub->SetError(2, "Certificate application failed");

    aos::CertInfo certInfo;

    auto err = mService->ApplyCert(
        "node2", "offline", "-----BEGIN CERTIFICATE-----\ntest_cert\n-----END CERTIFICATE-----", certInfo);

    EXPECT_NE(err, aos::ErrorEnum::eNone);
    EXPECT_EQ(err.Code(), 2);
    EXPECT_STREQ(err.Message(), "Certificate application failed");
}

TEST_F(CertificateServiceTest, UpdateRootCerts)
{
    aos::StaticArray<aos::StaticString<aos::crypto::cCertPEMLen>, 2> pemCerts;

    pemCerts.PushBack("-----BEGIN CERTIFICATE-----\nroot_cert1\n-----END CERTIFICATE-----");
    pemCerts.PushBack("-----BEGIN CERTIFICATE-----\nroot_cert2\n-----END CERTIFICATE-----");

    auto err = mService->UpdateRootCerts("node4", pemCerts);

    EXPECT_EQ(err, aos::ErrorEnum::eNone);
    EXPECT_STREQ(mStub->GetLastNodeID().c_str(), "node4");

    auto rootCerts = mStub->GetLastRootCerts();
    ASSERT_EQ(rootCerts.size(), 2);
    EXPECT_EQ(rootCerts[0], "-----BEGIN CERTIFICATE-----\nroot_cert1\n-----END CERTIFICATE-----");
    EXPECT_EQ(rootCerts[1], "-----BEGIN CERTIFICATE-----\nroot_cert2\n-----END CERTIFICATE-----");
}

TEST_F(CertificateServiceTest, UpdateRootCertsWithError)
{
    mStub->SetError(3, "Update root certs failed");

    aos::StaticArray<aos::StaticString<aos::crypto::cCertPEMLen>, 1> pemCerts;

    pemCerts.PushBack("-----BEGIN CERTIFICATE-----\nroot_cert1\n-----END CERTIFICATE-----");

    auto err = mService->UpdateRootCerts("node4", pemCerts);

    EXPECT_NE(err, aos::ErrorEnum::eNone);
    EXPECT_EQ(err.Code(), 3);
    EXPECT_STREQ(err.Message(), "Update root certs failed");
}

TEST_F(CertificateServiceTest, Reconnect)
{
    auto err = mService->Reconnect();
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    mStub->SetCSR("-----BEGIN CERTIFICATE REQUEST-----\nreconnect_test\n-----END CERTIFICATE REQUEST-----");

    aos::StaticString<1024> csr;
    err = mService->CreateKey("node3", "online", "CN=reconnect", "pass456", csr);

    EXPECT_EQ(err, aos::ErrorEnum::eNone);
    EXPECT_STREQ(csr.CStr(), "-----BEGIN CERTIFICATE REQUEST-----\nreconnect_test\n-----END CERTIFICATE REQUEST-----");
}

TEST_F(CertificateServiceTest, GetRootCerts)
{
    mStub->SetFingerprints({"fingerprint1", "fingerprint2"});

    aos::StaticArray<aos::SHA256Fingerprint, 4> fingerprints;

    auto err = mService->GetRootCerts("node5", fingerprints);

    EXPECT_EQ(err, aos::ErrorEnum::eNone);
    EXPECT_STREQ(mStub->GetLastNodeID().c_str(), "node5");
    ASSERT_EQ(fingerprints.Size(), 2);
    EXPECT_STREQ(fingerprints[0].CStr(), "fingerprint1");
    EXPECT_STREQ(fingerprints[1].CStr(), "fingerprint2");
}

TEST_F(CertificateServiceTest, GetRootCertsWithError)
{
    mStub->SetError(4, "Get root certs failed");

    aos::StaticArray<aos::SHA256Fingerprint, 4> fingerprints;

    auto err = mService->GetRootCerts("node5", fingerprints);

    EXPECT_EQ(err.Code(), 4);
    EXPECT_STREQ(err.Message(), "Get root certs failed");
    EXPECT_TRUE(fingerprints.IsEmpty());
}

TEST_F(CertificateServiceTest, GetRootCertsFailsIfResultArrayIsTooSmall)
{
    mStub->SetFingerprints({"fingerprint1", "fingerprint2"});

    aos::StaticArray<aos::SHA256Fingerprint, 1> fingerprints;

    auto err = mService->GetRootCerts("node5", fingerprints);

    EXPECT_TRUE(err.Is(aos::ErrorEnum::eNoMemory)) << err.Message();
}

TEST_F(CertificateServiceTest, MethodsFailIfServerUnavailable)
{
    mStub.reset();

    aos::StaticString<1024>                                          csr;
    aos::CertInfo                                                    certInfo;
    aos::StaticArray<aos::StaticString<aos::crypto::cCertPEMLen>, 1> pemCerts;
    aos::StaticArray<aos::SHA256Fingerprint, 1>                      fingerprints;

    EXPECT_TRUE(mService->CreateKey("node1", "online", "CN=test", "password", csr).Is(aos::ErrorEnum::eRuntime));
    EXPECT_TRUE(mService->ApplyCert("node1", "online", "pem", certInfo).Is(aos::ErrorEnum::eRuntime));
    EXPECT_TRUE(mService->UpdateRootCerts("node1", pemCerts).Is(aos::ErrorEnum::eRuntime));
    EXPECT_TRUE(mService->GetRootCerts("node1", fingerprints).Is(aos::ErrorEnum::eRuntime));
}

TEST_F(CertificateServiceTest, InitWithMTLSCredentials)
{
    TLSCredentialsMock tlsCredentials;

    EXPECT_CALL(tlsCredentials, GetMTLSClientCredentials(_)).WillOnce(Invoke([](const aos::String& certStorage) {
        EXPECT_STREQ(certStorage.CStr(), "secureStorage");

        return aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone};
    }));

    CertificateService service;

    ASSERT_EQ(service.Init("localhost:8009", "secureStorage", tlsCredentials, false), aos::ErrorEnum::eNone);

    mStub->SetCSR("secure_csr");

    aos::StaticString<1024> csr;

    EXPECT_EQ(service.CreateKey("node1", "online", "CN=test", "password", csr), aos::ErrorEnum::eNone);
    EXPECT_STREQ(csr.CStr(), "secure_csr");
}

TEST_F(CertificateServiceTest, InitFailsOnMTLSCredentialsError)
{
    TLSCredentialsMock tlsCredentials;

    EXPECT_CALL(tlsCredentials, GetMTLSClientCredentials(_))
        .WillOnce(
            Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {nullptr, aos::ErrorEnum::eFailed}));

    CertificateService service;

    EXPECT_TRUE(service.Init("localhost:8009", "secureStorage", tlsCredentials, false).Is(aos::ErrorEnum::eFailed));
}

TEST_F(CertificateServiceTest, ReconnectFailsOnMTLSCredentialsError)
{
    EXPECT_CALL(mTLSCredentialsMock, GetMTLSClientCredentials(_))
        .WillOnce(
            Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {nullptr, aos::ErrorEnum::eFailed}));

    EXPECT_TRUE(mService->Reconnect().Is(aos::ErrorEnum::eFailed));
}
