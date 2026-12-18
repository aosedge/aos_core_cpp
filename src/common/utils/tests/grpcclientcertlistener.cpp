/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <atomic>

#include <gmock/gmock.h>

#include <core/common/tests/utils/log.hpp>

#include <common/utils/grpcclientcertlistener.hpp>

using namespace testing;

namespace aos::common::utils {

namespace {

/**
 * Listener stub exposing the protected timer control.
 */
class TestCertListener : public GRPCClientCertListener {
public:
    TestCertListener()
        : GRPCClientCertListener("test-client")
    {
    }

    Error ReconnectClient() override
    {
        ++mReconnectCount;

        return ErrorEnum::eNone;
    }

    void StopTimer() { StopReconnectTimer(); }

    std::atomic<int> mReconnectCount {0};
};

} // namespace

class GRPCClientCertListenerTest : public Test {
protected:
    void SetUp() override { tests::utils::InitLog(); }
};

TEST_F(GRPCClientCertListenerTest, CertChangeSchedulesReconnectThatCanBeCancelled)
{
    TestCertListener listener;

    // The reconnect is scheduled with a long timeout: the callback must not be invoked while the test runs.
    listener.OnCertKeyChanged(CertInfo {});

    // Rescheduling restarts the timer.
    listener.OnCertKeyChanged(CertInfo {});

    listener.StopTimer();

    // Stopping an already stopped timer is not an error.
    listener.StopTimer();

    EXPECT_EQ(listener.mReconnectCount, 0);
}

TEST_F(GRPCClientCertListenerTest, StopWithoutScheduleIsHarmless)
{
    TestCertListener listener;

    listener.StopTimer();

    EXPECT_EQ(listener.mReconnectCount, 0);
}

} // namespace aos::common::utils
