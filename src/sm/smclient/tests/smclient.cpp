/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <functional>
#include <future>
#include <thread>

#include <gmock/gmock.h>
#include <google/protobuf/text_format.h>
#include <google/protobuf/util/message_differencer.h>

#include <core/common/tests/mocks/certprovidermock.hpp>
#include <core/common/tests/mocks/cloudconnectionmock.hpp>
#include <core/common/tests/mocks/currentnodeinfoprovidermock.hpp>
#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>
#include <core/common/tools/heapallocator.hpp>

#include <common/iamclient/tests/mocks/tlscredentialsmock.hpp>
#include <core/common/networkmanager/tests/mocks/pendingupdatehandlermock.hpp>
#include <core/common/tests/mocks/instancestatusprovidermock.hpp>
#include <core/sm/statushandler/statushandler.hpp>
#include <core/sm/tests/mocks/launchermock.hpp>
#include <core/sm/tests/mocks/resourcemanagermock.hpp>
#include <sm/smclient/smclient.hpp>
#include <sm/smclient/tests/mocks/jsonprovidermock.hpp>
#include <sm/smclient/tests/mocks/logprovidermock.hpp>
#include <sm/smclient/tests/mocks/monitoringmock.hpp>
#include <sm/smclient/tests/mocks/nodeconfighandlermock.hpp>
#include <sm/smclient/tests/mocks/runtimeinfoprovidermock.hpp>
#include <sm/smclient/tests/stubs/smservicestub.hpp>

using namespace testing;
using namespace aos;

/***********************************************************************************************************************
 * Test fixture
 **********************************************************************************************************************/

class SMClientTest : public Test {
protected:
    static constexpr auto cNodeID = "test-node";

    void SetUp() override
    {
        tests::utils::InitLog();

        ON_CALL(mCurrentNodeInfoProvider, GetCurrentNodeInfo(_)).WillByDefault(Invoke([](NodeInfo& nodeInfo) {
            nodeInfo.mNodeID = cNodeID;

            return ErrorEnum::eNone;
        }));
    }

    // Waits until the visible statuses of the status handler match the condition.
    bool WaitStatuses(std::function<bool(const Array<InstanceStatus>&)> condition)
    {
        auto statuses = std::make_unique<InstanceStatusArray>();

        for (int i = 0; i < 100; i++) {
            if (mStatusHandler.GetAllInstancesStatuses(*statuses).IsNone() && condition(*statuses)) {
                return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        return false;
    }

    // Status handler sends the node instances statuses to CM through the client.
    // The node instances statuses are set as launcher sets them on start, before the client is started.
    void InitStatusHandler(sm::smclient::SMClient& client)
    {
        auto err = mStatusHandler.Init(mAllocator, mCurrentNodeInfoProvider, client, client);
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

        err = mStatusHandler.Start();
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

        auto nodeStatuses = std::make_unique<InstanceStatusArray>();

        if (mNodeStatuses != nullptr) {
            ASSERT_TRUE(nodeStatuses->Assign(*mNodeStatuses).IsNone());
        }

        for (auto& status : *nodeStatuses) {
            status.mNodeID = cNodeID;
        }

        err = mStatusHandler.SetNodeInstancesStatuses(cNodeID, *nodeStatuses);
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    }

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

    static sm::smclient::Config GetLocalConfig(
        const std::string& url = cLocalURL, Duration reconnectTimeout = 100 * Time::cMilliseconds)
    {
        auto config = GetConfig();

        config.mCMServerURL        = url;
        config.mCMReconnectTimeout = reconnectTimeout;

        return config;
    }

    static RetWithError<std::shared_ptr<grpc::ChannelCredentials>> InsecureCredentials()
    {
        return {grpc::InsecureChannelCredentials(), ErrorEnum::eNone};
    }

    void SetDefaultExpectations()
    {
        ON_CALL(mTLSCredentials, GetTLSClientCredentials()).WillByDefault(Return(InsecureCredentials()));
        ON_CALL(mTLSCredentials, GetMTLSClientCredentials(_)).WillByDefault(Return(InsecureCredentials()));
        ON_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).WillByDefault(Invoke([](Array<RuntimeInfo>& out) {
            RuntimeInfo runtime;

            runtime.mRuntimeID   = "runtime1";
            runtime.mRuntimeType = "runc";

            return out.PushBack(runtime);
        }));
        ON_CALL(mResourceInfoProvider, GetResourcesInfos(_)).WillByDefault(Return(ErrorEnum::eNone));
    }

    void InitClient(sm::smclient::SMClient& client, const sm::smclient::Config& config = GetLocalConfig(),
        bool secureConnection = false)
    {
        auto err = client.Init(config, "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
            mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler,
            mJSONProvider, mPendingUpdateHandler, secureConnection);
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

        InitStatusHandler(client);
    }

    // Starts the client and waits until the connection handshake with the server is completed.
    void StartClient(sm::smclient::SMClient& client, SMServiceStub& server)
    {
        auto err = client.Start();
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

        ASSERT_TRUE(server.WaitRegistered());
        ASSERT_TRUE(server.WaitSMInfo());
        ASSERT_TRUE(server.WaitNodeInstancesStatus());
    }

    static constexpr auto cLocalURL = "localhost:8360";

    testing::NiceMock<TLSCredentialsMock>                            mTLSCredentials;
    testing::NiceMock<aos::iamclient::CertProviderMock>              mCertProvider;
    testing::NiceMock<sm::launcher::RuntimeInfoProviderMock>         mRuntimeInfoProvider;
    testing::NiceMock<sm::resourcemanager::ResourceInfoProviderMock> mResourceInfoProvider;
    testing::NiceMock<sm::nodeconfig::NodeConfigHandlerMock>         mNodeConfigHandler;
    testing::NiceMock<sm::launcher::LauncherMock>                    mLauncher;
    testing::NiceMock<sm::logging::LogProviderMock>                  mLogProvider;
    testing::NiceMock<monitoring::MonitoringMock>                    mMonitoring;
    testing::NiceMock<nodeconfig::JSONProviderMock>                  mJSONProvider;
    testing::NiceMock<PendingUpdateHandlerMock>                      mPendingUpdateHandler;
    testing::NiceMock<aos::iamclient::CurrentNodeInfoProviderMock>   mCurrentNodeInfoProvider;
    aos::HeapAllocator                                               mAllocator;
    sm::statushandler::StatusHandler                                 mStatusHandler;
    const Array<InstanceStatus>*                                     mNodeStatuses {};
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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    std::atomic_bool nodeStatusesReceived {};

    EXPECT_CALL(*server, OnSMInfo(_)).WillOnce(Invoke([&nodeStatusesReceived](const smproto::SMInfo& info) {
        // The node instances statuses are sent before the SM info.
        EXPECT_TRUE(nodeStatusesReceived);
        EXPECT_EQ(info.node_id(), "test-node");
        EXPECT_EQ(info.runtimes_size(), 1);
        EXPECT_EQ(info.runtimes(0).runtime_id(), "runtime1");
        EXPECT_EQ(info.runtimes(0).type(), "runc");
        EXPECT_EQ(info.resources_size(), 1);
        EXPECT_EQ(info.resources(0).name(), "resource1");
    }));

    EXPECT_CALL(*server, OnNodeInstancesStatus(_))
        .WillOnce(Invoke([&nodeStatusesReceived](const smproto::NodeInstancesStatus& status) {
            nodeStatusesReceived = true;

            EXPECT_EQ(status.node_id(), "test-node");
            EXPECT_EQ(status.instances_size(), 1);
            EXPECT_EQ(status.instances(0).instance().item_id(), "service1");
            EXPECT_EQ(status.instances(0).instance().version(), "1.0.0");
        }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).WillOnce(Invoke([](const smproto::SMInfo& info) {
        EXPECT_EQ(info.runtimes_size(), 3);
        EXPECT_EQ(info.resources_size(), 2);
    }));

    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);

    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).WillOnce(Invoke([](const smproto::NodeInstancesStatus& status) {
        EXPECT_EQ(status.instances_size(), 3);
        EXPECT_EQ(status.instances(0).instance().item_id(), "service0");
        EXPECT_EQ(status.instances(1).instance().item_id(), "service1");
        EXPECT_EQ(status.instances(2).instance().item_id(), "service2");
    }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(AtLeast(1));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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

    smproto::NodeInstancesStatus sentStatus;

    EXPECT_CALL(*server, OnNodeInstancesStatus(_))
        .WillOnce(Invoke([&sentStatus](const smproto::NodeInstancesStatus& status) { sentStatus = status; }));

    err = client->SendNodeInstancesStatuses(callbackStatuses);
    ASSERT_TRUE(err.IsNone()) << "SendNodeInstancesStatuses failed";

    ASSERT_TRUE(server->WaitNodeInstancesStatus());

    EXPECT_EQ(sentStatus.node_id(), cNodeID);
    ASSERT_EQ(sentStatus.instances_size(), 1);
    EXPECT_EQ(sentStatus.instances(0).instance().item_id(), "callback-service");

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, StatusHandlerSendsInstanceStatus)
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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);
    EXPECT_CALL(*server, OnInstanceStatus(_)).WillOnce(Invoke([](const smproto::InstanceStatus& status) {
        EXPECT_EQ(status.node_id(), "test-node");
        EXPECT_EQ(status.instance().item_id(), "service1");
        EXPECT_EQ(status.state(), "failed");
    }));

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

    err = client->Start();
    ASSERT_TRUE(err.IsNone()) << "Start failed";

    server->WaitRegistered();
    server->WaitSMInfo();
    server->WaitNodeInstancesStatus();

    // Launcher sets the changed status of an instance that is in the node list.
    auto updateStatuses = CreateInstanceStatuses();

    updateStatuses->Front().mState  = InstanceStateEnum::eFailed;
    updateStatuses->Front().mNodeID = cNodeID;

    err = mStatusHandler.SetInstanceStatus(updateStatuses->Front());
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(server->WaitInstanceStatus());

    err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << "Stop failed";
}

TEST_F(SMClientTest, ReceiveOtherNodesInstancesStatuses)
{
    auto server = std::make_unique<SMServiceStub>(GetLocalConfig().mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    SetDefaultExpectations();

    InitClient(*client);
    StartClient(*client, *server);

    smproto::NodeInstancesStatus nodeStatus;

    nodeStatus.set_node_id("node2");

    auto* protoStatus = nodeStatus.add_instances();

    protoStatus->mutable_instance()->set_item_id("service2");
    protoStatus->mutable_instance()->set_subject_id("subject1");
    protoStatus->mutable_instance()->set_instance(0);
    protoStatus->set_state("active");

    server->SendNodeInstancesStatus(nodeStatus);

    // Statuses inside the list get the node ID of the list.
    ASSERT_TRUE(WaitStatuses([](const Array<InstanceStatus>& statuses) {
        return statuses.Size() == 1 && statuses.Front().mNodeID == "node2"
            && statuses.Front().mState == InstanceStateEnum::eActive;
    }));

    // Instance status carries its own node ID.
    smproto::InstanceStatus instanceStatus = *protoStatus;

    instanceStatus.set_node_id("node2");
    instanceStatus.set_state("failed");

    // The statuses of other nodes are not sent back to CM.
    EXPECT_CALL(*server, OnInstanceStatus(_)).Times(0);

    server->SendInstanceStatus(instanceStatus);

    ASSERT_TRUE(WaitStatuses([](const Array<InstanceStatus>& statuses) {
        return statuses.Size() == 1 && statuses.Front().mState == InstanceStateEnum::eFailed;
    }));

    auto err = client->Stop();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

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
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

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
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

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
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(mLauncher, RunInstances(_)).WillOnce(Invoke([](const Array<InstanceInfo>& instances) {
        EXPECT_EQ(instances.Size(), 1);
        EXPECT_EQ(instances[0].mItemID, "start-service");

        return ErrorEnum::eNone;
    }));

    // The response carries only the error: the statuses are sent by the status handler.
    EXPECT_CALL(*server, OnRunInstancesResponse(_)).WillOnce(Invoke([](const smproto::RunInstancesResponse& response) {
        EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
    }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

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
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(mLogProvider, GetSystemLog(_)).WillOnce(Invoke([](const RequestLog& request) {
        EXPECT_EQ(request.mCorrelationID, "correlation-123");
        EXPECT_EQ(request.mLogType, LogTypeEnum::eSystemLog);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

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
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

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
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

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
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnReleaseNodeNetwork(_, _))
        .WillOnce(Invoke([](const smproto::ReleaseNodeNetworkRequest* request, smproto::ReleaseNodeNetworkResponse*) {
            EXPECT_EQ(request->network_id(), "network1");
            EXPECT_EQ(request->node_id(), "node1");

            return grpc::Status::OK;
        }));

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone()) << "Init failed";

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone());

    InitStatusHandler(*client);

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
    // Launcher sets the node instances statuses on start.
    mNodeStatuses = statuses.get();

    EXPECT_CALL(*server, OnSMInfo(_)).Times(1);
    EXPECT_CALL(*server, OnNodeInstancesStatus(_)).Times(1);

    auto err = client->Init(GetConfig(), "test-node", mTLSCredentials, mCertProvider, mRuntimeInfoProvider,
        mResourceInfoProvider, mNodeConfigHandler, mLauncher, mLogProvider, mMonitoring, mStatusHandler, mJSONProvider,
        mPendingUpdateHandler, false);
    ASSERT_TRUE(err.IsNone());

    InitStatusHandler(*client);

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

/***********************************************************************************************************************
 * Tests - error paths
 **********************************************************************************************************************/

TEST_F(SMClientTest, RequestsFailWhenNotConnected)
{
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    EXPECT_FALSE(client->IsConnected());

    auto monitoringData = std::make_unique<aos::monitoring::NodeMonitoringData>();
    auto blobInfo       = std::make_unique<BlobInfo>();

    StaticArray<InstanceStatus, 1>           statuses;
    StaticArray<InstanceNetworkStateInfo, 1> networkStates;
    InstanceIdent             instance {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};
    UpdateItemNetworkParams   serviceData;
    InstanceNetworkAllocation allocation;
    NetworkParams             networkParams;

    EXPECT_TRUE(client->SendAlert(AlertVariant(SystemAlert {})).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->SendMonitoringData(*monitoringData).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->SendLog(PushLog {}).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->SendNodeInstancesStatuses(statuses).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->SendInstanceStatus(InstanceStatus {}).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->GetBlobInfo("sha256:digest", *blobInfo).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->GetNodeNetworkParams("network1", "node1", networkParams).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(
        client->AllocateInstanceNetwork(instance, "network1", "node1", serviceData, allocation).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->ReleaseInstanceNetwork(instance, "node1").Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->ReleaseNodeNetwork("network1", "node1").Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->SyncNetworkState("node1", networkStates).Is(ErrorEnum::eFailed));
}

TEST_F(SMClientTest, StartFailsOnCredentialsOrCertSubscriptionError)
{
    SetDefaultExpectations();

    // TLS credentials error.
    {
        auto client = std::make_unique<sm::smclient::SMClient>();

        InitClient(*client);

        EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
            .WillOnce(Return(RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {nullptr, ErrorEnum::eFailed}))
            .RetiresOnSaturation();

        EXPECT_TRUE(client->Start().Is(ErrorEnum::eFailed));
        EXPECT_TRUE(client->Stop().IsNone());
    }

    // MTLS credentials error.
    {
        auto client = std::make_unique<sm::smclient::SMClient>();

        InitClient(*client, GetLocalConfig(), true);

        EXPECT_CALL(mTLSCredentials, GetMTLSClientCredentials(_))
            .WillOnce(Return(RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {nullptr, ErrorEnum::eNotFound}))
            .RetiresOnSaturation();
        EXPECT_CALL(mCertProvider, SubscribeCertKeyListener(_, _)).Times(0);

        EXPECT_TRUE(client->Start().Is(ErrorEnum::eNotFound));
        EXPECT_TRUE(client->Stop().IsNone());

        Mock::VerifyAndClearExpectations(&mTLSCredentials);
        Mock::VerifyAndClearExpectations(&mCertProvider);
        SetDefaultExpectations();
    }

    // Cert subscription error.
    {
        auto client = std::make_unique<sm::smclient::SMClient>();

        InitClient(*client, GetLocalConfig(), true);

        EXPECT_CALL(mCertProvider, SubscribeCertKeyListener(_, _))
            .WillOnce(Invoke([](const String& storage, iamclient::CertKeyListenerItf&) {
                EXPECT_EQ(storage, "sm");

                return ErrorEnum::eNotSupported;
            }));
        EXPECT_CALL(mCertProvider, UnsubscribeListener(_)).Times(0);

        EXPECT_TRUE(client->Start().Is(ErrorEnum::eNotSupported));
        EXPECT_TRUE(client->Stop().IsNone());
    }
}

TEST_F(SMClientTest, SecureConnectionReconnectsOnCertChange)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client, GetLocalConfig(), true);

    auto* listener = static_cast<iamclient::CertKeyListenerItf*>(client.get());

    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials()).Times(0);
    EXPECT_CALL(mTLSCredentials, GetMTLSClientCredentials(_))
        .Times(AtLeast(3))
        .WillRepeatedly(Invoke([](const String& storage) {
            EXPECT_EQ(storage, "sm");

            return InsecureCredentials();
        }));
    EXPECT_CALL(mCertProvider, SubscribeCertKeyListener(_, _))
        .WillOnce(Invoke([listener](const String& storage, iamclient::CertKeyListenerItf& subscribed) {
            EXPECT_EQ(storage, "sm");
            EXPECT_EQ(&subscribed, listener);

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mCertProvider, SubscribeRootCertsListener(Ref(*listener))).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mCertProvider, UnsubscribeListener(Ref(*listener))).WillOnce(Return(ErrorEnum::eNone));

    StartClient(*client, *server);

    client->OnCertKeyChanged(CertInfo {});

    // Certificate change drops the connection and the client registers again.
    EXPECT_TRUE(server->WaitRegistered());
    EXPECT_TRUE(server->WaitSMInfo());
    EXPECT_TRUE(server->WaitNodeInstancesStatus());

    ASSERT_TRUE(client->Stop().IsNone());

    // Certificate change after stop is ignored: there is no connection thread to register again.
    client->OnCertKeyChanged(CertInfo {});

    EXPECT_FALSE(server->WaitRegistered(std::chrono::seconds(0)));
}

TEST_F(SMClientTest, ReconnectsAfterHandshakeFailures)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client, GetLocalConfig(cLocalURL, 10 * Time::cMilliseconds));

    // Start succeeds, the first registration fails on credentials.
    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillOnce(Return(InsecureCredentials()))
        .WillOnce(Return(RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {nullptr, ErrorEnum::eFailed}))
        .WillRepeatedly(Return(InsecureCredentials()));
    // The second registration fails to get resources info.
    EXPECT_CALL(mResourceInfoProvider, GetResourcesInfos(_))
        .WillOnce(Return(ErrorEnum::eFailed))
        .WillRepeatedly(Return(ErrorEnum::eNone));
    struct ConnectListener : public sm::smclient::ConnectListenerItf {
        std::promise<void> mConnected;

        void OnConnect() override { mConnected.set_value(); }
    };

    ConnectListener listener;

    ASSERT_TRUE(client->SubscribeListener(listener).IsNone());

    ASSERT_TRUE(client->Start().IsNone());

    // Connect listeners are notified only after the full handshake.
    ASSERT_EQ(listener.mConnected.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    EXPECT_TRUE(server->WaitNodeInstancesStatus());

    ASSERT_TRUE(client->Stop().IsNone());
}

TEST_F(SMClientTest, RequestsFailWhenServerIsDown)
{
    SetDefaultExpectations();

    const auto config = GetLocalConfig("localhost:8361");

    auto server = std::make_unique<SMServiceStub>(config.mCMServerURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client, config);

    std::promise<void> reconnected;

    // Handshakes after reconnection fail before anything is written, so the client keeps a stream to the unavailable
    // server and nobody else writes to it.
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_))
        .WillOnce(Return(ErrorEnum::eNone))
        .WillOnce(Invoke([&reconnected](Array<RuntimeInfo>&) {
            reconnected.set_value();

            return ErrorEnum::eFailed;
        }))
        .WillRepeatedly(Return(ErrorEnum::eFailed));

    StartClient(*client, *server);

    server->Shutdown();
    server.reset();

    ASSERT_EQ(reconnected.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    auto monitoringData = std::make_unique<aos::monitoring::NodeMonitoringData>();
    auto blobInfo       = std::make_unique<BlobInfo>();

    StaticArray<InstanceStatus, 1>           statuses;
    StaticArray<InstanceNetworkStateInfo, 1> networkStates;
    InstanceIdent             instance {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};
    UpdateItemNetworkParams   serviceData;
    InstanceNetworkAllocation allocation;
    NetworkParams             networkParams;

    EXPECT_TRUE(client->SendAlert(AlertVariant(SystemAlert {})).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->SendMonitoringData(*monitoringData).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->SendLog(PushLog {}).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->SendNodeInstancesStatuses(statuses).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->SendInstanceStatus(InstanceStatus {}).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->GetBlobInfo("sha256:digest", *blobInfo).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->GetNodeNetworkParams("network1", "node1", networkParams).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(
        client->AllocateInstanceNetwork(instance, "network1", "node1", serviceData, allocation).Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->ReleaseInstanceNetwork(instance, "node1").Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->ReleaseNodeNetwork("network1", "node1").Is(ErrorEnum::eFailed));
    EXPECT_TRUE(client->SyncNetworkState("node1", networkStates).Is(ErrorEnum::eFailed));

    ASSERT_TRUE(client->Stop().IsNone());
}

/***********************************************************************************************************************
 * Tests - incoming messages
 **********************************************************************************************************************/

TEST_F(SMClientTest, ProcessCheckNodeConfig)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    EXPECT_CALL(mJSONProvider, NodeConfigFromJSON(_, _)).WillOnce(Invoke([](const String& json, NodeConfig&) {
        EXPECT_EQ(json, "{\"version\":\"2.0.0\"}");

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mNodeConfigHandler, GetNodeConfigStatus(_)).WillOnce(Invoke([](NodeConfigStatus& status) {
        status.mState   = UnitConfigStateEnum::eInstalled;
        status.mVersion = "1.0.0";

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mNodeConfigHandler, CheckNodeConfig(_)).WillOnce(Invoke([](const NodeConfig& config) {
        EXPECT_EQ(config.mVersion, "2.0.0");

        return Error(ErrorEnum::eInvalidArgument, "invalid config");
    }));
    EXPECT_CALL(mNodeConfigHandler, UpdateNodeConfig(_)).Times(0);
    EXPECT_CALL(*server, OnNodeConfigStatus(_)).WillOnce(Invoke([](const smproto::NodeConfigStatus& status) {
        EXPECT_EQ(status.state(), "installed");
        EXPECT_EQ(status.version(), "2.0.0");
        EXPECT_EQ(status.error().aos_code(), static_cast<int32_t>(ErrorEnum::eInvalidArgument));
        EXPECT_EQ(status.error().message(), "invalid config");
    }));

    StartClient(*client, *server);

    server->SendCheckNodeConfig("{\"version\":\"2.0.0\"}", "2.0.0");

    EXPECT_TRUE(server->WaitNodeConfigStatus());

    ASSERT_TRUE(client->Stop().IsNone());
}

TEST_F(SMClientTest, ProcessSetNodeConfig)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    EXPECT_CALL(mJSONProvider, NodeConfigFromJSON(_, _)).WillOnce(Invoke([](const String& json, NodeConfig&) {
        EXPECT_EQ(json, "{\"version\":\"3.0.0\"}");

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mNodeConfigHandler, GetNodeConfigStatus(_)).WillOnce(Invoke([](NodeConfigStatus& status) {
        status.mState   = UnitConfigStateEnum::eInstalled;
        status.mVersion = "2.0.0";

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mNodeConfigHandler, UpdateNodeConfig(_)).WillOnce(Invoke([](const NodeConfig& config) {
        EXPECT_EQ(config.mVersion, "3.0.0");

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mNodeConfigHandler, CheckNodeConfig(_)).Times(0);
    EXPECT_CALL(*server, OnNodeConfigStatus(_)).WillOnce(Invoke([](const smproto::NodeConfigStatus& status) {
        EXPECT_EQ(status.state(), "installed");
        EXPECT_EQ(status.version(), "3.0.0");
        EXPECT_EQ(status.error().aos_code(), static_cast<int32_t>(ErrorEnum::eNone));
    }));

    StartClient(*client, *server);

    server->SendSetNodeConfig("{\"version\":\"3.0.0\"}", "3.0.0");

    EXPECT_TRUE(server->WaitNodeConfigStatus());

    ASSERT_TRUE(client->Stop().IsNone());
}

TEST_F(SMClientTest, ProcessInstanceLogRequests)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    std::promise<void> instanceLogRequested;
    std::promise<void> crashLogRequested;

    EXPECT_CALL(mLogProvider, GetInstanceLog(_)).WillOnce(Invoke([&](const RequestLog& request) {
        EXPECT_EQ(request.mCorrelationID, "instance-log");
        EXPECT_EQ(request.mLogType, LogTypeEnum::eInstanceLog);
        EXPECT_TRUE(request.mFilter.mItemID.HasValue());
        EXPECT_EQ(request.mFilter.mItemID.GetValue(), "service1");

        instanceLogRequested.set_value();

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mLogProvider, GetInstanceCrashLog(_)).WillOnce(Invoke([&](const RequestLog& request) {
        EXPECT_EQ(request.mCorrelationID, "crash-log");
        EXPECT_EQ(request.mLogType, LogTypeEnum::eCrashLog);
        EXPECT_TRUE(request.mFilter.mItemID.HasValue());
        EXPECT_EQ(request.mFilter.mItemID.GetValue(), "service2");

        crashLogRequested.set_value();

        return ErrorEnum::eNone;
    }));

    StartClient(*client, *server);

    server->SendInstanceLogRequest("instance-log", "service1");
    server->SendInstanceCrashLogRequest("crash-log", "service2");

    EXPECT_EQ(instanceLogRequested.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    EXPECT_EQ(crashLogRequested.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    ASSERT_TRUE(client->Stop().IsNone());
}

TEST_F(SMClientTest, IncomingMessageErrorsKeepConnection)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    const auto tooLongID = std::string(cIDLen + 1, 'a');

    // Messages are processed in order: get node config status, check node config (JSON error), check node config
    // (status error), set node config (JSON error), set node config (status error) and the final get node config
    // status, which is answered.
    EXPECT_CALL(mNodeConfigHandler, GetNodeConfigStatus(_))
        .WillOnce(Return(ErrorEnum::eFailed))
        .WillOnce(Return(ErrorEnum::eFailed))
        .WillOnce(Return(ErrorEnum::eFailed))
        .WillOnce(Invoke([](NodeConfigStatus& status) {
            status.mState   = UnitConfigStateEnum::eInstalled;
            status.mVersion = "final";

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(mJSONProvider, NodeConfigFromJSON(_, _))
        .WillOnce(Return(ErrorEnum::eInvalidArgument))
        .WillOnce(Return(ErrorEnum::eNone))
        .WillOnce(Return(ErrorEnum::eInvalidArgument))
        .WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mNodeConfigHandler, CheckNodeConfig(_)).Times(0);
    EXPECT_CALL(mNodeConfigHandler, UpdateNodeConfig(_)).Times(0);

    // Only the second run instances request reaches the launcher, the first one can't be converted.
    EXPECT_CALL(mLauncher, RunInstances(_)).WillOnce(Return(ErrorEnum::eFailed));

    // Log requests with too long correlation ID can't be converted.
    EXPECT_CALL(mLogProvider, GetSystemLog(_)).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(mLogProvider, GetInstanceLog(_)).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_CALL(mLogProvider, GetInstanceCrashLog(_)).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_CALL(mMonitoring, GetAverageMonitoringData(_)).WillOnce(Return(ErrorEnum::eFailed));

    // Both run instances requests are answered with the error.
    EXPECT_CALL(*server, OnRunInstancesResponse(_))
        .WillOnce(Invoke([](const smproto::RunInstancesResponse& response) {
            EXPECT_NE(response.error().aos_code(), static_cast<int>(ErrorEnum::eNone));
        }))
        .WillOnce(Invoke([](const smproto::RunInstancesResponse& response) {
            EXPECT_EQ(response.error().aos_code(), static_cast<int>(ErrorEnum::eFailed));
        }));
    EXPECT_CALL(*server, OnAverageMonitoring(_)).Times(0);
    EXPECT_CALL(*server, OnNodeConfigStatus(_)).WillOnce(Invoke([](const smproto::NodeConfigStatus& status) {
        EXPECT_EQ(status.version(), "final");
    }));

    StartClient(*client, *server);

    server->SendGetNodeConfigStatus();
    server->SendCheckNodeConfig("invalid", "1.0.0");
    server->SendCheckNodeConfig("{}", "1.0.0");
    server->SendSetNodeConfig("invalid", "1.0.0");
    server->SendSetNodeConfig("{}", "1.0.0");

    smproto::RunInstancesRequest invalidRequest;

    invalidRequest.add_instances()->set_runtime_id(tooLongID);

    server->SendRunInstancesRequest(invalidRequest);

    smproto::RunInstancesRequest validRequest;

    validRequest.add_instances()->set_runtime_id("runtime1");

    server->SendRunInstancesRequest(validRequest);

    server->SendSystemLogRequest(tooLongID);
    server->SendSystemLogRequest("system-log");
    server->SendInstanceLogRequest(tooLongID, "service1");
    server->SendInstanceLogRequest("instance-log", "service1");
    server->SendInstanceCrashLogRequest(tooLongID, "service1");
    server->SendInstanceCrashLogRequest("crash-log", "service1");
    server->SendGetAverageMonitoring();
    server->SendEmptyMessage();
    server->SendGetNodeConfigStatus();

    EXPECT_TRUE(server->WaitNodeConfigStatus());

    ASSERT_TRUE(client->Stop().IsNone());
}

TEST_F(SMClientTest, ConnectionStatusNotifiesListeners)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    StrictMock<cloudconnection::ConnectionSubscriberMock> listener;

    ASSERT_TRUE(client->SubscribeListener(listener).IsNone());
    EXPECT_TRUE(client->SubscribeListener(listener).Is(ErrorEnum::eAlreadyExist));

    std::promise<void> connected;
    std::promise<void> disconnected;

    EXPECT_CALL(listener, OnConnect()).WillOnce(Invoke([&connected]() { connected.set_value(); }));
    EXPECT_CALL(listener, OnDisconnect()).WillOnce(Invoke([&disconnected]() { disconnected.set_value(); }));
    EXPECT_CALL(mNodeConfigHandler, GetNodeConfigStatus(_)).WillOnce(Return(ErrorEnum::eNone));

    StartClient(*client, *server);

    server->SendConnectionStatus(smproto::ConnectionEnum::CONNECTED);

    ASSERT_EQ(connected.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    EXPECT_TRUE(client->IsConnected());

    // The same status doesn't notify listeners again.
    server->SendConnectionStatus(smproto::ConnectionEnum::CONNECTED);
    server->SendConnectionStatus(smproto::ConnectionEnum::DISCONNECTED);

    ASSERT_EQ(disconnected.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    EXPECT_FALSE(client->IsConnected());

    ASSERT_TRUE(client->UnsubscribeListener(listener).IsNone());
    EXPECT_TRUE(client->UnsubscribeListener(listener).Is(ErrorEnum::eNotFound));

    // Unsubscribed listener isn't notified. The node config status response confirms the status is processed.
    server->SendConnectionStatus(smproto::ConnectionEnum::CONNECTED);
    server->SendGetNodeConfigStatus();

    EXPECT_TRUE(server->WaitNodeConfigStatus());
    EXPECT_TRUE(client->IsConnected());

    ASSERT_TRUE(client->Stop().IsNone());
}

TEST_F(SMClientTest, ConnectListenerSubscription)
{
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    struct ConnectListener : public sm::smclient::ConnectListenerItf {
        void OnConnect() override { }
    };

    ConnectListener listener;

    EXPECT_TRUE(client->SubscribeListener(listener).IsNone());
    EXPECT_TRUE(client->SubscribeListener(listener).Is(ErrorEnum::eAlreadyExist));
    EXPECT_TRUE(client->UnsubscribeListener(listener).IsNone());
    // Unsubscribing not subscribed listener is not an error.
    EXPECT_TRUE(client->UnsubscribeListener(listener).IsNone());
    EXPECT_TRUE(client->SubscribeListener(listener).IsNone());
}

/***********************************************************************************************************************
 * Tests - outgoing messages and requests
 **********************************************************************************************************************/

TEST_F(SMClientTest, SendLog)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    EXPECT_CALL(*server, OnLogData(_)).WillOnce(Invoke([](const smproto::LogData& log) {
        EXPECT_EQ(log.correlation_id(), "log-id");
        EXPECT_EQ(log.part_count(), 2);
        EXPECT_EQ(log.part(), 1);
        EXPECT_EQ(log.data(), "log content");
        EXPECT_EQ(log.status(), "ok");
    }));

    StartClient(*client, *server);

    PushLog log;

    log.mCorrelationID = "log-id";
    log.mNodeID        = "test-node";
    log.mPartsCount    = 2;
    log.mPart          = 1;
    log.mContent       = "log content";
    log.mStatus        = LogStatusEnum::eOK;

    auto err = client->SendLog(log);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(server->WaitLogData());

    ASSERT_TRUE(client->Stop().IsNone());
}

TEST_F(SMClientTest, RequestsReturnServerErrors)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    const auto setError = [](::common::v2::ErrorInfo& error, ErrorEnum code) {
        error.set_aos_code(static_cast<int32_t>(code));
        error.set_message("server error");
    };

    EXPECT_CALL(*server, OnGetNodeNetworkParams(_, _))
        .WillOnce(Invoke([&](const smproto::GetNodeNetworkParamsRequest*, smproto::GetNodeNetworkParamsResponse* rsp) {
            setError(*rsp->mutable_error(), ErrorEnum::eNotFound);

            return grpc::Status::OK;
        }));
    EXPECT_CALL(*server, OnAllocateInstanceNetwork(_, _))
        .WillOnce(
            Invoke([&](const smproto::AllocateInstanceNetworkRequest*, smproto::AllocateInstanceNetworkResponse* rsp) {
                setError(*rsp->mutable_error(), ErrorEnum::eNoMemory);

                return grpc::Status::OK;
            }))
        .WillOnce(Invoke(
            [](const smproto::AllocateInstanceNetworkRequest* request, smproto::AllocateInstanceNetworkResponse* rsp) {
                EXPECT_THAT(request->service_data().hosts(), ElementsAre("host1"));
                EXPECT_THAT(request->service_data().allowed_connections(), ElementsAre("service2/8080/tcp"));
                EXPECT_THAT(request->service_data().exposed_ports(), ElementsAre("9000/udp"));

                // More DNS servers than the client can hold.
                for (size_t i = 0; i <= cMaxNumDNSServers; i++) {
                    rsp->add_dns_servers("8.8.8." + std::to_string(i));
                }

                return grpc::Status::OK;
            }));
    EXPECT_CALL(*server, OnReleaseInstanceNetwork(_, _))
        .WillOnce(
            Invoke([&](const smproto::ReleaseInstanceNetworkRequest*, smproto::ReleaseInstanceNetworkResponse* rsp) {
                setError(*rsp->mutable_error(), ErrorEnum::eNotFound);

                return grpc::Status::OK;
            }));
    EXPECT_CALL(*server, OnReleaseNodeNetwork(_, _))
        .WillOnce(Invoke([&](const smproto::ReleaseNodeNetworkRequest*, smproto::ReleaseNodeNetworkResponse* rsp) {
            setError(*rsp->mutable_error(), ErrorEnum::eNotFound);

            return grpc::Status::OK;
        }));
    EXPECT_CALL(*server, OnSyncNetworkState(_, _))
        .WillOnce(Invoke([&](const smproto::SyncNetworkStateRequest*, smproto::SyncNetworkStateResponse* rsp) {
            setError(*rsp->mutable_error(), ErrorEnum::eFailed);

            return grpc::Status::OK;
        }));

    StartClient(*client, *server);

    InstanceIdent             instance {"service1", "1.0.0", "subject1", 0, UpdateItemTypeEnum::eService};
    UpdateItemNetworkParams   serviceData;
    InstanceNetworkAllocation allocation;
    NetworkParams             networkParams;

    ASSERT_TRUE(serviceData.mHosts.PushBack("host1").IsNone());
    ASSERT_TRUE(serviceData.mAllowedConnections.PushBack("service2/8080/tcp").IsNone());
    ASSERT_TRUE(serviceData.mExposedPorts.PushBack("9000/udp").IsNone());

    auto err = client->GetNodeNetworkParams("network1", "node1", networkParams);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);

    err = client->AllocateInstanceNetwork(instance, "network1", "node1", serviceData, allocation);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);

    err = client->AllocateInstanceNetwork(instance, "network1", "node1", serviceData, allocation);
    EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);

    err = client->ReleaseInstanceNetwork(instance, "node1");
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);

    err = client->ReleaseNodeNetwork("network1", "node1");
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);

    StaticArray<InstanceNetworkStateInfo, 1> networkStates;

    err = client->SyncNetworkState("node1", networkStates);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    auto blobInfo = std::make_unique<BlobInfo>();

    err = client->GetBlobInfo(SMServiceStub::cInvalidBlobDigest, *blobInfo);
    EXPECT_FALSE(err.IsNone());

    ASSERT_TRUE(client->Stop().IsNone());
}

TEST_F(SMClientTest, SubscribeInstanceNetworkUpdates_SkipsInvalidUpdates)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    StartClient(*client, *server);

    ASSERT_TRUE(server->WaitNetworkUpdateSubscribed());

    // More firewall rules than the client can hold.
    smproto::PendingFirewallUpdate invalidFirewallUpdate;

    invalidFirewallUpdate.mutable_instance()->set_item_id("invalid");

    for (size_t i = 0; i <= cMaxNumFirewallRules; i++) {
        invalidFirewallUpdate.add_firewall_rules()->set_dst_port(std::to_string(8000 + i));
    }

    // More network IDs than the client can hold.
    smproto::UnitNetworksUpdate invalidNetworksUpdate;

    for (size_t i = 0; i <= cMaxNumOwners; i++) {
        invalidNetworksUpdate.add_network_ids("network" + std::to_string(i));
    }

    smproto::PendingFirewallUpdate validFirewallUpdate;

    validFirewallUpdate.mutable_instance()->set_item_id("valid");

    std::promise<void> handlerCalled;

    EXPECT_CALL(mPendingUpdateHandler, OnUnitNetworksUpdate(_, _)).Times(0);
    EXPECT_CALL(mPendingUpdateHandler, OnPendingFirewallUpdate(_, _))
        .WillOnce(Invoke([&](const String& nodeID, const aos::networkmanager::PendingFirewallUpdate& update) {
            EXPECT_EQ(nodeID, "test-node");
            EXPECT_EQ(update.mInstanceIdent.mItemID, "valid");
            handlerCalled.set_value();
        }));

    server->SendPendingFirewallUpdate(invalidFirewallUpdate);
    server->SendUnitNetworksUpdate(invalidNetworksUpdate);
    server->SendPendingFirewallUpdate(validFirewallUpdate);

    ASSERT_EQ(handlerCalled.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    ASSERT_TRUE(client->Stop().IsNone());
}

TEST_F(SMClientTest, ResponseWriteFailsWhenConnectionIsDropped)
{
    SetDefaultExpectations();

    auto server = std::make_unique<SMServiceStub>(cLocalURL);
    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client, GetLocalConfig(cLocalURL, 10 * Time::cMilliseconds));

    // Each handler drops the connection (certificate change cancels the stream) before the response is written, so
    // the response is lost and the client reconnects.
    const auto dropConnection = [&client]() { client->OnCertKeyChanged(CertInfo {}); };

    EXPECT_CALL(mNodeConfigHandler, GetNodeConfigStatus(_)).WillRepeatedly(Invoke([&](NodeConfigStatus&) {
        dropConnection();

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mJSONProvider, NodeConfigFromJSON(_, _)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(mNodeConfigHandler, CheckNodeConfig(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mNodeConfigHandler, UpdateNodeConfig(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(mLauncher, RunInstances(_)).WillOnce(Invoke([&](const Array<InstanceInfo>&) {
        dropConnection();

        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(mMonitoring, GetAverageMonitoringData(_)).WillOnce(Invoke([&](aos::monitoring::NodeMonitoringData&) {
        dropConnection();

        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*server, OnNodeConfigStatus(_)).Times(0);
    EXPECT_CALL(*server, OnRunInstancesResponse(_)).Times(0);
    EXPECT_CALL(*server, OnAverageMonitoring(_)).Times(0);

    StartClient(*client, *server);

    const std::vector<std::function<void()>> requests = {
        [&server]() { server->SendGetNodeConfigStatus(); },
        [&server]() { server->SendCheckNodeConfig("{}", "1.0.0"); },
        [&server]() { server->SendSetNodeConfig("{}", "1.0.0"); },
        [&server]() { server->SendRunInstancesRequest(smproto::RunInstancesRequest {}); },
        [&server]() { server->SendGetAverageMonitoring(); },
    };

    for (const auto& sendRequest : requests) {
        sendRequest();

        // Reconnection confirms the request is processed.
        ASSERT_TRUE(server->WaitRegistered());
        ASSERT_TRUE(server->WaitSMInfo());
        ASSERT_TRUE(server->WaitNodeInstancesStatus());
    }

    ASSERT_TRUE(client->Stop().IsNone());
}

TEST_F(SMClientTest, StopBeforeConnectionIsEstablished)
{
    SetDefaultExpectations();

    auto client = std::make_unique<sm::smclient::SMClient>();

    InitClient(*client);

    std::promise<void> registrationFailed;

    // Start gets credentials, all registration attempts fail, so the client never gets network stub.
    EXPECT_CALL(mTLSCredentials, GetTLSClientCredentials())
        .WillOnce(Return(InsecureCredentials()))
        .WillOnce(Invoke([&registrationFailed]() {
            registrationFailed.set_value();

            return RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {nullptr, ErrorEnum::eFailed};
        }))
        .WillRepeatedly(Return(RetWithError<std::shared_ptr<grpc::ChannelCredentials>> {nullptr, ErrorEnum::eFailed}));
    EXPECT_CALL(mRuntimeInfoProvider, GetRuntimesInfos(_)).Times(0);

    ASSERT_TRUE(client->Start().IsNone());

    ASSERT_EQ(registrationFailed.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    EXPECT_FALSE(client->IsConnected());

    // Stop wakes up both the connection and the network update threads.
    ASSERT_TRUE(client->Stop().IsNone());
}
