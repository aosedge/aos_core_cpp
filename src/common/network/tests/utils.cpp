/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string>
#include <vector>

#include <net/if.h>
#include <netlink/errno.h>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <common/network/utils.hpp>
#include <common/utils/exception.hpp>

#include "utils/netns.hpp"

using namespace testing;

namespace aos::common::network {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class NetworkUtilsTest : public Test {
protected:
    void SetUp() override { aos::tests::utils::InitLog(); }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(NetworkUtilsTest, NLToAosErrAppendsNetlinkDescription)
{
    auto err = NLToAosErr(NLE_PERM, "failed to do something");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_EQ(std::string(err.Message()), "failed to do something: Operation not permitted");
}

TEST_F(NetworkUtilsTest, NLToAosExceptionThrowsAosException)
{
    try {
        NLToAosException(NLE_NODEV, "failed to find link");

        FAIL() << "exception expected";
    } catch (const utils::AosException& e) {
        EXPECT_TRUE(e.GetError().Is(ErrorEnum::eFailed));
        EXPECT_NE(std::string(e.GetError().Message()).find("failed to find link: "), std::string::npos);
    }
}

TEST_F(NetworkUtilsTest, ParseAddress)
{
    auto [addr, err] = ParseAddress("10.1.2.0/24");

    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_NE(addr, nullptr);

    EXPECT_EQ(nl_addr_get_family(addr), AF_INET);
    EXPECT_EQ(nl_addr_get_prefixlen(addr), 24u);

    nl_addr_put(addr);

    auto [badAddr, badErr] = ParseAddress("not-an-address");

    EXPECT_EQ(badAddr, nullptr);
    EXPECT_TRUE(badErr.Is(ErrorEnum::eFailed));
    EXPECT_NE(std::string(badErr.Message()).find("failed to parse not-an-address"), std::string::npos);
}

TEST_F(NetworkUtilsTest, NetworkContainsIP)
{
    EXPECT_TRUE(NetworkContainsIP("192.168.1.0/24", "192.168.1.200"));
    EXPECT_TRUE(NetworkContainsIP("10.0.0.0/8", "10.255.0.1"));
    EXPECT_FALSE(NetworkContainsIP("192.168.1.0/24", "192.168.2.1"));
    EXPECT_FALSE(NetworkContainsIP("10.0.0.0/8", "11.0.0.1"));
}

TEST_F(NetworkUtilsTest, NetworkContainsIPThrowsOnInvalidInput)
{
    EXPECT_THROW(NetworkContainsIP("bad-network", "10.0.0.1"), utils::AosException);
    EXPECT_THROW(NetworkContainsIP("10.0.0.0/8", "bad-ip"), utils::AosException);
}

TEST_F(NetworkUtilsTest, CheckRouteOverlapsNoRoutes)
{
    auto [overlaps, err] = CheckRouteOverlaps("10.0.0.0/24", {});

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_FALSE(overlaps);
}

TEST_F(NetworkUtilsTest, CheckRouteOverlapsGatewayInNetwork)
{
    std::vector<RouteInfo> routes {{std::nullopt, std::string("10.0.0.1"), 1}};

    auto [overlaps, err] = CheckRouteOverlaps("10.0.0.0/24", routes);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_TRUE(overlaps);
}

TEST_F(NetworkUtilsTest, CheckRouteOverlapsRouteDestinationInNetwork)
{
    std::vector<RouteInfo> routes {{std::string("10.0.0.128/25"), std::nullopt, 1}};

    auto [overlaps, err] = CheckRouteOverlaps("10.0.0.0/24", routes);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_TRUE(overlaps);
}

TEST_F(NetworkUtilsTest, CheckRouteOverlapsNetworkInRouteDestination)
{
    // 10.1.0.0/16 doesn't contain 10.0.0.0, but 10.0.0.0/8 contains 10.1.0.0.
    std::vector<RouteInfo> routes {{std::string("10.0.0.0/8"), std::nullopt, 1}};

    auto [overlaps, err] = CheckRouteOverlaps("10.1.0.0/16", routes);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_TRUE(overlaps);
}

TEST_F(NetworkUtilsTest, CheckRouteOverlapsDisjointRoutes)
{
    std::vector<RouteInfo> routes {
        {std::nullopt, std::string("192.168.0.1"), 1},
        {std::nullopt, std::nullopt, 1},
        {std::string("172.16.0.0/12"), std::nullopt, 2},
    };

    auto [overlaps, err] = CheckRouteOverlaps("10.0.0.0/24", routes);

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_FALSE(overlaps);
}

TEST_F(NetworkUtilsTest, CheckRouteOverlapsInvalidNetwork)
{
    std::vector<RouteInfo> routes {{std::string("10.0.0.0/8"), std::nullopt, 1}};

    auto [overlaps, err] = CheckRouteOverlaps("bad-network", routes);

    EXPECT_FALSE(overlaps);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
}

TEST_F(NetworkUtilsTest, CreateNetlinkSocket)
{
    auto [sock, err] = CreateNetlinkSocket();

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_NE(sock, nullptr);
}

TEST_F(NetworkUtilsTest, GetRouteList)
{
    // Route dump is read-only and works in any namespace. In a private namespace the table is empty.
    tests::PrivateNetNS netns;

    std::vector<RouteInfo> routes;

    auto err = GetRouteList(routes);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    if (netns.HasNetAdmin()) {
        EXPECT_TRUE(routes.empty());

        return;
    }

    for (const auto& route : routes) {
        char name[IF_NAMESIZE] = {};

        EXPECT_NE(if_indextoname(static_cast<unsigned>(route.mLinkIndex), name), nullptr)
            << "route refers to unknown link index " << route.mLinkIndex;

        if (route.mDestination.has_value()) {
            auto [dst, dstErr] = ParseAddress(*route.mDestination);

            EXPECT_TRUE(dstErr.IsNone()) << "invalid destination " << *route.mDestination;

            if (dst != nullptr) {
                nl_addr_put(dst);
            }
        }
    }
}

} // namespace aos::common::network
