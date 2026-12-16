/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cstring>
#include <limits>
#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <common/network/interfacemanager.hpp>
#include <common/network/tc.hpp>

#include "utils/netns.hpp"

using namespace testing;

namespace aos::common::network {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto     cMissingIf = "aostmiss0";
constexpr uint64_t cTooLarge  = static_cast<uint64_t>(std::numeric_limits<int>::max()) + 1;
constexpr auto     cDummyIf   = "aostdm0";

const TBFParams cTBFParams {125000, 16384, 65536};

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

class TCTest : public Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        mNetNS = std::make_unique<tests::PrivateNetNS>();

        if (HasNetAdmin()) {
            // Loopback has no qdisc that can be configured: use a dummy link in the private namespace.
            ASSERT_TRUE(mInterfaceManager.CreateLink(cDummyIf, "dummy").IsNone());
            ASSERT_TRUE(mInterfaceManager.SetupLink(cDummyIf).IsNone());
        }
    }

    void TearDown() override { mNetNS.reset(); }

    bool HasNetAdmin() const { return mNetNS->HasNetAdmin(); }

    // Interface used for modifying calls: a dummy link in the private namespace, otherwise loopback.
    const char* TestIf() const { return HasNetAdmin() ? cDummyIf : "lo"; }

    void ExpectPermissionDenied(const Error& err, const std::string& context)
    {
        // Error messages are length limited: the expected text may be truncated.
        const auto expected = context + ": " + tests::cPermissionDenied;
        const auto message  = std::string(err.Message());

        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << message;
        EXPECT_GT(message.size(), context.size() + std::strlen(": Operation")) << message;
        EXPECT_EQ(message, expected.substr(0, message.size()));
    }

    TC                                   mTC;
    InterfaceManager                     mInterfaceManager;
    std::unique_ptr<tests::PrivateNetNS> mNetNS;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(TCTest, AddRootTBFQDiscParamsOutOfRange)
{
    EXPECT_TRUE(mTC.AddRootTBFQDisc(TestIf(), {cTooLarge, 1, 1}).Is(ErrorEnum::eInvalidArgument));
    EXPECT_TRUE(mTC.AddRootTBFQDisc(TestIf(), {1, cTooLarge, 1}).Is(ErrorEnum::eInvalidArgument));
    EXPECT_TRUE(mTC.AddRootTBFQDisc(TestIf(), {1, 1, cTooLarge}).Is(ErrorEnum::eInvalidArgument));
}

TEST_F(TCTest, AddRootTBFQDiscUnknownInterface)
{
    auto err = mTC.AddRootTBFQDisc(cMissingIf, cTBFParams);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(TCTest, AddAndDelRootTBFQDisc)
{
    auto err = mTC.AddRootTBFQDisc(TestIf(), cTBFParams);

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();

        // Replacing existing TBF qdisc is allowed.
        err = mTC.AddRootTBFQDisc(TestIf(), cTBFParams);
        ASSERT_TRUE(err.IsNone()) << err.Message();

        err = mTC.DelRootTBFQDisc(TestIf());
        EXPECT_TRUE(err.IsNone()) << err.Message();

        // Nothing to delete anymore.
        err = mTC.DelRootTBFQDisc(TestIf());
        EXPECT_TRUE(err.IsNone()) << err.Message();

        return;
    }

    ExpectPermissionDenied(err, "failed to add root TBF qdisc");
}

TEST_F(TCTest, DelRootTBFQDiscKeepsNonTBFQDisc)
{
    // Root qdisc is the default one (or absent): it is left untouched, nothing is sent to the kernel.
    auto err = mTC.DelRootTBFQDisc(TestIf());

    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(TCTest, DelRootTBFQDiscUnknownInterface)
{
    auto err = mTC.DelRootTBFQDisc(cMissingIf);

    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(TCTest, AddIngressQDiscUnknownInterface)
{
    auto err = mTC.AddIngressQDisc(cMissingIf);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(TCTest, AddAndDelIngressQDisc)
{
    auto err = mTC.AddIngressQDisc(TestIf());

    if (HasNetAdmin()) {
        ASSERT_TRUE(err.IsNone()) << err.Message();

        // Ingress qdisc is added exclusively.
        err = mTC.AddIngressQDisc(TestIf());
        EXPECT_TRUE(Contains(err, "failed to add ingress qdisc")) << err.Message();

        err = mTC.DelIngressQDisc(TestIf());
        EXPECT_TRUE(err.IsNone()) << err.Message();

        return;
    }

    ExpectPermissionDenied(err, "failed to add ingress qdisc");
    ExpectPermissionDenied(mTC.DelIngressQDisc(TestIf()), "failed to delete ingress qdisc");
}

TEST_F(TCTest, DelIngressQDiscUnknownInterface)
{
    auto err = mTC.DelIngressQDisc(cMissingIf);

    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(TCTest, AddIngressMirredFilterUnknownInterfaces)
{
    auto err = mTC.AddIngressMirredFilter(cMissingIf, TestIf());

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();

    err = mTC.AddIngressMirredFilter(TestIf(), cMissingIf);

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(TCTest, AddIngressMirredFilter)
{
    if (HasNetAdmin()) {
        ASSERT_TRUE(mTC.AddIngressQDisc(TestIf()).IsNone());

        auto err = mTC.AddIngressMirredFilter(TestIf(), "lo");
        EXPECT_TRUE(err.IsNone()) << err.Message();

        EXPECT_TRUE(mTC.DelIngressQDisc(TestIf()).IsNone());

        return;
    }

    ExpectPermissionDenied(mTC.AddIngressMirredFilter(TestIf(), TestIf()), "failed to add ingress mirred filter");
}

} // namespace aos::common::network
