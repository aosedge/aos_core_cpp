/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <map>
#include <string>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <sm/networkmanager/firewall.hpp>

#include <sm/tests/mocks/firewallbackendmock.hpp>

#include "stubs/firewallbackend.hpp"

using namespace aos;
using namespace aos::sm::nftables;
using namespace aos::sm::networkmanager;

namespace {

InstanceFirewallParams MakeParams(const char* ip, const char* subnet, bool allowPublic = true)
{
    InstanceFirewallParams params;

    params.mIP          = ip;
    params.mSubnet      = subnet;
    params.mAllowPublic = allowPublic;

    return params;
}

void Expose(InstanceFirewallParams& params, const char* port = "7410", const char* proto = "udp")
{
    ASSERT_TRUE(params.mInput.PushBack({port, proto}).IsNone());
}

void Allow(InstanceFirewallParams& params, const char* ip, const char* port = "7410", const char* proto = "udp")
{
    ASSERT_TRUE(params.mOutput.PushBack({ip, port, proto, params.mIP}).IsNone());
}

using Backend = aos::sm::networkmanager::tests::FirewallBackend;

// Instance parameters producing every kind of rule: same network, exposed ports and allowed connections.
InstanceFirewallParams MakeRichParams(const char* ip)
{
    auto params = MakeParams(ip, "172.18.0.0/16", false);

    Expose(params);
    Allow(params, "172.17.0.3");

    return params;
}

std::map<std::string, size_t> Snapshot(const Backend& backend)
{
    std::map<std::string, size_t> result;

    for (const auto& [chain, rules] : backend.mState.mChains) {
        result[chain] = rules.size();
    }

    return result;
}

// Makes each rule addition of the operation fail in turn until the operation succeeds. Checks that every failed
// operation leaves the committed rules untouched and returns the number of failed attempts.
template <typename Op>
size_t FailEachRuleAddition(Backend& backend, Op operation)
{
    size_t failures = 0;

    for (size_t i = 0; i < 500; ++i) {
        const auto before = Snapshot(backend);

        backend.mFailAddAt = backend.mAddCalls + i;

        const auto err = operation();

        backend.mFailAddAt = static_cast<size_t>(-1);

        if (err.IsNone()) {
            return failures;
        }

        EXPECT_EQ(Snapshot(backend), before) << "attempt " << i;

        ++failures;
    }

    ADD_FAILURE() << "operation never succeeded";

    return failures;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class FirewallTest : public testing::Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        ASSERT_TRUE(mFirewall.Init(mBackend).IsNone());
        ASSERT_TRUE(mFirewall.Start().IsNone());
    }

    void AddPair(bool receiverFirst = false)
    {
        if (receiverFirst) {
            ASSERT_TRUE(mFirewall.AddInstance("b", mB).IsNone());
        }

        ASSERT_TRUE(mFirewall.AddInstance("a", mA).IsNone());

        if (!receiverFirst) {
            ASSERT_TRUE(mFirewall.AddInstance("b", mB).IsNone());
        }
    }

    aos::sm::networkmanager::tests::FirewallBackend mBackend;
    Firewall                                        mFirewall;
    InstanceFirewallParams                          mA = MakeParams("172.18.0.3", "172.18.0.0/16");
    InstanceFirewallParams                          mB = MakeParams("172.17.0.3", "172.17.0.0/16");
    // Used by TEST_F-generated subclasses.
    // cppcheck-suppress unusedStructMember
    aos::sm::networkmanager::tests::Packet mPacket {"172.18.0.3", "172.17.0.3"};
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(FirewallTest, SkeletonKeepsDefaultDropAndOrdersBothChecksBeforeAccept)
{
    EXPECT_EQ(mBackend.mState.mPolicies.at("forward"), FWActionEnum::eDrop);
    const auto& rules = mBackend.mState.mChains.at("forward");

    ASSERT_EQ(rules.size(), 5U);
    EXPECT_EQ(rules[2].mRule.mJumpTarget, "egress");
    EXPECT_EQ(rules[3].mRule.mJumpTarget, "ingress");
    EXPECT_EQ(rules[4].mRule.mJumpTarget, "accepted");
    EXPECT_FALSE(mBackend.Accepts(mPacket));
}

TEST_F(FirewallTest, ExposedPortWithoutAllowConnectionIsDeniedInBothCreationOrders)
{
    Expose(mB);
    AddPair();

    EXPECT_FALSE(mBackend.Accepts(mPacket));

    ASSERT_TRUE(mFirewall.RemoveInstance("a").IsNone());
    ASSERT_TRUE(mFirewall.RemoveInstance("b").IsNone());
    AddPair(true);

    EXPECT_FALSE(mBackend.Accepts(mPacket));
}

TEST_F(FirewallTest, AllowConnectionAndExposedPortPermitBothCreationOrders)
{
    Expose(mB);
    Allow(mA, mB.mIP.CStr());
    AddPair();

    EXPECT_TRUE(mBackend.Accepts(mPacket));

    ASSERT_TRUE(mFirewall.UpdateInstance("a", mA).IsNone());

    EXPECT_TRUE(mBackend.Accepts(mPacket));

    ASSERT_TRUE(mFirewall.UpdateInstance("b", mB).IsNone());

    EXPECT_TRUE(mBackend.Accepts(mPacket));
}

TEST_F(FirewallTest, AllowConnectionDoesNotBypassReceiverExposedPorts)
{
    Allow(mA, mB.mIP.CStr());
    AddPair();

    EXPECT_FALSE(mBackend.Accepts(mPacket));

    Expose(mB);
    ASSERT_TRUE(mFirewall.UpdateInstance("b", mB).IsNone());

    EXPECT_TRUE(mBackend.Accepts(mPacket));
}

TEST_F(FirewallTest, SameNetworkIsUnrestrictedWithoutExposedPortsOrAllowConnections)
{
    mB              = MakeParams("172.18.0.4", "172.18.0.0/16", false);
    mA.mAllowPublic = false;
    AddPair();

    for (const auto* proto : {"udp", "tcp", "icmp"}) {
        EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), mB.mIP.CStr(), proto, 65000}));
        EXPECT_TRUE(mBackend.Accepts({mB.mIP.CStr(), mA.mIP.CStr(), proto, 65000}));
    }
}

TEST_F(FirewallTest, PublicAccessDoesNotAuthorizeAnyReservedAosNetwork)
{
    ASSERT_TRUE(mFirewall.AddInstance("a", mA).IsNone());

    for (int octet = 17; octet <= 31; ++octet) {
        if (octet == 18) {
            continue;
        }

        EXPECT_FALSE(mBackend.Accepts({mA.mIP.CStr(), "172." + std::to_string(octet) + ".0.9"}));
    }

    EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), "8.8.8.8", "udp", 53}));
    EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), "192.168.1.10", "tcp", 443}));
    EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), "10.0.0.20", "tcp", 443}));
}

TEST_F(FirewallTest, DenyPublicKeepsExplicitConnectionAndSameNetworkWorking)
{
    mA.mAllowPublic = false;
    Expose(mB);
    Allow(mA, mB.mIP.CStr());
    AddPair();

    EXPECT_TRUE(mBackend.Accepts(mPacket));
    EXPECT_FALSE(mBackend.Accepts({mA.mIP.CStr(), "8.8.8.8"}));
    EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), "172.18.0.99", "tcp", 12}));
}

TEST_F(FirewallTest, RemoteNodesCheckTheirOwnSourceAndDestination)
{
    aos::sm::networkmanager::tests::FirewallBackend remoteBackend;

    Firewall remote;

    ASSERT_TRUE(remote.Init(remoteBackend).IsNone());
    ASSERT_TRUE(remote.Start().IsNone());
    ASSERT_TRUE(mFirewall.AddInstance("a", mA).IsNone());
    Expose(mB);
    ASSERT_TRUE(remote.AddInstance("b", mB).IsNone());

    EXPECT_FALSE(mBackend.Accepts(mPacket));
    EXPECT_TRUE(remoteBackend.Accepts(mPacket));

    Allow(mA, mB.mIP.CStr());
    ASSERT_TRUE(mFirewall.UpdateInstance("a", mA).IsNone());

    EXPECT_TRUE(mBackend.Accepts(mPacket) && remoteBackend.Accepts(mPacket));

    mB.mInput.Clear();
    ASSERT_TRUE(remote.UpdateInstance("b", mB).IsNone());

    EXPECT_FALSE(mBackend.Accepts(mPacket) && remoteBackend.Accepts(mPacket));
}

TEST_F(FirewallTest, ReplyTrafficIsAllowedButNewReverseConnectionNeedsPermission)
{
    Expose(mB);
    Expose(mA);
    Allow(mA, mB.mIP.CStr());
    AddPair();

    EXPECT_TRUE(mBackend.Accepts(mPacket));
    EXPECT_FALSE(mBackend.Accepts({mB.mIP.CStr(), mA.mIP.CStr()}));
    EXPECT_TRUE(mBackend.Accepts({mB.mIP.CStr(), mA.mIP.CStr(), "udp", 56000, "established"}));
    EXPECT_FALSE(mBackend.Accepts({mA.mIP.CStr(), mB.mIP.CStr(), "udp", 7410, "invalid"}));
}

TEST_F(FirewallTest, PortRangesAndProtocolsRestrictBothDirections)
{
    Expose(mB, "7410:7449");
    Allow(mA, mB.mIP.CStr(), "7410:7449");
    AddPair();

    for (uint16_t port : {7410, 7425, 7449}) {
        EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), mB.mIP.CStr(), "udp", port}));
    }

    for (uint16_t port : {7409, 7450}) {
        EXPECT_FALSE(mBackend.Accepts({mA.mIP.CStr(), mB.mIP.CStr(), "udp", port}));
    }

    EXPECT_FALSE(mBackend.Accepts({mA.mIP.CStr(), mB.mIP.CStr(), "tcp", 7410}));
}

TEST_F(FirewallTest, MissingProtocolDefaultsToTcp)
{
    Expose(mB, "8080", "");
    Allow(mA, mB.mIP.CStr(), "8080", "");
    AddPair();

    EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), mB.mIP.CStr(), "tcp", 8080}));
    EXPECT_FALSE(mBackend.Accepts({mA.mIP.CStr(), mB.mIP.CStr(), "udp", 8080}));
}

TEST_F(FirewallTest, RemovingPermissionBlocksNewConnections)
{
    Expose(mB);
    Allow(mA, mB.mIP.CStr());
    AddPair();

    EXPECT_TRUE(mBackend.Accepts(mPacket));

    mA.mOutput.Clear();
    ASSERT_TRUE(mFirewall.UpdateInstance("a", mA).IsNone());

    EXPECT_FALSE(mBackend.Accepts(mPacket));
}

TEST_F(FirewallTest, AddressUpdateRemovesOldDispatchAndAcceptRules)
{
    Expose(mB);
    Allow(mA, mB.mIP.CStr());
    AddPair();
    mA.mIP = "172.18.0.7";
    ASSERT_TRUE(mFirewall.UpdateInstance("a", mA).IsNone());

    EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), mB.mIP.CStr()}));
    EXPECT_FALSE(mBackend.Accepts({"172.18.0.3", "8.8.8.8"}));

    for (const auto& entry : mBackend.mState.mChains.at("accepted")) {
        EXPECT_NE(entry.mRule.mSrcAddr, "172.18.0.3");
    }
}

TEST_F(FirewallTest, RemoveInstanceRemovesBothChainsAndPublicAccess)
{
    ASSERT_TRUE(mFirewall.AddInstance("a", mA).IsNone());
    ASSERT_TRUE(mFirewall.RemoveInstance("a").IsNone());

    EXPECT_EQ(mBackend.mState.mChains.count("instance_a"), 0U);
    EXPECT_EQ(mBackend.mState.mChains.count("instance_a_out"), 0U);
    EXPECT_FALSE(mBackend.Accepts({mA.mIP.CStr(), "8.8.8.8"}));
    const auto commits = mBackend.mCommits;
    ASSERT_TRUE(mFirewall.RemoveInstance("a").IsNone());

    EXPECT_EQ(mBackend.mCommits, commits);
}

TEST_F(FirewallTest, RestartAdoptsRulesWithoutRewritingAndSupportsRemoval)
{
    Expose(mB, "7410:7449");
    Allow(mA, mB.mIP.CStr(), "7410:7449");
    AddPair();

    Firewall restarted;

    ASSERT_TRUE(restarted.Init(mBackend).IsNone());
    const auto commits = mBackend.mCommits;

    ASSERT_TRUE(restarted.Start().IsNone());

    EXPECT_EQ(mBackend.mCommits, commits);
    EXPECT_TRUE(mBackend.Accepts(mPacket));
    EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), "8.8.8.8"}));
    EXPECT_FALSE(mBackend.Accepts({mB.mIP.CStr(), mA.mIP.CStr()}));

    ASSERT_TRUE(restarted.RemoveInstance("a").IsNone());

    EXPECT_FALSE(mBackend.Accepts({mA.mIP.CStr(), "8.8.8.8"}));
}

TEST_F(FirewallTest, StopKeepsDefaultDropAndRemovesInstanceAndNatRules)
{
    AddPair();
    ASSERT_TRUE(mFirewall.AddMasquerade("172.18.0.0/16", "eth0").IsNone());
    ASSERT_TRUE(mFirewall.Stop().IsNone());

    EXPECT_EQ(mBackend.mState.mPolicies.at("forward"), FWActionEnum::eDrop);
    EXPECT_TRUE(mBackend.mState.mChains.at("postrouting").empty());
    EXPECT_FALSE(mBackend.Accepts(mPacket));

    ASSERT_TRUE(mFirewall.Stop().IsNone());
}

TEST_F(FirewallTest, BatchStagesUntilSingleAtomicCommit)
{
    const auto commits = mBackend.mCommits;
    ASSERT_TRUE(mFirewall.BeginBatch().IsNone());
    Expose(mB);
    Allow(mA, mB.mIP.CStr());
    AddPair();

    EXPECT_FALSE(mBackend.Accepts(mPacket));
    EXPECT_EQ(mBackend.mCommits, commits);

    ASSERT_TRUE(mFirewall.FlushBatch().IsNone());

    EXPECT_EQ(mBackend.mCommits, commits + 1);
    EXPECT_TRUE(mBackend.Accepts(mPacket));

    ASSERT_TRUE(mFirewall.Revert().IsNone());

    EXPECT_FALSE(mBackend.Accepts(mPacket));
}

TEST_F(FirewallTest, BatchRemovalIsDeferredUntilFlush)
{
    Expose(mB);
    Allow(mA, mB.mIP.CStr());
    AddPair();

    const auto commits = mBackend.mCommits;
    ASSERT_TRUE(mFirewall.BeginBatch().IsNone());
    ASSERT_TRUE(mFirewall.RemoveInstance("b").IsNone());

    EXPECT_TRUE(mBackend.Accepts(mPacket));
    EXPECT_EQ(mBackend.mCommits, commits);

    ASSERT_TRUE(mFirewall.FlushBatch().IsNone());

    EXPECT_EQ(mBackend.mCommits, commits + 1);
    EXPECT_FALSE(mBackend.mState.mChains.count("instance_b"));
    EXPECT_FALSE(mBackend.mState.mChains.count("instance_b_out"));
}

TEST_F(FirewallTest, FailedUpdateOrBatchKeepsPreviouslyInstalledRules)
{
    Expose(mB);
    Allow(mA, mB.mIP.CStr());
    AddPair();
    mA.mOutput.Clear();
    mBackend.mFailCommit = true;

    EXPECT_FALSE(mFirewall.UpdateInstance("a", mA).IsNone());
    EXPECT_TRUE(mBackend.Accepts(mPacket));

    ASSERT_TRUE(mFirewall.BeginBatch().IsNone());
    ASSERT_TRUE(mFirewall.RemoveInstance("a").IsNone());

    EXPECT_FALSE(mFirewall.FlushBatch().IsNone());

    mBackend.mFailCommit = false;
    ASSERT_TRUE(mFirewall.Revert().IsNone());

    EXPECT_TRUE(mBackend.Accepts(mPacket));

    ASSERT_TRUE(mFirewall.UpdateInstance("a", mA).IsNone());

    EXPECT_FALSE(mBackend.Accepts(mPacket));
}

TEST_F(FirewallTest, AbortBatchDoesNotChangeInstalledRules)
{
    ASSERT_TRUE(mFirewall.BeginBatch().IsNone());
    ASSERT_TRUE(mFirewall.AddInstance("a", mA).IsNone());
    ASSERT_TRUE(mFirewall.AbortBatch().IsNone());
    ASSERT_TRUE(mFirewall.FlushBatch().IsNone());
    ASSERT_TRUE(mFirewall.Revert().IsNone());

    EXPECT_FALSE(mBackend.Accepts({mA.mIP.CStr(), "8.8.8.8"}));
}

TEST_F(FirewallTest, RemoveOrphansAfterRestartKeepsKnownInstanceAndMasquerade)
{
    AddPair();
    ASSERT_TRUE(mFirewall.AddMasquerade("172.18.0.0/16", "eth0").IsNone());
    ASSERT_TRUE(mFirewall.AddMasquerade("172.17.0.0/16", "eth0").IsNone());

    StaticArray<StaticString<cIDLen>, 1> known;

    known.PushBack("a");

    StaticArray<MasqueradeParams, 1> nat;

    nat.PushBack({"172.18.0.0/16", "eth0"});

    Firewall restarted;

    ASSERT_TRUE(restarted.Init(mBackend).IsNone());
    ASSERT_TRUE(restarted.Start().IsNone());
    ASSERT_TRUE(restarted.RemoveOrphans(known, nat).IsNone());

    EXPECT_EQ(mBackend.mState.mChains.count("instance_b"), 0U);
    EXPECT_EQ(mBackend.mState.mChains.count("instance_b_out"), 0U);
    EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), "8.8.8.8"}));
    EXPECT_FALSE(mBackend.Accepts({mB.mIP.CStr(), "8.8.8.8"}));
    ASSERT_EQ(mBackend.mState.mChains.at("postrouting").size(), 1U);
    const auto commits = mBackend.mCommits;

    ASSERT_TRUE(restarted.AddMasquerade("172.18.0.0/16", "eth0").IsNone());

    EXPECT_EQ(mBackend.mCommits, commits);
}

TEST_F(FirewallTest, MasqueradeUsesPositiveUplinkMatchAndCanBeRemoved)
{
    ASSERT_TRUE(mFirewall.AddMasquerade("172.18.0.0/16", "eth0").IsNone());
    const auto& rule = mBackend.mState.mChains.at("postrouting").front().mRule;

    EXPECT_EQ(rule.mOIFName, "eth0");
    EXPECT_FALSE(rule.mOIFNeg);

    ASSERT_TRUE(mFirewall.RemoveMasquerade("172.18.0.0/16", "eth0").IsNone());

    EXPECT_TRUE(mBackend.mState.mChains.at("postrouting").empty());

    ASSERT_TRUE(mFirewall.RemoveMasquerade("172.18.0.0/16", "eth0").IsNone());
}

TEST_F(FirewallTest, InvalidPortsAndProtocolsAreRejectedWithoutInstallingRules)
{
    for (const auto* port : {"", "0", "65536", "abc", "10:5", ":5", "5:", "1:2:3"}) {
        mA.mInput.Clear();
        Expose(mA, port);

        EXPECT_FALSE(mFirewall.AddInstance("a", mA).IsNone()) << port;
        EXPECT_EQ(mBackend.mState.mChains.count("instance_a"), 0U);
    }

    mA.mInput.Clear();
    Expose(mA, "80", "sctp");

    EXPECT_FALSE(mFirewall.AddInstance("a", mA).IsNone());

    mA.mInput.Clear();

    for (const auto* port : {"", "0", "65536", "10:5"}) {
        mA.mOutput.Clear();
        Allow(mA, mB.mIP.CStr(), port);

        EXPECT_FALSE(mFirewall.AddInstance("a", mA).IsNone());
    }

    mA.mOutput.Clear();
    Allow(mA, "");

    EXPECT_FALSE(mFirewall.AddInstance("a", mA).IsNone());

    mA.mOutput.Clear();
    Allow(mA, mB.mIP.CStr(), "80", "sctp");

    EXPECT_FALSE(mFirewall.AddInstance("a", mA).IsNone());
}

TEST_F(FirewallTest, EmptyIPIsRejectedForAddAndUpdate)
{
    mA.mIP.Clear();

    EXPECT_FALSE(mFirewall.AddInstance("a", mA).IsNone());
    EXPECT_FALSE(mFirewall.UpdateInstance("a", mA).IsNone());
}

TEST_F(FirewallTest, BackendFailuresArePropagatedWithoutChangingLiveRules)
{
    mBackend.mFailAdd = true;

    EXPECT_FALSE(mFirewall.AddInstance("a", mA).IsNone());

    mBackend.mFailAdd = false;
    ASSERT_TRUE(mFirewall.AddInstance("a", mA).IsNone());
    mBackend.mFailList = "ingress";

    EXPECT_FALSE(mFirewall.UpdateInstance("a", mA).IsNone());
    EXPECT_TRUE(mBackend.Accepts({mA.mIP.CStr(), "8.8.8.8"}));
}

TEST(FirewallLifecycleTest, StopBeforeStartIsIdempotent)
{
    aos::sm::networkmanager::tests::FirewallBackend backend;

    Firewall firewall;

    ASSERT_TRUE(firewall.Init(backend).IsNone());

    EXPECT_TRUE(firewall.Stop().IsNone());
    EXPECT_TRUE(firewall.Stop().IsNone());
}

TEST_F(FirewallTest, BatchCommitKeepsNewAndExistingDispatchHandlesCached)
{
    ASSERT_TRUE(mFirewall.AddInstance("existing", MakeParams("172.19.0.3", "172.19.0.0/16")).IsNone());
    const auto lists   = mBackend.mLists;
    const auto commits = mBackend.mCommits;
    ASSERT_TRUE(mFirewall.BeginBatch().IsNone());
    AddPair();
    ASSERT_TRUE(mFirewall.FlushBatch().IsNone());

    EXPECT_EQ(mBackend.mCommits, commits + 1);
    EXPECT_EQ(mBackend.mLists, lists);

    ASSERT_TRUE(mFirewall.RemoveInstance("a").IsNone());
    ASSERT_TRUE(mFirewall.RemoveInstance("b").IsNone());
    ASSERT_TRUE(mFirewall.RemoveInstance("existing").IsNone());

    EXPECT_EQ(mBackend.mLists, lists);
}

TEST_F(FirewallTest, BatchRevertListsEachDispatchChainOnceAndKeepsOtherInstances)
{
    ASSERT_TRUE(mFirewall.AddInstance("existing", MakeParams("172.19.0.3", "172.19.0.0/16")).IsNone());
    ASSERT_TRUE(mFirewall.BeginBatch().IsNone());
    AddPair();
    ASSERT_TRUE(mFirewall.FlushBatch().IsNone());
    const auto lists   = mBackend.mLists;
    const auto commits = mBackend.mCommits;
    ASSERT_TRUE(mFirewall.Revert().IsNone());

    EXPECT_EQ(mBackend.mCommits, commits + 1);
    EXPECT_EQ(mBackend.mLists, lists + 3);
    EXPECT_EQ(mBackend.mState.mChains.count("instance_a"), 0U);
    EXPECT_EQ(mBackend.mState.mChains.count("instance_a_out"), 0U);
    EXPECT_EQ(mBackend.mState.mChains.count("instance_b"), 0U);
    EXPECT_EQ(mBackend.mState.mChains.count("instance_b_out"), 0U);
    EXPECT_TRUE(mBackend.Accepts({"172.19.0.3", "8.8.8.8"}));

    ASSERT_TRUE(mFirewall.RemoveInstance("existing").IsNone());

    EXPECT_EQ(mBackend.mLists, lists + 3);
}

/***********************************************************************************************************************
 * Failure injection
 **********************************************************************************************************************/

TEST_F(FirewallTest, AddInstanceFailsOnEveryRuleAdditionWithoutChangingLiveRules)
{
    const auto params = MakeRichParams("172.18.0.3");

    const auto failures = FailEachRuleAddition(mBackend, [&] { return mFirewall.AddInstance("x", params); });

    EXPECT_GT(failures, 15U);
    EXPECT_EQ(mBackend.mState.mChains.count("instance_x"), 1U);
}

TEST_F(FirewallTest, UpdateInstanceFailsOnEveryRuleAdditionWithoutChangingLiveRules)
{
    const auto params = MakeRichParams("172.18.0.3");

    ASSERT_TRUE(mFirewall.AddInstance("x", params).IsNone());

    const auto failures = FailEachRuleAddition(mBackend, [&] { return mFirewall.UpdateInstance("x", params); });

    EXPECT_GT(failures, 15U);
    EXPECT_EQ(mBackend.mState.mChains.count("instance_x"), 1U);
}

TEST_F(FirewallTest, BatchedAddInstanceFailsOnEveryRuleAddition)
{
    const auto params = MakeRichParams("172.18.0.3");

    ASSERT_TRUE(mFirewall.BeginBatch().IsNone());

    const auto failures = FailEachRuleAddition(mBackend, [&] { return mFirewall.AddInstance("x", params); });

    EXPECT_GT(failures, 15U);

    ASSERT_TRUE(mFirewall.FlushBatch().IsNone());
}

TEST_F(FirewallTest, StartFailsOnEverySkeletonRuleAdditionWithoutCreatingTable)
{
    Backend  backend;
    Firewall firewall;

    ASSERT_TRUE(firewall.Init(backend).IsNone());

    const auto failures = FailEachRuleAddition(backend, [&] { return firewall.Start(); });

    EXPECT_EQ(failures, 5U);
    EXPECT_EQ(backend.mState.mChains.count("forward"), 1U);
}

TEST_F(FirewallTest, StartFailsIfSkeletonCommitFails)
{
    Backend  backend;
    Firewall firewall;

    ASSERT_TRUE(firewall.Init(backend).IsNone());

    backend.mFailCommit = true;

    EXPECT_FALSE(firewall.Start().IsNone());
    EXPECT_TRUE(backend.mState.mChains.empty());
}

TEST_F(FirewallTest, AddInstanceFailsIfCommitFails)
{
    mBackend.mFailCommit = true;

    EXPECT_FALSE(mFirewall.AddInstance("a", mA).IsNone());

    mBackend.mFailCommit = false;

    EXPECT_EQ(mBackend.mState.mChains.count("instance_a"), 0U);
    EXPECT_TRUE(mFirewall.AddInstance("a", mA).IsNone());
}

TEST_F(FirewallTest, RemoveInstanceFailsIfCommitFails)
{
    AddPair();

    mBackend.mFailCommit = true;

    EXPECT_FALSE(mFirewall.RemoveInstance("a").IsNone());

    mBackend.mFailCommit = false;

    EXPECT_EQ(mBackend.mState.mChains.count("instance_a"), 1U);
    EXPECT_TRUE(mFirewall.RemoveInstance("a").IsNone());
}

TEST_F(FirewallTest, RemoveInstanceFailsIfDispatchChainListFails)
{
    AddPair();

    // Restart drops cached dispatch handles, so removal has to look the rules up.
    ASSERT_TRUE(mFirewall.Start().IsNone());

    for (const auto* chain : {"ingress", "egress", "accepted"}) {
        mBackend.mFailList = chain;

        EXPECT_FALSE(mFirewall.RemoveInstance("a").IsNone()) << chain;
        EXPECT_FALSE(mFirewall.UpdateInstance("a", mA).IsNone()) << chain;
    }

    mBackend.mFailList.clear();

    EXPECT_EQ(mBackend.mState.mChains.count("instance_a"), 1U);
    EXPECT_TRUE(mFirewall.RemoveInstance("a").IsNone());
    EXPECT_EQ(mBackend.mState.mChains.count("instance_a"), 0U);
}

TEST_F(FirewallTest, RemoveUnknownInstanceIsNoOpAndUpdateReportsNotFound)
{
    const auto before = Snapshot(mBackend);

    EXPECT_TRUE(mFirewall.RemoveInstance("unknown").IsNone());
    EXPECT_TRUE(mFirewall.UpdateInstance("unknown", mA).Is(ErrorEnum::eNotFound));
    EXPECT_EQ(Snapshot(mBackend), before);
}

TEST_F(FirewallTest, RevertFailsIfListFailsOrCommitFails)
{
    ASSERT_TRUE(mFirewall.BeginBatch().IsNone());
    ASSERT_TRUE(mFirewall.AddInstance("a", mA).IsNone());
    ASSERT_TRUE(mFirewall.FlushBatch().IsNone());

    for (const auto* chain : {"ingress", "egress", "accepted"}) {
        // Revert consumes the batch state, so create a new batch for each attempt.
        ASSERT_TRUE(mFirewall.RemoveInstance("a").IsNone());
        ASSERT_TRUE(mFirewall.BeginBatch().IsNone());
        ASSERT_TRUE(mFirewall.AddInstance("a", mA).IsNone());
        ASSERT_TRUE(mFirewall.FlushBatch().IsNone());

        mBackend.mFailList = chain;

        EXPECT_FALSE(mFirewall.Revert().IsNone()) << chain;

        mBackend.mFailList.clear();
    }

    ASSERT_TRUE(mFirewall.RemoveInstance("a").IsNone());
    ASSERT_TRUE(mFirewall.BeginBatch().IsNone());
    ASSERT_TRUE(mFirewall.AddInstance("a", mA).IsNone());
    ASSERT_TRUE(mFirewall.FlushBatch().IsNone());

    mBackend.mFailCommit = true;

    EXPECT_FALSE(mFirewall.Revert().IsNone());

    mBackend.mFailCommit = false;

    EXPECT_EQ(mBackend.mState.mChains.count("instance_a"), 1U);
}

TEST_F(FirewallTest, MasqueradeFailuresArePropagated)
{
    mBackend.mFailAdd = true;

    EXPECT_FALSE(mFirewall.AddMasquerade("172.18.0.0/16", "eth0").IsNone());

    mBackend.mFailAdd    = false;
    mBackend.mFailCommit = true;

    EXPECT_FALSE(mFirewall.AddMasquerade("172.18.0.0/16", "eth0").IsNone());

    mBackend.mFailCommit = false;

    // Failed additions are not remembered, so the successful one is committed.
    const auto commits = mBackend.mCommits;

    ASSERT_TRUE(mFirewall.AddMasquerade("172.18.0.0/16", "eth0").IsNone());
    EXPECT_EQ(mBackend.mCommits, commits + 1);

    mBackend.mFailList = "postrouting";

    EXPECT_FALSE(mFirewall.RemoveMasquerade("172.18.0.0/16", "eth0").IsNone());

    mBackend.mFailList.clear();
    mBackend.mFailCommit = true;

    EXPECT_FALSE(mFirewall.RemoveMasquerade("172.18.0.0/16", "eth0").IsNone());

    mBackend.mFailCommit = false;

    EXPECT_EQ(mBackend.mState.mChains.at("postrouting").size(), 1U);
    EXPECT_TRUE(mFirewall.RemoveMasquerade("172.18.0.0/16", "eth0").IsNone());
    EXPECT_TRUE(mBackend.mState.mChains.at("postrouting").empty());
}

TEST_F(FirewallTest, StopFailsIfReconcileFails)
{
    AddPair();
    ASSERT_TRUE(mFirewall.AddMasquerade("172.18.0.0/16", "eth0").IsNone());

    mBackend.mFailList = "postrouting";

    EXPECT_FALSE(mFirewall.Stop().IsNone());

    mBackend.mFailList.clear();
    mBackend.mFailCommit = true;

    EXPECT_FALSE(mFirewall.Stop().IsNone());

    mBackend.mFailCommit = false;

    // Restart drops cached dispatch handles so reconcile has to look the rules up.
    ASSERT_TRUE(mFirewall.Start().IsNone());

    mBackend.mFailList = "egress";

    EXPECT_FALSE(mFirewall.Stop().IsNone());

    mBackend.mFailList.clear();

    EXPECT_TRUE(mFirewall.Stop().IsNone());
    EXPECT_EQ(mBackend.mState.mChains.count("instance_a"), 0U);
}

TEST_F(FirewallTest, StopWithNothingToRemoveDoesNotCommit)
{
    const auto commits = mBackend.mCommits;

    EXPECT_TRUE(mFirewall.Stop().IsNone());
    EXPECT_EQ(mBackend.mCommits, commits);
}

TEST_F(FirewallTest, RemoveOrphansIgnoresMissingTable)
{
    Backend  backend;
    Firewall firewall;

    ASSERT_TRUE(firewall.Init(backend).IsNone());

    StaticArray<StaticString<cIDLen>, 1> known;
    StaticArray<MasqueradeParams, 1>     nat;

    EXPECT_TRUE(firewall.RemoveOrphans(known, nat).IsNone());
    EXPECT_EQ(backend.mCommits, 0U);
}

TEST_F(FirewallTest, RemoveOrphansWithNothingOrphanedDoesNotCommit)
{
    AddPair();
    ASSERT_TRUE(mFirewall.AddMasquerade("172.18.0.0/16", "eth0").IsNone());

    // Non-masquerade rules in the postrouting chain are ignored.
    FWListedRule other;

    other.mRule.mAction = FWActionEnum::eAccept;
    other.mHandle       = 1000;

    mBackend.mState.mChains.at("postrouting").push_back(other);

    StaticArray<StaticString<cIDLen>, 2> known;

    known.PushBack("a");
    known.PushBack("b");

    StaticArray<MasqueradeParams, 1> nat;

    nat.PushBack({"172.18.0.0/16", "eth0"});

    const auto commits = mBackend.mCommits;

    EXPECT_TRUE(mFirewall.RemoveOrphans(known, nat).IsNone());
    EXPECT_EQ(mBackend.mCommits, commits);
}

TEST_F(FirewallTest, RemoveOrphansFailsIfListOrCommitFails)
{
    AddPair();

    StaticArray<StaticString<cIDLen>, 1> known;
    StaticArray<MasqueradeParams, 1>     nat;

    known.PushBack("a");

    mBackend.mFailList = "postrouting";

    EXPECT_FALSE(mFirewall.RemoveOrphans(known, nat).IsNone());

    // The second listing of the ingress chain happens while looking up the orphan's rules.
    mBackend.mFailList     = "ingress";
    mBackend.mFailListSkip = 1;

    EXPECT_FALSE(mFirewall.RemoveOrphans(known, nat).IsNone());

    mBackend.mFailList.clear();
    mBackend.mFailListSkip = 0;
    mBackend.mFailCommit   = true;

    EXPECT_FALSE(mFirewall.RemoveOrphans(known, nat).IsNone());

    mBackend.mFailCommit = false;

    EXPECT_EQ(mBackend.mState.mChains.count("instance_b"), 1U);
    EXPECT_TRUE(mFirewall.RemoveOrphans(known, nat).IsNone());
    EXPECT_EQ(mBackend.mState.mChains.count("instance_b"), 0U);
}

// The commit echo can contain rules of other owners: such rules are not attributed to an instance.
TEST(FirewallBatchTest, FlushBatchIgnoresUnrelatedCommittedRules)
{
    using namespace testing;

    NiceMock<MockFWBackend> backend;
    Firewall                firewall;

    ASSERT_TRUE(firewall.Init(backend).IsNone());

    auto txn = std::make_unique<NiceMock<MockFWTxn>>();

    EXPECT_CALL(*txn, Commit(An<std::vector<FWListedRule>&>())).WillOnce([](std::vector<FWListedRule>& added) {
        FWListedRule jump;
        jump.mRule.mAction     = FWActionEnum::eJump;
        jump.mRule.mDstAddr    = "172.18.0.3";
        jump.mRule.mJumpTarget = "instance_a";
        jump.mHandle           = 1;

        FWListedRule unrelated;
        unrelated.mRule.mAction  = FWActionEnum::eAccept;
        unrelated.mRule.mSrcAddr = "10.99.0.1";
        unrelated.mHandle        = 2;

        added = {jump, unrelated};

        return Error(ErrorEnum::eNone);
    });

    EXPECT_CALL(backend, NewTxn()).WillOnce(Return(ByMove(std::move(txn))));

    ASSERT_TRUE(firewall.BeginBatch().IsNone());
    EXPECT_TRUE(firewall.FlushBatch().IsNone());
}
