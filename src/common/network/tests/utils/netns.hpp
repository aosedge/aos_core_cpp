/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_COMMON_NETWORK_TESTS_UTILS_NETNS_HPP_
#define AOS_COMMON_NETWORK_TESTS_UTILS_NETNS_HPP_

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <net/if.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <gtest/gtest.h>

namespace aos::common::network::tests {

/**
 * Moves the calling thread into a private network namespace for the lifetime of the object.
 *
 * Tests that could modify the network configuration use it so that they never touch the host network, even when
 * they run with CAP_NET_ADMIN/CAP_SYS_ADMIN. Without these capabilities unshare() fails with EPERM, the thread stays
 * in its original namespace and every modifying call is rejected by the kernel, so tests assert the error path.
 */
class PrivateNetNS {
public:
    /**
     * Tries to enter a private network namespace.
     */
    PrivateNetNS()
    {
        mOriginalNS = open("/proc/thread-self/ns/net", O_RDONLY | O_CLOEXEC);
        if (mOriginalNS < 0) {
            ADD_FAILURE() << "Can't open current netns: " << strerror(errno);

            return;
        }

        if (unshare(CLONE_NEWNET) == 0) {
            mIsolated = true;

            return;
        }

        EXPECT_EQ(errno, EPERM) << "Unexpected unshare error: " << strerror(errno);
    }

    /**
     * Returns to the original network namespace.
     */
    ~PrivateNetNS()
    {
        if (mIsolated) {
            EXPECT_EQ(setns(mOriginalNS, CLONE_NEWNET), 0) << "Can't restore netns: " << strerror(errno);
        }

        if (mOriginalNS >= 0) {
            close(mOriginalNS);
        }
    }

    PrivateNetNS(const PrivateNetNS&)            = delete;
    PrivateNetNS& operator=(const PrivateNetNS&) = delete;

    /**
     * Returns true if the thread runs in a private namespace, i.e. the process has CAP_SYS_ADMIN/CAP_NET_ADMIN and
     * the kernel accepts modifying netlink requests.
     *
     * @return bool.
     */
    bool HasNetAdmin() const { return mIsolated; }

private:
    int  mOriginalNS = -1;
    bool mIsolated   = false;
};

/**
 * Netlink error text the kernel returns for modifying requests without CAP_NET_ADMIN.
 */
constexpr auto cPermissionDenied = "Operation not permitted";

/**
 * Netns path that always exists: the namespace of the calling thread.
 */
constexpr auto cSelfNetNSPath = "/proc/thread-self/ns/net";

/**
 * Netns path that never exists.
 */
constexpr auto cMissingNetNSPath = "/proc/aos-network-test/missing/ns/net";

/**
 * Returns interface flags read with SIOCGIFFLAGS independently of libnl.
 *
 * @param ifname interface name.
 * @return interface flags or -1 on error.
 */
inline int GetIfFlags(const std::string& ifname)
{
    int sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (sock < 0) {
        return -1;
    }

    ifreq req {};

    ifname.copy(req.ifr_name, IFNAMSIZ - 1);

    int flags = ioctl(sock, SIOCGIFFLAGS, &req) == 0 ? req.ifr_flags : -1;

    close(sock);

    return flags;
}

/**
 * Returns interface hardware address read with SIOCGIFHWADDR independently of libnl.
 *
 * @param ifname interface name.
 * @return hardware address in xx:xx:xx:xx:xx:xx form or empty string on error.
 */
inline std::string GetIfHWAddr(const std::string& ifname)
{
    int sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (sock < 0) {
        return {};
    }

    ifreq req {};

    ifname.copy(req.ifr_name, IFNAMSIZ - 1);

    std::string result;

    if (ioctl(sock, SIOCGIFHWADDR, &req) == 0) {
        char buf[18] = {};

        const auto* mac = reinterpret_cast<const unsigned char*>(req.ifr_hwaddr.sa_data);

        (void)snprintf(
            buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

        result = buf;
    }

    close(sock);

    return result;
}

} // namespace aos::common::network::tests

#endif
