/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_CM_SMCONTROLLER_TESTS_STUBS_CERTPROVIDERSTUB_HPP_
#define AOS_CM_SMCONTROLLER_TESTS_STUBS_CERTPROVIDERSTUB_HPP_

#include <core/common/iamclient/itf/certprovider.hpp>

namespace aos::iamclient {

/**
 * Certificate provider stub.
 */
class CertProviderStub : public CertProviderItf {
public:
    Error GetCertKey(const String& storageID, const Array<uint8_t>& issuer, const Array<uint8_t>& serial,
        CertInfo& resCert) const override
    {
        (void)storageID;
        (void)issuer;
        (void)serial;
        (void)resCert;

        return mGetCertKeyError;
    }

    Error GetRootCerts(Array<CertInfo>& resCerts) const override
    {
        (void)resCerts;

        return ErrorEnum::eNone;
    }

    Error SubscribeCertKeyListener(const String& storageID, CertKeyListenerItf& certListener) override
    {
        (void)storageID;

        if (!mSubscribeError.IsNone()) {
            return mSubscribeError;
        }

        mListener = &certListener;

        return ErrorEnum::eNone;
    }

    Error SubscribeRootCertsListener(CertKeyListenerItf& certListener) override
    {
        mListener = &certListener;

        return ErrorEnum::eNone;
    }

    Error UnsubscribeListener(CertKeyListenerItf& certListener) override
    {
        if (mListener == &certListener) {
            mListener = nullptr;

            return ErrorEnum::eNone;
        }

        return ErrorEnum::eNotFound;
    }

    CertKeyListenerItf* GetListener() const { return mListener; }

    /**
     * Sets error returned by GetCertKey.
     *
     * @param err error.
     */
    void SetGetCertKeyError(const Error& err) { mGetCertKeyError = err; }

    /**
     * Sets error returned by SubscribeCertKeyListener.
     *
     * @param err error.
     */
    void SetSubscribeError(const Error& err) { mSubscribeError = err; }

private:
    CertKeyListenerItf* mListener {};
    Error               mGetCertKeyError;
    Error               mSubscribeError;
};

} // namespace aos::iamclient

#endif
