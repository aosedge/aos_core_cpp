/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <atomic>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <stdexcept>

#include <unistd.h>

#include <gtest/gtest.h>

#include <Poco/Exception.h>
#include <Poco/Net/HTTPClientSession.h>
#include <Poco/Net/HTTPRequest.h>
#include <Poco/Net/HTTPResponse.h>
#include <Poco/Net/HTTPSClientSession.h>
#include <Poco/Net/ServerSocket.h>
#include <Poco/Net/SocketAddress.h>
#include <Poco/Net/StreamSocket.h>
#include <Poco/StreamCopier.h>
#include <openssl/ssl.h>

#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/mocks/cryptomock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/common/tools/string.hpp>
#include <core/iam/tests/mocks/certloadermock.hpp>

#include <common/fileserver/fileserver.hpp>
#include <common/utils/filesystem.hpp>
#include <common/utils/httpstatus.hpp>

using namespace testing;

namespace aos::common::fileserver::test {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CommonFileserverTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();
        EXPECT_CALL(mCertProvider, UnsubscribeListener(Ref(mFileserver)))
            .Times(AnyNumber())
            .WillRepeatedly(Return(ErrorEnum::eNone));
        ASSERT_TRUE(
            mFileserver.Init("localhost:8000", "download", "cm", mCertProvider, mCertLoader, mCryptoProvider).IsNone());
    }

    StrictMock<aos::iamclient::CertProviderMock> mCertProvider;
    StrictMock<crypto::CertLoaderMock>           mCertLoader;
    StrictMock<crypto::x509::ProviderMock>       mCryptoProvider;
    Fileserver                                   mFileserver;
};

// Exercise file response handling independently of the production mTLS listener.
class FileRequestHandlerTest : public ::testing::Test {
protected:
    struct Result {
        int         mStatus {};
        std::string mReason;
        std::string mBody;
    };

    void SetUp() override
    {
        aos::tests::utils::InitLog();
        std::filesystem::create_directory("download");
        Poco::Net::ServerSocket socket(0);
        mPort    = socket.address().port();
        mFactory = new Fileserver::FileRequestHandlerFactory(
            "download", [this](int fd, void* buf, size_t count) { return Read(fd, buf, count); });
        mServer = std::make_unique<Poco::Net::HTTPServer>(mFactory, socket, new Poco::Net::HTTPServerParams);
        mServer->start();
    }

    void TearDown() override
    {
        mServer->stopAll(true);
        mServer.reset();
        std::filesystem::remove_all("download");
    }

    ssize_t Read(int fd, void* buf, size_t count)
    {
        if (++mReadCalls == mFailCall) {
            errno = mFailErrno;

            return -1;
        }

        return ::read(fd, buf, count);
    }

    void FailRead(int call, int err)
    {
        mReadCalls = 0;
        mFailErrno = err;
        mFailCall  = call;
    }

    void ResetRead() { FailRead(0, 0); }

    Result Get(const std::string& uri)
    {
        Poco::Net::HTTPClientSession session("localhost", mPort);
        Poco::Net::HTTPRequest       request(Poco::Net::HTTPRequest::HTTP_GET, uri);
        Poco::Net::HTTPResponse      response;

        session.sendRequest(request);
        auto& rs = session.receiveResponse(response);

        std::stringstream ss;

        try {
            Poco::StreamCopier::copyStream(rs, ss);
        } catch (const Poco::Exception&) {
        }

        return {static_cast<int>(response.getStatus()), response.getReason(), ss.str()};
    }

    std::string RawGet(const std::string& uri)
    {
        Poco::Net::StreamSocket socket(Poco::Net::SocketAddress("localhost", mPort));
        const std::string       request = "GET " + uri + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";

        socket.sendBytes(request.data(), static_cast<int>(request.size()));

        std::string response;
        char        buffer[1024];
        int         size = 0;

        while ((size = socket.receiveBytes(buffer, sizeof(buffer))) > 0) {
            response.append(buffer, size);
        }

        return response;
    }

    Poco::UInt16                           mPort {};
    Fileserver::FileRequestHandlerFactory* mFactory {};
    std::unique_ptr<Poco::Net::HTTPServer> mServer;
    std::atomic_int                        mReadCalls {0};
    std::atomic_int                        mFailCall {0};
    std::atomic_int                        mFailErrno {0};
};

std::string LargeContent()
{
    std::string content(200 * 1024 + 123, '\0');

    for (size_t i = 0; i < content.size(); ++i) {
        content[i] = static_cast<char>(i % 251);
    }

    return content;
}

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CommonFileserverTest, TranslateFilePathURL)
{
    StaticString<256> url;

    auto err = mFileserver.TranslateFilePathURL("download/test_file.dat", url);
    EXPECT_EQ(err, ErrorEnum::eNone);

    EXPECT_EQ(url, "https://localhost:8000/test_file.dat");
}

TEST_F(CommonFileserverTest, RejectHTTP)
{
    EXPECT_FALSE(
        mFileserver.Init("http://localhost:8000", "download", "cm", mCertProvider, mCertLoader, mCryptoProvider)
            .IsNone());
}

TEST_F(CommonFileserverTest, ExplicitHTTPSPreservesHostAndPort)
{
    ASSERT_TRUE(
        mFileserver.Init("https://main:8094", "download", "cm", mCertProvider, mCertLoader, mCryptoProvider).IsNone());
    StaticString<256> url;
    ASSERT_TRUE(mFileserver.TranslateFilePathURL("download/test_file.dat", url).IsNone());
    EXPECT_EQ(url, "https://main:8094/test_file.dat");
}

TEST_F(CommonFileserverTest, EmptyHostDefaultsToLocalhost)
{
    ASSERT_TRUE(
        mFileserver.Init("https://:8094", "download", "cm", mCertProvider, mCertLoader, mCryptoProvider).IsNone());
    StaticString<256> url;
    ASSERT_TRUE(mFileserver.TranslateFilePathURL("download/test_file.dat", url).IsNone());
    EXPECT_EQ(url, "https://localhost:8094/test_file.dat");
}

TEST_F(CommonFileserverTest, InvalidURLReturnsErrorAndInitCanRetry)
{
    EXPECT_FALSE(
        mFileserver.Init("https://[invalid", "download", "cm", mCertProvider, mCertLoader, mCryptoProvider).IsNone());
    ASSERT_TRUE(
        mFileserver.Init("localhost:8094", "download", "cm", mCertProvider, mCertLoader, mCryptoProvider).IsNone());
    StaticString<256> url;
    ASSERT_TRUE(mFileserver.TranslateFilePathURL("download/test_file.dat", url).IsNone());
    EXPECT_EQ(url, "https://localhost:8094/test_file.dat");
}

TEST_F(CommonFileserverTest, TranslateWithoutInitReturnsWrongState)
{
    Fileserver        server;
    StaticString<256> url;
    EXPECT_TRUE(server.TranslateFilePathURL("download/test_file.dat", url).Is(ErrorEnum::eWrongState));
}

TEST_F(CommonFileserverTest, StartWithoutInit)
{
    Fileserver server;
    EXPECT_TRUE(server.Start().Is(ErrorEnum::eWrongState));
    EXPECT_TRUE(server.Stop().IsNone());
}

TEST_F(CommonFileserverTest, StartReturnsCertificateErrorAndCanRetry)
{
    EXPECT_CALL(mCertProvider, GetCertKey(_, _, _, _))
        .Times(2)
        .WillRepeatedly(
            Invoke([](const String& storageID, const Array<uint8_t>&, const Array<uint8_t>&, CertInfo&) -> Error {
                EXPECT_EQ(storageID, "cm");
                return ErrorEnum::eNotFound;
            }));

    EXPECT_TRUE(mFileserver.Start().Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mFileserver.Start().Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mFileserver.Stop().IsNone());
}

TEST_F(CommonFileserverTest, CertificateNotificationAfterStopIsIgnored)
{
    EXPECT_TRUE(mFileserver.Stop().IsNone());

    auto info = std::make_unique<CertInfo>();
    mFileserver.OnCertKeyChanged(*info);

    EXPECT_TRUE(mFileserver.Stop().IsNone());
}

class FileserverRotationTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();
        Poco::Net::ServerSocket socket(0);
        mPort = socket.address().port();
        std::filesystem::create_directory("download");
        std::ofstream("download/test.txt") << "secure content";
    }

    void TearDown() override
    {
        if (mServer) {
            EXPECT_TRUE(mServer->Stop().IsNone());
            mServer.reset();
        }
        std::filesystem::remove_all("download");
    }

    void Init(std::chrono::milliseconds retryInterval = std::chrono::seconds(10))
    {
        ON_CALL(mConfigure, Call(_)).WillByDefault(Invoke(this, &FileserverRotationTest::Configure));
        mServer = std::make_unique<Fileserver>(
            [this](SSL_CTX* context) { return mConfigure.Call(context); }, retryInterval);
        ASSERT_TRUE(mServer
                        ->Init("localhost:" + std::to_string(mPort), "download", "cm", mCertProvider, mCertLoader,
                            mCryptoProvider)
                        .IsNone());
        EXPECT_CALL(mCertProvider, SubscribeCertKeyListener(_, Ref(*mServer))).WillOnce(Return(ErrorEnum::eNone));
        EXPECT_CALL(mCertProvider, SubscribeRootCertsListener(Ref(*mServer))).WillOnce(Return(ErrorEnum::eNone));
        EXPECT_CALL(mCertProvider, UnsubscribeListener(Ref(*mServer)))
            .Times(AtLeast(1))
            .WillRepeatedly(Return(ErrorEnum::eNone));
    }

    Error Configure(SSL_CTX* context)
    {
        if (SSL_CTX_use_certificate_file(context, mCert.c_str(), SSL_FILETYPE_PEM) != 1
            || SSL_CTX_use_PrivateKey_file(context, mKey.c_str(), SSL_FILETYPE_PEM) != 1
            || SSL_CTX_load_verify_locations(context, mCA.c_str(), nullptr) != 1) {
            return ErrorEnum::eFailed;
        }
        return ErrorEnum::eNone;
    }

    std::string Download(bool clientCertificate = true, std::string* peerName = nullptr)
    {
        auto                          context = Poco::makeAuto<Poco::Net::Context>(Poco::Net::Context::TLS_CLIENT_USE,
            clientCertificate ? mKey : "", clientCertificate ? mCert : "", mCA, Poco::Net::Context::VERIFY_STRICT);
        Poco::Net::HTTPSClientSession session("localhost", mPort, context);
        session.setTimeout(Poco::Timespan(2, 0));
        Poco::Net::HTTPRequest  request(Poco::Net::HTTPRequest::HTTP_GET, "/test.txt");
        Poco::Net::HTTPResponse response;
        session.sendRequest(request);
        std::stringstream contents;
        Poco::StreamCopier::copyStream(session.receiveResponse(response), contents);
        EXPECT_EQ(response.getStatus(), Poco::Net::HTTPResponse::HTTP_OK);
        if (peerName) {
            *peerName = session.serverCertificate().commonName();
        }
        return contents.str();
    }

    void Notify()
    {
        auto info = std::make_unique<CertInfo>();
        mServer->OnCertKeyChanged(*info);
    }

    const std::string                            mCert = CERTIFICATES_DIR "/server.cer";
    const std::string                            mKey  = CERTIFICATES_DIR "/server.key";
    const std::string                            mCA   = CERTIFICATES_DIR "/ca.pem";
    Poco::UInt16                                 mPort {};
    StrictMock<aos::iamclient::CertProviderMock> mCertProvider;
    StrictMock<crypto::CertLoaderMock>           mCertLoader;
    StrictMock<crypto::x509::ProviderMock>       mCryptoProvider;
    NiceMock<MockFunction<Error(SSL_CTX*)>>      mConfigure;
    std::unique_ptr<Fileserver>                  mServer;
};

TEST_F(FileserverRotationTest, MutualTLSRequiresClientCertificate)
{
    Init();
    ASSERT_TRUE(mServer->Start().IsNone());
    EXPECT_NO_THROW(EXPECT_EQ(Download(), "secure content"));
    EXPECT_ANY_THROW(Download(false));
}

TEST_F(FileserverRotationTest, MutualTLSRejectsUntrustedClientCertificate)
{
    Init();
    ASSERT_TRUE(mServer->Start().IsNone());
    auto context = Poco::makeAuto<Poco::Net::Context>(Poco::Net::Context::TLS_CLIENT_USE,
        CERTIFICATES_DIR "/ca_old.key", CERTIFICATES_DIR "/ca_old.pem", mCA, Poco::Net::Context::VERIFY_STRICT);

    Poco::Net::HTTPSClientSession session("localhost", mPort, context);
    session.setTimeout(Poco::Timespan(2, 0));
    Poco::Net::HTTPRequest  request(Poco::Net::HTTPRequest::HTTP_GET, "/test.txt");
    Poco::Net::HTTPResponse response;
    EXPECT_THROW(
        {
            session.sendRequest(request);
            session.receiveResponse(response);
        },
        Poco::Exception);
    EXPECT_EQ(Download(), "secure content");
}

TEST_F(FileserverRotationTest, RestartAfterStopRestoresListenerAndSubscription)
{
    Init();
    EXPECT_CALL(mCertProvider, SubscribeCertKeyListener(_, Ref(*mServer)))
        .WillOnce(Return(ErrorEnum::eNone))
        .RetiresOnSaturation();
    EXPECT_CALL(mCertProvider, SubscribeRootCertsListener(Ref(*mServer)))
        .WillOnce(Return(ErrorEnum::eNone))
        .RetiresOnSaturation();
    ASSERT_TRUE(mServer->Start().IsNone());
    ASSERT_TRUE(mServer->Stop().IsNone());
    EXPECT_ANY_THROW(Download());
    ASSERT_TRUE(mServer->Start().IsNone());
    EXPECT_EQ(Download(), "secure content");
}

TEST_F(FileserverRotationTest, SuccessfulRotationServesNewCertificate)
{
    Init();
    ASSERT_TRUE(mServer->Start().IsNone());
    std::string peerName;
    ASSERT_EQ(Download(true, &peerName), "secure content");
    ASSERT_EQ(peerName, "localhost");

    EXPECT_CALL(mConfigure, Call(_)).WillOnce(Invoke([&](SSL_CTX* context) -> Error {
        auto err = Configure(context);
        if (!err.IsNone()) {
            return err;
        }
        if (SSL_CTX_use_certificate_file(context, CERTIFICATES_DIR "/rotated.cer", SSL_FILETYPE_PEM) != 1) {
            return ErrorEnum::eFailed;
        }
        return SSL_CTX_use_PrivateKey_file(context, CERTIFICATES_DIR "/rotated.key", SSL_FILETYPE_PEM) == 1
            ? ErrorEnum::eNone
            : ErrorEnum::eFailed;
    }));
    Notify();

    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (peerName != "rotated.localhost" && std::chrono::steady_clock::now() < deadline) {
        try {
            EXPECT_EQ(Download(true, &peerName), "secure content");
        } catch (const Poco::Exception&) {
            // The old listening socket is closed before the replacement binds the same port.
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(peerName, "rotated.localhost");
    EXPECT_TRUE(mServer->Stop().IsNone());
}

TEST_F(FileserverRotationTest, SubscriptionFailureStopsListenerAndCanRetry)
{
    Init();
    EXPECT_CALL(mCertProvider, SubscribeCertKeyListener(_, Ref(*mServer)))
        .WillOnce(Return(ErrorEnum::eFailed))
        .RetiresOnSaturation();
    EXPECT_TRUE(mServer->Start().Is(ErrorEnum::eFailed));
    EXPECT_ANY_THROW(Download());
    ASSERT_TRUE(mServer->Start().IsNone());
    EXPECT_NO_THROW(EXPECT_EQ(Download(), "secure content"));
}

TEST_F(FileserverRotationTest, RepeatedStopIsSafe)
{
    Init();
    ASSERT_TRUE(mServer->Start().IsNone());
    EXPECT_TRUE(mServer->Stop().IsNone());
    EXPECT_TRUE(mServer->Stop().IsNone());
}

TEST_F(FileserverRotationTest, UnsubscribeErrorDoesNotOverrideStopResult)
{
    Init();
    ASSERT_TRUE(mServer->Start().IsNone());
    EXPECT_CALL(mCertProvider, UnsubscribeListener(Ref(*mServer)))
        .WillOnce(Return(ErrorEnum::eFailed))
        .RetiresOnSaturation();
    EXPECT_TRUE(mServer->Stop().IsNone());
}

TEST_F(FileserverRotationTest, LoadingFailureKeepsListenerAndRetries)
{
    Init(std::chrono::milliseconds(100));
    ASSERT_TRUE(mServer->Start().IsNone());
    std::promise<void> failed;
    std::promise<void> retried;
    auto               failure = failed.get_future();
    auto               retry   = retried.get_future();
    EXPECT_CALL(mConfigure, Call(_))
        .WillOnce(Invoke([&](SSL_CTX*) -> Error {
            failed.set_value();
            return ErrorEnum::eFailed;
        }))
        .WillOnce(Invoke([&](SSL_CTX* context) {
            auto err = Configure(context);
            retried.set_value();
            return err;
        }));
    Notify();
    EXPECT_EQ(failure.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    EXPECT_NO_THROW(EXPECT_EQ(Download(), "secure content"));
    EXPECT_EQ(retry.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    EXPECT_TRUE(mServer->Stop().IsNone());
}

class FileserverSupersededContextTest : public FileserverRotationTest, public WithParamInterface<bool> { };

TEST_P(FileserverSupersededContextTest, NotificationDuringLoadingImmediatelyLoadsLatestContext)
{
    Init();
    ASSERT_TRUE(mServer->Start().IsNone());
    std::promise<void> loading;
    std::promise<void> release;
    std::promise<void> reloaded;
    auto               started = loading.get_future();
    auto               resume  = release.get_future();
    auto               latest  = reloaded.get_future();
    EXPECT_CALL(mConfigure, Call(_))
        .WillOnce(Invoke([&](SSL_CTX* context) -> Error {
            loading.set_value();
            resume.wait();
            return GetParam() ? Configure(context) : Error(ErrorEnum::eFailed);
        }))
        .WillOnce(Invoke([&](SSL_CTX* context) {
            auto err = Configure(context);
            reloaded.set_value();
            return err;
        }));
    Notify();
    EXPECT_EQ(started.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    EXPECT_NO_THROW(EXPECT_EQ(Download(), "secure content"));
    Notify();
    release.set_value();
    EXPECT_EQ(latest.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    EXPECT_TRUE(mServer->Stop().IsNone());
}

INSTANTIATE_TEST_SUITE_P(Credentials, FileserverSupersededContextTest, Bool());

TEST_F(FileserverRotationTest, StopDuringLoadingWaitsAndDoesNotRestartListener)
{
    Init();
    ASSERT_TRUE(mServer->Start().IsNone());
    std::promise<void> loading;
    std::promise<void> release;
    auto               started = loading.get_future();
    auto               resume  = release.get_future();
    EXPECT_CALL(mConfigure, Call(_)).WillOnce(Invoke([&](SSL_CTX* context) {
        loading.set_value();
        resume.wait();
        return Configure(context);
    }));
    Notify();
    EXPECT_EQ(started.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    auto stopped = std::async(std::launch::async, [&]() { return mServer->Stop(); });
    EXPECT_EQ(stopped.wait_for(std::chrono::milliseconds(50)), std::future_status::timeout);
    release.set_value();
    EXPECT_TRUE(stopped.get().IsNone());
    EXPECT_ANY_THROW(Download());
}

TEST_F(FileserverRotationTest, StartWhileRunningKeepsExistingListener)
{
    Init();
    ASSERT_TRUE(mServer->Start().IsNone());
    EXPECT_TRUE(mServer->Start().Is(ErrorEnum::eWrongState));
    EXPECT_NO_THROW(EXPECT_EQ(Download(), "secure content"));
}

TEST_F(FileserverRotationTest, ContextExceptionIsReturnedAndStartupCanRetry)
{
    Init();
    EXPECT_CALL(mConfigure, Call(_))
        .WillOnce(Throw(std::runtime_error("cannot load credentials")))
        .WillOnce(Invoke([this](SSL_CTX* context) { return Configure(context); }));
    EXPECT_FALSE(mServer->Start().IsNone());
    EXPECT_ANY_THROW(Download());
    ASSERT_TRUE(mServer->Start().IsNone());
    EXPECT_NO_THROW(EXPECT_EQ(Download(), "secure content"));
}

TEST_F(FileserverRotationTest, OccupiedPortIsReturnedAndStartupCanRetry)
{
    Init();
    Poco::Net::ServerSocket occupied;
    occupied.bind(Poco::Net::SocketAddress("0.0.0.0", mPort), false, false);
    occupied.listen();
    EXPECT_FALSE(mServer->Start().IsNone());
    occupied.close();
    ASSERT_TRUE(mServer->Start().IsNone());
    EXPECT_NO_THROW(EXPECT_EQ(Download(), "secure content"));
}

TEST_F(FileserverRotationTest, StopInterruptsCertificateRetryDelay)
{
    Init(std::chrono::seconds(10));
    ASSERT_TRUE(mServer->Start().IsNone());
    std::promise<void> failed;
    auto               failure = failed.get_future();
    EXPECT_CALL(mConfigure, Call(_)).WillOnce(Invoke([&](SSL_CTX*) -> Error {
        failed.set_value();
        return ErrorEnum::eNotFound;
    }));
    Notify();
    EXPECT_EQ(failure.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    auto started = std::chrono::steady_clock::now();
    EXPECT_TRUE(mServer->Stop().IsNone());
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(2));
    EXPECT_ANY_THROW(Download());
}

TEST_F(FileRequestHandlerTest, DownloadFileSuccess)
{
    std::string testContent = "This is a test file content for download";
    {
        std::ofstream testFile("download/test_file.txt");
        testFile << testContent;
    }

    Poco::Net::HTTPClientSession session("localhost", mPort);
    Poco::Net::HTTPRequest       request(Poco::Net::HTTPRequest::HTTP_GET, "/test_file.txt");
    Poco::Net::HTTPResponse      response;

    session.sendRequest(request);
    std::istream& rs = session.receiveResponse(response);

    EXPECT_EQ(response.getStatus(), Poco::Net::HTTPResponse::HTTP_OK);
    EXPECT_EQ(response.getContentType(), "text/plain");
    EXPECT_EQ(response.getContentLength(), testContent.length());
    EXPECT_FALSE(response.get("Last-Modified").empty());
    EXPECT_FALSE(response.getKeepAlive());

    std::stringstream ss;
    Poco::StreamCopier::copyStream(rs, ss);
    EXPECT_EQ(ss.str(), testContent);

    std::filesystem::remove("download/test_file.txt");
}

TEST_F(FileRequestHandlerTest, DownloadFileNotFound)
{
    Poco::Net::HTTPClientSession session("localhost", mPort);
    Poco::Net::HTTPRequest       request(Poco::Net::HTTPRequest::HTTP_GET, "/non_existent_file.dat");
    Poco::Net::HTTPResponse      response;

    session.sendRequest(request);
    session.receiveResponse(response);

    EXPECT_EQ(response.getStatus(), Poco::Net::HTTPResponse::HTTP_NOT_FOUND);
}

TEST_F(FileRequestHandlerTest, DownloadFileWithDifferentMimeTypes)
{
    {
        std::ofstream htmlFile("download/test.html");
        htmlFile << "<html><body>Test</body></html>";
    }

    {
        std::ofstream jsonFile("download/test.json");
        jsonFile << "{\"test\": \"value\"}";
    }

    // Test HTML file
    {
        Poco::Net::HTTPClientSession session("localhost", mPort);
        Poco::Net::HTTPRequest       request(Poco::Net::HTTPRequest::HTTP_GET, "/test.html");
        Poco::Net::HTTPResponse      response;

        session.sendRequest(request);
        auto& rs = session.receiveResponse(response);

        EXPECT_EQ(response.getStatus(), Poco::Net::HTTPResponse::HTTP_OK);
        EXPECT_EQ(response.getContentType(), "text/html");

        std::stringstream ss;
        Poco::StreamCopier::copyStream(rs, ss);
        EXPECT_EQ(ss.str(), "<html><body>Test</body></html>");
    }

    // Test JSON file
    {
        Poco::Net::HTTPClientSession session("localhost", mPort);
        Poco::Net::HTTPRequest       request(Poco::Net::HTTPRequest::HTTP_GET, "/test.json");
        Poco::Net::HTTPResponse      response;

        session.sendRequest(request);
        auto& rs = session.receiveResponse(response);

        EXPECT_EQ(response.getStatus(), Poco::Net::HTTPResponse::HTTP_OK);
        EXPECT_EQ(response.getContentType(), "application/json");

        std::stringstream ss;
        Poco::StreamCopier::copyStream(rs, ss);
        EXPECT_EQ(ss.str(), "{\"test\": \"value\"}");
    }
}

TEST_F(FileRequestHandlerTest, DownloadBrokenFileReturnsIntegrityError)
{
    ASSERT_TRUE(common::utils::WriteFile("download/blob.dat", "blob content").IsNone());

    FailRead(1, EBADMSG);

    auto result = Get("/blob.dat");

    EXPECT_EQ(result.mStatus, common::utils::cIntegrityHTTPStatus);
    EXPECT_EQ(result.mReason, common::utils::cIntegrityHTTPReason);
    EXPECT_TRUE(result.mBody.empty());
}

TEST_F(FileRequestHandlerTest, ReadErrorBeforeHeadersReturnsIntegrityStatus)
{
    const std::string content = "blob content";

    ASSERT_TRUE(common::utils::WriteFile("download/blob.dat", content).IsNone());

    for (auto err : {EIO, EUCLEAN}) {
        FailRead(1, err);

        auto result = Get("/blob.dat");

        EXPECT_EQ(result.mStatus, common::utils::cIntegrityHTTPStatus);
        EXPECT_EQ(result.mReason, common::utils::cIntegrityHTTPReason);

        ResetRead();

        result = Get("/blob.dat");

        EXPECT_EQ(result.mStatus, Poco::Net::HTTPResponse::HTTP_OK);
        EXPECT_EQ(result.mBody, content);
    }
}

TEST_F(FileRequestHandlerTest, ReadErrorBeforeHeadersReturnsInternalError)
{
    ASSERT_TRUE(common::utils::WriteFile("download/blob.dat", "blob content").IsNone());

    FailRead(1, EACCES);

    auto result = Get("/blob.dat");

    EXPECT_EQ(result.mStatus, Poco::Net::HTTPResponse::HTTP_INTERNAL_SERVER_ERROR);
}

TEST_F(FileRequestHandlerTest, ReadErrorAfterHeadersMarksFile)
{
    const auto content = LargeContent();

    ASSERT_TRUE(common::utils::WriteFile("download/large.dat", content).IsNone());

    FailRead(2, EIO);

    auto result = Get("/large.dat");

    EXPECT_EQ(result.mStatus, Poco::Net::HTTPResponse::HTTP_OK);
    EXPECT_LT(result.mBody.size(), content.size());

    ResetRead();

    result = Get("/large.dat");

    EXPECT_EQ(result.mStatus, common::utils::cIntegrityHTTPStatus);
    EXPECT_EQ(result.mReason, common::utils::cIntegrityHTTPReason);
    EXPECT_EQ(mReadCalls.load(), 0);

    result = Get("/large.dat");

    EXPECT_EQ(result.mStatus, Poco::Net::HTTPResponse::HTTP_OK);
    EXPECT_EQ(result.mBody, content);
    EXPECT_GT(mReadCalls.load(), 0);
}

TEST_F(FileRequestHandlerTest, ModifiedFileDropsMark)
{
    const auto content = LargeContent();

    ASSERT_TRUE(common::utils::WriteFile("download/large.dat", content).IsNone());

    FailRead(2, EIO);

    auto result = Get("/large.dat");

    EXPECT_EQ(result.mStatus, Poco::Net::HTTPResponse::HTTP_OK);
    EXPECT_LT(result.mBody.size(), content.size());

    const std::string newContent = "new content";
    auto              mtime      = std::filesystem::last_write_time("download/large.dat");

    ASSERT_TRUE(common::utils::WriteFile("download/large.dat", newContent).IsNone());
    std::filesystem::last_write_time("download/large.dat", mtime + std::chrono::seconds(10));

    ResetRead();

    result = Get("/large.dat");

    EXPECT_EQ(result.mStatus, Poco::Net::HTTPResponse::HTTP_OK);
    EXPECT_EQ(result.mBody, newContent);
}

TEST_F(FileRequestHandlerTest, PathTraversalReturnsNotFound)
{
    const std::string secret = "outside secret content";

    ASSERT_TRUE(common::utils::WriteFile("outside_secret.txt", secret).IsNone());

    for (const auto& uri : {"../outside_secret.txt", "/../outside_secret.txt", "../../outside_secret.txt",
             "/dir/../../outside_secret.txt"}) {
        auto response = RawGet(uri);

        EXPECT_NE(response.substr(0, response.find("\r\n")).find(" 404 "), std::string::npos) << uri;
        EXPECT_EQ(response.find(secret), std::string::npos) << uri;
    }

    std::filesystem::remove("outside_secret.txt");
}

TEST_F(FileRequestHandlerTest, DownloadLargeFileSuccess)
{
    const auto content = LargeContent();

    ASSERT_TRUE(common::utils::WriteFile("download/large.dat", content).IsNone());

    Poco::Net::HTTPClientSession session("localhost", mPort);
    Poco::Net::HTTPRequest       request(Poco::Net::HTTPRequest::HTTP_GET, "/large.dat");
    Poco::Net::HTTPResponse      response;

    session.sendRequest(request);
    auto& rs = session.receiveResponse(response);

    EXPECT_EQ(response.getStatus(), Poco::Net::HTTPResponse::HTTP_OK);
    EXPECT_EQ(response.getContentType(), "application/octet-stream");
    EXPECT_EQ(response.getContentLength(), content.length());
    EXPECT_FALSE(response.getKeepAlive());

    std::stringstream ss;
    Poco::StreamCopier::copyStream(rs, ss);
    EXPECT_EQ(ss.str(), content);
}

TEST_F(FileRequestHandlerTest, HeadFileReturnsHeadersOnly)
{
    const std::string content = "head content";

    ASSERT_TRUE(common::utils::WriteFile("download/head.dat", content).IsNone());

    Poco::Net::HTTPClientSession session("localhost", mPort);
    Poco::Net::HTTPRequest       request(Poco::Net::HTTPRequest::HTTP_HEAD, "/head.dat");
    Poco::Net::HTTPResponse      response;

    session.sendRequest(request);
    auto& rs = session.receiveResponse(response);

    EXPECT_EQ(response.getStatus(), Poco::Net::HTTPResponse::HTTP_OK);
    EXPECT_EQ(response.getContentLength(), content.length());

    std::stringstream ss;
    Poco::StreamCopier::copyStream(rs, ss);
    EXPECT_TRUE(ss.str().empty());
}

TEST_F(FileRequestHandlerTest, DownloadDirectoryReturnsNotFound)
{
    std::filesystem::create_directory("download/dir");

    Poco::Net::HTTPClientSession session("localhost", mPort);
    Poco::Net::HTTPRequest       request(Poco::Net::HTTPRequest::HTTP_GET, "/dir");
    Poco::Net::HTTPResponse      response;

    session.sendRequest(request);
    session.receiveResponse(response);

    EXPECT_EQ(response.getStatus(), Poco::Net::HTTPResponse::HTTP_NOT_FOUND);
}

TEST_F(FileRequestHandlerTest, DownloadFileIgnoresQueryString)
{
    const std::string content = "query content";

    ASSERT_TRUE(common::utils::WriteFile("download/query.txt", content).IsNone());

    Poco::Net::HTTPClientSession session("localhost", mPort);
    Poco::Net::HTTPRequest       request(Poco::Net::HTTPRequest::HTTP_GET, "/query.txt?token=abc&x=1");
    Poco::Net::HTTPResponse      response;

    session.sendRequest(request);
    auto& rs = session.receiveResponse(response);

    EXPECT_EQ(response.getStatus(), Poco::Net::HTTPResponse::HTTP_OK);

    std::stringstream ss;
    Poco::StreamCopier::copyStream(rs, ss);
    EXPECT_EQ(ss.str(), content);
}

TEST_F(FileRequestHandlerTest, SymlinkLoopReturnsInternalError)
{
    std::filesystem::create_symlink("loop", "download/loop");

    Poco::Net::HTTPClientSession session("localhost", mPort);
    Poco::Net::HTTPRequest       request(Poco::Net::HTTPRequest::HTTP_GET, "/loop");
    Poco::Net::HTTPResponse      response;

    session.sendRequest(request);
    session.receiveResponse(response);

    EXPECT_EQ(response.getStatus(), Poco::Net::HTTPResponse::HTTP_INTERNAL_SERVER_ERROR);

    std::filesystem::remove("download/loop");
}

} // namespace aos::common::fileserver::test
