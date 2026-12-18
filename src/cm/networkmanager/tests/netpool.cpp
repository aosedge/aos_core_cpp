/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <algorithm>
#include <string>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <cm/networkmanager/netpool.hpp>
#include <common/utils/exception.hpp>

using namespace testing;

namespace aos::cm::networkmanager {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class NetPoolTest : public Test {
protected:
    void SetUp() override { tests::utils::InitLog(); }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(NetPoolTest, GetNetPoolsSplitsPoolsIntoSubnets)
{
    const auto pools = GetNetPools();

    // 172.17.0.0/16, 172.18.0.0/16, 172.19.0.0/16 and three /14 pools split into /16 subnets.
    EXPECT_EQ(pools.size(), 15U);

    EXPECT_EQ(pools.front(), "172.17.0.0/16");
    EXPECT_NE(std::find(pools.begin(), pools.end(), "172.23.0.0/16"), pools.end());
    EXPECT_NE(std::find(pools.begin(), pools.end(), "172.31.0.0/16"), pools.end());
    EXPECT_EQ(pools.back(), "172.31.0.0/16");
}

TEST_F(NetPoolTest, GenerateSubnetIPsSkipsNetworkGatewayAndBroadcast)
{
    const auto ips = GenerateSubnetIPs("10.0.0.0/29");

    // 10.0.0.1 is reserved for the gateway, 10.0.0.7 is the broadcast address.
    ASSERT_EQ(ips.size(), 5U);
    EXPECT_EQ(ips.front(), "10.0.0.2");
    EXPECT_EQ(ips.back(), "10.0.0.6");
}

TEST_F(NetPoolTest, GenerateSubnetIPsNormalizesHostBitsOfCIDR)
{
    const auto ips = GenerateSubnetIPs("10.0.0.5/29");

    ASSERT_EQ(ips.size(), 5U);
    EXPECT_EQ(ips.front(), "10.0.0.2");
}

TEST_F(NetPoolTest, GenerateSubnetIPsOfSmallestUsableSubnet)
{
    const auto ips = GenerateSubnetIPs("10.0.0.0/30");

    ASSERT_EQ(ips.size(), 1U);
    EXPECT_EQ(ips.front(), "10.0.0.2");
}

TEST_F(NetPoolTest, GenerateSubnetIPsFailsForTooSmallSubnet)
{
    EXPECT_THROW(GenerateSubnetIPs("10.0.0.0/31"), common::utils::AosException);
    EXPECT_THROW(GenerateSubnetIPs("10.0.0.0/32"), common::utils::AosException);
}

TEST_F(NetPoolTest, GenerateSubnetIPsFailsForInvalidCIDR)
{
    EXPECT_THROW(GenerateSubnetIPs("not-a-cidr"), common::utils::AosException);
}

} // namespace aos::cm::networkmanager
