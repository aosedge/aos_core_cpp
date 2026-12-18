/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <common/iamclient/nodesservice.hpp>
#include <common/utils/exception.hpp>
#include <core/common/tests/utils/log.hpp>

#include "mocks/tlscredentialsmock.hpp"
#include "stubs/iamnodesservicestub.hpp"

using namespace testing;
using namespace aos::common::iamclient;

/***********************************************************************************************************************
 * Test Suite
 **********************************************************************************************************************/

class NodesServiceTest : public Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        mStub = std::make_unique<IAMNodesServiceStub>();

        EXPECT_CALL(mTLSCredentialsMock, GetMTLSClientCredentials(_))
            .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
                grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));

        mService = std::make_unique<NodesService>();

        auto err = mService->Init("localhost:8010", "testStorage", mTLSCredentialsMock, true);
        ASSERT_EQ(err, aos::ErrorEnum::eNone);
    }

    void TearDown() override
    {
        mService.reset();
        mStub.reset();
    }

    std::unique_ptr<IAMNodesServiceStub> mStub;
    std::unique_ptr<NodesService>        mService;
    TLSCredentialsMock                   mTLSCredentialsMock;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(NodesServiceTest, PauseNode)
{
    auto err = mService->PauseNode("node1");

    EXPECT_EQ(err, aos::ErrorEnum::eNone);
    EXPECT_STREQ(mStub->GetLastNodeID().c_str(), "node1");
}

TEST_F(NodesServiceTest, PauseNodeWithError)
{
    mStub->SetError(1, "Pause failed");

    auto err = mService->PauseNode("node1");

    EXPECT_NE(err, aos::ErrorEnum::eNone);
    EXPECT_EQ(err.Code(), 1);
    EXPECT_STREQ(err.Message(), "Pause failed");
}

TEST_F(NodesServiceTest, ResumeNode)
{
    auto err = mService->ResumeNode("node2");

    EXPECT_EQ(err, aos::ErrorEnum::eNone);
    EXPECT_STREQ(mStub->GetLastNodeID().c_str(), "node2");
}

TEST_F(NodesServiceTest, ResumeNodeWithError)
{
    mStub->SetError(2, "Resume failed");

    auto err = mService->ResumeNode("node2");

    EXPECT_NE(err, aos::ErrorEnum::eNone);
    EXPECT_EQ(err.Code(), 2);
    EXPECT_STREQ(err.Message(), "Resume failed");
}

TEST_F(NodesServiceTest, Reconnect)
{
    auto err = mService->Reconnect();
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    err = mService->PauseNode("node3");
    EXPECT_EQ(err, aos::ErrorEnum::eNone);

    EXPECT_STREQ(mStub->GetLastNodeID().c_str(), "node3");
}

TEST_F(NodesServiceTest, MethodsFailIfServerUnavailable)
{
    mStub.reset();

    EXPECT_TRUE(mService->PauseNode("node1").Is(aos::ErrorEnum::eRuntime));
    EXPECT_TRUE(mService->ResumeNode("node1").Is(aos::ErrorEnum::eRuntime));
}

TEST_F(NodesServiceTest, InitWithMTLSCredentials)
{
    TLSCredentialsMock tlsCredentials;

    EXPECT_CALL(tlsCredentials, GetMTLSClientCredentials(_)).WillOnce(Invoke([](const aos::String& certStorage) {
        EXPECT_STREQ(certStorage.CStr(), "secureStorage");

        return aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone};
    }));

    NodesService service;

    ASSERT_EQ(service.Init("localhost:8010", "secureStorage", tlsCredentials, false), aos::ErrorEnum::eNone);

    EXPECT_EQ(service.PauseNode("node7"), aos::ErrorEnum::eNone);
    EXPECT_STREQ(mStub->GetLastNodeID().c_str(), "node7");
}

TEST_F(NodesServiceTest, InitFailsOnMTLSCredentialsError)
{
    TLSCredentialsMock tlsCredentials;

    EXPECT_CALL(tlsCredentials, GetMTLSClientCredentials(_))
        .WillOnce(
            Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {nullptr, aos::ErrorEnum::eFailed}));

    NodesService service;

    EXPECT_TRUE(service.Init("localhost:8010", "secureStorage", tlsCredentials, false).Is(aos::ErrorEnum::eFailed));
}

TEST_F(NodesServiceTest, ReconnectFailsOnMTLSCredentialsError)
{
    EXPECT_CALL(mTLSCredentialsMock, GetMTLSClientCredentials(_))
        .WillOnce(
            Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {nullptr, aos::ErrorEnum::eFailed}));

    EXPECT_TRUE(mService->Reconnect().Is(aos::ErrorEnum::eFailed));
}
