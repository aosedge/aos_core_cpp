/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <functional>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <common/utils/syncmessagesender.hpp>

using namespace testing;

namespace aos::common::utils {

namespace {

/***********************************************************************************************************************
 * Types
 **********************************************************************************************************************/

struct Request {
    int mID {};
};

struct Response {
    int mID {};
    int mValue {};
};

class StreamStub : public grpc::ServerReaderWriterInterface<Request, Response> {
public:
    void SetWriteHandler(std::function<bool(const Request&, size_t)> handler) { mWriteHandler = std::move(handler); }

    size_t GetWriteCount() const { return mWriteCount; }

    void SendInitialMetadata() override { }

    bool NextMessageSize(uint32_t* size) override
    {
        *size = 0;

        return false;
    }

    bool Read(Response*) override { return false; }

    bool Write(const Request& request, grpc::WriteOptions) override
    {
        mWriteCount++;

        return mWriteHandler ? mWriteHandler(request, mWriteCount) : true;
    }

private:
    std::function<bool(const Request&, size_t)> mWriteHandler;
    size_t                                      mWriteCount {};
};

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class SyncMessageSenderTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        mSender.Init(&mStream, mWriteMutex, std::chrono::seconds(1));
        mSender.RegisterResponseHandler([](const Response& response) { return response.mID == cRequestID; },
            [](const Response& src, Response& dst) { dst = src; });
    }

    // Responds to the request when it is written for the given time.
    void RespondOnWrite(size_t respondOnWrite)
    {
        mStream.SetWriteHandler([this, respondOnWrite](const Request& request, size_t writeCount) {
            if (writeCount == respondOnWrite) {
                Response response {request.mID, cResponseValue};

                EXPECT_TRUE(mSender.ProcessResponse(response).HasValue());
            }

            return true;
        });
    }

    static constexpr auto cRequestID     = 1;
    static constexpr auto cResponseValue = 42;

    StreamStub                           mStream;
    std::mutex                           mWriteMutex;
    SyncMessageSender<Request, Response> mSender;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(SyncMessageSenderTest, ResponseReceived)
{
    RespondOnWrite(1);

    Response response {cRequestID};

    auto err = mSender.SendSync(Request {cRequestID}, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(response.mValue, cResponseValue);
    EXPECT_EQ(mStream.GetWriteCount(), 1);
}

TEST_F(SyncMessageSenderTest, ResponseReceivedOnRetry)
{
    RespondOnWrite(2);

    Response response {cRequestID};

    auto err = mSender.SendSync(Request {cRequestID}, response, 3);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(response.mValue, cResponseValue);
    EXPECT_EQ(mStream.GetWriteCount(), 2);
}

TEST_F(SyncMessageSenderTest, TimeoutAfterRetries)
{
    Response response {cRequestID};

    auto err = mSender.SendSync(Request {cRequestID}, response, 2);
    EXPECT_TRUE(err.Is(ErrorEnum::eTimeout)) << err.Message();

    EXPECT_EQ(mStream.GetWriteCount(), 2);

    // Late response doesn't match any request.
    auto processErr = mSender.ProcessResponse(response);
    ASSERT_TRUE(processErr.HasValue());
    EXPECT_FALSE(processErr->IsNone());
}

TEST_F(SyncMessageSenderTest, NotRetriedByDefault)
{
    Response response {cRequestID};

    auto err = mSender.SendSync(Request {cRequestID}, response);
    EXPECT_TRUE(err.Is(ErrorEnum::eTimeout)) << err.Message();

    EXPECT_EQ(mStream.GetWriteCount(), 1);
}

TEST_F(SyncMessageSenderTest, WriteFailedNotRetried)
{
    mStream.SetWriteHandler([](const Request&, size_t) { return false; });

    Response response {cRequestID};

    auto err = mSender.SendSync(Request {cRequestID}, response, 3);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();

    EXPECT_EQ(mStream.GetWriteCount(), 1);
}

} // namespace aos::common::utils
