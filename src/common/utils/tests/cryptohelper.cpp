/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fstream>
#include <sstream>

#include <gmock/gmock.h>

#include <openssl/err.h>
#include <openssl/sha.h>
#include <openssl/ssl.h>

#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/mocks/cryptomock.hpp>
#include <core/common/tests/stubs/testallocator.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/iam/tests/mocks/certloadermock.hpp>

#include <common/utils/cryptohelper.hpp>

using namespace testing;

namespace aos::common::utils {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

namespace {

constexpr auto cCertURL   = "file:///cert.pem";
constexpr auto cRootURL1  = "file:///root1.pem";
constexpr auto cRootURL2  = "file:///root2.pem";
constexpr auto cCertPEM   = "-----BEGIN CERTIFICATE-----\ncert\n-----END CERTIFICATE-----\n";
constexpr auto cStorageID = "storage";
constexpr auto cPKCS11Key = "pkcs11:token=aos;object=key;id=%01?module-path=/usr/lib/softhsm/libsofthsm2.so";

Matcher<const String&> StringIs(const std::string& expected)
{
    return Truly([expected](const String& value) { return expected == value.CStr(); });
}

std::string ReadFile(const std::string& path)
{
    std::ifstream     stream(path);
    std::stringstream buffer;

    buffer << stream.rdbuf();

    return buffer.str();
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CryptoHelperTest : public Test {
protected:
    void SetUp() override { tests::utils::InitLog(); }

    // Expects loading of the certificate chain with the given raw certificate data.
    void ExpectChainLoad(const std::string& url, const std::vector<std::vector<uint8_t>>& raws)
    {
        EXPECT_CALL(mCertLoader, LoadCertsChainByURL(StringIs(url))).WillOnce(Invoke([this, raws](const String&) {
            auto chain = MakeShared<crypto::x509::CertificateChain>(&mAllocator);

            for (const auto& raw : raws) {
                crypto::x509::Certificate cert;

                EXPECT_TRUE(cert.mRaw.Assign(Array<uint8_t>(raw.data(), raw.size())).IsNone());
                EXPECT_TRUE(chain->PushBack(cert).IsNone());
            }

            return RetWithError<SharedPtr<crypto::x509::CertificateChain>> {chain, ErrorEnum::eNone};
        }));
    }

    void ExpectRootCerts(const std::vector<std::string>& urls)
    {
        EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(Invoke([urls](Array<CertInfo>& certs) {
            for (const auto& url : urls) {
                CertInfo info;

                info.mCertURL = url.c_str();

                if (auto err = certs.PushBack(info); !err.IsNone()) {
                    return err;
                }
            }

            return Error(ErrorEnum::eNone);
        }));
    }

    void ExpectPEMConversion(const char* pem, int times = 1)
    {
        EXPECT_CALL(mCryptoProvider, X509CertToPEM(_, _))
            .Times(times)
            .WillRepeatedly(Invoke([pem](const auto&, String& dst) { return dst.Assign(pem); }));
    }

    tests::TestAllocator mAllocator;

    StrictMock<iamclient::CertProviderMock> mCertProvider;
    StrictMock<crypto::CertLoaderMock>      mCertLoader;
    StrictMock<crypto::x509::ProviderMock>  mCryptoProvider;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CryptoHelperTest, LoadPEMCertificatesSucceeds)
{
    ExpectChainLoad(cCertURL, {{1}, {2}});
    ExpectPEMConversion(cCertPEM, 2);

    auto [pem, err] = LoadPEMCertificates(cCertURL, mCertLoader, mCryptoProvider);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_EQ(pem, std::string(cCertPEM) + cCertPEM);
}

TEST_F(CryptoHelperTest, LoadPEMCertificatesFailsOnLoadError)
{
    EXPECT_CALL(mCertLoader, LoadCertsChainByURL(_))
        .WillOnce(Return(RetWithError<SharedPtr<crypto::x509::CertificateChain>> {{}, ErrorEnum::eNotFound}));

    auto [pem, err] = LoadPEMCertificates(cCertURL, mCertLoader, mCryptoProvider);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
    EXPECT_TRUE(pem.empty());
}

TEST_F(CryptoHelperTest, LoadPEMCertificatesFailsOnConversionError)
{
    ExpectChainLoad(cCertURL, {{1}});

    EXPECT_CALL(mCryptoProvider, X509CertToPEM(_, _)).WillOnce(Return(ErrorEnum::eFailed));

    auto [pem, err] = LoadPEMCertificates(cCertURL, mCertLoader, mCryptoProvider);

    EXPECT_FALSE(err.IsNone());
    EXPECT_TRUE(pem.empty());
}

TEST_F(CryptoHelperTest, LoadRootCertificatesSucceeds)
{
    ExpectRootCerts({cRootURL1, cRootURL2});
    ExpectChainLoad(cRootURL1, {{1}});
    ExpectChainLoad(cRootURL2, {{2}});
    ExpectPEMConversion(cCertPEM, 2);

    auto [pem, err] = LoadRootCertificates(mCertProvider, mCertLoader, mCryptoProvider);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_EQ(pem, std::string(cCertPEM) + cCertPEM);
}

TEST_F(CryptoHelperTest, LoadRootCertificatesFailsIfProviderFails)
{
    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(Return(ErrorEnum::eFailed));

    auto [pem, err] = LoadRootCertificates(mCertProvider, mCertLoader, mCryptoProvider);

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(pem.empty());
}

TEST_F(CryptoHelperTest, LoadRootCertificatesFailsIfNoRootCerts)
{
    ExpectRootCerts({});

    auto [pem, err] = LoadRootCertificates(mCertProvider, mCertLoader, mCryptoProvider);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
    EXPECT_TRUE(pem.empty());
}

TEST_F(CryptoHelperTest, LoadRootCertificatesFailsIfCertificateLoadFails)
{
    ExpectRootCerts({cRootURL1});

    EXPECT_CALL(mCertLoader, LoadCertsChainByURL(_))
        .WillOnce(Return(RetWithError<SharedPtr<crypto::x509::CertificateChain>> {{}, ErrorEnum::eFailed}));

    auto [pem, err] = LoadRootCertificates(mCertProvider, mCertLoader, mCryptoProvider);

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(pem.empty());
}

TEST_F(CryptoHelperTest, GetRootCertsFingerprintsSucceeds)
{
    const std::vector<uint8_t> raw1 = {1, 2, 3};
    const std::vector<uint8_t> raw2 = {4, 5, 6, 7};

    ExpectRootCerts({cRootURL1, cRootURL2});
    ExpectChainLoad(cRootURL1, {raw1});
    ExpectChainLoad(cRootURL2, {raw2});

    StaticArray<SHA256Fingerprint, 4> fingerprints;

    // Existing content must be replaced.
    ASSERT_TRUE(fingerprints.PushBack("stale").IsNone());

    auto err = GetRootCertsFingerprints(mCertProvider, mCertLoader, fingerprints);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    auto expected = [](const std::vector<uint8_t>& raw) {
        uint8_t hash[SHA256_DIGEST_LENGTH];

        SHA256(raw.data(), raw.size(), hash);

        StaticString<crypto::cSHA256HexLen> result;

        EXPECT_TRUE(result.ByteArrayToHex(Array<uint8_t>(hash, sizeof(hash))).IsNone());

        return result;
    };

    ASSERT_EQ(fingerprints.Size(), 2);
    EXPECT_EQ(fingerprints[0], expected(raw1));
    EXPECT_EQ(fingerprints[1], expected(raw2));
}

TEST_F(CryptoHelperTest, GetRootCertsFingerprintsFailures)
{
    StaticArray<SHA256Fingerprint, 1> fingerprints;

    // Provider error.
    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_TRUE(GetRootCertsFingerprints(mCertProvider, mCertLoader, fingerprints).Is(ErrorEnum::eFailed));

    // Loader error.
    ExpectRootCerts({cRootURL1});
    EXPECT_CALL(mCertLoader, LoadCertsChainByURL(_))
        .WillOnce(Return(RetWithError<SharedPtr<crypto::x509::CertificateChain>> {{}, ErrorEnum::eNotFound}));
    EXPECT_TRUE(GetRootCertsFingerprints(mCertProvider, mCertLoader, fingerprints).Is(ErrorEnum::eNotFound));

    // Empty chain.
    ExpectRootCerts({cRootURL1});
    ExpectChainLoad(cRootURL1, {});
    EXPECT_TRUE(GetRootCertsFingerprints(mCertProvider, mCertLoader, fingerprints).Is(ErrorEnum::eNotFound));

    // Not enough room for all fingerprints.
    ExpectRootCerts({cRootURL1, cRootURL2});
    ExpectChainLoad(cRootURL1, {{1}});
    ExpectChainLoad(cRootURL2, {{2}});
    EXPECT_TRUE(GetRootCertsFingerprints(mCertProvider, mCertLoader, fingerprints).Is(ErrorEnum::eNoMemory));
}

TEST_F(CryptoHelperTest, LoadRootCertsToSSLContext)
{
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx(SSL_CTX_new(TLS_method()), &SSL_CTX_free);
    ASSERT_NE(ctx, nullptr);

    const auto caPEM = ReadFile(std::string(CERTIFICATES_DIR) + "/ca.pem");
    ASSERT_FALSE(caPEM.empty());

    auto* store = SSL_CTX_get_cert_store(ctx.get());

    const auto before = sk_X509_OBJECT_num(X509_STORE_get0_objects(store));

    auto err = LoadRootCertsToSSLContext(caPEM + ReadFile(std::string(CERTIFICATES_DIR) + "/ca_old.pem"), ctx.get());
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(sk_X509_OBJECT_num(X509_STORE_get0_objects(store)), before + 2);

    err = LoadRootCertsToSSLContext("not a pem", ctx.get());
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << err.Message();

    err = LoadRootCertsToSSLContext("", ctx.get());
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << err.Message();
}

TEST_F(CryptoHelperTest, GetOpensslErrorStringDrainsErrorQueue)
{
    ERR_clear_error();

    EXPECT_TRUE(GetOpensslErrorString().empty());

    ERR_raise(ERR_LIB_USER, ERR_R_PASSED_NULL_PARAMETER);

    EXPECT_FALSE(GetOpensslErrorString().empty());
    EXPECT_TRUE(GetOpensslErrorString().empty());
}

TEST_F(CryptoHelperTest, ConfigureSSLContextFailsIfCertKeyUnavailable)
{
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx(SSL_CTX_new(TLS_method()), &SSL_CTX_free);

    EXPECT_CALL(mCertProvider, GetCertKey(StringIs(cStorageID), _, _, _)).WillOnce(Return(ErrorEnum::eNotFound));

    auto err = ConfigureSSLContext(cStorageID, mCertProvider, mCertLoader, mCryptoProvider, ctx.get());

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(CryptoHelperTest, ConfigureSSLContextFailsIfCertificateLoadFails)
{
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx(SSL_CTX_new(TLS_method()), &SSL_CTX_free);

    EXPECT_CALL(mCertProvider, GetCertKey(_, _, _, _))
        .WillOnce(Invoke([](const String&, const auto&, const auto&, CertInfo& info) {
            info.mCertURL = cCertURL;
            info.mKeyURL  = cPKCS11Key;

            return Error(ErrorEnum::eNone);
        }));
    EXPECT_CALL(mCertLoader, LoadCertsChainByURL(_))
        .WillOnce(Return(RetWithError<SharedPtr<crypto::x509::CertificateChain>> {{}, ErrorEnum::eFailed}));

    auto err = ConfigureSSLContext(cStorageID, mCertProvider, mCertLoader, mCryptoProvider, ctx.get());

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
}

TEST_F(CryptoHelperTest, ConfigureSSLContextFailsIfRootCertsUnavailable)
{
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx(SSL_CTX_new(TLS_method()), &SSL_CTX_free);

    EXPECT_CALL(mCertProvider, GetCertKey(_, _, _, _))
        .WillOnce(Invoke([](const String&, const auto&, const auto&, CertInfo& info) {
            info.mCertURL = cCertURL;
            info.mKeyURL  = cPKCS11Key;

            return Error(ErrorEnum::eNone);
        }));
    ExpectChainLoad(cCertURL, {{1}});
    ExpectPEMConversion(cCertPEM);
    EXPECT_CALL(mCertProvider, GetRootCerts(_)).WillOnce(Return(ErrorEnum::eFailed));

    auto err = ConfigureSSLContext(cStorageID, mCertProvider, mCertLoader, mCryptoProvider, ctx.get());

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
}

TEST_F(CryptoHelperTest, ConfigureSSLContextFailsIfPrivateKeyCannotBeLoaded)
{
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx(SSL_CTX_new(TLS_method()), &SSL_CTX_free);

    EXPECT_CALL(mCertProvider, GetCertKey(_, _, _, _))
        .WillOnce(Invoke([](const String&, const auto&, const auto&, CertInfo& info) {
            info.mCertURL = cCertURL;
            info.mKeyURL  = "not-a-pkcs11-url";

            return Error(ErrorEnum::eNone);
        }));
    ExpectChainLoad(cCertURL, {{1}});
    ExpectRootCerts({cRootURL1});
    ExpectChainLoad(cRootURL1, {{2}});
    ExpectPEMConversion(cCertPEM, 2);

    // The PKCS11 provider is not available for the OpenSSL, so the key can't be read.
    auto err = ConfigureSSLContext(cStorageID, mCertProvider, mCertLoader, mCryptoProvider, ctx.get());

    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << err.Message();
}

TEST_F(CryptoHelperTest, SubscribeCertChanges)
{
    iamclient::CertListenerMock listener;

    // Without storage ID only root certs listener is subscribed.
    EXPECT_CALL(mCertProvider, SubscribeRootCertsListener(Ref(static_cast<iamclient::CertKeyListenerItf&>(listener))))
        .WillOnce(Return(ErrorEnum::eNone));

    EXPECT_TRUE(SubscribeCertChanges(mCertProvider, "", listener).IsNone());

    // Both listeners subscribed.
    EXPECT_CALL(mCertProvider, SubscribeCertKeyListener(StringIs(cStorageID), _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mCertProvider, SubscribeRootCertsListener(_)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_TRUE(SubscribeCertChanges(mCertProvider, cStorageID, listener).IsNone());

    // Root certs subscription failure is propagated.
    EXPECT_CALL(mCertProvider, SubscribeRootCertsListener(_)).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_TRUE(SubscribeCertChanges(mCertProvider, "", listener).Is(ErrorEnum::eFailed));

    // Cert subscription failure stops the sequence.
    EXPECT_CALL(mCertProvider, SubscribeCertKeyListener(_, _)).WillOnce(Return(ErrorEnum::eNotFound));

    EXPECT_TRUE(SubscribeCertChanges(mCertProvider, cStorageID, listener).Is(ErrorEnum::eNotFound));
}

} // namespace aos::common::utils
