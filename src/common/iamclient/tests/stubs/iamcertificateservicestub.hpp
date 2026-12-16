/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_COMMON_IAMCLIENT_TESTS_STUBS_IAMCERTIFICATESERVICESTUB_HPP_
#define AOS_COMMON_IAMCLIENT_TESTS_STUBS_IAMCERTIFICATESERVICESTUB_HPP_

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <grpcpp/grpcpp.h>
#include <iamanager/v7/iamanager.grpc.pb.h>
#include <iamanager/v7/iamanager.pb.h>

#include <common/utils/grpchelper.hpp>

/**
 * Test stub for IAMCertificateService v6.
 */
class IAMCertificateServiceStub final : public iamanager::v7::IAMCertificateService::Service {
public:
    IAMCertificateServiceStub()
    {
        grpc::ServerBuilder builder;

        aos::common::utils::SetGRPCServerOptions(builder);

        builder.AddListeningPort("localhost:8009", grpc::InsecureServerCredentials());
        builder.RegisterService(this);
        mServer = builder.BuildAndStart();
    }

    ~IAMCertificateServiceStub()
    {
        if (mServer) {
            mServer->Shutdown();
        }
    }

    void SetCSR(const std::string& csr)
    {
        std::lock_guard lock {mMutex};

        mCSR = csr;
    }

    void SetCertInfo(const std::string& certURL, const std::string& keyURL)
    {
        std::lock_guard lock {mMutex};

        mCertURL = certURL;
        mKeyURL  = keyURL;
    }

    void SetFingerprints(const std::vector<std::string>& fingerprints)
    {
        std::lock_guard lock {mMutex};

        mFingerprints = fingerprints;
    }

    void SetError(int exitCode, const std::string& message)
    {
        std::lock_guard lock {mMutex};

        mHasError      = true;
        mErrorExitCode = exitCode;
        mErrorMessage  = message;
    }

    void ClearError()
    {
        std::lock_guard lock {mMutex};

        mHasError = false;
    }

    std::string GetLastNodeID() const
    {
        std::lock_guard lock {mMutex};

        return mLastNodeID;
    }

    std::string GetLastStorageID() const
    {
        std::lock_guard lock {mMutex};

        return mLastStorageID;
    }

    std::string GetLastSubject() const
    {
        std::lock_guard lock {mMutex};

        return mLastSubject;
    }

    std::string GetLastPassword() const
    {
        std::lock_guard lock {mMutex};

        return mLastPassword;
    }

    std::string GetLastPemCert() const
    {
        std::lock_guard lock {mMutex};

        return mLastPemCert;
    }

    std::vector<std::string> GetLastRootCerts() const
    {
        std::lock_guard lock {mMutex};

        return mLastRootCerts;
    }

    grpc::Status CreateKey([[maybe_unused]] grpc::ServerContext* context,
        const iamanager::v7::CreateKeyRequest* request, iamanager::v7::CreateKeyResponse* response) override
    {
        std::lock_guard lock {mMutex};

        mLastNodeID    = request->node_id();
        mLastStorageID = request->storage_id();
        mLastSubject   = request->subject();
        mLastPassword  = request->password();

        if (mHasError) {
            response->mutable_error()->set_exit_code(mErrorExitCode);
            response->mutable_error()->set_message(mErrorMessage);
        } else {
            response->set_csr(mCSR);
        }

        return grpc::Status::OK;
    }

    grpc::Status ApplyCert([[maybe_unused]] grpc::ServerContext* context,
        const iamanager::v7::ApplyCertRequest* request, iamanager::v7::ApplyCertResponse* response) override
    {
        std::lock_guard lock {mMutex};

        mLastNodeID    = request->node_id();
        mLastStorageID = request->storage_id();
        mLastPemCert   = request->cert();

        if (mHasError) {
            response->mutable_error()->set_exit_code(mErrorExitCode);
            response->mutable_error()->set_message(mErrorMessage);
        } else {
            response->mutable_cert_info()->set_cert_url(mCertURL);
            response->mutable_cert_info()->set_key_url(mKeyURL);
        }

        return grpc::Status::OK;
    }

    grpc::Status UpdateRootCerts([[maybe_unused]] grpc::ServerContext* context,
        const iamanager::v7::UpdateRootCertsRequest* request, iamanager::v7::UpdateRootCertsResponse* response) override
    {
        std::lock_guard lock {mMutex};

        mLastNodeID = request->node_id();
        mLastRootCerts.assign(request->root_certs().begin(), request->root_certs().end());

        response->set_node_id(mLastNodeID);

        if (mHasError) {
            response->mutable_error()->set_exit_code(mErrorExitCode);
            response->mutable_error()->set_message(mErrorMessage);
        }

        return grpc::Status::OK;
    }

    grpc::Status GetRootCertsFingerprints([[maybe_unused]] grpc::ServerContext* context,
        const iamanager::v7::GetRootCertsFingerprintsRequest*                   request,
        iamanager::v7::RootCertsFingerprints*                                   response) override
    {
        std::lock_guard lock {mMutex};

        mLastNodeID = request->node_id();

        if (mHasError) {
            response->mutable_error()->set_exit_code(mErrorExitCode);
            response->mutable_error()->set_message(mErrorMessage);
        } else {
            for (const auto& fingerprint : mFingerprints) {
                response->add_cert_fingerprints(fingerprint);
            }
        }

        return grpc::Status::OK;
    }

private:
    std::unique_ptr<grpc::Server> mServer;
    mutable std::mutex            mMutex;
    std::string                   mCSR;
    std::string                   mCertURL;
    std::string                   mKeyURL;
    bool                          mHasError {false};
    int                           mErrorExitCode {0};
    std::string                   mErrorMessage;
    std::string                   mLastNodeID;
    std::string                   mLastStorageID;
    std::string                   mLastSubject;
    std::string                   mLastPassword;
    std::string                   mLastPemCert;
    std::vector<std::string>      mLastRootCerts;
    std::vector<std::string>      mFingerprints;
};

#endif
