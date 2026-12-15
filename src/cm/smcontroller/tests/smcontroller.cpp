/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <future>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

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
            mInstanceStatusReceiver, mSMInfoReceiver, mNetworkProvider, mUpdateSubscriptionListener, true);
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

    CloudConnectionStub                  mCloudConnection;
    iamclient::CertProviderStub          mCertProvider;
    crypto::CertLoaderStub               mCertLoader;
    crypto::x509::ProviderStub           mX509Provider;
    BlobInfoProviderStub                 mBlobInfoProvider;
    alerts::ReceiverStub                 mAlertsReceiver;
    SenderStub                           mSMControllerSender;
    launcher::SenderStub                 mLauncherSender;
    monitoring::ReceiverStub             mMonitoringReceiver;
    launcher::InstanceStatusReceiverStub mInstanceStatusReceiver;
    nodeinfoprovider::SMInfoReceiverStub mSMInfoReceiver;
    NetworkProviderStub                  mNetworkProvider;

    NiceMock<networkmanager::MockUpdateSubscriptionListener> mUpdateSubscriptionListener;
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

    err = client.SendInstanceStatus(instanceIdent, InstanceStateEnum::eActivating);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 4) Wait for instance status
    err = mInstanceStatusReceiver.WaitInstanceStatus(cMainNodeID, instanceIdent);
    EXPECT_TRUE(err.IsNone()) << err.Message();

    // Instance status of other node is rejected
    auto otherInstanceIdent = CreateInstanceIdent("service2", "subject1", 0);

    err = client.SendInstanceStatus(otherInstanceIdent, InstanceStateEnum::eActivating, cSecondaryNodeID);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    err = mInstanceStatusReceiver.WaitInstanceStatus(cSecondaryNodeID, otherInstanceIdent);
    EXPECT_FALSE(err.IsNone());

    // 5) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 6) Wait for disconnect
    err = mSMInfoReceiver.WaitDisconnect(cMainNodeID);
    EXPECT_TRUE(err.IsNone()) << err.Message();
}

TEST_F(SMControllerTest, SendInstancesStatuses)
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

    // 3) Send other nodes instances statuses
    auto statuses = std::make_unique<StaticArray<InstanceStatus, 2>>();

    ASSERT_TRUE(statuses->EmplaceBack().IsNone());
    static_cast<InstanceIdent&>(statuses->Back()) = CreateInstanceIdent("service1", "subject1", 0);
    statuses->Back().mNodeID                      = cSecondaryNodeID;
    statuses->Back().mState                       = InstanceStateEnum::eActive;

    ASSERT_TRUE(statuses->EmplaceBack().IsNone());
    static_cast<InstanceIdent&>(statuses->Back()) = CreateInstanceIdent("service2", "subject1", 0);
    statuses->Back().mState                       = InstanceStateEnum::eFailed;

    err = mSMController.SendOtherNodesInstancesStatuses(cMainNodeID, *statuses);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    servicemanager::v5::OtherNodeInstancesStatuses otherStatuses;

    err = client.WaitOtherNodeInstancesStatuses(otherStatuses);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_EQ(otherStatuses.instances_size(), 2);
    EXPECT_EQ(otherStatuses.instances(0).instance().item_id(), "service1");
    EXPECT_EQ(otherStatuses.instances(0).node_id(), cSecondaryNodeID);
    EXPECT_EQ(otherStatuses.instances(0).state(), "active");
    EXPECT_EQ(otherStatuses.instances(1).instance().item_id(), "service2");
    EXPECT_TRUE(otherStatuses.instances(1).node_id().empty());
    EXPECT_EQ(otherStatuses.instances(1).state(), "failed");

    // 4) Send single instance status
    statuses->Back().mState = InstanceStateEnum::eActive;

    err = mSMController.SendInstanceStatus(cMainNodeID, statuses->Back());
    ASSERT_TRUE(err.IsNone()) << err.Message();

    std::vector<servicemanager::v5::InstanceStatus> received;

    err = client.WaitInstanceStatuses(1, received);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_EQ(received.size(), 1);
    EXPECT_EQ(received[0].instance().item_id(), "service2");
    EXPECT_EQ(received[0].state(), "active");

    // 5) Unknown node
    err = mSMController.SendInstanceStatus(cSecondaryNodeID, statuses->Back());
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();

    err = mSMController.SendOtherNodesInstancesStatuses(cSecondaryNodeID, *statuses);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << err.Message();

    // 6) Stop client
    err = client.Stop();
    ASSERT_TRUE(err.IsNone()) << err.Message();

    // 7) Wait for disconnect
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

} // namespace aos::cm::smcontroller
