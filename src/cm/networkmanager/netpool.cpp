/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cstdint>
#include <stdexcept>

#include <arpa/inet.h>
#include <netlink/addr.h>
#include <netlink/netlink.h>

#include <common/network/netpools.hpp>
#include <common/network/utils.hpp>
#include <common/utils/exception.hpp>
#include <core/common/tools/memory.hpp>

#include "netpool.hpp"

namespace aos::cm::networkmanager {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

std::pair<uint32_t, int> ParseCIDRWithNetlink(const std::string& cidr)
{
    struct nl_addr* subnet = nullptr;

    if (auto errSubnet = nl_addr_parse(cidr.c_str(), AF_INET, &subnet); errSubnet < 0) {
        common::network::NLToAosException(errSubnet, "failed to parse subnet CIDR " + cidr);
    }

    [[maybe_unused]] auto cleanupSubnet = DeferRelease(subnet, [](nl_addr* subnet) { nl_addr_put(subnet); });

    void* addrData = nl_addr_get_binary_addr(subnet);
    if (!addrData) {
        AOS_ERROR_THROW(ErrorEnum::eFailed, "failed to get binary address from " + cidr);
    }

    uint32_t IP = ntohl(*reinterpret_cast<uint32_t*>(addrData)); // NOSONAR cpp:S3630 - libnl C API

    int prefix = nl_addr_get_prefixlen(subnet);

    return {IP, prefix};
}

std::string UINT32ToIP(uint32_t ip)
{
    struct in_addr addr;
    addr.s_addr = htonl(ip);

    return std::string(inet_ntoa(addr));
}

std::vector<std::string> MakeNetPool(int targetPrefix, uint32_t baseIP, int basePrefix)
{
    std::vector<std::string> result;
    uint32_t                 mask         = (0xFFFFFFFFU << (32 - basePrefix));
    uint32_t                 maskedBaseIP = baseIP & mask;
    int                      subnetCount  = 1 << (targetPrefix - basePrefix);
    uint32_t                 subnetSize   = 1 << (32 - targetPrefix);

    for (int i = 0; i < subnetCount; i++) {
        uint32_t subnetIP = maskedBaseIP + (i * subnetSize);

        (void)result.emplace_back(UINT32ToIP(subnetIP) + "/" + std::to_string(targetPrefix));
    }

    return result;
}

} // namespace

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

std::vector<std::string> GetNetPools()
{
    std::vector<std::string> pools;

    for (const auto& [pool, size] : common::network::cNetworkPools) {
        auto [baseIP, basePrefix] = ParseCIDRWithNetlink(pool);

        if (size <= 0 || size < basePrefix) {
            AOS_ERROR_THROW(ErrorEnum::eInvalidArgument,
                "invalid pool size: " + std::to_string(size) + " for prefix " + std::to_string(basePrefix));
        }

        auto subnets = MakeNetPool(size, baseIP, basePrefix);

        (void)pools.insert(pools.end(), subnets.begin(), subnets.end());
    }

    return pools;
}

std::deque<std::string> GenerateSubnetIPs(const std::string& cidr)
{
    std::deque<std::string> result;

    nl_addr* subnet = nullptr;
    if (auto errSubnet = nl_addr_parse(cidr.c_str(), AF_INET, &subnet); errSubnet < 0) {
        common::network::NLToAosException(errSubnet, "failed to parse subnet CIDR " + cidr);
    }

    [[maybe_unused]] auto cleanupSubnet = DeferRelease(subnet, [](nl_addr* subnet) { nl_addr_put(subnet); });

    void* addrData = nl_addr_get_binary_addr(subnet);
    if (!addrData) {
        AOS_ERROR_THROW(ErrorEnum::eFailed, "failed to get binary address from " + cidr);
    }

    uint32_t base      = ntohl(*reinterpret_cast<uint32_t*>(addrData)); // NOSONAR cpp:S3630 - libnl C API
    int      prefixLen = nl_addr_get_prefixlen(subnet);
    uint32_t mask      = prefixLen == 0 ? 0 : 0xFFFFFFFFU << (32 - prefixLen);
    uint32_t network   = base & mask;
    uint32_t broadcast = network | (~mask);

    uint32_t hostBits = broadcast - network;
    if (hostBits <= 2) {
        AOS_ERROR_THROW(ErrorEnum::eInvalidArgument, "invalid subnet CIDR: " + cidr);
    }

    uint32_t count = hostBits - 2;

    for (uint32_t i = 1; i <= count; ++i) {
        uint32_t ip = network + i + 1;
        if (ip >= broadcast) {
            break;
        }

        result.push_back(UINT32ToIP(ip));
    }

    return result;
}

} // namespace aos::cm::networkmanager
