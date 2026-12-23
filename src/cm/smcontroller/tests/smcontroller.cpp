/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <future>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <core/common/tests/mocks/statushandlermock.hpp>
#include <core/common/tests/utils/log.hpp>

#include <cm/networkmanager/tests/mocks/updatesubscriptionlistenermock.hpp>
#include <cm/smcontroller/smcontroller.hpp>
#include <common/pbconvert/sm.hpp>

#include "stubs/alertsreceiverstub.hpp"
#include "stubs/blobinfoproviderstub.hpp"
#include "stubs/certloaderstub.hpp"
#include "stubs/certproviderstub.hpp"
#include "stubs/cloudconnectionstub.hpp"
#include "stubs/instancestatusreceiverstub.hpp"
#include "stubs/launchersenderstub.hpp"
#include "stubs/monitoringreceiverstub.hpp"
#include "stubs/networkproviderstub.hpp"
#include "stubs/smclientstub.hpp"
#include "stubs/smcontrollersenderstub.hpp"
#include "stubs/sminforeceiverstub.hpp"
#include "stubs/x509providerstub.hpp"

using namespace testing;

namespace aos::cm::smcontroller {

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class SMControllerTest : public Test {
protected:
    static constexpr auto cMainNodeID      = "main";
    static constexpr auto cSecondaryNodeID = "secondary";

    void SetUp() override
    {
        tests::utils::InitLog();

        mConfig.mCMServerURL = "localhost:8094";

        auto err = mSMController.Init(mConfig, mCloudConnection, mCertProvider, mCertLoader, mX509Provider,
            mBlobInfoProvider, mAlertsReceiver, mSMControllerSender, mLauncherSender, mMonitoringReceiver,
            mInstanceStatusReceiver, mStatusHandler, mSMInfoReceiver, mNetworkProvider, mUpdateSubscriptionListener,
            true);
        ASSERT_TRUE(err.IsNone()) << err.Message();

        err = mSMController.Start();
        ASSERT_TRUE(err.IsNone()) << err.Message();
    }

    void TearDown() override
    {
        auto err = mSMController.Stop();

        EXPECT_TRUE(err.IsNone()) << err.Message();
    }

    InstanceIdent CreateInstanceIdent(const char* serviceID, const char* subjectID, uint64_t instance)
    {
        InstanceIdent ident;

        ident.mItemID    = serviceID;
        ident.mSubjectID = subjectID;
        ident.mInstance  = instance;

        return ident;
    }

    EnvVarsInstanceInfo CreateEnvVarsInstanceInfo(
        const char* serviceID, const char* subjectID, uint64_t instance, const char* varName, const char* varValue)
    {
        EnvVarsInstanceInfo envVarsInstance;

        envVarsInstance.mItemID.SetValue(serviceID);
        envVarsInstance.mSubjectID.SetValue(subjectID);
        envVarsInstance.mInstance.SetValue(instance);

        EnvVarInfo var;

        var.mName  = varName;
        var.mValue = varValue;
        envVarsInstance.mVariables.PushBack(var);

        return envVarsInstance;
    }

    SMController mSMController;
    Config       mConfig;

    CloudConnectionStub                       mCloudConnection;
    iamclient::CertProviderStub               mCertProvider;
    crypto::CertLoaderStub                    mCertLoader;
    crypto::x509::ProviderStub                mX509Provider;
    BlobInfoProviderStub                      mBlobInfoProvider;
    alerts::ReceiverStub                      mAlertsReceiver;
    SenderStub                                mSMControllerSender;
    launcher::SenderStub                      mLauncherSender;
    monitoring::ReceiverStub                  mMonitoringReceiver;
    launcher::InstanceStatusReceiverStub      mInstanceStatusReceiver;
    NiceMock<aos::statushandler::HandlerMock> mStatusHandler;
    nodeinfoprovider::SMInfoReceiverStub      mSMInfoReceiver;
    NetworkProviderStub                       mNetworkProvider;

    NiceMock<networkmanager::MockUpdateSubscriptionListener> mUpdateSubscriptionListener;
};

class SMControllerStartTest : public SMControllerTest {
protected:
    void SetUp() override { tests::utils::InitLog(); }

    void TearDown() override { }

    Error InitAndStart(const std::string& serverURL, bool insecure = true)
    {
        mConfig.mCMServerURL = serverURL;

        if (auto err = mSMController.Init(mConfig, mCloudConnection, mCertProvider, mCertLoader, mX509Provider,
                mBlobInfoProvider, mAlertsReceiver, mSMControllerSender, mLauncherSender, mMonitoringReceiver,
                mInstanceStatusReceiver, mStatusHandler, mSMInfoReceiver, mNetworkProvider, mUpdateSubscriptionListener,
                insecure);
            !err.IsNone()) {
            return err;
        }

        return mSMController.Start();
    }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(SMControllerTest, SMClientConnected)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for connection
    err = mSMInfoReceiver.WaitConnect(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(mSMInfoReceiver.IsNodeConnected(cMainNodeID));

    // 3) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_TRUE(mSMInfoReceiver.HasSMInfo(cMainNodeID));

    auto smInfo = mSMInfoReceiver.GetSMInfo(cMainNodeID);

    EXPECT_EQ(smInfo.mNodeID, String(cMainNodeID));

    // 4) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 5) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    EXPECT_FALSE(mSMInfoReceiver.IsNodeConnected(cMainNodeID));
}

TEST_F(SMControllerTest, CheckNodeConfig)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 3) Check node config
    NodeConfig nodeConfig;

    nodeConfig.mNodeID   = cMainNodeID;
    nodeConfig.mNodeType = "main";
    nodeConfig.mVersion  = "1.0.0";
    // check OK
    err = mSMController.CheckNodeConfig(cMainNodeID, nodeConfig);
    EXPECT_TRUE(err.IsNone()) << err.Message();
    // check Not Found
    err = mSMController.CheckNodeConfig(cSecondaryNodeID, nodeConfig);
    EXPECT_FALSE(err.IsNone()) << err.Message();

    // 4) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 5) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, UpdateNodeConfig)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 3) Update node config
    NodeConfig nodeConfig;

    nodeConfig.mNodeID   = cMainNodeID;
    nodeConfig.mNodeType = "main";
    nodeConfig.mVersion  = "1.0.0";
    // update OK
    err = mSMController.UpdateNodeConfig(cMainNodeID, nodeConfig);
    EXPECT_TRUE(err.IsNone()) << err.Message();
    // update Not Found
    err = mSMController.UpdateNodeConfig(cSecondaryNodeID, nodeConfig);
    EXPECT_FALSE(err.IsNone()) << err.Message();

    // 4) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 5) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, GetNodeConfigStatus)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_TRUE(mSMInfoReceiver.HasSMInfo(cMainNodeID));

    // 3) Get node config status
    NodeConfigStatus status;

    // get OK
    err = mSMController.GetNodeConfigStatus(cMainNodeID, status);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    // get Not Found
    err = mSMController.GetNodeConfigStatus(cSecondaryNodeID, status);
    EXPECT_FALSE(err.IsNone()) << err.Message();

    // 4) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 5) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, RequestLog)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_TRUE(mSMInfoReceiver.HasSMInfo(cMainNodeID));

    // 3.1) Request system log
    RequestLog systemLog;

    systemLog.mCorrelationID = "system-log-id";
    systemLog.mLogType       = LogTypeEnum::eSystemLog;
    systemLog.mFilter.mNodes.EmplaceBack(cMainNodeID);

    err = mSMController.RequestLog(systemLog);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    // Wait for both parts
    err = mSMControllerSender.WaitLog("system-log-id", 0);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    err = mSMControllerSender.WaitLog("system-log-id", 1);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    // 3.2) Request instance log
    RequestLog instanceLog;

    instanceLog.mCorrelationID = "instance-log-id";
    instanceLog.mLogType       = LogTypeEnum::eInstanceLog;
    instanceLog.mFilter.mNodes.EmplaceBack(cMainNodeID);

    err = mSMController.RequestLog(instanceLog);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    // Wait for both parts
    err = mSMControllerSender.WaitLog("instance-log-id", 0);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    err = mSMControllerSender.WaitLog("instance-log-id", 1);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    // 3.3) Request crash log
    RequestLog crashLog;

    crashLog.mCorrelationID = "crash-log-id";
    crashLog.mLogType       = LogTypeEnum::eCrashLog;
    crashLog.mFilter.mNodes.EmplaceBack(cMainNodeID);

    err = mSMController.RequestLog(crashLog);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    // Wait for both parts
    err = mSMControllerSender.WaitLog("crash-log-id", 0);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    err = mSMControllerSender.WaitLog("crash-log-id", 1);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    // 3.4) Request log for non-existent node
    RequestLog notFoundLog;

    notFoundLog.mCorrelationID = "not-found-log-id";
    notFoundLog.mLogType       = LogTypeEnum::eSystemLog;
    notFoundLog.mFilter.mNodes.EmplaceBack(cSecondaryNodeID);

    err = mSMController.RequestLog(notFoundLog);
    EXPECT_FALSE(err.IsNone()) << err.Message();

    // 4) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 5) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, GetNodeNetworkParams)
{
    NetworkParams expectedParams;
    expectedParams.mSubnet = "192.168.1.0/24";
    expectedParams.mIP     = "192.168.1.1";
    expectedParams.mVlanID = 100;
    mNetworkProvider.SetNodeNetworkParams(expectedParams);

    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    servicemanager::v5::GetNodeNetworkParamsResponse response;

    err = client.GetNodeNetworkParams("network1", cMainNodeID, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(response.subnet(), "192.168.1.0/24");
    EXPECT_EQ(response.ip(), "192.168.1.1");
    EXPECT_EQ(response.vlan_id(), 100);
    EXPECT_FALSE(response.has_error());

    EXPECT_EQ(mNetworkProvider.mLastNetworkID, String("network1"));
    EXPECT_EQ(mNetworkProvider.mLastNodeID, String(cMainNodeID));

    mNetworkProvider.SetError(Error(ErrorEnum::eNotFound, "network not found"));

    err = client.GetNodeNetworkParams("network2", cMainNodeID, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(response.has_error());

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, AllocateInstanceNetwork)
{
    InstanceNetworkAllocation expectedParams;
    expectedParams.mSubnet = "192.168.1.0/24";
    expectedParams.mIP     = "192.168.1.10";
    expectedParams.mDNSServers.PushBack("8.8.8.8");
    mNetworkProvider.SetInstanceNetworkParams(expectedParams);

    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    auto instanceIdent = CreateInstanceIdent("service1", "subject1", 0);

    servicemanager::v5::AllocateInstanceNetworkResponse response;

    err = client.AllocateInstanceNetwork(instanceIdent, "network1", cMainNodeID, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(response.subnet(), "192.168.1.0/24");
    EXPECT_EQ(response.ip(), "192.168.1.10");
    ASSERT_EQ(response.dns_servers_size(), 1);
    EXPECT_EQ(response.dns_servers(0), "8.8.8.8");
    EXPECT_FALSE(response.has_error());

    EXPECT_EQ(mNetworkProvider.mLastNetworkID, String("network1"));
    EXPECT_EQ(mNetworkProvider.mLastNodeID, String(cMainNodeID));
    EXPECT_EQ(mNetworkProvider.mLastInstance.mItemID, String("service1"));

    mNetworkProvider.SetError(Error(ErrorEnum::eFailed, "allocation failed"));

    err = client.AllocateInstanceNetwork(instanceIdent, "network1", cMainNodeID, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(response.has_error());

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, ReleaseInstanceNetwork)
{
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    auto instanceIdent = CreateInstanceIdent("service1", "subject1", 0);

    servicemanager::v5::ReleaseInstanceNetworkResponse response;

    err = client.ReleaseInstanceNetwork(instanceIdent, cMainNodeID, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_FALSE(response.has_error());

    EXPECT_EQ(mNetworkProvider.mLastNodeID, String(cMainNodeID));
    EXPECT_EQ(mNetworkProvider.mLastInstance.mItemID, String("service1"));

    mNetworkProvider.SetError(Error(ErrorEnum::eFailed, "release failed"));

    err = client.ReleaseInstanceNetwork(instanceIdent, cMainNodeID, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(response.has_error());

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, ReleaseNodeNetwork)
{
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    servicemanager::v5::ReleaseNodeNetworkResponse response;

    err = client.ReleaseNodeNetwork("network1", cMainNodeID, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_FALSE(response.has_error());

    EXPECT_EQ(mNetworkProvider.mLastNetworkID, String("network1"));
    EXPECT_EQ(mNetworkProvider.mLastNodeID, String(cMainNodeID));

    mNetworkProvider.SetError(Error(ErrorEnum::eFailed, "release failed"));

    err = client.ReleaseNodeNetwork("network1", cMainNodeID, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(response.has_error());

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, RunInstances)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_TRUE(mSMInfoReceiver.HasSMInfo(cMainNodeID));

    // 3) Run instances
    StaticArray<InstanceInfo, 2> instances;
    InstanceInfo                 instance1;

    static_cast<InstanceIdent&>(instance1) = CreateInstanceIdent("service2", "subject2", 1);

    instance1.mRuntimeID      = "runc";
    instance1.mManifestDigest = "image2";
    instances.PushBack(instance1);

    StaticArray<InstanceStatus, 2> statuses;

    // run OK: initial statuses are returned synchronously
    err = mSMController.RunInstances(cMainNodeID, instances, statuses);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_EQ(statuses.Size(), 1);
    EXPECT_EQ(static_cast<const InstanceIdent&>(statuses[0]), static_cast<const InstanceIdent&>(instance1));
    EXPECT_EQ(statuses[0].mNodeID, cMainNodeID);
    EXPECT_EQ(statuses[0].mRuntimeID, instance1.mRuntimeID);
    EXPECT_EQ(statuses[0].mManifestDigest, instance1.mManifestDigest);
    EXPECT_EQ(statuses[0].mState, InstanceStateEnum::eActivating);

    // Wait for instance status
    err = mInstanceStatusReceiver.WaitInstanceStatus(cMainNodeID, instance1);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    // run Not Found
    err = mSMController.RunInstances(cSecondaryNodeID, instances, statuses);
    EXPECT_FALSE(err.IsNone()) << err.Message();

    // 4) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 5) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, InstanceStatusesReceived)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 3) Send instance status
    auto instanceIdent = CreateInstanceIdent("service1", "subject1", 0);

    std::promise<InstanceStatus> statusHandlerStatus;

    EXPECT_CALL(mStatusHandler, SetInstanceStatus(_)).WillOnce(Invoke([&](const InstanceStatus& status) {
        statusHandlerStatus.set_value(status);

        return ErrorEnum::eNone;
    }));

    err = client.SendInstanceStatus(instanceIdent, InstanceStateEnum::eActivating);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 4) Wait for instance status
    err = mInstanceStatusReceiver.WaitInstanceStatus(cMainNodeID, instanceIdent);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    // The status gets the node ID of the message.
    auto future = statusHandlerStatus.get_future();

    ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready);

    auto status = future.get();

    EXPECT_EQ(static_cast<const InstanceIdent&>(status), instanceIdent);
    EXPECT_EQ(status.mNodeID, cMainNodeID);
    EXPECT_EQ(status.mState, InstanceStateEnum::eActivating);

    // 5) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 6) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, NodeInstancesStatusesReceived)
{
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // SM sends its node instances statuses on connect, before the SM info: the node ID is taken from the message.
    servicemanager::v5::SMOutgoingMessages msg;
    auto&                                  nodeStatus = *msg.mutable_node_instances_status();

    nodeStatus.set_node_id(cMainNodeID);

    auto* protoStatus = nodeStatus.add_instances();

    protoStatus->mutable_instance()->set_item_id("service1");
    protoStatus->mutable_instance()->set_subject_id("subject1");
    protoStatus->set_state("active");

    client.SetConnectMessages({msg});

    std::promise<std::vector<InstanceStatus>> statusHandlerStatuses;
    bool                                      smInfoReceived {true};

    EXPECT_CALL(mStatusHandler, SetNodeInstancesStatuses(String(cMainNodeID), _))
        .WillOnce(Invoke([&](const String&, const Array<InstanceStatus>& statuses) {
            smInfoReceived = mSMInfoReceiver.HasSMInfo(cMainNodeID);

            statusHandlerStatuses.set_value(std::vector<InstanceStatus>(statuses.begin(), statuses.end()));

            return ErrorEnum::eNone;
        }));

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    auto future = statusHandlerStatuses.get_future();

    ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready);

    auto statuses = future.get();

    EXPECT_FALSE(smInfoReceived);
    ASSERT_EQ(statuses.size(), 1);
    EXPECT_EQ(statuses[0].mItemID, "service1");
    EXPECT_EQ(statuses[0].mNodeID, cMainNodeID);
    EXPECT_EQ(statuses[0].mState, InstanceStateEnum::eActive);

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, SendStatusesToNode)
{
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    InstanceStatus status;

    static_cast<InstanceIdent&>(status) = CreateInstanceIdent("service1", "subject1", 0);
    status.mNodeID                      = cSecondaryNodeID;
    status.mState                       = InstanceStateEnum::eActive;

    // Node instances statuses: the node ID is set in the list only.
    err = mSMController.SendNodeInstancesStatuses(cMainNodeID, cSecondaryNodeID, Array<InstanceStatus>(&status, 1));
    ASSERT_TRUE(err.IsNone()) << err.Message();

    servicemanager::v5::NodeInstancesStatus nodeStatus;

    err = client.WaitNodeInstancesStatus(nodeStatus);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(nodeStatus.node_id(), cSecondaryNodeID);
    ASSERT_EQ(nodeStatus.instances_size(), 1);
    EXPECT_EQ(nodeStatus.instances(0).instance().item_id(), "service1");
    EXPECT_TRUE(nodeStatus.instances(0).node_id().empty());

    // Unassigned instances: empty node ID.
    err = mSMController.SendNodeInstancesStatuses(cMainNodeID, "", Array<InstanceStatus>());
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.WaitNodeInstancesStatus(nodeStatus);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(nodeStatus.node_id().empty());
    EXPECT_EQ(nodeStatus.instances_size(), 0);

    // Instance status carries its own node ID.
    status.mState = InstanceStateEnum::eFailed;

    err = mSMController.SendInstanceStatus(cMainNodeID, status);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    servicemanager::v5::InstanceStatus instanceStatus;

    err = client.WaitInstanceStatus(instanceStatus);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(instanceStatus.node_id(), cSecondaryNodeID);
    EXPECT_EQ(instanceStatus.instance().item_id(), "service1");
    EXPECT_EQ(instanceStatus.state(), "failed");

    // Unknown target node.
    EXPECT_TRUE(mSMController.SendInstanceStatus(cSecondaryNodeID, status).Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mSMController.SendNodeInstancesStatuses(cSecondaryNodeID, "", Array<InstanceStatus>())
                    .Is(ErrorEnum::eNotFound));

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, GetAverageMonitoring)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 3) Get average monitoring
    aos::monitoring::NodeMonitoringData monitoring;

    // get OK
    err = mSMController.GetAverageMonitoring(cMainNodeID, monitoring);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(monitoring.mNodeID, String(cMainNodeID));
    EXPECT_EQ(monitoring.mMonitoringData.mCPU, 50);
    EXPECT_EQ(monitoring.mMonitoringData.mRAM, 1024);

    // get Not Found
    err = mSMController.GetAverageMonitoring(cSecondaryNodeID, monitoring);
    EXPECT_FALSE(err.IsNone()) << err.Message();

    // 4) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 5) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, InstantMonitoringReceived)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 3) Send instant monitoring
    auto instanceIdent = CreateInstanceIdent("service1", "subject1", 0);

    err = client.SendInstantMonitoring(instanceIdent);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 4) Wait for monitoring data
    err = mMonitoringReceiver.WaitMonitoringData(cMainNodeID, instanceIdent);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    auto instMonitoring = mMonitoringReceiver.GetInstanceMonitoringData(cMainNodeID, instanceIdent);

    EXPECT_EQ(instMonitoring.mMonitoringData.mCPU, 80);
    EXPECT_EQ(instMonitoring.mMonitoringData.mRAM, 1536);

    // 5) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 6) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, CloudConnectedReceived)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 3) Wait for cloud connection
    err = client.WaitCloudConnection();
    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_FALSE(client.IsCloudConnected());

    client.ResetCloudStatus();

    // 4) Trigger cloud connection event
    mCloudConnection.TriggerConnect();

    // 5) Wait for cloud connection
    err = client.WaitCloudConnection();
    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_TRUE(client.IsCloudConnected());

    // 6) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 7) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, CloudDisconnectedReceived)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 3) Trigger cloud connection event
    mCloudConnection.TriggerDisconnect();

    // 4) Wait for cloud connection
    err = client.WaitCloudConnection();
    ASSERT_TRUE(err.IsNone()) << err.Message();
    EXPECT_FALSE(client.IsCloudConnected());

    // 5) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 6) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, AlertReceived)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 3) Send system alert
    const std::string alertMessage = "Test system alert";

    err = client.SendSystemAlert(alertMessage);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 4) Wait for alert
    err = mAlertsReceiver.WaitAlert(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    auto latestAlert = mAlertsReceiver.GetLatestAlert(cMainNodeID);
    EXPECT_EQ(latestAlert.mMessage.CStr(), alertMessage);
    EXPECT_EQ(latestAlert.mNodeID.CStr(), std::string(cMainNodeID));

    // 5) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 6) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, OnCertKeyChanged)
{
    // 1) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 2) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 3) Verify listener is registered
    auto* listener = mCertProvider.GetListener();
    ASSERT_NE(listener, nullptr);

    // 4) Trigger certificate change
    CertInfo certInfo;
    certInfo.mStorageID = "online";
    certInfo.mCertURL   = "file:///path/to/cert.pem";
    certInfo.mKeyURL    = "file:///path/to/key.pem";

    listener->OnCertKeyChanged(certInfo);

    // 5) Wait for reconnection - old client should disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID, std::chrono::seconds(11));
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 6) Reconnect client after server restart
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 7) Wait for SM info after reconnection
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 8) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 9) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, GetBlobsInfo)
{
    const std::string digest1 = "sha256:1234567890abcdef1234567890abcdef1234567890abcdef1234567890abcdef";
    const std::string digest2 = "sha256:abcdef1234567890abcdef1234567890abcdef1234567890abcdef1234567890";
    const std::string url1    = "https://example.com/blob1.tar";
    const std::string url2    = "https://example.com/blob2.tar";

    // 1) Setup blob URLs in stub
    mBlobInfoProvider.SetBlobURLs(digest1, {url1, "https://backup.example.com/blob1.tar"});
    mBlobInfoProvider.SetBlobURLs(digest2, {url2});

    // 2) Start client
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 3) Wait for SM info
    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 4) Call GetBlobsInfo
    servicemanager::v5::BlobInfo blobInfo;

    ASSERT_TRUE(client.GetBlobsInfo(digest1, blobInfo).IsNone());

    EXPECT_FALSE(blobInfo.has_error());
    ASSERT_EQ(blobInfo.urls_size(), 2);
    EXPECT_EQ(blobInfo.urls(0), url1);
    EXPECT_EQ(blobInfo.urls(1), "https://backup.example.com/blob1.tar");

    blobInfo.Clear();

    ASSERT_TRUE(client.GetBlobsInfo(digest2, blobInfo).IsNone());

    EXPECT_FALSE(blobInfo.has_error());
    ASSERT_EQ(blobInfo.urls_size(), 1);
    EXPECT_EQ(blobInfo.urls(0), url2);

    // 5) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 6) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, GetBlobsInfoFails)
{
    const std::string knownDigest   = "sha256:1234567890abcdef1234567890abcdef1234567890abcdef1234567890abcdef";
    const std::string noURLsDigest  = "sha256:abcdef1234567890abcdef1234567890abcdef1234567890abcdef1234567890";
    const std::string unknownDigest = "sha256:0000000000000000000000000000000000000000000000000000000000000000";

    mBlobInfoProvider.SetBlobURLs(knownDigest, {"https://example.com/blob.tar"});
    mBlobInfoProvider.SetBlobURLs(noURLsDigest, {});

    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // The provider error is returned in the response with its code.
    servicemanager::v5::BlobInfo blobInfo;

    ASSERT_TRUE(client.GetBlobsInfo(unknownDigest, blobInfo).IsNone());

    ASSERT_TRUE(blobInfo.has_error());
    EXPECT_TRUE(common::pbconvert::ConvertFromProto(blobInfo.error()).Is(ErrorEnum::eNotFound));
    EXPECT_EQ(blobInfo.urls_size(), 0);

    blobInfo.Clear();

    ASSERT_TRUE(client.GetBlobsInfo(noURLsDigest, blobInfo).IsNone());

    ASSERT_TRUE(blobInfo.has_error());
    EXPECT_NE(blobInfo.error().message().find("blob has no URLs"), std::string::npos) << blobInfo.error().message();

    blobInfo.Clear();

    ASSERT_TRUE(client.GetBlobsInfo(knownDigest, blobInfo).IsNone());

    EXPECT_FALSE(blobInfo.has_error());
    EXPECT_EQ(blobInfo.urls_size(), 1);

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, SubscribeInstanceNetworkUpdates_ReceivesPendingFirewallUpdate)
{
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.SubscribeInstanceNetworkUpdates();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    aos::networkmanager::PendingFirewallUpdate update;
    update.mInstanceIdent.mItemID    = "serviceA";
    update.mInstanceIdent.mSubjectID = "subject1";
    update.mInstanceIdent.mInstance  = 1;

    FirewallRule rule;
    rule.mDstIP   = "10.0.0.5";
    rule.mDstPort = "8080";
    rule.mProto   = "tcp";
    rule.mSrcIP   = "192.168.1.2";
    update.mFirewallRules.PushBack(rule);

    mSMController.OnPendingFirewallUpdate(cMainNodeID, update);

    err = client.WaitPendingFirewallUpdate();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    auto& received = client.GetReceivedUpdates();
    ASSERT_EQ(received.size(), 1);
    EXPECT_EQ(received[0].instance().item_id(), "serviceA");
    EXPECT_EQ(received[0].instance().subject_id(), "subject1");
    EXPECT_EQ(received[0].instance().instance(), 1);
    ASSERT_EQ(received[0].firewall_rules_size(), 1);
    EXPECT_EQ(received[0].firewall_rules(0).dst_ip(), "10.0.0.5");
    EXPECT_EQ(received[0].firewall_rules(0).dst_port(), "8080");
    EXPECT_EQ(received[0].firewall_rules(0).proto(), "tcp");
    EXPECT_EQ(received[0].firewall_rules(0).src_ip(), "192.168.1.2");

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, SubscribeInstanceNetworkUpdates_ReceivesUnitNetworksUpdate)
{
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.SubscribeInstanceNetworkUpdates();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    StaticArray<StaticString<cIDLen>, 2> networkIDs;
    networkIDs.PushBack("network1");
    networkIDs.PushBack("network2");

    mSMController.OnUnitNetworksUpdate(cMainNodeID, networkIDs);

    err = client.WaitUnitNetworksUpdate();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(client.GetReceivedUpdates().empty());

    auto& received = client.GetReceivedUnitNetworksUpdates();
    ASSERT_EQ(received.size(), 1);
    ASSERT_EQ(received[0].network_ids_size(), 2);
    EXPECT_EQ(received[0].network_ids(0), "network1");
    EXPECT_EQ(received[0].network_ids(1), "network2");

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, SubscribeInstanceNetworkUpdates_NotifiesSubscriptionListener)
{
    std::promise<void> subscribed;
    std::promise<void> unsubscribed;

    EXPECT_CALL(mUpdateSubscriptionListener, OnNodeSubscribed(String(cMainNodeID))).WillOnce(Invoke([&](const String&) {
        subscribed.set_value();
    }));
    EXPECT_CALL(mUpdateSubscriptionListener, OnNodeUnsubscribed(String(cMainNodeID)))
        .WillOnce(Invoke([&](const String&) { unsubscribed.set_value(); }));

    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.SubscribeInstanceNetworkUpdates();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_EQ(subscribed.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_EQ(unsubscribed.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, SubscribeInstanceNetworkUpdates_ListenerPushesUnitNetworksOnSubscribe)
{
    EXPECT_CALL(mUpdateSubscriptionListener, OnNodeSubscribed(String(cMainNodeID)))
        .WillOnce(Invoke([this](const String& nodeID) {
            StaticArray<StaticString<cIDLen>, 1> networkIDs;
            networkIDs.PushBack("network1");

            mSMController.OnUnitNetworksUpdate(nodeID, networkIDs);
        }));

    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.SubscribeInstanceNetworkUpdates();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.WaitUnitNetworksUpdate();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    auto& received = client.GetReceivedUnitNetworksUpdates();
    ASSERT_EQ(received.size(), 1);
    ASSERT_EQ(received[0].network_ids_size(), 1);
    EXPECT_EQ(received[0].network_ids(0), "network1");

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, SyncNetworkState)
{
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    servicemanager::v5::SyncNetworkStateRequest request;

    request.set_node_id(cMainNodeID);

    for (const auto& itemID : {"service1", "service2"}) {
        auto* instance = request.add_instances();

        instance->mutable_instance()->set_item_id(itemID);
        instance->mutable_instance()->set_subject_id("subject1");
        instance->set_network_id("network1");
        instance->set_ip("172.17.0.2");

        auto* rule = instance->add_firewall_rules();

        rule->set_dst_ip("10.0.0.5");
        rule->set_dst_port("8080");
        rule->set_proto("tcp");
        rule->set_src_ip("172.17.0.2");
    }

    // sync OK

    servicemanager::v5::SyncNetworkStateResponse response;

    err = client.SyncNetworkState(request, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_FALSE(response.has_error());
    EXPECT_EQ(mNetworkProvider.mLastNodeID, String(cMainNodeID));
    EXPECT_EQ(mNetworkProvider.mSyncInstancesCount, 2);

    // network provider fails

    mNetworkProvider.SetError(Error(ErrorEnum::eFailed, "sync failed"));

    response.Clear();

    err = client.SyncNetworkState(request, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_TRUE(response.has_error());
    EXPECT_TRUE(common::pbconvert::ConvertFromProto(response.error()).Is(ErrorEnum::eFailed));

    mNetworkProvider.SetError(ErrorEnum::eNone);
    mNetworkProvider.mSyncInstancesCount = 0;

    // too many firewall rules

    auto tooManyRules = request;

    for (size_t i = 0; i < cMaxNumFirewallRules; ++i) {
        tooManyRules.mutable_instances(0)->add_firewall_rules()->set_proto("udp");
    }

    response.Clear();

    err = client.SyncNetworkState(tooManyRules, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_TRUE(response.has_error());
    EXPECT_TRUE(common::pbconvert::ConvertFromProto(response.error()).Is(ErrorEnum::eNoMemory));
    EXPECT_EQ(mNetworkProvider.mSyncInstancesCount, 0);

    // too many instances

    auto tooManyInstances = request;

    for (size_t i = 0; i < cMaxNumInstances; ++i) {
        tooManyInstances.add_instances()->mutable_instance()->set_item_id("service");
    }

    response.Clear();

    err = client.SyncNetworkState(tooManyInstances, response);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_TRUE(response.has_error());
    EXPECT_TRUE(common::pbconvert::ConvertFromProto(response.error()).Is(ErrorEnum::eNoMemory));
    EXPECT_EQ(mNetworkProvider.mSyncInstancesCount, 0);

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, NetworkUpdatesForNotSubscribedNodeAreDropped)
{
    std::promise<void> subscribed;

    EXPECT_CALL(mUpdateSubscriptionListener, OnNodeSubscribed(String(cMainNodeID))).WillOnce(Invoke([&](const String&) {
        subscribed.set_value();
    }));

    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.SubscribeInstanceNetworkUpdates();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_EQ(subscribed.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);

    StaticArray<StaticString<cIDLen>, 1> networkIDs;
    networkIDs.PushBack("network1");

    aos::networkmanager::PendingFirewallUpdate update;
    update.mInstanceIdent.mItemID = "serviceA";

    // updates for not subscribed node are dropped
    mSMController.OnPendingFirewallUpdate(cSecondaryNodeID, update);
    mSMController.OnUnitNetworksUpdate(cSecondaryNodeID, networkIDs);

    // update for subscribed node is delivered after the dropped ones
    mSMController.OnUnitNetworksUpdate(cMainNodeID, networkIDs);

    err = client.WaitUnitNetworksUpdate();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_TRUE(client.GetReceivedUpdates().empty());
    EXPECT_EQ(client.GetReceivedUnitNetworksUpdates().size(), 1);

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, RequestLogWithUnknownTypeFails)
{
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    RequestLog log;

    log.mCorrelationID = "unknown-log-id";
    log.mLogType       = LogType(static_cast<LogTypeEnum>(100));
    log.mFilter.mNodes.EmplaceBack(cMainNodeID);

    err = mSMController.RequestLog(log);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotSupported)) << err.Message();

    EXPECT_FALSE(mSMControllerSender.HasLog("unknown-log-id", 0));

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, InvalidSMMessagesAreSkipped)
{
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // message without payload
    client.SendOutgoingMessage(servicemanager::v5::SMOutgoingMessages());

    // response without request
    {
        servicemanager::v5::SMOutgoingMessages msg;

        msg.mutable_node_config_status()->set_state("installed");
        client.SendOutgoingMessage(msg);
    }

    // instance statuses with invalid state
    {
        servicemanager::v5::SMOutgoingMessages msg;

        msg.mutable_instance_status()->set_state("invalid");
        client.SendOutgoingMessage(msg);

        msg.Clear();

        msg.mutable_node_instances_status()->add_instances()->set_state("invalid");
        client.SendOutgoingMessage(msg);
    }

    // too many node instance statuses
    {
        servicemanager::v5::SMOutgoingMessages msg;

        for (size_t i = 0; i <= cMaxNumInstances; ++i) {
            msg.mutable_node_instances_status()->add_instances()->set_state("active");
        }

        client.SendOutgoingMessage(msg);
    }

    // log with invalid status
    {
        servicemanager::v5::SMOutgoingMessages msg;

        msg.mutable_log()->set_correlation_id("invalid-log-id");
        msg.mutable_log()->set_status("invalid");
        client.SendOutgoingMessage(msg);
    }

    // alert without type
    {
        servicemanager::v5::SMOutgoingMessages msg;

        msg.mutable_alert();
        client.SendOutgoingMessage(msg);
    }

    // valid message is processed after the invalid ones
    err = client.SendSystemAlert("valid alert");
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mAlertsReceiver.WaitAlert(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_STREQ(mAlertsReceiver.GetLatestAlert(cMainNodeID).mMessage.CStr(), "valid alert");
    EXPECT_FALSE(mSMControllerSender.HasLog("invalid-log-id", 0));

    // sync requests still work after the unexpected response
    NodeConfigStatus status;

    err = mSMController.GetNodeConfigStatus(cMainNodeID, status);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, ReceiverErrorsAreSkipped)
{
    mSMInfoReceiver.SetError(ErrorEnum::eFailed);
    mInstanceStatusReceiver.SetError(ErrorEnum::eFailed);
    mSMControllerSender.SetError(ErrorEnum::eFailed);
    mMonitoringReceiver.SetError(ErrorEnum::eFailed);
    mAlertsReceiver.SetError(ErrorEnum::eFailed);

    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    auto instanceIdent = CreateInstanceIdent("service1", "subject1", 0);

    err = client.SendInstanceStatus(instanceIdent, InstanceStateEnum::eActive);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mInstanceStatusReceiver.WaitInstanceStatus(cMainNodeID, instanceIdent);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    auto nodeInstanceIdent = CreateInstanceIdent("service2", "subject1", 0);

    {
        servicemanager::v5::SMOutgoingMessages msg;

        msg.mutable_node_instances_status()->set_node_id(cMainNodeID);

        auto* status = msg.mutable_node_instances_status()->add_instances();

        status->mutable_instance()->set_item_id(nodeInstanceIdent.mItemID.CStr());
        status->mutable_instance()->set_subject_id(nodeInstanceIdent.mSubjectID.CStr());
        status->set_state("active");

        client.SendOutgoingMessage(msg);

        msg.Clear();

        msg.mutable_log()->set_correlation_id("log-id");
        msg.mutable_log()->set_status("ok");

        client.SendOutgoingMessage(msg);
    }

    err = mInstanceStatusReceiver.WaitInstanceStatus(cMainNodeID, nodeInstanceIdent);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    err = mSMControllerSender.WaitLog("log-id", 0);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    err = client.SendInstantMonitoring(instanceIdent);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mMonitoringReceiver.WaitMonitoringData(cMainNodeID, instanceIdent);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    err = client.SendSystemAlert("alert");
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mAlertsReceiver.WaitAlert(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, InvalidSyncResponsesAreReported)
{
    SMClientStub client;

    auto err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    client.SetNodeConfigState("invalid");
    client.SetRunInstancesState("invalid");

    err = client.Start(mConfig.mCMServerURL);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    NodeConfigStatus status;

    err = mSMController.GetNodeConfigStatus(cMainNodeID, status);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();

    StaticArray<InstanceInfo, 1> instances;
    InstanceInfo                 instance;

    static_cast<InstanceIdent&>(instance) = CreateInstanceIdent("service1", "subject1", 0);
    instances.PushBack(instance);

    StaticArray<InstanceStatus, 1> statuses;

    err = mSMController.RunInstances(cMainNodeID, instances, statuses);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerStartTest, StartFailsOnEmptyServerURL)
{
    auto err = InitAndStart("");
    EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << err.Message();

    // not subscribed to cert changes
    err = mSMController.Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(SMControllerStartTest, StartFailsOnInvalidServerURL)
{
    auto err = InitAndStart("unix:/nonexistent/aos_smcontroller_test/socket");
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();

    err = mSMController.Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(SMControllerStartTest, StartOnPortOnlyServerURL)
{
    auto err = InitAndStart(":8450");
    ASSERT_TRUE(err.IsNone()) << err.Message();

    SMClientStub client;

    err = client.Init(cMainNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = client.Start("localhost:8450");
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitSMInfo(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    err = mSMController.Stop();
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerStartTest, StartFailsOnServerCertError)
{
    mCertProvider.SetGetCertKeyError(ErrorEnum::eNotFound);

    auto err = InitAndStart("localhost:8451", false);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();

    err = mSMController.Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(SMControllerStartTest, StartFailsOnRootCertsError)
{
    // cert provider stub has no root certificates
    auto err = InitAndStart("localhost:8452", false);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();

    err = mSMController.Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(SMControllerStartTest, StartFailsOnCertSubscribeError)
{
    mConfig.mCertStorage = "sm";
    mCertProvider.SetSubscribeError(ErrorEnum::eFailed);

    auto err = InitAndStart("localhost:8453");
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();

    // server is stopped, but there is no subscription to remove
    err = mSMController.Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();
}

TEST_F(SMControllerStartTest, StartAndStopFailOnCloudConnectionErrors)
{
    mCloudConnection.SetSubscribeError(ErrorEnum::eFailed);

    auto err = InitAndStart("localhost:8454");
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << err.Message();

    mCloudConnection.SetUnsubscribeError(ErrorEnum::eWrongState);

    err = mSMController.Stop();
    EXPECT_TRUE(err.Is(ErrorEnum::eWrongState)) << err.Message();

    EXPECT_EQ(mCertProvider.GetListener(), nullptr);
}

} // namespace aos::cm::smcontroller
