/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_SM_SMCLIENT_TESTS_MOCKS_STATUSHANDLERMOCK_HPP_
#define AOS_SM_SMCLIENT_TESTS_MOCKS_STATUSHANDLERMOCK_HPP_

#include <gmock/gmock.h>

#include <core/common/statushandler/itf/provider.hpp>
#include <core/sm/statushandler/itf/handler.hpp>

namespace aos::sm::statushandler {

/**
 * Status provider mock.
 */
class StatusProviderMock : public aos::statushandler::ProviderItf {
public:
    MOCK_METHOD(Error, GetAllInstancesStatuses, (Array<InstanceStatus>&), (override));
    MOCK_METHOD(Error, GetNodeInstancesStatuses, (const String&, Array<InstanceStatus>&), (override));
    MOCK_METHOD(Error, SubscribeListener, (aos::statushandler::ListenerItf&), (override));
    MOCK_METHOD(Error, UnsubscribeListener, (aos::statushandler::ListenerItf&), (override));
};

/**
 * SM status handler mock.
 */
class StatusHandlerMock : public HandlerItf {
public:
    MOCK_METHOD(Error, SetInstanceStatus, (const InstanceStatus&), (override));
    MOCK_METHOD(Error, SetNodeInstancesStatuses, (const String&, const Array<InstanceStatus>&), (override));
    MOCK_METHOD(Error, ClearOrphanStatuses, (), (override));
    MOCK_METHOD(Error, SetOtherNodesInstancesStatuses, (const Array<InstanceStatus>&), (override));
    MOCK_METHOD(Error, SetOtherNodeInstanceStatus, (const InstanceStatus&), (override));
};

} // namespace aos::sm::statushandler

#endif
