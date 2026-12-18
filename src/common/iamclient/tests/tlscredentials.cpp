/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <common/iamclient/tlscredentials.hpp>
#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/mocks/cryptomock.hpp>
#include <core/common/tests/stubs/testallocator.hpp>
#include <core/common/tests/utils/log.hpp>

#include "mocks/certloadermock.hpp"

using namespace testing;
using namespace aos::common::iamclient;

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

namespace {

constexpr auto cRootCertURL = "file:///root.pem";
constexpr auto cRootCertPEM = "-----BEGIN CERTIFICATE-----\nroot\n-----END CERTIFICATE-----\n";

// Fills root certificates list with the given number of certificates.
auto GiveRootCerts(size_t count)
{
    return Invoke([count](aos::Array<aos::CertInfo>& certs) {
        for (size_t i = 0; i < count; i++) {
            aos::CertInfo info;

            info.mCertURL = cRootCertURL;

            if (auto err = certs.PushBack(info); !err.IsNone()) {
                return err;
            }
        }

        return aos::Error(aos::ErrorEnum::eNone);
    });
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class TLSCredentialsTest : public Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        ASSERT_EQ(mCredentials.Init(mCertProvider, mCertLoader, mCryptoProvider), aos::ErrorEnum::eNone);
    }

    // Root certificate chain with one certificate converted to PEM by the crypto provider mock.
    void ExpectRootCertLoaded()
    {
        EXPECT_CALL(mCertLoader, LoadCertsChainByURL(_)).WillOnce(Invoke([this](const aos::String& url) {
            EXPECT_STREQ(url.CStr(), cRootCertURL);

            auto chain = aos::MakeShared<aos::crypto::x509::CertificateChain>(&mAllocator);

            EXPECT_TRUE(chain->PushBack(aos::crypto::x509::Certificate {}).IsNone());

            return aos::RetWithError<aos::SharedPtr<aos::crypto::x509::CertificateChain>> {
                chain, aos::ErrorEnum::eNone};
        }));

        EXPECT_CALL(mCryptoProvider, X509CertToPEM(_, _)).WillOnce(Invoke([](const auto&, aos::String& dst) {
            return dst.Assign(cRootCertPEM);
        }));
    }

    aos::tests::TestAllocator mAllocator;

    aos::iamclient::CertProviderMock mCertProvider;
    IAMCertLoaderMock                mCertLoader;
    aos::crypto::x509::ProviderMock  mCryptoProvider;
    TLSCredentials                   mCredentials;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(TLSCredentialsTest, GetTLSClientCredentialsFailsIfRootCertsUnavailable)
{
    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(Return(aos::ErrorEnum::eFailed));

    auto [credentials, err] = mCredentials.GetTLSClientCredentials();

    EXPECT_FALSE(err.IsNone());
    EXPECT_EQ(credentials, nullptr);
}

TEST_F(TLSCredentialsTest, GetTLSClientCredentialsFailsIfNoRootCerts)
{
    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(GiveRootCerts(0));

    auto [credentials, err] = mCredentials.GetTLSClientCredentials();

    EXPECT_TRUE(err.Is(aos::ErrorEnum::eNotFound)) << err.Message();
    EXPECT_EQ(credentials, nullptr);
}

TEST_F(TLSCredentialsTest, GetTLSClientCredentialsFailsIfRootCertLoadFails)
{
    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(GiveRootCerts(1));
    EXPECT_CALL(mCertLoader, LoadCertsChainByURL(_))
        .WillOnce(Return(
            aos::RetWithError<aos::SharedPtr<aos::crypto::x509::CertificateChain>> {{}, aos::ErrorEnum::eNotFound}));

    auto [credentials, err] = mCredentials.GetTLSClientCredentials();

    EXPECT_FALSE(err.IsNone());
    EXPECT_EQ(credentials, nullptr);
}

TEST_F(TLSCredentialsTest, GetTLSClientCredentialsSucceeds)
{
    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(GiveRootCerts(1));
    ExpectRootCertLoaded();

    auto [credentials, err] = mCredentials.GetTLSClientCredentials();

    EXPECT_TRUE(err.IsNone()) << err.Message();
    EXPECT_NE(credentials, nullptr);
}

TEST_F(TLSCredentialsTest, GetMTLSClientCredentialsFailsIfCertKeyUnavailable)
{
    EXPECT_CALL(mCertProvider, GetCertKey(_, _, _, _)).WillOnce(Invoke([](const aos::String& storage, auto&&...) {
        EXPECT_STREQ(storage.CStr(), "online");

        return aos::Error(aos::ErrorEnum::eNotFound);
    }));

    auto [credentials, err] = mCredentials.GetMTLSClientCredentials("online");

    EXPECT_TRUE(err.Is(aos::ErrorEnum::eNotFound));
    EXPECT_EQ(credentials, nullptr);
}

TEST_F(TLSCredentialsTest, GetMTLSClientCredentialsFailsIfRootCertsUnavailable)
{
    EXPECT_CALL(mCertProvider, GetCertKey(_, _, _, _)).WillOnce(Return(aos::ErrorEnum::eNone));
    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(Return(aos::ErrorEnum::eFailed));

    auto [credentials, err] = mCredentials.GetMTLSClientCredentials("online");

    EXPECT_FALSE(err.IsNone());
    EXPECT_EQ(credentials, nullptr);
}

TEST_F(TLSCredentialsTest, GetMTLSClientCredentialsSucceeds)
{
    EXPECT_CALL(mCertProvider, GetCertKey(_, _, _, _))
        .WillOnce(Invoke(
            [](const aos::String&, const aos::Array<uint8_t>&, const aos::Array<uint8_t>&, aos::CertInfo& certInfo) {
                certInfo.mCertURL = cRootCertURL;
                certInfo.mKeyURL = "pkcs11:token=aoscore;object=sm;id=%2C%38%6B%2F%64%1D%6A%5E%92%2E%74%55%51%5D%93%4F";

                return aos::Error(aos::ErrorEnum::eNone);
            }));
    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(GiveRootCerts(1));

    // Root certificates and the client certificate chain are loaded and converted to PEM.
    EXPECT_CALL(mCertLoader, LoadCertsChainByURL(_)).Times(2).WillRepeatedly(Invoke([this](const aos::String&) {
        auto chain = aos::MakeShared<aos::crypto::x509::CertificateChain>(&mAllocator);

        EXPECT_TRUE(chain->PushBack(aos::crypto::x509::Certificate {}).IsNone());

        return aos::RetWithError<aos::SharedPtr<aos::crypto::x509::CertificateChain>> {chain, aos::ErrorEnum::eNone};
    }));
    EXPECT_CALL(mCryptoProvider, X509CertToPEM(_, _)).Times(2).WillRepeatedly(Invoke([](const auto&, aos::String& dst) {
        return dst.Assign(cRootCertPEM);
    }));

    auto [credentials, err] = mCredentials.GetMTLSClientCredentials("online");

    EXPECT_TRUE(err.IsNone()) << err.Message();
    EXPECT_NE(credentials, nullptr);
}
