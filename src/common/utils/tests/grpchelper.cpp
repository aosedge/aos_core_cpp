/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <atomic>
#include <memory>

#include <gmock/gmock.h>

#include <grpcpp/generic/async_generic_service.h>
#include <grpcpp/grpcpp.h>

#include <core/common/tests/mocks/cryptomock.hpp>
#include <core/common/tests/stubs/testallocator.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/iam/tests/mocks/certloadermock.hpp>

#include <common/utils/grpchelper.hpp>

using namespace testing;

namespace aos::common::utils {

namespace {

constexpr auto cCertPEM = "-----BEGIN CERTIFICATE-----\ncert\n-----END CERTIFICATE-----\n";

int GetIntArg(const grpc::ChannelArguments& args, const std::string& key)
{
    const auto* channelArgs = args.c_channel_args().args;

    for (size_t i = 0; i < args.c_channel_args().num_args; ++i) {
        if (key == channelArgs[i].key) {
            return channelArgs[i].value.integer;
        }
    }

    ADD_FAILURE() << "argument not found: " << key;

    return -1;
}

/**
 * Minimal gRPC server with the generic async service, so no real service has to be generated.
 */
class TestServer {
public:
    explicit TestServer(bool applyOptions)
    {
        grpc::ServerBuilder builder;

        if (applyOptions) {
            SetGRPCServerOptions(builder);
        }

        builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &mPort);
        builder.RegisterAsyncGenericService(&mService);

        mQueue  = builder.AddCompletionQueue();
        mServer = builder.BuildAndStart();
    }

    ~TestServer()
    {
        if (mServer) {
            mServer->Shutdown();
        }

        mQueue->Shutdown();

        void* tag = nullptr;
        bool  ok  = false;

        while (mQueue->Next(&tag, &ok)) { }
    }

    bool Started() const { return mServer != nullptr; }
    int  Port() const { return mPort; }

private:
    int                                          mPort {};
    grpc::AsyncGenericService                    mService;
    std::unique_ptr<grpc::ServerCompletionQueue> mQueue;
    std::unique_ptr<grpc::Server>                mServer;
};

} // namespace

class GRPCHelperTest : public Test {
protected:
    void SetUp() override
    {
        tests::utils::InitLog();

        mCertInfo.mCertURL = "file:///cert.pem";
        mCertInfo.mKeyURL  = "pkcs11:token=aos;object=key;id=%01?module-path=/usr/lib/softhsm/libsofthsm2.so";
    }

    void ExpectCertificateLoaded()
    {
        EXPECT_CALL(mCertLoader, LoadCertsChainByURL(_)).WillOnce(Invoke([this](const String&) {
            auto chain = MakeShared<crypto::x509::CertificateChain>(&mAllocator);

            EXPECT_TRUE(chain->PushBack(crypto::x509::Certificate {}).IsNone());

            return RetWithError<SharedPtr<crypto::x509::CertificateChain>> {chain, ErrorEnum::eNone};
        }));
        EXPECT_CALL(mCryptoProvider, X509CertToPEM(_, _)).WillOnce(Invoke([](const auto&, String& dst) {
            return dst.Assign(cCertPEM);
        }));
    }

    void ExpectCertificateLoadFailure()
    {
        EXPECT_CALL(mCertLoader, LoadCertsChainByURL(_))
            .WillOnce(Return(RetWithError<SharedPtr<crypto::x509::CertificateChain>> {{}, ErrorEnum::eNotFound}));
    }

    tests::TestAllocator mAllocator;

    StrictMock<crypto::CertLoaderMock>     mCertLoader;
    StrictMock<crypto::x509::ProviderMock> mCryptoProvider;

    CertInfo mCertInfo;
};

TEST_F(GRPCHelperTest, CredentialsAreCreated)
{
    ExpectCertificateLoaded();
    EXPECT_NE(GetMTLSServerCredentials(mCertInfo, cCertPEM, mCertLoader, mCryptoProvider), nullptr);

    ExpectCertificateLoaded();
    EXPECT_NE(GetTLSServerCredentials(mCertInfo, mCertLoader, mCryptoProvider), nullptr);

    ExpectCertificateLoaded();
    EXPECT_NE(GetMTLSClientCredentials(mCertInfo, cCertPEM, mCertLoader, mCryptoProvider), nullptr);

    EXPECT_NE(GetTLSClientCredentials(cCertPEM), nullptr);
}

TEST_F(GRPCHelperTest, CredentialsFailIfCertificateCannotBeLoaded)
{
    ExpectCertificateLoadFailure();
    EXPECT_ANY_THROW(GetMTLSServerCredentials(mCertInfo, cCertPEM, mCertLoader, mCryptoProvider));

    ExpectCertificateLoadFailure();
    EXPECT_ANY_THROW(GetTLSServerCredentials(mCertInfo, mCertLoader, mCryptoProvider));

    ExpectCertificateLoadFailure();
    EXPECT_ANY_THROW(GetMTLSClientCredentials(mCertInfo, cCertPEM, mCertLoader, mCryptoProvider));
}

TEST_F(GRPCHelperTest, ChannelArgumentsContainKeepAliveAndReconnectSettings)
{
    const auto args = CreateGRPCChannelArguments();

    EXPECT_EQ(GetIntArg(args, GRPC_ARG_KEEPALIVE_TIME_MS), 10000);
    EXPECT_EQ(GetIntArg(args, GRPC_ARG_KEEPALIVE_TIMEOUT_MS), 3000);
    EXPECT_EQ(GetIntArg(args, GRPC_ARG_KEEPALIVE_PERMIT_WITHOUT_CALLS), 1);
    EXPECT_EQ(GetIntArg(args, GRPC_ARG_HTTP2_MAX_PINGS_WITHOUT_DATA), 0);
    EXPECT_EQ(GetIntArg(args, GRPC_ARG_INITIAL_RECONNECT_BACKOFF_MS), 1000);
    EXPECT_EQ(GetIntArg(args, GRPC_ARG_MIN_RECONNECT_BACKOFF_MS), 1000);
    EXPECT_EQ(GetIntArg(args, GRPC_ARG_MAX_RECONNECT_BACKOFF_MS), 3000);
    EXPECT_EQ(GetIntArg(args, GRPC_ARG_DNS_ARES_QUERY_TIMEOUT_MS), 1000);
}

TEST_F(GRPCHelperTest, ServerOptionsAreApplied)
{
    TestServer server(true);

    ASSERT_TRUE(server.Started());
    EXPECT_GT(server.Port(), 0);
}

TEST_F(GRPCHelperTest, WaitForChannelReadyHandlesInvalidArguments)
{
    EXPECT_FALSE(WaitForChannelReady(nullptr, std::chrono::milliseconds(100)));

    auto channel = grpc::CreateChannel("127.0.0.1:1", grpc::InsecureChannelCredentials());

    EXPECT_FALSE(WaitForChannelReady(channel, std::chrono::seconds(5), [] { return true; }));
}

TEST_F(GRPCHelperTest, WaitForChannelReadySucceedsForRunningServer)
{
    TestServer server(false);

    ASSERT_TRUE(server.Started());
    ASSERT_GT(server.Port(), 0);

    auto channel
        = grpc::CreateChannel("127.0.0.1:" + std::to_string(server.Port()), grpc::InsecureChannelCredentials());

    EXPECT_TRUE(WaitForChannelReady(channel, std::chrono::seconds(10)));
}

TEST_F(GRPCHelperTest, WaitForChannelReadyTimesOutIfServerUnavailable)
{
    // Port 1 is not listened by anyone: the connection is refused and the timeout expires.
    auto channel = grpc::CreateChannel("127.0.0.1:1", grpc::InsecureChannelCredentials());

    std::atomic<int> stopChecks {0};

    EXPECT_FALSE(WaitForChannelReady(channel, std::chrono::milliseconds(300), [&stopChecks] {
        ++stopChecks;

        return false;
    }));

    EXPECT_GT(stopChecks, 0);
}

} // namespace aos::common::utils
