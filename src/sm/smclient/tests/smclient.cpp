/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <atomic>
#include <future>
#include <thread>

#include <gmock/gmock.h>
#include <google/protobuf/text_format.h>
#include <google/protobuf/util/message_differencer.h>

#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/mocks/instancestatusprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>

#include <common/iamclient/tests/mocks/tlscredentialsmock.hpp>
#include <core/common/networkmanager/tests/mocks/pendingupdatehandlermock.hpp>
#include <core/sm/tests/mocks/launchermock.hpp>
#include <core/sm/tests/mocks/resourcemanagermock.hpp>
#include <sm/smclient/smclient.hpp>
#include <sm/smclient/tests/mocks/jsonprovidermock.hpp>
#include <sm/smclient/tests/mocks/logprovidermock.hpp>
#include <sm/smclient/tests/mocks/monitoringmock.hpp>
#include <sm/smclient/tests/mocks/nodeconfighandlermock.hpp>
#include <sm/smclient/tests/mocks/runtimeinfoprovidermock.hpp>
#include <sm/smclient/tests/mocks/statushandlermock.hpp>
#include <sm/smclient/tests/stubs/smservicestub.hpp>

using namespace testing;
using namespace aos;

/***********************************************************************************************************************
 * Test fixture
 **********************************************************************************************************************/

class SMClientTest : public Test {
protected:
    void SetUp() override { tests::utils::InitLog(); }

    static sm::smclient::Config GetConfig()
    {
        sm::smclient::Config config;

        config.mCMServerURL        = "localhost:5556";
        config.mCertStorage        = "sm";
        config.mCMReconnectTimeout = 100 * Time::cMilliseconds;

        return config;
    }

    auto CreateRuntimeInfos()
    {
        auto        runtimes = std::make_unique<RuntimeInfoArray>();
        RuntimeInfo runtime;

        runtime.mRuntimeID   = "runtime1";
        runtime.mRuntimeType = "runc";
        runtime.mMaxDMIPS.SetValue(1000);
        runtime.mAllowedDMIPS.SetValue(800);
        runtime.mTotalRAM.SetValue(1024 * 1024 * 1024);
        runtime.mAllowedRAM.SetValue(512 * 1024 * 1024);
        runtime.mMaxInstances = 10;

        runtimes->PushBack(runtime);

        return runtimes;
    }

    auto CreateResourceInfos()
    {
        auto         resources = std::make_unique<StaticArray<ResourceInfo, 4>>();
        ResourceInfo resource;

        resource.mName        = "resource1";
        resource.mSharedCount = 2;

        resources->PushBack(resource);

        return resources;
    }

    auto CreateInstanceStatuses()
    {
        auto           statuses = std::make_unique<InstanceStatusArray>();
        InstanceStatus status;

        static_cast<InstanceIdent&>(status)
            = InstanceIdent {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};
        status.mVersion        = "1.0.0";
        status.mPersistent     = false;
        status.mRuntimeID      = "runtime1";
        status.mManifestDigest = "sha256:1234567890";
        status.mState          = InstanceStateEnum::eActive;

        statuses->PushBack(status);

        return statuses;
    }

    testing::NiceMock<TLSCredentialsMock>                            mTLSCredentials;
    testing::NiceMock<aos::iamclient::CertProviderMock>              mCertProvider;
    testing::NiceMock<sm::launcher::RuntimeInfoProviderMock>         mRuntimeInfoProvider;
    testing::NiceMock<sm::resourcemanager::ResourceInfoProviderMock> mResourceInfoProvider;
    testing::NiceMock<sm::nodeconfig::NodeConfigHandlerMock>         mNodeConfigHandler;
    testing::NiceMock<sm::launcher::LauncherMock>                    mLauncher;
    testing::NiceMock<sm::logging::LogProviderMock>                  mLogProvider;
    testing::NiceMock<monitoring::MonitoringMock>                    mMonitoring;
    testing::NiceMock<instancestatusprovider::ProviderMock>          mInstanceStatusProvider;
    testing::NiceMock<sm::statushandler::StatusProviderMock>         mStatusProvider;
    testing::NiceMock<sm::statushandler::StatusHandlerMock>          mStatusHandler;
    testing::NiceMock<nodeconfig::JSONProviderMock>                  mJSONProvider;
    testing::NiceMock<PendingUpdateHandlerMock>                      mPendingUpdateHandler;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(SMClientTest, RegisterSMSucceeds)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).WillOnce(Invoke([](const smproto::SMInfo& info) {
        EXPECT_EQ(info.node_id(), "test-node");
        EXPECT_EQ(info.runtimes_size(), 1);
        EXPECT_EQ(info.runtimes(0).runtime_id(), "runtime1");
        EXPECT_EQ(info.runtimes(0).type(), "runc");
        EXPECT_EQ(info.resources_size(), 1);
        EXPECT_EQ(info.resources(0).name(), "resource1");
    }));

    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).WillOnce(Invoke([](const smproto::NodeInstancesStatus& status) {
        EXPECT_EQ(status.instances_size(), 1);
        EXPECT_EQ(status.instances(0).instance().item_id(), "service1");
        EXPECT_EQ(status.instances(0).instance().version(), "1.0.0");
    }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SendSMInfoWithMultipleRuntimesAndResources)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes = std::make_unique<RuntimeInfoArray>();
    for (int i = 0; i < 3; i++) {
        RuntimeInfo runtime;
        runtime.mRuntimeID   = (std::string("runtime") + std::to_string(i)).c_str();
        runtime.mRuntimeType = "runc";
        runtimes->PushBack(runtime);
    }

    auto resources = std::make_unique<StaticArray<sm::resourcemanager::ResourceInfo, 4>>();
    for (int i = 0; i < 2; i++) {
        sm::resourcemanager::ResourceInfo resource;
        resource.mName = (std::string("resource") + std::to_string(i)).c_str();
        resources->PushBack(resource);
    }

    auto statuses = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).WillOnce(Invoke([](const smproto::SMInfo& info) {
        EXPECT_EQ(info.runtimes_size(), 3);
        EXPECT_EQ(info.resources_size(), 2);
    }));

    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SendNodeInstancesStatusWithMultipleInstances)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();

    auto statuses = std::make_unique<InstanceStatusArray>();
    for (int i = 0; i < 3; i++) {
        InstanceStatus status;
        static_cast<InstanceIdent&>(status) = InstanceIdent {(std::string("service") + std::to_string(i)).c_str(),
            "1.0.0", "subject1", static_cast<uint64_t>(i), UpdateItemTypeEnum::eService};
        status.mVersion                     = "1.0.0";
        status.mRuntimeID                   = "runtime1";
        status.mState                       = InstanceStateEnum::eActive;
        statuses->PushBack(status);
    }

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);

    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).WillOnce(Invoke([](const smproto::NodeInstancesStatus& status) {
        EXPECT_EQ(status.instances_size(), 3);
        EXPECT_EQ(status.instances(0).instance().item_id(), "service0");
        EXPECT_EQ(status.instances(1).instance().item_id(), "service1");
        EXPECT_EQ(status.instances(2).instance().item_id(), "service2");
    }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitNodeInstancesStatus();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, ClientNotStarted)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    EXPECT_CALL(*server, OnSMInfo(_)).Times(0);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(0);

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop should return no error if start wasn't called";
}

TEST_F(SMClientTest, SecondStartReturnsError)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "First Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    err = client->Start();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << "Second Start should fail";

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SendNodeInstancesStatusesCallback)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(AtLeast(1));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    InstanceStatusArray callbackStatuses;
    InstanceStatus      status;
    static_cast<InstanceIdent&>(status)
        = InstanceIdent {"callback-service", "1.0.0", "subject1", 1, UpdateItemTypeEnum::eService};
    status.mVersion   = "2.0.0";
    status.mRuntimeID = "runtime1";
    status.mState     = InstanceStateEnum::eActive;
    callbackStatuses.PushBack(status);

    err = client->SendNodeInstancesStatuses(callbackStatuses);
    ASSERT_TRUE(err.IsNone()) << "SendNodeInstancesStatuses failed";

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SendInstanceStatus)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);
    EXPECT_CALL(*server, OnInstanceStatus(_)).WillOnce(Invoke([](const smproto::InstanceStatus& status) {
        EXPECT_EQ(status.instance().item_id(), "update-service");
        EXPECT_EQ(status.node_id(), "test-node");
        EXPECT_EQ(status.state(), "active");
    }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    InstanceStatus status;
    static_cast<InstanceIdent&>(status)
        = InstanceIdent {"update-service", "1.0.0", "subject1", 2, UpdateItemTypeEnum::eService};
    status.mVersion   = "3.0.0";
    status.mRuntimeID = "runtime1";
    status.mNodeID    = "test-node";
    status.mState     = InstanceStateEnum::eActive;

    err = client->SendInstanceStatus(status);
    ASSERT_TRUE(err.IsNone()) << "SendInstanceStatus failed";

    server->WaitInstanceStatus();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, InstanceStatusIsSentAfterLaunchFinished)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    std::promise<void> launchFinished;
    auto               launchFinishedFuture = launchFinished.get_future().share();
    std::atomic_bool   launched {};

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    // The launcher provides the statuses when the launch is finished.
    EXPECT_CALL(mInstanceStatusProvider, GetInstancesStatuses(_))
        .WillRepeatedly(Invoke([launchFinishedFuture](Array<InstanceStatus>&) {
            launchFinishedFuture.wait();

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).WillOnce(Invoke([&launched](const smproto::NodeInstancesStatus&) {
        EXPECT_TRUE(launched.load());
    }));
    EXPECT_CALL(*server, OnInstanceStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();

    InstanceStatus status;
    static_cast<InstanceIdent&>(status)
        = InstanceIdent {"update-service", "1.0.0", "subject1", 2, UpdateItemTypeEnum::eService};
    status.mNodeID = "test-node";
    status.mState  = InstanceStateEnum::eActive;

    // CM gets the instance status with the node instances statuses, which are sent when the launch is finished.
    err = client->SendInstanceStatus(status);
    EXPECT_TRUE(err.Is(ErrorEnum::eWrongState)) << err.Message();

    launched = true;
    launchFinished.set_value();

    server->WaitNodeInstancesStatus();

    err = client->SendInstanceStatus(status);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    server->WaitInstanceStatus();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SendMonitoringData)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);
    EXPECT_CALL(*server, OnInstantMonitoring(_)).WillOnce(Invoke([](const smproto::InstantMonitoring& monitoring) {
        EXPECT_TRUE(monitoring.has_node_monitoring());
        EXPECT_EQ(monitoring.instances_monitoring_size(), 2);
        EXPECT_EQ(monitoring.instances_monitoring(0).instance().item_id(), "service1");
        EXPECT_EQ(monitoring.instances_monitoring(0).runtime_id(), "runtime1");
        EXPECT_EQ(monitoring.instances_monitoring(1).instance().item_id(), "service2");
        EXPECT_EQ(monitoring.instances_monitoring(1).runtime_id(), "runtime2");
    }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    aos::monitoring::NodeMonitoringData monitoringData;
    monitoringData.mMonitoringData.mTimestamp = Time::Now();
    monitoringData.mNodeID                    = "test-node";

    monitoringData.mMonitoringData.mRAM      = 1024 * 1024 * 512; // 512 MB
    monitoringData.mMonitoringData.mCPU      = 50.5;
    monitoringData.mMonitoringData.mDownload = 1000;
    monitoringData.mMonitoringData.mUpload   = 500;

    aos::monitoring::InstanceMonitoringData instance1;
    instance1.mInstanceIdent  = InstanceIdent {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};
    instance1.mRuntimeID      = "runtime1";
    instance1.mMonitoringData = monitoringData.mMonitoringData;
    monitoringData.mInstances.PushBack(instance1);

    aos::monitoring::InstanceMonitoringData instance2;
    instance2.mInstanceIdent  = InstanceIdent {"service2", "1.0.0", "subject1", 1, UpdateItemTypeEnum::eService};
    instance2.mRuntimeID      = "runtime2";
    instance2.mMonitoringData = monitoringData.mMonitoringData;
    monitoringData.mInstances.PushBack(instance2);

    err = client->SendMonitoringData(monitoringData);
    ASSERT_TRUE(err.IsNone()) << "SendMonitoringData failed";

    server->WaitInstantMonitoring();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SendAlert)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    EXPECT_CALL(*server, OnAlert(_))
        .Times(6)
        .WillOnce(Invoke([](const smproto::Alert& alert) {
            // SystemAlert
            EXPECT_TRUE(alert.has_timestamp());
            EXPECT_TRUE(alert.has_system_alert());
            EXPECT_EQ(alert.system_alert().message(), "System alert message");
        }))
        .WillOnce(Invoke([](const smproto::Alert& alert) {
            // CoreAlert
            EXPECT_TRUE(alert.has_timestamp());
            EXPECT_TRUE(alert.has_core_alert());
            EXPECT_EQ(alert.core_alert().core_component(), "SM");
            EXPECT_EQ(alert.core_alert().message(), "Core alert message");
        }))
        .WillOnce(Invoke([](const smproto::Alert& alert) {
            // SystemQuotaAlert
            EXPECT_TRUE(alert.has_timestamp());
            EXPECT_TRUE(alert.has_system_quota_alert());
            EXPECT_EQ(alert.system_quota_alert().parameter(), "ram");
            EXPECT_EQ(alert.system_quota_alert().value(), 1024);
            EXPECT_EQ(alert.system_quota_alert().status(), "raise");
        }))
        .WillOnce(Invoke([](const smproto::Alert& alert) {
            // InstanceQuotaAlert
            EXPECT_TRUE(alert.has_timestamp());
            EXPECT_TRUE(alert.has_instance_quota_alert());
            EXPECT_EQ(alert.instance_quota_alert().instance().item_id(), "service1");
            EXPECT_EQ(alert.instance_quota_alert().parameter(), "cpu");
            EXPECT_EQ(alert.instance_quota_alert().value(), 90);
            EXPECT_EQ(alert.instance_quota_alert().status(), "raise");
        }))
        .WillOnce(Invoke([](const smproto::Alert& alert) {
            // ResourceAllocateAlert
            EXPECT_TRUE(alert.has_timestamp());
            EXPECT_TRUE(alert.has_resource_allocate_alert());
            EXPECT_EQ(alert.resource_allocate_alert().instance().item_id(), "service1");
            EXPECT_EQ(alert.resource_allocate_alert().resource(), "gpu");
            EXPECT_EQ(alert.resource_allocate_alert().message(), "Resource allocation failed");
        }))
        .WillOnce(Invoke([](const smproto::Alert& alert) {
            // InstanceAlert
            EXPECT_TRUE(alert.has_timestamp());
            EXPECT_TRUE(alert.has_instance_alert());
            EXPECT_EQ(alert.instance_alert().instance().item_id(), "service1");
            EXPECT_EQ(alert.instance_alert().instance().version(), "1.0.0");
            EXPECT_EQ(alert.instance_alert().message(), "Instance alert message");
        }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    // Send SystemAlert
    {
        SystemAlert alert;
        alert.mTimestamp = Time::Now();
        alert.mNodeID    = "test-node";
        alert.mMessage   = "System alert message";

        err = client->SendAlert(AlertVariant(alert));
        ASSERT_TRUE(err.IsNone()) << "SendAlert(SystemAlert) failed";
        server->WaitAlert();
    }

    // Send CoreAlert
    {
        CoreAlert alert;
        alert.mTimestamp     = Time::Now();
        alert.mNodeID        = "test-node";
        alert.mCoreComponent = CoreComponentEnum::eSM;
        alert.mMessage       = "Core alert message";

        err = client->SendAlert(AlertVariant(alert));
        ASSERT_TRUE(err.IsNone()) << "SendAlert(CoreAlert) failed";
        server->WaitAlert();
    }

    // Send SystemQuotaAlert
    {
        SystemQuotaAlert alert;
        alert.mTimestamp = Time::Now();
        alert.mNodeID    = "test-node";
        alert.mParameter = "ram";
        alert.mValue     = 1024;
        alert.mState     = QuotaAlertStateEnum::eRaise;

        err = client->SendAlert(AlertVariant(alert));
        ASSERT_TRUE(err.IsNone()) << "SendAlert(SystemQuotaAlert) failed";
        server->WaitAlert();
    }

    // Send InstanceQuotaAlert
    {
        InstanceQuotaAlert alert;
        alert.mTimestamp = Time::Now();
        static_cast<InstanceIdent&>(alert)
            = InstanceIdent {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};
        alert.mParameter = "cpu";
        alert.mValue     = 90;
        alert.mState     = QuotaAlertStateEnum::eRaise;

        err = client->SendAlert(AlertVariant(alert));
        ASSERT_TRUE(err.IsNone()) << "SendAlert(InstanceQuotaAlert) failed";
        server->WaitAlert();
    }

    // Send ResourceAllocateAlert
    {
        ResourceAllocateAlert alert;
        alert.mTimestamp = Time::Now();
        alert.mNodeID    = "test-node";
        static_cast<InstanceIdent&>(alert)
            = InstanceIdent {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};
        alert.mResource = "gpu";
        alert.mMessage  = "Resource allocation failed";

        err = client->SendAlert(AlertVariant(alert));
        ASSERT_TRUE(err.IsNone()) << "SendAlert(ResourceAllocateAlert) failed";
        server->WaitAlert();
    }

    // Send InstanceAlert
    {
        InstanceAlert alert;
        alert.mTimestamp = Time::Now();
        static_cast<InstanceIdent&>(alert)
            = InstanceIdent {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};
        alert.mVersion = "1.0.0";
        alert.mMessage = "Instance alert message";

        err = client->SendAlert(AlertVariant(alert));
        ASSERT_TRUE(err.IsNone()) << "SendAlert(InstanceAlert) failed";
        server->WaitAlert();
    }

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, GetBlobInfo)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    auto blobInfo = std::make_unique<BlobInfo>();

    err = client->GetBlobInfo("sha256:1234567890abcdef", *blobInfo);
    ASSERT_TRUE(err.IsNone()) << "GetBlobInfo failed";

    const uint8_t cSHA256[] = {1, 2, 3, 4};

    EXPECT_EQ(blobInfo->mDigest, "sha256:1234567890abcdef");
    ASSERT_EQ(blobInfo->mURLs.Size(), 2);
    EXPECT_EQ(blobInfo->mURLs[0], "http://example.com/blobs/sha256:1234567890abcdef");
    EXPECT_EQ(blobInfo->mURLs[1], "http://mirror.example.com/blobs/sha256:1234567890abcdef");
    EXPECT_EQ(blobInfo->mSHA256, Array<uint8_t>(cSHA256, sizeof(cSHA256)));
    EXPECT_EQ(blobInfo->mSize, 1024);

    err = client->GetBlobInfo(SMServiceStub::cMissingBlobDigest, *blobInfo);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << "GetBlobInfo should fail for missing blob";

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, ProcessGetNodeConfigStatus)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(mNodeConfigHandler, GetNodeConfigStatus(_)).WillOnce(Invoke([](NodeConfigStatus& status) {
        status.mState   = UnitConfigStateEnum::eInstalled;
        status.mVersion = "1.0.0";
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);
    EXPECT_CALL(*server, OnNodeConfigStatus(_)).WillOnce(Invoke([](const smproto::NodeConfigStatus& status) {
        EXPECT_EQ(status.state(), "installed");
        EXPECT_EQ(status.version(), "1.0.0");
    }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    server->SendGetNodeConfigStatus();
    server->WaitNodeConfigStatus();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, ProcessRunInstancesRequest)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(mLauncher, RunInstances(_, _))
        .WillOnce(Invoke([](const Array<InstanceInfo>& instances, Array<InstanceStatus>& runStatuses) {
            EXPECT_EQ(instances.Size(), 1);
            EXPECT_EQ(instances[0].mItemID, "start-service");

            InstanceStatus status;

            static_cast<InstanceIdent&>(status) = static_cast<const InstanceIdent&>(instances[0]);
            status.mState                       = InstanceStateEnum::eActivating;

            return runStatuses.PushBack(status);
        }));

    EXPECT_CALL(*server, OnRunInstancesResponse(_)).WillOnce(Invoke([](const smproto::RunInstancesResponse& response) {
        ASSERT_EQ(response.instances_size(), 1);
        EXPECT_EQ(response.instances(0).instance().item_id(), "start-service");
        EXPECT_EQ(response.instances(0).state(), "activating");
    }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    smproto::InstanceInfo startInstance;
    startInstance.mutable_instance()->set_item_id("start-service");
    startInstance.mutable_instance()->set_subject_id("subject1");
    startInstance.mutable_instance()->set_instance(0);

    server->SendRunInstancesRequest({startInstance});

    EXPECT_TRUE(server->WaitRunInstancesResponse());

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, ProcessOtherNodesInstancesStatuses)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));

    std::promise<void> otherStatusesReceived;
    std::promise<void> otherStatusReceived;

    EXPECT_CALL(mStatusHandler, SetOtherNodesInstancesStatuses(_))
        .WillOnce(Invoke([&otherStatusesReceived](const Array<InstanceStatus>& statuses) {
            EXPECT_EQ(statuses.Size(), 2);

            if (statuses.Size() == 2) {
                EXPECT_EQ(statuses[0].mItemID, "service1");
                EXPECT_EQ(statuses[0].mNodeID, "node1");
                EXPECT_EQ(statuses[1].mItemID, "service2");
                EXPECT_TRUE(statuses[1].mNodeID.IsEmpty());
            }

            otherStatusesReceived.set_value();

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusHandler, SetOtherNodeInstanceStatus(_))
        .WillOnce(Invoke([&otherStatusReceived](const InstanceStatus& status) {
            EXPECT_EQ(status.mItemID, "service3");
            EXPECT_EQ(status.mNodeID, "node2");
            EXPECT_EQ(status.mState, InstanceStateEnum::eActive);

            otherStatusReceived.set_value();

            return ErrorEnum::eNone;
        }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    auto createStatus = [](const std::string& itemID, const std::string& nodeID) {
        smproto::InstanceStatus status;

        status.mutable_instance()->set_item_id(itemID);
        status.mutable_instance()->set_subject_id("subject1");
        status.set_node_id(nodeID);
        status.set_state("active");

        return status;
    };

    server->SendOtherNodeInstancesStatuses({createStatus("service1", "node1"), createStatus("service2", "")});
    server->SendInstanceStatus(createStatus("service3", "node2"));

    EXPECT_EQ(otherStatusesReceived.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    EXPECT_EQ(otherStatusReceived.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, ProcessGetAverageMonitoring)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(mMonitoring, GetAverageMonitoringData(_))
        .WillOnce(Invoke([](aos::monitoring::NodeMonitoringData& data) {
            data.mNodeID                   = "test-node";
            data.mMonitoringData.mRAM      = 512 * 1024 * 1024;
            data.mMonitoringData.mCPU      = 25;
            data.mMonitoringData.mDownload = 1000;
            data.mMonitoringData.mUpload   = 500;
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);
    EXPECT_CALL(*server, OnAverageMonitoring(_)).WillOnce(Invoke([](const smproto::AverageMonitoring& monitoring) {
        EXPECT_TRUE(monitoring.has_node_monitoring());
        EXPECT_EQ(monitoring.node_monitoring().ram(), 512 * 1024 * 1024);
        EXPECT_EQ(monitoring.node_monitoring().cpu(), 25);
    }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    server->SendGetAverageMonitoring();
    server->WaitAverageMonitoring();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, ProcessSystemLogRequest)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(mLogProvider, GetSystemLog(_)).WillOnce(Invoke([](const RequestLog& request) {
        EXPECT_EQ(request.mCorrelationID, "correlation-123");
        EXPECT_EQ(request.mLogType, LogTypeEnum::eSystemLog);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    server->SendSystemLogRequest("correlation-123");

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, GetNodeNetworkParams)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnGetNodeNetworkParams(_, _))
        .WillOnce(Invoke(
            [](const smproto::GetNodeNetworkParamsRequest* request, smproto::GetNodeNetworkParamsResponse* response) {
                EXPECT_EQ(request->network_id(), "network1");
                EXPECT_EQ(request->node_id(), "node1");

                response->set_subnet("192.168.1.0/24");
                response->set_ip("192.168.1.1");
                response->set_vlan_id(100);

                return grpc::Status::OK;
            }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    NetworkParams result;

    err = client->GetNodeNetworkParams("network1", "node1", result);
    ASSERT_TRUE(err.IsNone()) << "GetNodeNetworkParams failed: " << err.Message();

    EXPECT_EQ(result.mSubnet, "192.168.1.0/24");
    EXPECT_EQ(result.mIP, "192.168.1.1");
    EXPECT_EQ(result.mVlanID, 100);

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, AllocateInstanceNetwork)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnAllocateInstanceNetwork(_, _))
        .WillOnce(Invoke([](const smproto::AllocateInstanceNetworkRequest* request,
                             smproto::AllocateInstanceNetworkResponse*     response) {
            EXPECT_EQ(request->network_id(), "network1");
            EXPECT_EQ(request->node_id(), "node1");
            EXPECT_EQ(request->instance().item_id(), "service1");
            EXPECT_EQ(request->instance().subject_id(), "subject1");
            EXPECT_EQ(request->instance().instance(), 0);

            response->set_subnet("192.168.1.0/24");
            response->set_ip("192.168.1.10");
            response->add_dns_servers("8.8.8.8");

            return grpc::Status::OK;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    InstanceIdent           instance {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};
    UpdateItemNetworkParams serviceData;

    InstanceNetworkAllocation result;

    err = client->AllocateInstanceNetwork(instance, "network1", "node1", serviceData, result);
    ASSERT_TRUE(err.IsNone()) << "AllocateInstanceNetwork failed: " << err.Message();

    EXPECT_EQ(result.mSubnet, "192.168.1.0/24");
    EXPECT_EQ(result.mIP, "192.168.1.10");
    EXPECT_EQ(result.mDNSServers.Size(), 1);
    EXPECT_EQ(result.mDNSServers[0], "8.8.8.8");

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, ReleaseInstanceNetwork)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnReleaseInstanceNetwork(_, _))
        .WillOnce(
            Invoke([](const smproto::ReleaseInstanceNetworkRequest* request, smproto::ReleaseInstanceNetworkResponse*) {
                EXPECT_EQ(request->node_id(), "node1");
                EXPECT_EQ(request->instance().item_id(), "service1");
                EXPECT_EQ(request->instance().subject_id(), "subject1");
                EXPECT_EQ(request->instance().instance(), 0);

                return grpc::Status::OK;
            }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    InstanceIdent instance {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};

    err = client->ReleaseInstanceNetwork(instance, "node1");
    ASSERT_TRUE(err.IsNone()) << "ReleaseInstanceNetwork failed: " << err.Message();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, ReleaseNodeNetwork)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnReleaseNodeNetwork(_, _))
        .WillOnce(Invoke([](const smproto::ReleaseNodeNetworkRequest* request, smproto::ReleaseNodeNetworkResponse*) {
            EXPECT_EQ(request->network_id(), "network1");
            EXPECT_EQ(request->node_id(), "node1");

            return grpc::Status::OK;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    err = client->ReleaseNodeNetwork("network1", "node1");
    ASSERT_TRUE(err.IsNone()) << "ReleaseNodeNetwork failed: " << err.Message();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SubscribeInstanceNetworkUpdates_ReceivesUpdate)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    ASSERT_TRUE(server->WaitNetworkUpdateSubscribed());

    smproto::PendingFirewallUpdate protoUpdate;
    protoUpdate.mutable_instance()->set_item_id("serviceA");
    protoUpdate.mutable_instance()->set_subject_id("subject1");
    protoUpdate.mutable_instance()->set_instance(1);

    auto* rule = protoUpdate.add_firewall_rules();
    rule->set_dst_ip("10.0.0.5");
    rule->set_dst_port("8080");
    rule->set_proto("tcp");
    rule->set_src_ip("192.168.1.2");

    std::promise<void> handlerCalled;

    EXPECT_CALL(mPendingUpdateHandler, OnPendingFirewallUpdate(_, _))
        .WillOnce(Invoke([&](const String& nodeID, const aos::networkmanager::PendingFirewallUpdate& update) {
            EXPECT_EQ(nodeID, "test-node");
            EXPECT_EQ(update.mInstanceIdent.mItemID, "serviceA");
            EXPECT_EQ(update.mFirewallRules.Size(), 1);
            EXPECT_EQ(update.mFirewallRules[0].mDstPort, "8080");
            handlerCalled.set_value();
        }));

    server->SendPendingFirewallUpdate(protoUpdate);

    ASSERT_EQ(handlerCalled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SubscribeInstanceNetworkUpdates_ReceivesUnitNetworksUpdate)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    ASSERT_TRUE(server->WaitNetworkUpdateSubscribed());

    smproto::UnitNetworksUpdate protoUpdate;
    protoUpdate.add_network_ids("network1");
    protoUpdate.add_network_ids("network2");

    std::promise<void> handlerCalled;

    EXPECT_CALL(mPendingUpdateHandler, OnUnitNetworksUpdate(_, _))
        .WillOnce(Invoke([&](const String& nodeID, const Array<StaticString<cIDLen>>& networkIDs) {
            EXPECT_EQ(nodeID, "test-node");
            ASSERT_EQ(networkIDs.Size(), 2);
            EXPECT_EQ(networkIDs[0], "network1");
            EXPECT_EQ(networkIDs[1], "network2");
            handlerCalled.set_value();
        }));

    server->SendUnitNetworksUpdate(protoUpdate);

    ASSERT_EQ(handlerCalled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SubscribeInstanceNetworkUpdates_SkipsInvalidUnitNetworksUpdate)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    ASSERT_TRUE(server->WaitNetworkUpdateSubscribed());

    smproto::UnitNetworksUpdate invalidUpdate;
    invalidUpdate.add_network_ids("network1");
    invalidUpdate.add_network_ids(std::string(cIDLen + 1, 'a'));

    smproto::UnitNetworksUpdate validUpdate;
    validUpdate.add_network_ids("network3");

    std::promise<void> handlerCalled;

    EXPECT_CALL(mPendingUpdateHandler, OnUnitNetworksUpdate(_, _))
        .WillOnce(Invoke([&](const String& nodeID, const Array<StaticString<cIDLen>>& networkIDs) {
            EXPECT_EQ(nodeID, "test-node");
            ASSERT_EQ(networkIDs.Size(), 1);
            EXPECT_EQ(networkIDs[0], "network3");
            handlerCalled.set_value();
        }));

    server->SendUnitNetworksUpdate(invalidUpdate);
    server->SendUnitNetworksUpdate(validUpdate);

    ASSERT_EQ(handlerCalled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SyncNetworkState_SendsStateToServer)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone());

    err = client->Start();
    ASSERT_TRUE(err.IsNone());

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    EXPECT_CALL(*server, OnSyncNetworkState(_, _))
        .WillOnce(Invoke(
            [](const smproto::SyncNetworkStateRequest* request, smproto::SyncNetworkStateResponse*) -> grpc::Status {
                EXPECT_EQ(request->node_id(), "test-node");
                EXPECT_EQ(request->instances_size(), 1);
                EXPECT_EQ(request->instances(0).network_id(), "network1");
                EXPECT_EQ(request->instances(0).ip(), "172.17.0.2");
                EXPECT_EQ(request->instances(0).instance().item_id(), "serviceA");
                EXPECT_EQ(request->instances(0).firewall_rules_size(), 1);
                EXPECT_EQ(request->instances(0).firewall_rules(0).dst_port(), "8080");

                return grpc::Status::OK;
            }));

    StaticArray<InstanceNetworkStateInfo, cMaxNumInstances> instances;
    InstanceIdent                                           ident;
    ident.mItemID    = "serviceA";
    ident.mSubjectID = "subject1";
    ident.mInstance  = 1;

    StaticArray<FirewallRule, cMaxNumFirewallRules> rules;
    FirewallRule                                    rule;
    rule.mDstPort = "8080";
    rule.mProto   = "tcp";
    rules.PushBack(rule);

    instances.EmplaceBack(ident, "network1", "172.17.0.2", rules);

    err = client->SyncNetworkState("test-node", instances);
    EXPECT_TRUE(err.IsNone());

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, CloudConnectionListenerMaySendThroughClient)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);
    EXPECT_CALL(*server, OnInstanceStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone());

    // The launcher is a cloud connection listener, and it sends the instances statuses through the client.
    struct TestConnectionListener : public aos::cloudconnection::ConnectionListenerItf {
        explicit TestConnectionListener(sm::smclient::SMClient& client)
            : mClient(client)
        {
        }

        void OnConnect() override
        {
            InstanceStatus status;

            static_cast<InstanceIdent&>(status)
                = InstanceIdent {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};
            status.mState = InstanceStateEnum::eActive;

            mSendErr = mClient.SendInstanceStatus(status);
            mConnected.set_value();
        }

        void OnDisconnect() override { }

        sm::smclient::SMClient& mClient;
        Error                   mSendErr;
        std::promise<void>      mConnected;
    };

    TestConnectionListener listener {*client};

    err = client->SubscribeListener(listener);
    ASSERT_TRUE(err.IsNone());

    err = client->Start();
    ASSERT_TRUE(err.IsNone());

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    server->SendConnectionStatus(smproto::ConnectionEnum::CONNECTED);

    ASSERT_EQ(listener.mConnected.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    EXPECT_TRUE(listener.mSendErr.IsNone()) << listener.mSendErr.Message();

    server->WaitInstanceStatus();

    err = client->UnsubscribeListener(listener);
    ASSERT_TRUE(err.IsNone());

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, SubscribeListener_NotifiesOnConnect)
{
    auto server = std::make_unique<SMServiceStub>(GetConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    auto runtimes  = CreateRuntimeInfos();
    auto resources = CreateResourceInfos();
    auto statuses  = CreateInstanceStatuses();

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillRepeatedly(Return(aos::RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {
            grpc::InsecureChannelCredentials(), aos::ErrorEnum::eNone}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillRepeatedly(Invoke([&runtimes](Array<RuntimeInfo>& out) {
        for (const auto& item : *runtimes) {
            out.PushBack(item);
        }
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillRepeatedly(Invoke([&resources](Array<ResourceInfo>& out) {
            for (const auto& item : *resources) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mStatusProvider, GetNodeInstancesStatuses(_, _))
        .WillRepeatedly(Invoke([&statuses](const String&, Array<InstanceStatus>& out) {
            for (const auto& item : *statuses) {
                out.PushBack(item);
            }
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mInstanceStatusProvider,
        mStatusProvider, mStatusHandler, mJSONProvider, mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone());

    struct TestConnectListener : public aos::sm::smclient::ConnectListenerItf {
        std::promise<void> mConnected;

        void OnConnect() override { mConnected.set_value(); }
    };

    TestConnectListener listener;

    err = client->SubscribeListener(listener);
    ASSERT_TRUE(err.IsNone());

    err = client->Start();
    ASSERT_TRUE(err.IsNone());

    ASSERT_EQ(listener.mConnected.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}
