/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <cm/utils/uidgidvalidator.hpp>

namespace aos::cm::utils {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

namespace {

// Root user and group always exist.
constexpr size_t cRootID = 0;

// Very high identifier that is not assigned to any user or group in passwd/group databases.
constexpr size_t cUnusedID = 4000000000U;

} // namespace

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST(UIDGIDValidatorTest, ExistingUIDIsNotValid)
{
    EXPECT_FALSE(IsUIDValid(cRootID));
}

TEST(UIDGIDValidatorTest, UnusedUIDIsValid)
{
    EXPECT_TRUE(IsUIDValid(cUnusedID));
}

TEST(UIDGIDValidatorTest, ExistingGIDIsNotValid)
{
    EXPECT_FALSE(IsGIDValid(cRootID));
}

TEST(UIDGIDValidatorTest, UnusedGIDIsValid)
{
    EXPECT_TRUE(IsGIDValid(cUnusedID));
}

} // namespace aos::cm::utils
