/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <algorithm>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <cm/networkmanager/ipsubnet.hpp>
#include <cm/networkmanager/netpool.hpp>
#include <common/utils/exception.hpp>

using namespace testing;

namespace aos::cm::networkmanager {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class IpSubnetTest : public Test {
protected:
    void SetUp() override
    {
        tests::utils::InitLog();

        mIpSubnet.Init();
    }

    IpSubnet mIpSubnet;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(IpSubnetTest, GetAvailableSubnetReturnsSameSubnetForSameNetwork)
{
    const auto pools = GetNetPools();

    // The subnet is not taken from the pool of already allocated ones.
    mIpSubnet.RemoveAllocatedSubnet("network1", pools.front(), {});

    EXPECT_EQ(mIpSubnet.GetAvailableSubnet("network1"), pools.front());
    EXPECT_EQ(mIpSubnet.GetAvailableSubnet("network1"), pools.front());
}

TEST_F(IpSubnetTest, GetAvailableSubnetAllocatesDifferentSubnetsForDifferentNetworks)
{
    const auto subnet1 = mIpSubnet.GetAvailableSubnet("network1");
    const auto subnet2 = mIpSubnet.GetAvailableSubnet("network2");

    EXPECT_NE(subnet1, subnet2);
}

TEST_F(IpSubnetTest, GetAvailableSubnetFailsIfPoolIsExhausted)
{
    const auto pools = GetNetPools();

    for (size_t i = 0; i < pools.size(); ++i) {
        mIpSubnet.RemoveAllocatedSubnet("network" + std::to_string(i), pools[i], {});
    }

    EXPECT_THROW(mIpSubnet.GetAvailableSubnet("another"), common::utils::AosException);
}

TEST_F(IpSubnetTest, GetAvailableIPFailsForUnknownNetwork)
{
    EXPECT_THROW(mIpSubnet.GetAvailableIP("unknown"), common::utils::AosException);
}

TEST_F(IpSubnetTest, GetAvailableIPFailsIfNoIPLeft)
{
    const auto subnet = mIpSubnet.GetAvailableSubnet("network1");
    const auto ips    = GenerateSubnetIPs(subnet);

    for (size_t i = 0; i < ips.size(); ++i) {
        ASSERT_EQ(mIpSubnet.GetAvailableIP("network1"), ips[i]);
    }

    EXPECT_THROW(mIpSubnet.GetAvailableIP("network1"), common::utils::AosException);
}

TEST_F(IpSubnetTest, ReleaseIPToSubnetMakesIPAvailableAgain)
{
    const auto subnet = mIpSubnet.GetAvailableSubnet("network1");
    const auto ips    = GenerateSubnetIPs(subnet);

    const auto first = mIpSubnet.GetAvailableIP("network1");

    ASSERT_EQ(first, ips.front());
    ASSERT_NE(mIpSubnet.GetAvailableIP("network1"), first);

    mIpSubnet.ReleaseIPToSubnet("network1", first);

    // Released IPs are queued after all the other free ones.
    for (size_t i = 2; i < ips.size(); ++i) {
        ASSERT_EQ(mIpSubnet.GetAvailableIP("network1"), ips[i]);
    }

    EXPECT_EQ(mIpSubnet.GetAvailableIP("network1"), first);
}

TEST_F(IpSubnetTest, ReleaseIPToUnknownNetworkIsIgnored)
{
    mIpSubnet.ReleaseIPToSubnet("unknown", "10.0.0.1");

    EXPECT_THROW(mIpSubnet.GetAvailableIP("unknown"), common::utils::AosException);
}

TEST_F(IpSubnetTest, ReleaseIPNetPoolReturnsSubnetToPool)
{
    const auto pools = GetNetPools();

    mIpSubnet.RemoveAllocatedSubnet("network0", pools[0], {});

    // The subnet is taken: it can not be allocated for another network.
    mIpSubnet.RemoveAllocatedSubnet("network1", pools[0], {});

    EXPECT_THROW(mIpSubnet.GetAvailableIP("network1"), common::utils::AosException);

    mIpSubnet.ReleaseIPNetPool("network0");

    EXPECT_THROW(mIpSubnet.GetAvailableIP("network0"), common::utils::AosException);

    // The subnet is free again.
    mIpSubnet.RemoveAllocatedSubnet("network1", pools[0], {});

    EXPECT_EQ(mIpSubnet.GetAvailableIP("network1"), GenerateSubnetIPs(pools[0]).front());
}

TEST_F(IpSubnetTest, ReleaseIPNetPoolOfUnknownNetworkIsIgnored)
{
    EXPECT_NO_THROW(mIpSubnet.ReleaseIPNetPool("unknown"));
}

TEST_F(IpSubnetTest, RemoveAllocatedSubnetExcludesAllocatedIPs)
{
    const auto pools = GetNetPools();
    const auto ips   = GenerateSubnetIPs(pools.front());

    mIpSubnet.RemoveAllocatedSubnet("network1", pools.front(), {ips[0], ips[2]});

    EXPECT_EQ(mIpSubnet.GetAvailableSubnet("network1"), pools.front());
    EXPECT_EQ(mIpSubnet.GetAvailableIP("network1"), ips[1]);
    EXPECT_EQ(mIpSubnet.GetAvailableIP("network1"), ips[3]);
}

TEST_F(IpSubnetTest, RemoveAllocatedSubnetIgnoresUnknownSubnet)
{
    // The subnet is not in the predefined pools: the network is not registered, so there is nothing to exclude IPs
    // from.
    mIpSubnet.RemoveAllocatedSubnet("network1", "192.0.2.0/24", {"192.0.2.2"});

    EXPECT_THROW(mIpSubnet.GetAvailableIP("network1"), common::utils::AosException);
}

} // namespace aos::cm::networkmanager
