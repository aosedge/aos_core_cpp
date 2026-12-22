/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <chrono>
#include <string>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <common/utils/exception.hpp>
#include <sm/utils/journal.hpp>

using namespace testing;

namespace aos::sm::utils {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

// The local journal can be opened in any environment, but its content depends on the host. The match that no entry has
// makes it look empty everywhere.
class JournalTest : public Test {
protected:
    void SetUp() override
    {
        tests::utils::InitLog();

        mJournal.AddMatch("AOS_JOURNAL_TEST=no-such-entry");
    }

    // Checks that the call throws Aos exception that mentions the given text.
    template <typename F>
    void ExpectThrows(F&& call, const std::string& text)
    {
        try {
            call();
        } catch (const common::utils::AosException& e) {
            EXPECT_FALSE(e.GetError().IsNone());
            EXPECT_NE(e.displayText().find(text), std::string::npos) << e.displayText();

            return;
        } catch (...) {
            ADD_FAILURE() << "unexpected exception type";

            return;
        }

        ADD_FAILURE() << "exception expected: " << text;
    }

    Journal mJournal;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(JournalTest, SeekHeadAndNextOnEmptyJournal)
{
    mJournal.SeekHead();

    EXPECT_FALSE(mJournal.Next());
    EXPECT_FALSE(mJournal.Previous());
}

TEST_F(JournalTest, SeekTailAndPreviousOnEmptyJournal)
{
    mJournal.SeekTail();

    EXPECT_FALSE(mJournal.Previous());
    EXPECT_FALSE(mJournal.Next());
}

TEST_F(JournalTest, SeekRealtimeSucceeds)
{
    EXPECT_NO_THROW(mJournal.SeekRealtime(Time::Now()));
    EXPECT_FALSE(mJournal.Next());
}

TEST_F(JournalTest, AddMatchAndDisjunctionSucceed)
{
    EXPECT_NO_THROW(mJournal.AddMatch("_SYSTEMD_UNIT=first.service"));
    EXPECT_NO_THROW(mJournal.AddMatch("PRIORITY=3"));
    EXPECT_NO_THROW(mJournal.AddDisjunction());
    EXPECT_NO_THROW(mJournal.AddMatch("_SYSTEMD_UNIT=second.service"));

    mJournal.SeekHead();

    EXPECT_FALSE(mJournal.Next());
}

TEST_F(JournalTest, AddMatchFailsOnInvalidMatch)
{
    ExpectThrows([&] { mJournal.AddMatch("no-equal-sign"); }, "can't add journal match");
    ExpectThrows([&] { mJournal.AddMatch(""); }, "can't add journal match");
}

TEST_F(JournalTest, SeekCursorFailsOnInvalidCursor)
{
    ExpectThrows([&] { mJournal.SeekCursor("not a cursor"); }, "can't seek journal");
    ExpectThrows([&] { mJournal.SeekCursor("s=0123456789abcdef;i=1"); }, "can't seek journal");
}

TEST_F(JournalTest, GetCursorFailsWithoutEntry)
{
    ExpectThrows([&] { mJournal.GetCursor(); }, "can't get journal cursor");

    mJournal.SeekHead();
    ASSERT_FALSE(mJournal.Next());

    ExpectThrows([&] { mJournal.GetCursor(); }, "can't get journal cursor");
}

TEST_F(JournalTest, GetEntryFailsWithoutEntry)
{
    ExpectThrows([&] { mJournal.GetEntry(); }, "failed getting message field");

    mJournal.SeekTail();
    ASSERT_FALSE(mJournal.Previous());

    ExpectThrows([&] { mJournal.GetEntry(); }, "failed getting message field");
}

TEST_F(JournalTest, WaitReturnsRemainingTime)
{
    using namespace std::chrono;

    const auto timeout = duration_cast<microseconds>(seconds(10));

    // Nothing to wait for, so the call returns at once with most of the timeout left.
    const auto remaining = mJournal.Wait(timeout);

    EXPECT_GT(remaining, microseconds::zero());
    EXPECT_LE(remaining, timeout);

    EXPECT_EQ(mJournal.Wait(microseconds::zero()), microseconds::zero());
}

} // namespace aos::sm::utils
