/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <common/utils/utils.hpp>

#include <sm/launcher/instanceidprovider.hpp>

using namespace testing;

namespace aos::sm::launcher {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

InstanceIdent CreateInstanceIdent(uint64_t instance)
{
    InstanceIdent ident;

    ident.mItemID    = "item0";
    ident.mSubjectID = "subject0";
    ident.mInstance  = instance;

    return ident;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class InstanceIDProviderTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    InstanceIDProvider mProvider;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(InstanceIDProviderTest, GetInstanceID)
{
    auto ident0 = CreateInstanceIdent(0);
    auto ident1 = CreateInstanceIdent(1);

    StaticString<cIDLen> instanceID0;
    StaticString<cIDLen> instanceID1;
    StaticString<cIDLen> instanceID;

    auto err = mProvider.GetInstanceID(ident0, instanceID0);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(instanceID0, common::utils::NameUUID("item0:subject0:0").c_str());

    err = mProvider.GetInstanceID(ident1, instanceID1);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_NE(instanceID0, instanceID1);

    // The ID is stable for the same instance.
    err = mProvider.GetInstanceID(ident0, instanceID);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(instanceID, instanceID0);
}

TEST_F(InstanceIDProviderTest, GetInstanceIDFailsOnShortString)
{
    auto            ident = CreateInstanceIdent(0);
    StaticString<8> instanceID;

    auto err = mProvider.GetInstanceID(ident, instanceID);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
}

} // namespace aos::sm::launcher
