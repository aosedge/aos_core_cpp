/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <net/if.h>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/sm/networkmanager/tests/mocks/randommock.hpp>

#include <common/network/interfacemanager.hpp>

#include "utils/netns.hpp"

using namespace testing;

namespace aos::common::network {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto cMissingIf = "aostmiss0";
constexpr auto cBridgeIf  = "aostbr0";
constexpr auto cDummyIf   = "aostdm0";
constexpr auto cVethHost  = "aostvh0";
constexpr auto cVethPeer  = "aostvp0";

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

bool Contains(const Error& err, const std::string& text)
{
    return std::string(err.Message()).find(text) != std::string::npos;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class InterfaceManagerTest : public Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        mNetNS = std::make_unique<tests::PrivateNetNS>();

        ASSERT_TRUE(mManager.Init(mRandom).IsNone());
    }

    void TearDown() override { mNetNS.reset(); }

    bool HasNetAdmin() const { return mNetNS->HasNetAdmin(); }

    // Without CAP_NET_ADMIN the kernel rejects every modifying netlink request.
    void ExpectPermissionDenied(const Error& err, const std::string& context)
    {
        // Error messages are length limited: the expected text may be truncated.
        const auto expected = context + ": " + tests::cPermissionDenied;
        const auto message  = std::string(err.Message());

        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << message;
        EXPECT_GT(message.size(), context.size() + std::strlen(": Operation")) << message;
        EXPECT_EQ(message, expected.substr(0, message.size()));
    }

    // Without CAP_SYS_ADMIN entering a netns fails.
    void ExpectEnterNetNSDenied(const Error& err)
    {
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
        EXPECT_TRUE(Contains(err, "failed to enter netns")) << err.Message();
    }

    void ExpectOpenNetNSFailed(const Error& err)
    {
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
        EXPECT_TRUE(Contains(err, "failed to open netns")) << err.Message();
    }

    bool HasDefaultRoute() const
    {
        std::vector<RouteInfo> routes;

        EXPECT_TRUE(GetRouteList(routes).IsNone());

        return std::any_of(
            routes.begin(), routes.end(), [](const RouteInfo& route) { return !route.mDestination.has_value(); });
    }

    sm::networkmanager::RandomMock       mRandom;
    InterfaceManager                     mManager;
    std::unique_ptr<tests::PrivateNetNS> mNetNS;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(InterfaceManagerTest, LinkTypes)
{
    LinkAttrs attrs;

    attrs.mName = "link0";

    Bridge bridge(attrs);

    EXPECT_EQ(bridge.GetAttrs().mName, "link0");
    EXPECT_STREQ(bridge.GetType(), "bridge");

    Vlan vlan(attrs, 42);

    EXPECT_EQ(vlan.GetAttrs().mName, "link0");
    EXPECT_STREQ(vlan.GetType(), "vlan");
    EXPECT_EQ(vlan.GetVlanId(), 42);
}

TEST_F(InterfaceManagerTest, GetLinkLoopback)
{
    sm::networkmanager::LinkInfo info;

    info.mMaster = "garbage";
    info.mVlanID = 7;

    auto err = mManager.GetLink("lo", info);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(info.mName, "lo");
    EXPECT_EQ(info.mKind, sm::networkmanager::LinkKindEnum::eUnknown);
    EXPECT_TRUE(info.mMaster.IsEmpty());
    EXPECT_EQ(info.mVlanID, 0u);

    auto flags = tests::GetIfFlags("lo");

    ASSERT_GE(flags, 0);
    EXPECT_EQ(info.mUp, (flags & IFF_UP) != 0);

    if (HasNetAdmin()) {
        // Loopback of a new namespace is down.
        EXPECT_FALSE(info.mUp);
    }
}

TEST_F(InterfaceManagerTest, GetLinkMatchesAllSystemInterfaces)
{
    auto* names = if_nameindex();
    ASSERT_NE(names, nullptr);

    for (auto* item = names; item->if_index != 0 && item->if_name != nullptr; ++item) {
        sm::networkmanager::LinkInfo info;

        auto err = mManager.GetLink(item->if_name, info);
        EXPECT_TRUE(err.IsNone()) << item->if_name << ": " << err.Message();

        EXPECT_EQ(info.mName, item->if_name);

        auto flags = tests::GetIfFlags(item->if_name);

        EXPECT_GE(flags, 0);
        EXPECT_EQ(info.mUp, (flags & IFF_UP) != 0) << item->if_name;

        if (info.mKind != sm::networkmanager::LinkKindEnum::eVlan) {
            EXPECT_EQ(info.mVlanID, 0u) << item->if_name;
        }

        if (!info.mMaster.IsEmpty()) {
            EXPECT_NE(if_nametoindex(info.mMaster.CStr()), 0u) << item->if_name;
        }
    }

    if_freenameindex(names);
}

TEST_F(InterfaceManagerTest, GetLinkNotFound)
{
    sm::networkmanager::LinkInfo info;

    auto err = mManager.GetLink(cMissingIf, info);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(InterfaceManagerTest, GetUplinkInterface)
{
    StaticString<cInterfaceLen> ifname;

    auto err = mManager.GetUplinkInterface(ifname);

    if (HasNetAdmin() || !HasDefaultRoute()) {
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
        EXPECT_TRUE(Contains(err, "no master interface found")) << err.Message();

        return;
    }

    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_FALSE(ifname.IsEmpty());
    EXPECT_NE(if_nametoindex(ifname.CStr()), 0u);
}

TEST_F(InterfaceManagerTest, DeleteLink)
{
    auto err = mManager.DeleteLink(cMissingIf);

    if (HasNetAdmin()) {
        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();

        ASSERT_TRUE(mManager.CreateLink(cDummyIf, "dummy").IsNone());

        err = mManager.DeleteLink(cDummyIf);
        EXPECT_TRUE(err.IsNone()) << err.Message();
        EXPECT_EQ(if_nametoindex(cDummyIf), 0u);

        return;
    }

    ExpectPermissionDenied(err, "failed to delete link");
}

TEST_F(InterfaceManagerTest, SetupLink)
{
    auto err = mManager.SetupLink("lo");

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();
        EXPECT_NE(tests::GetIfFlags("lo") & IFF_UP, 0);

        return;
    }

    ExpectPermissionDenied(err, "failed to set link up");
}

TEST_F(InterfaceManagerTest, SetupLinkInNetNS)
{
    auto err = mManager.SetupLink("lo", tests::cSelfNetNSPath);

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();
        EXPECT_NE(tests::GetIfFlags("lo") & IFF_UP, 0);

        return;
    }

    ExpectEnterNetNSDenied(err);
}

TEST_F(InterfaceManagerTest, SetupLinkMissingNetNS)
{
    ExpectOpenNetNSFailed(mManager.SetupLink("lo", tests::cMissingNetNSPath));
}

TEST_F(InterfaceManagerTest, AddLinkBridge)
{
    LinkAttrs attrs;

    attrs.mName   = cBridgeIf;
    attrs.mTxQLen = 100;
    attrs.mMac    = "02:00:00:00:00:01";

    Bridge bridge(attrs);

    auto err = mManager.AddLink(&bridge);

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();

        sm::networkmanager::LinkInfo info;

        ASSERT_TRUE(mManager.GetLink(cBridgeIf, info).IsNone());
        EXPECT_EQ(info.mKind, sm::networkmanager::LinkKindEnum::eBridge);
        EXPECT_TRUE(info.mUp);

        return;
    }

    ExpectPermissionDenied(err, "failed to add link");
}

TEST_F(InterfaceManagerTest, AddLinkVlanWithParentAndMaster)
{
    LinkAttrs attrs;

    attrs.mName        = "aostvl0";
    attrs.mTxQLen      = -1;
    attrs.mParentIndex = static_cast<int>(if_nametoindex("lo"));
    attrs.mMasterIndex = static_cast<int>(if_nametoindex("lo"));

    Vlan vlan(attrs, 10);

    auto err = mManager.AddLink(&vlan);

    if (HasNetAdmin()) {
        // VLAN on top of loopback is rejected by the kernel.
        EXPECT_FALSE(err.IsNone());
        EXPECT_TRUE(Contains(err, "failed to add link")) << err.Message();
        EXPECT_EQ(if_nametoindex("aostvl0"), 0u);

        return;
    }

    ExpectPermissionDenied(err, "failed to add link");
}

TEST_F(InterfaceManagerTest, AddLinkInvalidMAC)
{
    LinkAttrs attrs;

    attrs.mName = cBridgeIf;
    attrs.mMac  = "invalid-mac";

    Bridge bridge(attrs);

    auto err = mManager.AddLink(&bridge);

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(Contains(err, "failed to parse MAC address")) << err.Message();
}

TEST_F(InterfaceManagerTest, GetAddrList)
{
    StaticArray<IPAddr, 32> addresses;

    auto err = mManager.GetAddrList("lo", AF_UNSPEC, addresses);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    for (const auto& addr : addresses) {
        EXPECT_TRUE(addr.mFamily == AF_INET || addr.mFamily == AF_INET6);
    }

    err = mManager.GetAddrList(cMissingIf, AF_INET, addresses);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(InterfaceManagerTest, AddAddr)
{
    IPAddr addr;

    addr.mIP     = "10.250.0.1";
    addr.mSubnet = "10.250.0.0/24";
    addr.mLabel  = "lo:aost";

    auto err = mManager.AddAddr("lo", addr);

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();

        // Adding the same address again is not an error.
        err = mManager.AddAddr("lo", addr);
        EXPECT_TRUE(err.IsNone()) << err.Message();

        return;
    }

    ExpectPermissionDenied(err, "failed to add address");
}

TEST_F(InterfaceManagerTest, AddAddrUnknownInterface)
{
    IPAddr addr;

    addr.mIP = "10.250.0.1";

    auto err = mManager.AddAddr(cMissingIf, addr);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(InterfaceManagerTest, AddAddrInvalidIP)
{
    IPAddr addr;

    addr.mIP = "bad-ip";

    auto err = mManager.AddAddr("lo", addr);

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(Contains(err, "failed to parse IP address bad-ip")) << err.Message();
}

TEST_F(InterfaceManagerTest, AddAddrInvalidSubnet)
{
    IPAddr addr;

    addr.mIP     = "10.250.0.1";
    addr.mSubnet = "bad-subnet";

    auto err = mManager.AddAddr("lo", addr);

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(Contains(err, "failed to parse subnet CIDR bad-subnet")) << err.Message();
}

TEST_F(InterfaceManagerTest, AddAddrIPv6LabelTooLong)
{
    IPAddr addr;

    addr.mIP     = "fd00::1";
    addr.mSubnet = "fd00::/64";
    addr.mFamily = AF_INET6;
    addr.mLabel  = "label-longer-than-ifnamsiz";

    auto err = mManager.AddAddr("lo", addr);

    EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << err.Message();
}

TEST_F(InterfaceManagerTest, DeleteAddr)
{
    IPAddr addr;

    addr.mIP = "10.250.0.1";

    auto err = mManager.DeleteAddr("lo", addr);

    if (HasNetAdmin()) {
        // There is no such address in the new namespace.
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
        EXPECT_TRUE(Contains(err, "failed to delete address")) << err.Message();

        return;
    }

    ExpectPermissionDenied(err, "failed to delete address");
}

TEST_F(InterfaceManagerTest, DeleteAddrInvalidIP)
{
    IPAddr addr;

    addr.mIP = "bad-ip";

    auto err = mManager.DeleteAddr("lo", addr);

    EXPECT_FALSE(err.IsNone());
    EXPECT_TRUE(Contains(err, "failed to parse IP address bad-ip")) << err.Message();
}

TEST_F(InterfaceManagerTest, SetMasterLinkUnknownInterfaces)
{
    auto err = mManager.SetMasterLink("lo", cMissingIf);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
    EXPECT_TRUE(Contains(err, "master interface not found")) << err.Message();

    err = mManager.SetMasterLink(cMissingIf, "lo");

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
    EXPECT_TRUE(Contains(err, "slave interface not found")) << err.Message();
}

TEST_F(InterfaceManagerTest, SetMasterLink)
{
    if (HasNetAdmin()) {
        ASSERT_TRUE(mManager.CreateLink(cBridgeIf, "bridge").IsNone());
        ASSERT_TRUE(mManager.CreateLink(cDummyIf, "dummy").IsNone());

        auto err = mManager.SetMasterLink(cDummyIf, cBridgeIf);
        ASSERT_TRUE(err.IsNone()) << err.Message();

        sm::networkmanager::LinkInfo info;

        ASSERT_TRUE(mManager.GetLink(cDummyIf, info).IsNone());
        EXPECT_EQ(info.mMaster, cBridgeIf);

        return;
    }

    ExpectPermissionDenied(mManager.SetMasterLink("lo", "lo"), "failed to set master for lo to bridge lo");
}

TEST_F(InterfaceManagerTest, CreateBridge)
{
    auto err = mManager.CreateBridge(cBridgeIf, "10.250.0.1", "10.250.0.0/24");

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();

        sm::networkmanager::LinkInfo info;

        ASSERT_TRUE(mManager.GetLink(cBridgeIf, info).IsNone());
        EXPECT_EQ(info.mKind, sm::networkmanager::LinkKindEnum::eBridge);
        EXPECT_TRUE(info.mUp);

        return;
    }

    ExpectPermissionDenied(err, "failed to add link");
}

TEST_F(InterfaceManagerTest, CreateBridgeInvalidIP)
{
    auto err = mManager.CreateBridge(cBridgeIf, "bad-ip", "10.250.0.0/24");

    if (HasNetAdmin()) {
        // The bridge is created, assigning the address fails.
        EXPECT_TRUE(Contains(err, "failed to parse IP address bad-ip")) << err.Message();

        return;
    }

    ExpectPermissionDenied(err, "failed to add link");
}

TEST_F(InterfaceManagerTest, CreateVlanNotInitialized)
{
    InterfaceManager manager;

    auto err = manager.CreateVlan("aostvl0", 10, "");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(Contains(err, "random generator is not initialized")) << err.Message();
}

TEST_F(InterfaceManagerTest, CreateVlan)
{
    if (HasNetAdmin()) {
        // A new namespace has no default route, so there is no uplink.
        auto err = mManager.CreateVlan("aostvl0", 10, "");

        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
        EXPECT_TRUE(Contains(err, "no master interface found")) << err.Message();

        // Provide an uplink with a default route and a bridge to enslave the VLAN to.
        ASSERT_TRUE(mManager.CreateLink(cDummyIf, "dummy").IsNone());
        ASSERT_TRUE(mManager.ConfigureInstanceInterface(cDummyIf, "10.250.0.2/24", "10.250.0.1", tests::cSelfNetNSPath)
                        .IsNone());
        ASSERT_TRUE(mManager.CreateLink(cBridgeIf, "bridge").IsNone());
    } else if (!HasDefaultRoute()) {
        EXPECT_CALL(mRandom, RandBuffer).Times(0);

        auto err = mManager.CreateVlan("aostvl0", 10, "");

        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
        EXPECT_TRUE(Contains(err, "no master interface found")) << err.Message();

        return;
    }

    // Unknown master is detected before the MAC address is generated.
    auto err = mManager.CreateVlan("aostvl0", 10, cMissingIf);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
    EXPECT_TRUE(Contains(err, "master interface not found")) << err.Message();

    // MAC generation error is propagated.
    EXPECT_CALL(mRandom, RandBuffer).WillOnce(Return(ErrorEnum::eNoMemory));

    err = mManager.CreateVlan("aostvl0", 10, "");

    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << err.Message();

    EXPECT_CALL(mRandom, RandBuffer).WillOnce(Invoke([](Array<uint8_t>& buffer, size_t size) {
        // Same contract as the crypto providers: zero size means the whole buffer.
        auto err = buffer.Resize(size == 0 ? buffer.MaxSize() : size);

        EXPECT_EQ(buffer.Size(), 6u);

        for (size_t i = 0; i < buffer.Size(); ++i) {
            buffer[i] = static_cast<uint8_t>(0xF1 + i);
        }

        return err;
    }));

    if (!HasNetAdmin()) {
        // Generated MAC is accepted, link creation is rejected by the kernel.
        ExpectPermissionDenied(mManager.CreateVlan("aostvl0", 10, "lo"), "failed to add link");

        return;
    }

    err = mManager.CreateVlan("aostvl0", 10, cBridgeIf);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    sm::networkmanager::LinkInfo info;

    ASSERT_TRUE(mManager.GetLink("aostvl0", info).IsNone());
    EXPECT_EQ(info.mKind, sm::networkmanager::LinkKindEnum::eVlan);
    EXPECT_EQ(info.mVlanID, 10u);
    EXPECT_EQ(info.mMaster, cBridgeIf);
    EXPECT_TRUE(info.mUp);

    // The generated MAC is a locally administered unicast address.
    EXPECT_EQ(tests::GetIfHWAddr("aostvl0"), "f2:f2:f3:f4:f5:f6");
}

TEST_F(InterfaceManagerTest, CreateLink)
{
    auto err = mManager.CreateLink(cDummyIf, "dummy");

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();

        sm::networkmanager::LinkInfo info;

        ASSERT_TRUE(mManager.GetLink(cDummyIf, info).IsNone());
        // Kinds not known to LinkKind are reported as unknown.
        EXPECT_EQ(info.mKind, sm::networkmanager::LinkKindEnum::eUnknown);

        return;
    }

    ExpectPermissionDenied(err, "failed to add link");
}

TEST_F(InterfaceManagerTest, CreateVeth)
{
    auto err = mManager.CreateVeth(cVethHost, cVethPeer);

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();

        sm::networkmanager::LinkInfo info;

        ASSERT_TRUE(mManager.GetLink(cVethHost, info).IsNone());
        EXPECT_EQ(info.mKind, sm::networkmanager::LinkKindEnum::eVeth);
        ASSERT_TRUE(mManager.GetLink(cVethPeer, info).IsNone());
        EXPECT_EQ(info.mKind, sm::networkmanager::LinkKindEnum::eVeth);

        return;
    }

    ExpectPermissionDenied(err, "failed to create veth pair");
}

TEST_F(InterfaceManagerTest, CreateVethToNamespace)
{
    auto err = mManager.CreateVethToNamespace(cVethHost, cVethPeer, tests::cSelfNetNSPath, "");

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();

        sm::networkmanager::LinkInfo info;

        ASSERT_TRUE(mManager.GetLink(cVethHost, info).IsNone());
        EXPECT_TRUE(info.mUp);
        EXPECT_TRUE(mManager.GetLink(cVethPeer, info).IsNone());

        return;
    }

    ExpectPermissionDenied(err, "failed to create veth pair into namespace");
}

TEST_F(InterfaceManagerTest, CreateVethToNamespaceWithMaster)
{
    if (HasNetAdmin()) {
        ASSERT_TRUE(mManager.CreateLink(cBridgeIf, "bridge").IsNone());

        auto err = mManager.CreateVethToNamespace(cVethHost, cVethPeer, tests::cSelfNetNSPath, cBridgeIf);
        ASSERT_TRUE(err.IsNone()) << err.Message();

        sm::networkmanager::LinkInfo info;

        ASSERT_TRUE(mManager.GetLink(cVethHost, info).IsNone());
        EXPECT_EQ(info.mMaster, cBridgeIf);

        return;
    }

    ExpectPermissionDenied(mManager.CreateVethToNamespace(cVethHost, cVethPeer, tests::cSelfNetNSPath, "lo"),
        "failed to create veth pair into namespace");
}

TEST_F(InterfaceManagerTest, CreateVethToNamespaceInvalidArguments)
{
    ExpectOpenNetNSFailed(mManager.CreateVethToNamespace(cVethHost, cVethPeer, tests::cMissingNetNSPath, ""));

    auto err = mManager.CreateVethToNamespace(cVethHost, cVethPeer, tests::cSelfNetNSPath, cMissingIf);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
    EXPECT_TRUE(Contains(err, "master interface not found")) << err.Message();
}

TEST_F(InterfaceManagerTest, ConfigureInstanceInterface)
{
    if (HasNetAdmin()) {
        ASSERT_TRUE(mManager.CreateLink(cDummyIf, "dummy").IsNone());

        auto err = mManager.ConfigureInstanceInterface(cDummyIf, "10.250.0.2/24", "10.250.0.1", tests::cSelfNetNSPath);
        ASSERT_TRUE(err.IsNone()) << err.Message();

        EXPECT_NE(tests::GetIfFlags(cDummyIf) & IFF_UP, 0);

        StaticString<cInterfaceLen> uplink;

        ASSERT_TRUE(mManager.GetUplinkInterface(uplink).IsNone());
        EXPECT_EQ(uplink, cDummyIf);

        return;
    }

    ExpectEnterNetNSDenied(
        mManager.ConfigureInstanceInterface("lo", "10.250.0.2/24", "10.250.0.1", tests::cSelfNetNSPath));
}

TEST_F(InterfaceManagerTest, ConfigureInstanceInterfaceInvalidArguments)
{
    auto err = mManager.ConfigureInstanceInterface("lo", "10.250.0.2", "10.250.0.1", tests::cSelfNetNSPath);

    EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << err.Message();

    ExpectOpenNetNSFailed(
        mManager.ConfigureInstanceInterface("lo", "10.250.0.2/24", "10.250.0.1", tests::cMissingNetNSPath));
}

TEST_F(InterfaceManagerTest, ConfigureInstanceInterfaceFailedSteps)
{
    if (!HasNetAdmin()) {
        // Steps are executed only after entering the namespace.
        ExpectEnterNetNSDenied(
            mManager.ConfigureInstanceInterface(cMissingIf, "10.250.0.2/24", "10.250.0.1", tests::cSelfNetNSPath));

        return;
    }

    // Link setup fails.
    auto err = mManager.ConfigureInstanceInterface(cMissingIf, "10.250.0.2/24", "10.250.0.1", tests::cSelfNetNSPath);
    EXPECT_TRUE(Contains(err, "failed to set link up")) << err.Message();

    // Address assignment fails.
    err = mManager.ConfigureInstanceInterface("lo", "bad-ip/24", "10.250.0.1", tests::cSelfNetNSPath);
    EXPECT_TRUE(Contains(err, "failed to parse IP address bad-ip")) << err.Message();

    // Route add fails.
    err = mManager.ConfigureInstanceInterface("lo", "10.250.0.2/24", "bad-gw", tests::cSelfNetNSPath);
    EXPECT_TRUE(Contains(err, "failed to parse gateway: bad-gw")) << err.Message();
}

TEST_F(InterfaceManagerTest, MoveLinkToNamespace)
{
    if (HasNetAdmin()) {
        ASSERT_TRUE(mManager.CreateLink(cDummyIf, "dummy").IsNone());

        // Moving to the namespace the link is already in is a no-op.
        auto err = mManager.MoveLinkToNamespace(cDummyIf, tests::cSelfNetNSPath);
        ASSERT_TRUE(err.IsNone()) << err.Message();
        EXPECT_NE(if_nametoindex(cDummyIf), 0u);

        return;
    }

    ExpectPermissionDenied(
        mManager.MoveLinkToNamespace("lo", tests::cSelfNetNSPath), "failed to move link to namespace");
}

TEST_F(InterfaceManagerTest, MoveLinkToNamespaceInvalidArguments)
{
    ExpectOpenNetNSFailed(mManager.MoveLinkToNamespace("lo", tests::cMissingNetNSPath));

    auto err = mManager.MoveLinkToNamespace(cMissingIf, tests::cSelfNetNSPath);

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(Contains(err, "interface not found")) << err.Message();
}

TEST_F(InterfaceManagerTest, RenameLink)
{
    if (HasNetAdmin()) {
        ASSERT_TRUE(mManager.CreateLink(cDummyIf, "dummy").IsNone());

        auto err = mManager.RenameLink(cDummyIf, "aostdm1", "");
        ASSERT_TRUE(err.IsNone()) << err.Message();
        EXPECT_EQ(if_nametoindex(cDummyIf), 0u);
        EXPECT_NE(if_nametoindex("aostdm1"), 0u);

        err = mManager.RenameLink("aostdm1", cDummyIf, tests::cSelfNetNSPath);
        ASSERT_TRUE(err.IsNone()) << err.Message();
        EXPECT_NE(if_nametoindex(cDummyIf), 0u);

        return;
    }

    ExpectPermissionDenied(mManager.RenameLink("lo", "aostlo0", ""), "failed to rename link");
    ExpectEnterNetNSDenied(mManager.RenameLink("lo", "aostlo0", tests::cSelfNetNSPath));
}

TEST_F(InterfaceManagerTest, RenameLinkInvalidArguments)
{
    auto err = mManager.RenameLink(cMissingIf, "aostdm1", "");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(Contains(err, "interface not found")) << err.Message();

    ExpectOpenNetNSFailed(mManager.RenameLink("lo", "aostlo0", tests::cMissingNetNSPath));
}

TEST_F(InterfaceManagerTest, AddAddress)
{
    auto err = mManager.AddAddress("lo", "10.250.0.3/24", "");

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();

        err = mManager.AddAddress("lo", "10.250.1.3/24", tests::cSelfNetNSPath);
        ASSERT_TRUE(err.IsNone()) << err.Message();

        return;
    }

    ExpectPermissionDenied(err, "failed to add address");
    ExpectEnterNetNSDenied(mManager.AddAddress("lo", "10.250.1.3/24", tests::cSelfNetNSPath));
}

TEST_F(InterfaceManagerTest, AddAddressInvalidArguments)
{
    auto err = mManager.AddAddress("lo", "10.250.0.3", "");

    EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << err.Message();

    err = mManager.AddAddress(cMissingIf, "10.250.0.3/24", "");

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();

    ExpectOpenNetNSFailed(mManager.AddAddress("lo", "10.250.0.3/24", tests::cMissingNetNSPath));
}

TEST_F(InterfaceManagerTest, AddRoute)
{
    if (HasNetAdmin()) {
        ASSERT_TRUE(mManager.CreateLink(cDummyIf, "dummy").IsNone());
        ASSERT_TRUE(mManager.SetupLink(cDummyIf).IsNone());
        ASSERT_TRUE(mManager.AddAddress(cDummyIf, "10.250.0.2/24", "").IsNone());

        auto err = mManager.AddRoute("10.251.0.0/16", "10.250.0.1", "");
        ASSERT_TRUE(err.IsNone()) << err.Message();

        err = mManager.AddRoute("10.252.0.0/16", "10.250.0.1", tests::cSelfNetNSPath);
        ASSERT_TRUE(err.IsNone()) << err.Message();

        std::vector<RouteInfo> routes;

        ASSERT_TRUE(GetRouteList(routes).IsNone());
        EXPECT_TRUE(std::any_of(routes.begin(), routes.end(), [](const RouteInfo& route) {
            return route.mDestination == "10.251.0.0/16" && route.mGateway == "10.250.0.1";
        }));

        return;
    }

    ExpectPermissionDenied(mManager.AddRoute("10.251.0.0/16", "10.250.0.1", ""), "failed to add route");
    ExpectEnterNetNSDenied(mManager.AddRoute("10.251.0.0/16", "10.250.0.1", tests::cSelfNetNSPath));
}

TEST_F(InterfaceManagerTest, AddRouteInvalidArguments)
{
    auto err = mManager.AddRoute("bad-dst", "10.250.0.1", "");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(Contains(err, "failed to parse destination: bad-dst")) << err.Message();

    err = mManager.AddRoute("10.251.0.0/16", "bad-gw", "");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(Contains(err, "failed to parse gateway: bad-gw")) << err.Message();

    ExpectOpenNetNSFailed(mManager.AddRoute("10.251.0.0/16", "10.250.0.1", tests::cMissingNetNSPath));
}

TEST_F(InterfaceManagerTest, SetHairpin)
{
    if (HasNetAdmin()) {
        ASSERT_TRUE(mManager.CreateLink(cBridgeIf, "bridge").IsNone());
        ASSERT_TRUE(mManager.CreateVeth(cVethHost, cVethPeer).IsNone());
        ASSERT_TRUE(mManager.SetMasterLink(cVethHost, cBridgeIf).IsNone());

        // sysfs of the private namespace isn't mounted: the brport attributes of the new link are not visible.
        auto err = mManager.SetHairpin(cVethHost, true);

        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
        EXPECT_TRUE(Contains(err, "failed to open /sys/class/net/aostvh0/brport/hairpin_mode")) << err.Message();

        return;
    }

    // Not a bridge port.
    auto err = mManager.SetHairpin("lo", true);

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(Contains(err, "failed to open /sys/class/net/lo/brport/hairpin_mode")) << err.Message();
}

TEST_F(InterfaceManagerTest, SetHairpinUnknownInterface)
{
    auto err = mManager.SetHairpin(cMissingIf, false);

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
    EXPECT_TRUE(Contains(err, "failed to open")) << err.Message();
}

} // namespace aos::common::network
