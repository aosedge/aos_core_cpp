/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_COMMON_IAMCLIENT_TESTS_MOCKS_CERTLOADERMOCK_HPP_
#define AOS_COMMON_IAMCLIENT_TESTS_MOCKS_CERTLOADERMOCK_HPP_

#include <gmock/gmock.h>

#include <core/common/crypto/itf/certloader.hpp>

/**
 * Mock for CertLoaderItf.
 */
class IAMCertLoaderMock : public aos::crypto::CertLoaderItf {
public:
    MOCK_METHOD(aos::RetWithError<aos::SharedPtr<aos::crypto::x509::CertificateChain>>, LoadCertsChainByURL,
        (const aos::String&), (override));
    MOCK_METHOD(aos::RetWithError<aos::SharedPtr<aos::crypto::PrivateKeyItf>>, LoadPrivKeyByURL, (const aos::String&),
        (override));
};

#endif
