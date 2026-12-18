/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fcntl.h>
#include <fstream>
#include <memory>
#include <sched.h>
#include <string>
#include <unistd.h>
#include <vector>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <sm/nftables/nftables.hpp>

using namespace testing;

namespace aos::sm::nftables {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

namespace {

constexpr auto cTable = "aos_ut";

constexpr auto cUnsafeChars = " \t\n\r;\"{}\\";

// Error messages are truncated by the Error class, so only the beginning of the text is compared.
constexpr auto cPermissionError = "Operation not permi";

constexpr unsigned cCapNetAdmin = 12;

bool HasNetAdminCapability()
{
    std::ifstream status("/proc/self/status");
    std::string   line;

    while (std::getline(status, line)) {
        if (line.rfind("CapEff:", 0) == 0) {
            const auto caps = std::stoull(line.substr(7), nullptr, 16);

            return ((caps >> cCapNetAdmin) & 1U) != 0;
        }
    }

    return false;
}

FWRule MakeRule(FWActionEnum action)
{
    FWRule rule {};

    rule.mAction = action;

    return rule;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

/**
 * Every command that reaches the kernel runs inside a private network namespace entered with unshare(CLONE_NEWNET), so
 * the host firewall is never touched. If the namespace can not be created (no CAP_SYS_ADMIN), the commands are expected
 * to be rejected by the kernel. If the process has CAP_NET_ADMIN but isolation is impossible, the fixture refuses to
 * run kernel commands at all.
 */
class NFTablesTest : public Test {
protected:
    void SetUp() override
    {
        tests::utils::InitLog();

        mOriginalNS = open("/proc/self/ns/net", O_RDONLY | O_CLOEXEC);
        ASSERT_GE(mOriginalNS, 0);

        mIsolated = unshare(CLONE_NEWNET) == 0;

        if (!mIsolated) {
            ASSERT_FALSE(HasNetAdminCapability()) << "CAP_NET_ADMIN without ability to isolate the network namespace";
        }

        mFirewall = std::make_unique<NFTables>();
    }

    void TearDown() override
    {
        if (mIsolated) {
            EXPECT_EQ(setns(mOriginalNS, CLONE_NEWNET), 0);
        }

        if (mOriginalNS >= 0) {
            close(mOriginalNS);
        }
    }

    // Checks result of a command that has to reach the kernel.
    void CheckKernelResult(const Error& err)
    {
        if (mIsolated) {
            EXPECT_TRUE(err.IsNone()) << err.Message();

            return;
        }

        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
        EXPECT_NE(std::string(err.Message()).find(cPermissionError), std::string::npos) << err.Message();
    }

    void PrepareChains()
    {
        auto txn = mFirewall->NewTxn();

        txn->AddTable(cTable);
        txn->AddBaseChain({cTable, "input", FWChainTypeEnum::eFilter, FWHookEnum::eInput, 0, FWActionEnum::eAccept});
        txn->AddChain({cTable, "sub"});

        CheckKernelResult(txn->Commit());
    }

    std::unique_ptr<NFTables> mFirewall;
    bool                      mIsolated {};
    int                       mOriginalNS {-1};
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(NFTablesTest, EnumStrings)
{
    EXPECT_STREQ(FWChainType(FWChainTypeEnum::eFilter).ToString().CStr(), "filter");
    EXPECT_STREQ(FWChainType(FWChainTypeEnum::eNAT).ToString().CStr(), "nat");

    EXPECT_STREQ(FWHook(FWHookEnum::eForward).ToString().CStr(), "forward");
    EXPECT_STREQ(FWHook(FWHookEnum::ePostrouting).ToString().CStr(), "postrouting");
    EXPECT_STREQ(FWHook(FWHookEnum::eInput).ToString().CStr(), "input");
    EXPECT_STREQ(FWHook(FWHookEnum::eOutput).ToString().CStr(), "output");

    EXPECT_STREQ(FWAction(FWActionEnum::eAccept).ToString().CStr(), "accept");
    EXPECT_STREQ(FWAction(FWActionEnum::eDrop).ToString().CStr(), "drop");
    EXPECT_STREQ(FWAction(FWActionEnum::eJump).ToString().CStr(), "jump");
    EXPECT_STREQ(FWAction(FWActionEnum::eMasquerade).ToString().CStr(), "masquerade");
    EXPECT_STREQ(FWAction(FWActionEnum::eReturn).ToString().CStr(), "return");
}

TEST_F(NFTablesTest, CommitEmptyTransactionSucceeds)
{
    auto txn = mFirewall->NewTxn();

    EXPECT_TRUE(txn->Commit().IsNone());

    std::vector<FWRuleHandle> handles;
    EXPECT_TRUE(txn->Commit(handles).IsNone());
    EXPECT_TRUE(handles.empty());

    std::vector<FWListedRule> rules;
    EXPECT_TRUE(txn->Commit(rules).IsNone());
    EXPECT_TRUE(rules.empty());
}

TEST_F(NFTablesTest, AddRuleRejectsUnsafeTokens)
{
    auto txn = mFirewall->NewTxn();

    const std::vector<std::string FWRule::*> fields {&FWRule::mSrcAddr, &FWRule::mDstAddr, &FWRule::mProto,
        &FWRule::mOIFName, &FWRule::mJumpTarget, &FWRule::mCtState};

    for (const auto field : fields) {
        for (const auto* ch = cUnsafeChars; *ch != '\0'; ++ch) {
            auto rule = MakeRule(FWActionEnum::eAccept);

            rule.*field = std::string("a") + *ch + "b";

            const auto err = txn->AddRule(cTable, "input", rule);

            EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << "char code " << static_cast<int>(*ch);
        }
    }

    // Nothing has been queued by the rejected rules.
    EXPECT_TRUE(txn->Commit().IsNone());
}

TEST_F(NFTablesTest, CommitAlwaysClearsQueue)
{
    auto txn = mFirewall->NewTxn();

    txn->AddTable("");

    EXPECT_TRUE(txn->Commit().Is(ErrorEnum::eFailed));

    // The failed buffer is dropped, the next commit is empty.
    EXPECT_TRUE(txn->Commit().IsNone());

    std::vector<FWRuleHandle> handles;

    txn->AddTable("");
    EXPECT_TRUE(txn->Commit(handles).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(txn->Commit(handles).IsNone());

    std::vector<FWListedRule> rules;

    txn->AddTable("");
    EXPECT_TRUE(txn->Commit(rules).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(txn->Commit(rules).IsNone());
}

TEST_F(NFTablesTest, CommitReportsSyntaxError)
{
    // Syntax errors are detected by libnftables before the kernel is involved.
    auto txn = mFirewall->NewTxn();

    txn->AddTable("");

    auto err = txn->Commit();

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_NE(std::string(err.Message()).find("syntax error"), std::string::npos) << err.Message();

    std::vector<FWRuleHandle> handles;

    txn->AddTable("");
    err = txn->Commit(handles);

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_NE(std::string(err.Message()).find("syntax error"), std::string::npos) << err.Message();
    EXPECT_TRUE(handles.empty());

    std::vector<FWListedRule> rules;

    txn->AddTable("");
    err = txn->Commit(rules);

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_NE(std::string(err.Message()).find("syntax error"), std::string::npos) << err.Message();
    EXPECT_TRUE(rules.empty());
}

TEST_F(NFTablesTest, CommitRejectsMalformedRule)
{
    auto txn = mFirewall->NewTxn();

    // Protocol is not validated by the builder, libnftables rejects it while parsing.
    auto rule = MakeRule(FWActionEnum::eAccept);

    rule.mProto   = "notaproto";
    rule.mDstPort = 80;

    ASSERT_TRUE(txn->AddRule(cTable, "input", rule).IsNone());

    const auto err = txn->Commit();

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_NE(std::string(err.Message()).find("syntax error"), std::string::npos) << err.Message();
}

TEST_F(NFTablesTest, CommitTableAndChainOperations)
{
    PrepareChains();

    auto txn = mFirewall->NewTxn();

    txn->AddBaseChain({cTable, "post", FWChainTypeEnum::eNAT, FWHookEnum::ePostrouting, 100, FWActionEnum::eAccept});
    txn->AddBaseChain({cTable, "forw", FWChainTypeEnum::eFilter, FWHookEnum::eForward, -10, FWActionEnum::eDrop});
    txn->FlushChain(cTable, "sub");

    CheckKernelResult(txn->Commit());

    txn->DeleteChain(cTable, "sub");
    txn->DeleteTable(cTable);

    CheckKernelResult(txn->Commit());
}

TEST_F(NFTablesTest, CommitRules)
{
    PrepareChains();

    auto txn = mFirewall->NewTxn();

    txn->AddBaseChain({cTable, "nat", FWChainTypeEnum::eNAT, FWHookEnum::ePostrouting, 100, FWActionEnum::eAccept});

    CheckKernelResult(txn->Commit());

    auto jump = MakeRule(FWActionEnum::eJump);

    jump.mSrcAddr    = "10.0.0.0/24";
    jump.mDstAddr    = "10.0.1.1";
    jump.mJumpTarget = "sub";
    jump.mCounter    = true;

    auto tcp = MakeRule(FWActionEnum::eAccept);

    tcp.mProto      = "tcp";
    tcp.mDstPort    = 8000;
    tcp.mDstPortEnd = 8010;
    tcp.mCtState    = "established,related";

    auto masq = MakeRule(FWActionEnum::eMasquerade);

    masq.mOIFName = "br0";
    masq.mOIFNeg  = true;

    ASSERT_TRUE(txn->AddRule(cTable, "input", jump).IsNone());
    ASSERT_TRUE(txn->AddRule(cTable, "input", tcp).IsNone());
    ASSERT_TRUE(txn->AddRule(cTable, "sub", MakeRule(FWActionEnum::eDrop)).IsNone());
    ASSERT_TRUE(txn->AddRule(cTable, "sub", MakeRule(FWActionEnum::eReturn)).IsNone());
    ASSERT_TRUE(txn->AddRule(cTable, "nat", masq).IsNone());

    CheckKernelResult(txn->Commit());

    txn->DeleteRuleByHandle(cTable, "input", 1000);

    const auto err = txn->Commit();

    if (mIsolated) {
        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
    } else {
        CheckKernelResult(err);
    }
}

TEST_F(NFTablesTest, CommitWithHandles)
{
    PrepareChains();

    auto txn = mFirewall->NewTxn();

    auto tcp = MakeRule(FWActionEnum::eAccept);

    tcp.mProto   = "udp";
    tcp.mDstPort = 53;

    ASSERT_TRUE(txn->AddRule(cTable, "input", tcp).IsNone());
    ASSERT_TRUE(txn->AddRule(cTable, "input", MakeRule(FWActionEnum::eDrop)).IsNone());

    std::vector<FWRuleHandle> handles;

    CheckKernelResult(txn->Commit(handles));

    if (mIsolated) {
        ASSERT_EQ(handles.size(), 2U);
        EXPECT_LT(handles[0], handles[1]);

        txn->DeleteRuleByHandle(cTable, "input", handles[0]);
        txn->DeleteRuleByHandle(cTable, "input", handles[1]);

        EXPECT_TRUE(txn->Commit().IsNone());
    } else {
        EXPECT_TRUE(handles.empty());
    }
}

TEST_F(NFTablesTest, CommitWithRules)
{
    PrepareChains();

    auto txn = mFirewall->NewTxn();

    auto jump = MakeRule(FWActionEnum::eJump);

    jump.mDstAddr    = "10.0.1.1";
    jump.mJumpTarget = "sub";
    jump.mCounter    = true;

    auto accept = MakeRule(FWActionEnum::eAccept);

    accept.mProto      = "tcp";
    accept.mDstPort    = 100;
    accept.mDstPortEnd = 200;
    accept.mSrcAddr    = "10.0.2.2";
    accept.mOIFName    = "eth0";
    accept.mCounter    = true;

    ASSERT_TRUE(txn->AddRule(cTable, "input", jump).IsNone());
    ASSERT_TRUE(txn->AddRule(cTable, "input", accept).IsNone());
    // Drop and return rules are not reported back.
    ASSERT_TRUE(txn->AddRule(cTable, "input", MakeRule(FWActionEnum::eDrop)).IsNone());
    ASSERT_TRUE(txn->AddRule(cTable, "sub", MakeRule(FWActionEnum::eReturn)).IsNone());

    std::vector<FWListedRule> rules;

    CheckKernelResult(txn->Commit(rules));

    if (!mIsolated) {
        EXPECT_TRUE(rules.empty());

        return;
    }

    ASSERT_EQ(rules.size(), 2U);

    EXPECT_TRUE(rules[0].mRule.mAction == FWActionEnum::eJump);
    EXPECT_EQ(rules[0].mRule.mJumpTarget, "sub");
    EXPECT_EQ(rules[0].mRule.mDstAddr, "10.0.1.1");
    EXPECT_TRUE(rules[0].mRule.mCounter);

    EXPECT_TRUE(rules[1].mRule.mAction == FWActionEnum::eAccept);
    EXPECT_EQ(rules[1].mRule.mProto, "tcp");
    EXPECT_EQ(rules[1].mRule.mDstPort, 100);
    EXPECT_EQ(rules[1].mRule.mDstPortEnd, 200);
    EXPECT_EQ(rules[1].mRule.mSrcAddr, "10.0.2.2");
    EXPECT_EQ(rules[1].mRule.mOIFName, "eth0");
    EXPECT_FALSE(rules[1].mRule.mOIFNeg);
    EXPECT_LT(rules[0].mHandle, rules[1].mHandle);
}

TEST_F(NFTablesTest, ListChainRulesFailsWithoutChain)
{
    std::vector<FWListedRule> rules;

    const auto err = mFirewall->ListChainRules(cTable, "input", rules);

    EXPECT_TRUE(rules.empty());

    if (mIsolated) {
        // Chain does not exist in a fresh namespace.
        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
    } else {
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
        EXPECT_NE(std::string(err.Message()).find(cPermissionError), std::string::npos) << err.Message();
    }
}

TEST_F(NFTablesTest, ListChainRulesReturnsParsedRules)
{
    PrepareChains();

    auto txn = mFirewall->NewTxn();

    auto tcp = MakeRule(FWActionEnum::eAccept);

    tcp.mProto      = "tcp";
    tcp.mDstPort    = 8000;
    tcp.mDstPortEnd = 8010;
    tcp.mCtState    = "established,related";
    tcp.mCounter    = true;

    auto udp = MakeRule(FWActionEnum::eDrop);

    udp.mProto   = "udp";
    udp.mDstPort = 53;
    udp.mOIFName = "br0";
    udp.mOIFNeg  = true;

    auto jump = MakeRule(FWActionEnum::eJump);

    jump.mSrcAddr    = "10.0.0.1";
    jump.mDstAddr    = "10.0.0.2";
    jump.mJumpTarget = "sub";

    ASSERT_TRUE(txn->AddRule(cTable, "input", tcp).IsNone());
    ASSERT_TRUE(txn->AddRule(cTable, "input", udp).IsNone());
    ASSERT_TRUE(txn->AddRule(cTable, "input", jump).IsNone());
    ASSERT_TRUE(txn->AddRule(cTable, "input", MakeRule(FWActionEnum::eReturn)).IsNone());

    CheckKernelResult(txn->Commit());

    std::vector<FWListedRule> rules;

    const auto err = mFirewall->ListChainRules(cTable, "input", rules);

    if (!mIsolated) {
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();
        EXPECT_TRUE(rules.empty());

        return;
    }

    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_EQ(rules.size(), 4U);

    EXPECT_TRUE(rules[0].mRule.mAction == FWActionEnum::eAccept);
    EXPECT_EQ(rules[0].mRule.mProto, "tcp");
    EXPECT_EQ(rules[0].mRule.mDstPort, 8000);
    EXPECT_EQ(rules[0].mRule.mDstPortEnd, 8010);
    EXPECT_EQ(rules[0].mRule.mCtState, "established,related");
    EXPECT_TRUE(rules[0].mRule.mCounter);
    EXPECT_EQ(rules[0].mPackets, 0U);
    EXPECT_EQ(rules[0].mBytes, 0U);

    EXPECT_TRUE(rules[1].mRule.mAction == FWActionEnum::eDrop);
    EXPECT_EQ(rules[1].mRule.mProto, "udp");
    EXPECT_EQ(rules[1].mRule.mDstPort, 53);
    EXPECT_EQ(rules[1].mRule.mOIFName, "br0");
    EXPECT_TRUE(rules[1].mRule.mOIFNeg);

    EXPECT_TRUE(rules[2].mRule.mAction == FWActionEnum::eJump);
    EXPECT_EQ(rules[2].mRule.mJumpTarget, "sub");
    EXPECT_EQ(rules[2].mRule.mSrcAddr, "10.0.0.1");
    EXPECT_EQ(rules[2].mRule.mDstAddr, "10.0.0.2");

    EXPECT_TRUE(rules[3].mRule.mAction == FWActionEnum::eReturn);

    EXPECT_LT(rules[0].mHandle, rules[1].mHandle);
    EXPECT_LT(rules[1].mHandle, rules[2].mHandle);
    EXPECT_LT(rules[2].mHandle, rules[3].mHandle);
}

} // namespace aos::sm::nftables
