/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <iam/identhandler/visidentifier/wspendingrequests.hpp>

namespace aos::iam::visidentifier {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class WSPendingRequestsTest : public testing::Test {
protected:
    static constexpr Duration cShortTimeout = 10 * Time::cMilliseconds;
    static constexpr Duration cLongTimeout  = 5 * Time::cSeconds;

    PendingRequests mPendingRequests;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(WSPendingRequestsTest, RequestParamsHoldRequestId)
{
    const RequestParams params("request-id");

    EXPECT_EQ(params.GetRequestId(), "request-id");
}

TEST_F(WSPendingRequestsTest, TryWaitForResponseTimesOutWithoutResponse)
{
    RequestParams params("request-id");
    std::string   response = "unchanged";

    EXPECT_FALSE(params.TryWaitForResponse(response, cShortTimeout));
    EXPECT_EQ(response, "unchanged");
}

TEST_F(WSPendingRequestsTest, TryWaitForResponseReturnsResponse)
{
    RequestParams params("request-id");
    std::string   response;

    params.SetResponse("test-response");

    EXPECT_TRUE(params.TryWaitForResponse(response, cLongTimeout));
    EXPECT_EQ(response, "test-response");
}

TEST_F(WSPendingRequestsTest, SetResponseForUnknownRequestFails)
{
    EXPECT_FALSE(mPendingRequests.SetResponse("unknown-request-id", "response"));
}

TEST_F(WSPendingRequestsTest, SetResponseDeliversResponseToMatchingRequest)
{
    auto first  = std::make_shared<RequestParams>("first-id");
    auto second = std::make_shared<RequestParams>("second-id");

    mPendingRequests.Add(first);
    mPendingRequests.Add(second);

    EXPECT_TRUE(mPendingRequests.SetResponse("second-id", "second-response"));

    std::string response;

    EXPECT_FALSE(first->TryWaitForResponse(response, cShortTimeout));
    EXPECT_TRUE(second->TryWaitForResponse(response, cLongTimeout));
    EXPECT_EQ(response, "second-response");
}

TEST_F(WSPendingRequestsTest, RemovedRequestDoesNotReceiveResponse)
{
    auto first  = std::make_shared<RequestParams>("first-id");
    auto second = std::make_shared<RequestParams>("second-id");

    mPendingRequests.Add(first);
    mPendingRequests.Add(second);

    mPendingRequests.Remove(first);

    EXPECT_FALSE(mPendingRequests.SetResponse("first-id", "response"));
    EXPECT_TRUE(mPendingRequests.SetResponse("second-id", "response"));
}

} // namespace aos::iam::visidentifier
