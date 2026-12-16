/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_IAM_IDENTHANDLER_VISIDENTIFIER_TESTS_MOCKS_UUIDPROVIDERMOCK_HPP_
#define AOS_IAM_IDENTHANDLER_VISIDENTIFIER_TESTS_MOCKS_UUIDPROVIDERMOCK_HPP_

#include <gmock/gmock.h>

#include <core/common/crypto/itf/uuid.hpp>

namespace aos::iam::visidentifier {

/**
 * UUID provider mock.
 */
class UUIDProviderMock : public crypto::UUIDItf {
public:
    MOCK_METHOD(RetWithError<uuid::UUID>, CreateUUIDv4, (), (override));
    MOCK_METHOD(RetWithError<uuid::UUID>, CreateUUIDv5, (const uuid::UUID&, const Array<uint8_t>&), (override));
};

} // namespace aos::iam::visidentifier

#endif
