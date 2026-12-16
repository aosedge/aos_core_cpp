/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <cm/networkmanager/ipsubnet.hpp>
#include <cm/networkmanager/netpool.hpp>
#include <cm/networkmanager/networkmanager.hpp>

#include <common/network/utils.hpp>
#include <common/utils/exception.hpp>

#include <core/common/networkmanager/tests/mocks/pendingupdatehandlermock.hpp>

#include "mocks/dnsservermock.hpp"
#include "mocks/randommock.hpp"
#include "mocks/storagemock.hpp"

using namespace testing;

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

namespace aos::cm::networkmanager {

class CMNetworkManagerTest : public Test {
public:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        mNetworkManager = std::make_unique<NetworkManager>();
        mStorage        = std::make_unique<StrictMock<MockStorage>>();
        mRandom         = std::make_unique<StrictMock<crypto::MockRandom>>();
        mDNSServer      = std::make_unique<StrictMock<MockDNSServer>>();

        // Default: no pending connections in DB
        EXPECT_CALL(*mStorage, GetAllPendingConnections(_)).WillRepeatedly(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mStorage, AddPendingConnection(_)).WillRepeatedly(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mStorage, RemovePendingConnection(_)).WillRepeatedly(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mStorage, RemovePendingConnections(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    }

    void TearDown() override { }

protected:
    std::unique_ptr<NetworkManager>                 mNetworkManager;
    std::unique_ptr<StrictMock<MockStorage>>        mStorage;
    std::unique_ptr<StrictMock<crypto::MockRandom>> mRandom;
    std::unique_ptr<StrictMock<MockDNSServer>>      mDNSServer;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(CMNetworkManagerTest, GetNodeNetworkParams_NewNetwork)
{
    String networkID = "network1";
    String nodeID    = "node1";

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mRandom, RandInt(_)).WillOnce(Return(RetWithError<uint64_t>(1000u, ErrorEnum::eNone)));

    EXPECT_CALL(*mStorage, AddNetwork(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddHost(_, _)).WillOnce(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    NetworkParams result;

    err = mNetworkManager->GetNodeNetworkParams(networkID, nodeID, result);
    EXPECT_TRUE(err.IsNone());

    EXPECT_EQ(result.mNetworkID, "network1");
    EXPECT_FALSE(result.mSubnet.IsEmpty());
    EXPECT_FALSE(result.mIP.IsEmpty());
    EXPECT_EQ(result.mVlanID, 1000);
}

TEST_F(CMNetworkManagerTest, GetNodeNetworkParams_ExistingNetwork_NewNode)
{
    String networkID = "network1";
    String nodeID    = "node2";

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(String("network1"), String("node1"), _)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mStorage, AddHost(String("network1"), _)).WillOnce(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    NetworkParams result;

    err = mNetworkManager->GetNodeNetworkParams(networkID, nodeID, result);
    EXPECT_TRUE(err.IsNone());

    EXPECT_EQ(result.mNetworkID, "network1");
    EXPECT_EQ(result.mSubnet, "172.17.0.0/16");
    EXPECT_EQ(result.mVlanID, 1000);
    EXPECT_FALSE(result.mIP.IsEmpty());
    EXPECT_NE(result.mIP, "172.17.0.1");
}

TEST_F(CMNetworkManagerTest, GetNodeNetworkParams_ExistingNetwork_ExistingNode)
{
    String networkID = "network1";
    String nodeID    = "node1";

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(String("network1"), String("node1"), _)).WillOnce(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    NetworkParams result;

    err = mNetworkManager->GetNodeNetworkParams(networkID, nodeID, result);
    EXPECT_TRUE(err.IsNone());

    EXPECT_EQ(result.mNetworkID, "network1");
    EXPECT_EQ(result.mSubnet, "172.17.0.0/16");
    EXPECT_EQ(result.mIP, "172.17.0.1");
    EXPECT_EQ(result.mVlanID, 1000);
}

TEST_F(CMNetworkManagerTest, GetNodeNetworkParams_StorageError)
{
    String networkID = "network1";
    String nodeID    = "node1";

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mRandom, RandInt(_)).WillOnce(Return(RetWithError<uint64_t>(1000u, ErrorEnum::eNone)));

    EXPECT_CALL(*mStorage, AddNetwork(_)).WillOnce(Return(Error(ErrorEnum::eRuntime, "Storage error")));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    NetworkParams result;

    err = mNetworkManager->GetNodeNetworkParams(networkID, nodeID, result);
    EXPECT_FALSE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, GetNodeNetworkParams_RandomError)
{
    String networkID = "network1";
    String nodeID    = "node1";

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mRandom, RandInt(_))
        .WillOnce(Return(RetWithError<uint64_t>(0u, Error(ErrorEnum::eRuntime, "Random error"))));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    NetworkParams result;

    err = mNetworkManager->GetNodeNetworkParams(networkID, nodeID, result);
    EXPECT_FALSE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, GetNodeNetworkParams_UsedVlanIDIsGeneratedAgain)
{
    String networkID = "network2";
    String nodeID    = "node1";

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mRandom, RandInt(_))
        .WillOnce(Return(RetWithError<uint64_t>(1000u, ErrorEnum::eNone)))
        .WillOnce(Return(RetWithError<uint64_t>(1001u, ErrorEnum::eNone)));

    EXPECT_CALL(*mStorage, AddNetwork(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddHost(_, _)).WillOnce(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    NetworkParams result;

    err = mNetworkManager->GetNodeNetworkParams(networkID, nodeID, result);
    EXPECT_TRUE(err.IsNone());

    EXPECT_EQ(result.mNetworkID, "network2");
    EXPECT_EQ(result.mVlanID, 1001);
}

TEST_F(CMNetworkManagerTest, GetNodeNetworkParams_FailsIfAllGeneratedVlanIDsAreUsed)
{
    String networkID = "network2";
    String nodeID    = "node1";

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mRandom, RandInt(_)).Times(4).WillRepeatedly(Return(RetWithError<uint64_t>(1000u, ErrorEnum::eNone)));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    NetworkParams result;

    err = mNetworkManager->GetNodeNetworkParams(networkID, nodeID, result);
    EXPECT_FALSE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_NewInstance_Success)
{
    InstanceIdent instanceIdent;
    instanceIdent.mItemID    = "service1";
    instanceIdent.mSubjectID = "subject1";
    instanceIdent.mInstance  = 1;

    String networkID = "network1";
    String nodeID    = "node1";

    UpdateItemNetworkParams   instanceData;
    InstanceNetworkAllocation result1;
    InstanceNetworkAllocation result2;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.2";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(String("network1"), String("node1"), _)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mStorage, AddInstance(_)).Times(2);

    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8")).WillOnce(Return("1.1.1.1"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent, networkID, nodeID, instanceData, result1);

    EXPECT_TRUE(err.IsNone());
    EXPECT_EQ(result1.mNetworkID, "network1");
    EXPECT_EQ(result1.mSubnet, "172.17.0.0/16");
    EXPECT_EQ(result1.mDNSServers.Size(), 1);
    EXPECT_EQ(result1.mDNSServers[0], "8.8.8.8");
    EXPECT_FALSE(result1.mIP.IsEmpty());
    EXPECT_NE(result1.mIP, "172.17.0.2");

    InstanceIdent instanceIdent2;
    instanceIdent2.mItemID    = "service2";
    instanceIdent2.mSubjectID = "subject2";
    instanceIdent2.mInstance  = 1;

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent2, networkID, nodeID, instanceData, result2);
    EXPECT_TRUE(err.IsNone());

    EXPECT_NE(result1.mIP, result2.mIP);
    EXPECT_EQ(result1.mSubnet, result2.mSubnet);
    EXPECT_EQ(result1.mNetworkID, result2.mNetworkID);
    EXPECT_EQ(result2.mDNSServers.Size(), 1);
    EXPECT_EQ(result2.mDNSServers[0], "1.1.1.1");
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_ExistingInstance_Success)
{
    InstanceIdent instanceIdent;
    instanceIdent.mItemID    = "service1";
    instanceIdent.mSubjectID = "subject1";
    instanceIdent.mInstance  = 1;

    String networkID = "network1";
    String nodeID    = "node1";

    UpdateItemNetworkParams   instanceData;
    InstanceNetworkAllocation result;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(String("network1"), String("node1"), _))
        .WillOnce(Invoke([&instanceIdent](const String&, const String&, Array<Instance>& instances) -> Error {
            Instance instance;
            instance.mNetworkID     = "network1";
            instance.mNodeID        = "node1";
            instance.mInstanceIdent = instanceIdent;
            instance.mIP            = "172.17.0.10";
            instances.PushBack(instance);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillOnce(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent, networkID, nodeID, instanceData, result);

    EXPECT_TRUE(err.IsNone());
    EXPECT_EQ(result.mNetworkID, "network1");
    EXPECT_EQ(result.mSubnet, "172.17.0.0/16");
    EXPECT_EQ(result.mIP, "172.17.0.10");
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_NetworkNotFound_Error)
{
    InstanceIdent instanceIdent;
    instanceIdent.mItemID    = "service1";
    instanceIdent.mSubjectID = "subject1";
    instanceIdent.mInstance  = 1;

    String networkID = "network_nonexistent";
    String nodeID    = "node1";

    UpdateItemNetworkParams   instanceData;
    InstanceNetworkAllocation result;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent, networkID, nodeID, instanceData, result);
    EXPECT_FALSE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_NodeNotFound_Error)
{
    InstanceIdent instanceIdent;
    instanceIdent.mItemID    = "service1";
    instanceIdent.mSubjectID = "subject1";
    instanceIdent.mInstance  = 1;

    String networkID = "network1";
    String nodeID    = "node_nonexistent";

    UpdateItemNetworkParams   instanceData;
    InstanceNetworkAllocation result;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(String("network1"), String("node1"), _)).WillOnce(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent, networkID, nodeID, instanceData, result);
    EXPECT_FALSE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_DynamicDNS)
{
    InstanceIdent instanceIdent1;
    instanceIdent1.mItemID    = "service1";
    instanceIdent1.mSubjectID = "subject1";
    instanceIdent1.mInstance  = 1;

    InstanceIdent instanceIdent2;
    instanceIdent2.mItemID    = "service2";
    instanceIdent2.mSubjectID = "subject2";
    instanceIdent2.mInstance  = 0;

    String networkID = "network1";
    String nodeID    = "node1";

    UpdateItemNetworkParams instanceData1;
    instanceData1.mHosts.PushBack("custom1.example.com");
    instanceData1.mHosts.PushBack("api1.example.com");
    instanceData1.mHosts.PushBack("1.subject1.service1");
    instanceData1.mHosts.PushBack("1.subject1.service1.network1");

    UpdateItemNetworkParams instanceData2;
    instanceData2.mHosts.PushBack("custom2.example.com");
    instanceData2.mHosts.PushBack("0.subject2.service2");
    instanceData2.mHosts.PushBack("0.subject2.service2.network1");
    instanceData2.mHosts.PushBack("subject2.service2");
    instanceData2.mHosts.PushBack("subject2.service2.network1");

    InstanceNetworkAllocation result1, result2;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.2";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(String("network1"), String("node1"), _)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mStorage, AddInstance(_)).Times(2);

    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8")).WillOnce(Return("1.1.1.1"));

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_))
        .WillOnce(Return(ErrorEnum::eNone))
        .WillOnce(Invoke([&](const HostsMap& hosts) -> Error {
            EXPECT_EQ(hosts.size(), 2);

            auto it1 = hosts.find(result1.mIP.CStr());
            auto it2 = hosts.find(result2.mIP.CStr());

            EXPECT_NE(it1, hosts.end());
            EXPECT_NE(it2, hosts.end());

            if (it1 != hosts.end()) {
                const auto& hosts1 = it1->second;
                EXPECT_TRUE(std::find(hosts1.begin(), hosts1.end(), "custom1.example.com") != hosts1.end());
                EXPECT_TRUE(std::find(hosts1.begin(), hosts1.end(), "api1.example.com") != hosts1.end());
                EXPECT_TRUE(std::find(hosts1.begin(), hosts1.end(), "1.subject1.service1") != hosts1.end());
                EXPECT_TRUE(std::find(hosts1.begin(), hosts1.end(), "1.subject1.service1.network1") != hosts1.end());
            }

            if (it2 != hosts.end()) {
                const auto& hosts2 = it2->second;
                EXPECT_TRUE(std::find(hosts2.begin(), hosts2.end(), "custom2.example.com") != hosts2.end());
                EXPECT_TRUE(std::find(hosts2.begin(), hosts2.end(), "0.subject2.service2") != hosts2.end());
                EXPECT_TRUE(std::find(hosts2.begin(), hosts2.end(), "0.subject2.service2.network1") != hosts2.end());
                EXPECT_TRUE(std::find(hosts2.begin(), hosts2.end(), "subject2.service2") != hosts2.end());
                EXPECT_TRUE(std::find(hosts2.begin(), hosts2.end(), "subject2.service2.network1") != hosts2.end());
            }

            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mDNSServer, Restart()).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent1, networkID, nodeID, instanceData1, result1);
    EXPECT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent2, networkID, nodeID, instanceData2, result2);
    EXPECT_TRUE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_CrossNetworkFirewall_Success)
{
    InstanceIdent instanceIdent1;
    instanceIdent1.mItemID    = "service1";
    instanceIdent1.mSubjectID = "subject1";
    instanceIdent1.mInstance  = 1;

    InstanceIdent instanceIdent2;
    instanceIdent2.mItemID    = "service2";
    instanceIdent2.mSubjectID = "subject2";
    instanceIdent2.mInstance  = 1;

    String networkID1 = "network1";
    String networkID2 = "network2";
    String nodeID     = "node1";

    UpdateItemNetworkParams instanceData1;
    instanceData1.mExposedPorts.PushBack("8080/tcp");
    instanceData1.mExposedPorts.PushBack("9090/udp");

    UpdateItemNetworkParams instanceData2;
    instanceData2.mAllowedConnections.PushBack("service1/8080/tcp");
    instanceData2.mAllowedConnections.PushBack("service1/9090/udp");

    InstanceNetworkAllocation result1, result2;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network1;
        network1.mNetworkID = "network1";
        network1.mSubnet    = "172.17.0.0/16";
        network1.mVlanID    = 1000;
        networks.PushBack(network1);

        Network network2;
        network2.mNetworkID = "network2";
        network2.mSubnet    = "172.18.0.0/16";
        network2.mVlanID    = 2000;
        networks.PushBack(network2);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(_, _))
        .WillRepeatedly(Invoke([](const String& networkID, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            if (networkID == "network1") {
                host.mIP = "172.17.0.2";
            } else {
                host.mIP = "172.18.0.2";
            }
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mStorage, AddInstance(_)).Times(2);

    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8")).WillOnce(Return("1.1.1.1"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent1, networkID1, nodeID, instanceData1, result1);
    EXPECT_TRUE(err.IsNone());

    EXPECT_EQ(result1.mNetworkID, "network1");
    EXPECT_EQ(result1.mSubnet, "172.17.0.0/16");
    EXPECT_EQ(result1.mDNSServers.Size(), 1);
    EXPECT_EQ(result1.mDNSServers[0], "8.8.8.8");
    EXPECT_FALSE(result1.mIP.IsEmpty());
    EXPECT_NE(result1.mIP, "172.17.0.2");
    EXPECT_EQ(result1.mFirewallRules.Size(), 0);

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent2, networkID2, nodeID, instanceData2, result2);
    EXPECT_TRUE(err.IsNone());

    EXPECT_EQ(result2.mNetworkID, "network2");
    EXPECT_EQ(result2.mSubnet, "172.18.0.0/16");
    EXPECT_EQ(result2.mDNSServers.Size(), 1);
    EXPECT_EQ(result2.mDNSServers[0], "1.1.1.1");
    EXPECT_FALSE(result2.mIP.IsEmpty());
    EXPECT_NE(result2.mIP, "172.18.0.2");

    EXPECT_EQ(result2.mFirewallRules.Size(), 2);

    if (result2.mFirewallRules.Size() >= 2) {
        EXPECT_EQ(result2.mFirewallRules[0].mDstIP, result1.mIP);
        EXPECT_EQ(result2.mFirewallRules[0].mSrcIP, result2.mIP);
        EXPECT_EQ(result2.mFirewallRules[0].mProto, "tcp");
        EXPECT_EQ(result2.mFirewallRules[0].mDstPort, "8080");

        EXPECT_EQ(result2.mFirewallRules[1].mDstIP, result1.mIP);
        EXPECT_EQ(result2.mFirewallRules[1].mSrcIP, result2.mIP);
        EXPECT_EQ(result2.mFirewallRules[1].mProto, "udp");
        EXPECT_EQ(result2.mFirewallRules[1].mDstPort, "9090");
    }
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_CrossNetworkPortRange_Success)
{
    InstanceIdent instanceIdent1;
    instanceIdent1.mItemID    = "service1";
    instanceIdent1.mSubjectID = "subject1";
    instanceIdent1.mInstance  = 1;

    InstanceIdent instanceIdent2;
    instanceIdent2.mItemID    = "service2";
    instanceIdent2.mSubjectID = "subject2";
    instanceIdent2.mInstance  = 1;

    String networkID1 = "network1";
    String networkID2 = "network2";
    String nodeID     = "node1";

    UpdateItemNetworkParams instanceData1;
    instanceData1.mExposedPorts.PushBack("8080/tcp");
    instanceData1.mExposedPorts.PushBack("8081/tcp");
    instanceData1.mExposedPorts.PushBack("8082/tcp");
    instanceData1.mExposedPorts.PushBack("7400/udp");
    instanceData1.mExposedPorts.PushBack("7401/udp");

    UpdateItemNetworkParams instanceData2;
    instanceData2.mAllowedConnections.PushBack("service1/8080:8082/tcp");
    instanceData2.mAllowedConnections.PushBack("service1/8081:8082/tcp");
    instanceData2.mAllowedConnections.PushBack("service1/8080:8083/tcp");
    instanceData2.mAllowedConnections.PushBack("service1/8080:8082/udp");
    instanceData2.mAllowedConnections.PushBack("service1/8080/tcp");
    instanceData2.mAllowedConnections.PushBack("service1/7400:7401/udp");

    InstanceNetworkAllocation result1, result2;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network1;
        network1.mNetworkID = "network1";
        network1.mSubnet    = "172.17.0.0/16";
        network1.mVlanID    = 1000;
        networks.PushBack(network1);

        Network network2;
        network2.mNetworkID = "network2";
        network2.mSubnet    = "172.18.0.0/16";
        network2.mVlanID    = 2000;
        networks.PushBack(network2);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(_, _))
        .WillRepeatedly(Invoke([](const String& networkID, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            if (networkID == "network1") {
                host.mIP = "172.17.0.2";
            } else {
                host.mIP = "172.18.0.2";
            }
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mStorage, AddInstance(_)).Times(2);

    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8")).WillOnce(Return("1.1.1.1"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent1, networkID1, nodeID, instanceData1, result1);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent2, networkID2, nodeID, instanceData2, result2);
    ASSERT_TRUE(err.IsNone());

    ASSERT_EQ(result2.mFirewallRules.Size(), 4);

    EXPECT_EQ(result2.mFirewallRules[0].mDstIP, result1.mIP);
    EXPECT_EQ(result2.mFirewallRules[0].mSrcIP, result2.mIP);
    EXPECT_EQ(result2.mFirewallRules[0].mProto, "tcp");
    EXPECT_EQ(result2.mFirewallRules[0].mDstPort, "8080:8082");

    EXPECT_EQ(result2.mFirewallRules[1].mProto, "tcp");
    EXPECT_EQ(result2.mFirewallRules[1].mDstPort, "8081:8082");

    EXPECT_EQ(result2.mFirewallRules[2].mProto, "tcp");
    EXPECT_EQ(result2.mFirewallRules[2].mDstPort, "8080");

    EXPECT_EQ(result2.mFirewallRules[3].mProto, "udp");
    EXPECT_EQ(result2.mFirewallRules[3].mDstPort, "7400:7401");
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_RTPSPortRangeOverManyExposedPorts)
{
    InstanceIdent instanceIdent1;
    instanceIdent1.mItemID    = "service1";
    instanceIdent1.mSubjectID = "subject1";
    instanceIdent1.mInstance  = 1;

    InstanceIdent instanceIdent2;
    instanceIdent2.mItemID    = "service2";
    instanceIdent2.mSubjectID = "subject2";
    instanceIdent2.mInstance  = 1;

    String networkID1 = "network1";
    String networkID2 = "network2";
    String nodeID     = "node1";

    constexpr uint16_t cFirstPort = 7410;
    constexpr uint16_t cLastPort  = 7450;

    auto instanceData1 = std::make_unique<UpdateItemNetworkParams>();

    for (uint16_t port = cFirstPort; port <= cLastPort; ++port) {
        ASSERT_TRUE(instanceData1->mExposedPorts.PushBack((std::to_string(port) + "/udp").c_str()).IsNone());
    }

    ASSERT_GT(instanceData1->mExposedPorts.Size(), 8U);

    auto instanceData2 = std::make_unique<UpdateItemNetworkParams>();
    instanceData2->mAllowedConnections.PushBack("service1/7410:7450/udp");
    instanceData2->mAllowedConnections.PushBack("service1/7410/udp");

    InstanceNetworkAllocation result1, result2;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network1;
        network1.mNetworkID = "network1";
        network1.mSubnet    = "172.17.0.0/16";
        network1.mVlanID    = 1000;
        networks.PushBack(network1);

        Network network2;
        network2.mNetworkID = "network2";
        network2.mSubnet    = "172.18.0.0/16";
        network2.mVlanID    = 2000;
        networks.PushBack(network2);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(_, _))
        .WillRepeatedly(Invoke([](const String& networkID, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            if (networkID == "network1") {
                host.mIP = "172.17.0.2";
            } else {
                host.mIP = "172.18.0.2";
            }
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).Times(2);

    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8")).WillOnce(Return("1.1.1.1"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent1, networkID1, nodeID, *instanceData1, result1);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent2, networkID2, nodeID, *instanceData2, result2);
    ASSERT_TRUE(err.IsNone());

    ASSERT_EQ(result2.mFirewallRules.Size(), 2);

    EXPECT_EQ(result2.mFirewallRules[0].mDstIP, result1.mIP);
    EXPECT_EQ(result2.mFirewallRules[0].mSrcIP, result2.mIP);
    EXPECT_EQ(result2.mFirewallRules[0].mProto, "udp");
    EXPECT_EQ(result2.mFirewallRules[0].mDstPort, "7410:7450");

    EXPECT_EQ(result2.mFirewallRules[1].mProto, "udp");
    EXPECT_EQ(result2.mFirewallRules[1].mDstPort, "7410");
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_MaxExposedPorts)
{
    InstanceIdent instanceIdent;
    instanceIdent.mItemID    = "service1";
    instanceIdent.mSubjectID = "subject1";
    instanceIdent.mInstance  = 1;

    String networkID = "network1";
    String nodeID    = "node1";

    auto instanceData = std::make_unique<UpdateItemNetworkParams>();

    for (size_t i = 0; i < cMaxNumExposedPorts; ++i) {
        ASSERT_TRUE(instanceData->mExposedPorts.PushBack((std::to_string(7000 + i) + "/udp").c_str()).IsNone());
    }

    EXPECT_FALSE(instanceData->mExposedPorts.PushBack("9999/udp").IsNone());

    InstanceNetworkAllocation result;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.2";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).Times(1);

    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent, networkID, nodeID, *instanceData, result);
    EXPECT_TRUE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_InvalidExposedPort_Fails)
{
    InstanceIdent instanceIdent;
    instanceIdent.mItemID    = "service1";
    instanceIdent.mSubjectID = "subject1";
    instanceIdent.mInstance  = 1;

    String networkID = "network1";
    String nodeID    = "node1";

    UpdateItemNetworkParams instanceData;
    instanceData.mExposedPorts.PushBack("8080:8081/tcp");

    InstanceNetworkAllocation result;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(_, _)).WillRepeatedly(Invoke([](const String&, Array<Host>& hosts) -> Error {
        Host host;
        host.mNodeID = "node1";
        host.mIP     = "172.17.0.2";
        hosts.PushBack(host);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8"));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    EXPECT_FALSE(
        mNetworkManager->AllocateInstanceNetwork(instanceIdent, networkID, nodeID, instanceData, result).IsNone());
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_MigrateInstance_Success)
{
    InstanceIdent instanceIdent;
    instanceIdent.mItemID    = "service1";
    instanceIdent.mSubjectID = "subject1";
    instanceIdent.mInstance  = 1;

    String networkID = "network1";
    String nodeID1   = "node1";
    String nodeID2   = "node2";

    UpdateItemNetworkParams   instanceData;
    InstanceNetworkAllocation result1;
    InstanceNetworkAllocation result2;
    InstanceNetworkAllocation result3;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host1;
            host1.mNodeID = "node1";
            host1.mIP     = "172.17.0.1";
            hosts.PushBack(host1);

            Host host2;
            host2.mNodeID = "node2";
            host2.mIP     = "172.17.0.2";
            hosts.PushBack(host2);

            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mStorage, AddInstance(_)).Times(2);
    EXPECT_CALL(*mStorage, RemoveNetworkInstance(instanceIdent)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).Times(3).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).Times(3).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent, networkID, nodeID1, instanceData, result1);
    ASSERT_TRUE(err.IsNone());
    EXPECT_FALSE(result1.mIP.IsEmpty());
    EXPECT_EQ(result1.mDNSServers.Size(), 1);
    EXPECT_EQ(result1.mDNSServers[0], "8.8.8.8");

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent, networkID, nodeID2, instanceData, result2);
    ASSERT_TRUE(err.IsNone());

    EXPECT_EQ(result2.mIP, result1.mIP);
    EXPECT_EQ(result2.mDNSServers.Size(), 1);
    EXPECT_EQ(result2.mDNSServers[0], "8.8.8.8");
    EXPECT_EQ(result2.mNetworkID, "network1");
    EXPECT_EQ(result2.mSubnet, "172.17.0.0/16");

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent, networkID, nodeID2, instanceData, result3);
    ASSERT_TRUE(err.IsNone());
    EXPECT_EQ(result3.mIP, result1.mIP);
}

TEST_F(CMNetworkManagerTest, ReleaseInstanceNetwork_Success)
{
    InstanceIdent instanceIdent;
    instanceIdent.mItemID    = "service1";
    instanceIdent.mSubjectID = "subject1";
    instanceIdent.mInstance  = 1;

    String nodeID = "node1";

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(String("network1"), String("node1"), _))
        .WillOnce(Invoke([&instanceIdent](const String&, const String&, Array<Instance>& instances) -> Error {
            Instance instance;
            instance.mNetworkID     = "network1";
            instance.mNodeID        = "node1";
            instance.mInstanceIdent = instanceIdent;
            instance.mIP            = "172.17.0.10";
            instances.PushBack(instance);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, RemoveNetworkInstance(instanceIdent)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->ReleaseInstanceNetwork(instanceIdent, nodeID);
    EXPECT_TRUE(err.IsNone());

    InstanceNetworkAllocation result;
    UpdateItemNetworkParams   instanceData;

    err = mNetworkManager->AllocateInstanceNetwork(instanceIdent, "network1", nodeID, instanceData, result);
    EXPECT_TRUE(err.IsNone());

    EXPECT_EQ(result.mSubnet, "172.17.0.0/16");
    EXPECT_EQ(result.mNetworkID, "network1");
    EXPECT_FALSE(result.mIP.IsEmpty());
    EXPECT_EQ(result.mDNSServers.Size(), 1);
    EXPECT_EQ(result.mDNSServers[0], "8.8.8.8");
}

TEST_F(CMNetworkManagerTest, ReleaseNodeNetwork_Success)
{
    String networkID = "network1";
    String nodeID1   = "node1";

    InstanceIdent instanceIdent;
    instanceIdent.mItemID    = "service1";
    instanceIdent.mSubjectID = "subject1";
    instanceIdent.mInstance  = 1;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host1;
            host1.mNodeID = "node1";
            host1.mIP     = "172.17.0.1";
            hosts.PushBack(host1);

            Host host2;
            host2.mNodeID = "node2";
            host2.mIP     = "172.17.0.2";
            hosts.PushBack(host2);

            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(String("network1"), String("node1"), _))
        .WillOnce(Invoke([&instanceIdent](const String&, const String&, Array<Instance>& instances) -> Error {
            Instance instance;
            instance.mNetworkID     = "network1";
            instance.mNodeID        = "node1";
            instance.mInstanceIdent = instanceIdent;
            instance.mIP            = "172.17.0.10";
            instances.PushBack(instance);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(String("network1"), String("node2"), _)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mStorage, RemoveNetworkInstance(instanceIdent)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, RemoveHost(String("network1"), String("node1"))).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillOnce(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->ReleaseNodeNetwork(networkID, nodeID1);
    EXPECT_TRUE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, ReleaseNodeNetwork_EmptyNetwork)
{
    String networkID = "network1";
    String nodeID    = "node1";

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(String("network1"), String("node1"), _)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mStorage, RemoveHost(String("network1"), String("node1"))).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, RemoveNetwork(String("network1"))).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillOnce(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->ReleaseNodeNetwork(networkID, nodeID);
    EXPECT_TRUE(err.IsNone());
}

/***********************************************************************************************************************
 * Deferred Firewall Tests
 **********************************************************************************************************************/

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_MissingDependency_ReturnsPartialRules)
{
    InstanceIdent identA;
    identA.mItemID    = "serviceA";
    identA.mSubjectID = "subject1";
    identA.mInstance  = 1;

    String networkID = "network1";
    String nodeID    = "node1";

    UpdateItemNetworkParams dataA;
    dataA.mAllowedConnections.PushBack("serviceB/8080/tcp");
    dataA.mExposedPorts.PushBack("80/tcp");

    InstanceNetworkAllocation resultA;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillOnce(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(identA, networkID, nodeID, dataA, resultA);
    EXPECT_TRUE(err.IsNone());
    EXPECT_TRUE(resultA.mFirewallRules.IsEmpty());
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_ResolvesPending_PushesNotification)
{
    PendingUpdateHandlerMock handler;

    InstanceIdent identA;
    identA.mItemID    = "serviceA";
    identA.mSubjectID = "subject1";
    identA.mInstance  = 1;

    InstanceIdent identB;
    identB.mItemID    = "serviceB";
    identB.mSubjectID = "subject1";
    identB.mInstance  = 1;

    String networkID1 = "network1";
    String networkID2 = "network2";
    String nodeID1    = "node1";
    String nodeID2    = "node2";

    UpdateItemNetworkParams dataA;
    dataA.mAllowedConnections.PushBack("serviceB/8080/tcp");

    UpdateItemNetworkParams dataB;
    dataB.mExposedPorts.PushBack("8080/tcp");

    InstanceNetworkAllocation resultA;
    InstanceNetworkAllocation resultB;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network net1;
        net1.mNetworkID = "network1";
        net1.mSubnet    = "172.17.0.0/16";
        net1.mVlanID    = 1000;
        networks.PushBack(net1);

        Network net2;
        net2.mNetworkID = "network2";
        net2.mSubnet    = "172.18.0.0/16";
        net2.mVlanID    = 1001;
        networks.PushBack(net2);

        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetHosts(String("network2"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node2";
            host.mIP     = "172.18.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, GetIP()).WillRepeatedly(Return("8.8.8.8"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer, &handler);
    ASSERT_TRUE(err.IsNone());

    // Allocate A on network1/node1 — B doesn't exist → partial rules
    err = mNetworkManager->AllocateInstanceNetwork(identA, networkID1, nodeID1, dataA, resultA);
    EXPECT_TRUE(err.IsNone());
    EXPECT_TRUE(resultA.mFirewallRules.IsEmpty());

    // Allocate B on network2/node2 — resolves pending for A
    EXPECT_CALL(handler, OnPendingFirewallUpdate(_, _))
        .WillOnce(Invoke([&](const String& /*nodeID*/, const aos::networkmanager::PendingFirewallUpdate& update) {
            EXPECT_EQ(update.mInstanceIdent, identA);
            EXPECT_EQ(update.mFirewallRules.Size(), 1);
            EXPECT_EQ(update.mFirewallRules[0].mDstPort, "8080");
            EXPECT_EQ(update.mFirewallRules[0].mProto, "tcp");
        }));

    err = mNetworkManager->AllocateInstanceNetwork(identB, networkID2, nodeID2, dataB, resultB);
    EXPECT_TRUE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_ResolvesPendingPortRange)
{
    PendingUpdateHandlerMock handler;

    InstanceIdent identA;
    identA.mItemID    = "serviceA";
    identA.mSubjectID = "subject1";
    identA.mInstance  = 1;

    InstanceIdent identB;
    identB.mItemID    = "serviceB";
    identB.mSubjectID = "subject1";
    identB.mInstance  = 1;

    String networkID1 = "network1";
    String networkID2 = "network2";
    String nodeID1    = "node1";
    String nodeID2    = "node2";

    UpdateItemNetworkParams dataA;
    dataA.mAllowedConnections.PushBack("serviceB/7400:7401/udp");

    UpdateItemNetworkParams dataB;
    dataB.mExposedPorts.PushBack("7400/udp");
    dataB.mExposedPorts.PushBack("7401/udp");

    InstanceNetworkAllocation resultA;
    InstanceNetworkAllocation resultB;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network net1;
        net1.mNetworkID = "network1";
        net1.mSubnet    = "172.17.0.0/16";
        net1.mVlanID    = 1000;
        networks.PushBack(net1);

        Network net2;
        net2.mNetworkID = "network2";
        net2.mSubnet    = "172.18.0.0/16";
        net2.mVlanID    = 1001;
        networks.PushBack(net2);

        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetHosts(String("network2"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node2";
            host.mIP     = "172.18.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, GetIP()).WillRepeatedly(Return("8.8.8.8"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer, &handler);
    ASSERT_TRUE(err.IsNone());

    // serviceB does not exist yet: the ranged request is stored as pending.
    err = mNetworkManager->AllocateInstanceNetwork(identA, networkID1, nodeID1, dataA, resultA);
    EXPECT_TRUE(err.IsNone());
    EXPECT_TRUE(resultA.mFirewallRules.IsEmpty());

    // serviceB starts later and exposes a containing range: pending resolves
    // and carries the requested range, not the exposed one.
    EXPECT_CALL(handler, OnPendingFirewallUpdate(_, _))
        .WillOnce(Invoke([&](const String& /*nodeID*/, const aos::networkmanager::PendingFirewallUpdate& update) {
            EXPECT_EQ(update.mInstanceIdent, identA);
            ASSERT_EQ(update.mFirewallRules.Size(), 1);
            EXPECT_EQ(update.mFirewallRules[0].mDstPort, "7400:7401");
            EXPECT_EQ(update.mFirewallRules[0].mProto, "udp");
        }));

    err = mNetworkManager->AllocateInstanceNetwork(identB, networkID2, nodeID2, dataB, resultB);
    EXPECT_TRUE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, AllocateInstanceNetwork_InvalidAllowedConnectionPort_Fails)
{
    InstanceIdent instanceIdent;
    instanceIdent.mItemID    = "service1";
    instanceIdent.mSubjectID = "subject1";
    instanceIdent.mInstance  = 1;

    String networkID = "network1";
    String nodeID    = "node1";

    UpdateItemNetworkParams instanceData;
    instanceData.mAllowedConnections.PushBack("service2/10:5/udp");

    InstanceNetworkAllocation result;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        network.mVlanID    = 1000;
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(_, _)).WillRepeatedly(Invoke([](const String&, Array<Host>& hosts) -> Error {
        Host host;
        host.mNodeID = "node1";
        host.mIP     = "172.17.0.2";
        hosts.PushBack(host);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mDNSServer, GetIP()).WillOnce(Return("8.8.8.8"));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    EXPECT_FALSE(
        mNetworkManager->AllocateInstanceNetwork(instanceIdent, networkID, nodeID, instanceData, result).IsNone());
}

TEST_F(CMNetworkManagerTest, ReleaseInstanceNetwork_CleansPending)
{
    PendingUpdateHandlerMock handler;

    InstanceIdent identA;
    identA.mItemID    = "serviceA";
    identA.mSubjectID = "subject1";
    identA.mInstance  = 1;

    InstanceIdent identB;
    identB.mItemID    = "serviceB";
    identB.mSubjectID = "subject1";
    identB.mInstance  = 1;

    String networkID1 = "network1";
    String networkID2 = "network2";
    String nodeID1    = "node1";
    String nodeID2    = "node2";

    UpdateItemNetworkParams dataA;
    dataA.mAllowedConnections.PushBack("serviceB/8080/tcp");

    UpdateItemNetworkParams dataB;
    dataB.mExposedPorts.PushBack("8080/tcp");

    InstanceNetworkAllocation resultA;
    InstanceNetworkAllocation resultB;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network net1;
        net1.mNetworkID = "network1";
        net1.mSubnet    = "172.17.0.0/16";
        net1.mVlanID    = 1000;
        networks.PushBack(net1);

        Network net2;
        net2.mNetworkID = "network2";
        net2.mSubnet    = "172.18.0.0/16";
        net2.mVlanID    = 1001;
        networks.PushBack(net2);

        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetHosts(String("network2"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node2";
            host.mIP     = "172.18.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, RemoveNetworkInstance(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, GetIP()).WillRepeatedly(Return("8.8.8.8"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer, &handler);
    ASSERT_TRUE(err.IsNone());

    // Allocate A with pending on B
    err = mNetworkManager->AllocateInstanceNetwork(identA, networkID1, nodeID1, dataA, resultA);
    ASSERT_TRUE(err.IsNone());

    // Release A — pending cleaned
    err = mNetworkManager->ReleaseInstanceNetwork(identA, nodeID1);
    EXPECT_TRUE(err.IsNone());

    // Allocate B — should NOT trigger notification (pending was cleaned)
    EXPECT_CALL(handler, OnPendingFirewallUpdate(_, _)).Times(0);

    err = mNetworkManager->AllocateInstanceNetwork(identB, networkID2, nodeID2, dataB, resultB);
    EXPECT_TRUE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, SyncNetworkState_ReleasesStaleInstances)
{
    InstanceIdent identA;
    identA.mItemID    = "serviceA";
    identA.mSubjectID = "subject1";
    identA.mInstance  = 1;

    InstanceIdent identB;
    identB.mItemID    = "serviceB";
    identB.mSubjectID = "subject1";
    identB.mInstance  = 1;

    String networkID = "network1";
    String nodeID    = "node1";

    UpdateItemNetworkParams data;

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network net;
        net.mNetworkID = "network1";
        net.mSubnet    = "172.17.0.0/16";
        net.mVlanID    = 1000;
        networks.PushBack(net);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(_, _)).WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
        Host host;
        host.mNodeID = "node1";
        host.mIP     = "172.17.0.1";
        hosts.PushBack(host);
        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, RemoveNetworkInstance(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, GetIP()).WillRepeatedly(Return("8.8.8.8"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer);
    ASSERT_TRUE(err.IsNone());

    InstanceNetworkAllocation resultA, resultB;
    err = mNetworkManager->AllocateInstanceNetwork(identA, networkID, nodeID, data, resultA);
    ASSERT_TRUE(err.IsNone());

    err = mNetworkManager->AllocateInstanceNetwork(identB, networkID, nodeID, data, resultB);
    ASSERT_TRUE(err.IsNone());

    StaticArray<InstanceNetworkStateInfo, cMaxNumInstances> smState;
    smState.EmplaceBack(identA, networkID, resultA.mIP, resultA.mFirewallRules);

    err = mNetworkManager->SyncNetworkState(nodeID, smState);
    EXPECT_TRUE(err.IsNone());

    err = mNetworkManager->ReleaseInstanceNetwork(identB, nodeID);
    EXPECT_TRUE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, SyncNetworkState_ReResolvePendingConnections)
{
    PendingUpdateHandlerMock handler;

    InstanceIdent identA;
    identA.mItemID    = "serviceA";
    identA.mSubjectID = "subject1";
    identA.mInstance  = 1;

    InstanceIdent identB;
    identB.mItemID    = "serviceB";
    identB.mSubjectID = "subject1";
    identB.mInstance  = 1;

    String networkID1 = "network1";
    String networkID2 = "network2";
    String nodeID1    = "node1";
    String nodeID2    = "node2";

    UpdateItemNetworkParams dataA;
    dataA.mAllowedConnections.PushBack("serviceB/8080/tcp");

    UpdateItemNetworkParams dataB;
    dataB.mExposedPorts.PushBack("8080/tcp");

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network net1;
        net1.mNetworkID = "network1";
        net1.mSubnet    = "172.17.0.0/16";
        net1.mVlanID    = 1000;
        networks.PushBack(net1);

        Network net2;
        net2.mNetworkID = "network2";
        net2.mSubnet    = "172.18.0.0/16";
        net2.mVlanID    = 1001;
        networks.PushBack(net2);

        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetHosts(String("network2"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node2";
            host.mIP     = "172.18.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, GetIP()).WillRepeatedly(Return("8.8.8.8"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer, &handler);
    ASSERT_TRUE(err.IsNone());

    InstanceNetworkAllocation resultA;
    err = mNetworkManager->AllocateInstanceNetwork(identA, networkID1, nodeID1, dataA, resultA);
    ASSERT_TRUE(err.IsNone());
    EXPECT_TRUE(resultA.mFirewallRules.IsEmpty());

    EXPECT_CALL(handler, OnPendingFirewallUpdate(_, _)).Times(1);

    InstanceNetworkAllocation resultB;
    err = mNetworkManager->AllocateInstanceNetwork(identB, networkID2, nodeID2, dataB, resultB);
    ASSERT_TRUE(err.IsNone());

    StaticArray<InstanceNetworkStateInfo, cMaxNumInstances> smState;
    StaticArray<FirewallRule, cMaxNumFirewallRules>         emptyRules;
    smState.EmplaceBack(identA, networkID1, resultA.mIP, emptyRules);

    EXPECT_CALL(*mStorage, GetAllPendingConnections(_))
        .WillRepeatedly(Invoke([&](Array<PendingConnection>& connections) -> Error {
            PendingConnection pending;
            pending.mRequesterIdent  = identA;
            pending.mNodeID          = nodeID1;
            pending.mNetworkID       = networkID1;
            pending.mRequesterIP     = resultA.mIP;
            pending.mRequesterSubnet = resultA.mSubnet;
            pending.mTarget          = "serviceB";
            pending.mPort            = "8080";
            pending.mProtocol        = "tcp";
            connections.PushBack(pending);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(handler, OnPendingFirewallUpdate(_, _))
        .WillOnce(Invoke([&](const String& /*nodeID*/, const aos::networkmanager::PendingFirewallUpdate& update) {
            EXPECT_EQ(update.mInstanceIdent, identA);
            EXPECT_EQ(update.mFirewallRules.Size(), 1);
        }));

    err = mNetworkManager->SyncNetworkState(nodeID1, smState);
    EXPECT_TRUE(err.IsNone());
}

TEST_F(CMNetworkManagerTest, SyncNetworkState_ConfirmedRulesKeptAndNotPushedAgain)
{
    PendingUpdateHandlerMock handler;

    InstanceIdent identA;
    identA.mItemID    = "serviceA";
    identA.mSubjectID = "subject1";
    identA.mInstance  = 1;

    InstanceIdent identB;
    identB.mItemID    = "serviceB";
    identB.mSubjectID = "subject1";
    identB.mInstance  = 1;

    String networkID1 = "network1";
    String networkID2 = "network2";
    String nodeID1    = "node1";
    String nodeID2    = "node2";

    UpdateItemNetworkParams dataA;
    dataA.mAllowedConnections.PushBack("serviceB/8080/tcp");

    UpdateItemNetworkParams dataB;
    dataB.mExposedPorts.PushBack("8080/tcp");

    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network net1;
        net1.mNetworkID = "network1";
        net1.mSubnet    = "172.17.0.0/16";
        net1.mVlanID    = 1000;
        networks.PushBack(net1);

        Network net2;
        net2.mNetworkID = "network2";
        net2.mSubnet    = "172.18.0.0/16";
        net2.mVlanID    = 1001;
        networks.PushBack(net2);

        return ErrorEnum::eNone;
    }));

    EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node1";
            host.mIP     = "172.17.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetHosts(String("network2"), _))
        .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
            Host host;
            host.mNodeID = "node2";
            host.mIP     = "172.18.0.1";
            hosts.PushBack(host);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, GetIP()).WillRepeatedly(Return("8.8.8.8"));
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));

    auto err = mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer, &handler);
    ASSERT_TRUE(err.IsNone());

    InstanceNetworkAllocation resultA;
    err = mNetworkManager->AllocateInstanceNetwork(identA, networkID1, nodeID1, dataA, resultA);
    ASSERT_TRUE(err.IsNone());

    EXPECT_CALL(handler, OnPendingFirewallUpdate(_, _)).Times(AnyNumber());

    InstanceNetworkAllocation resultB;
    err = mNetworkManager->AllocateInstanceNetwork(identB, networkID2, nodeID2, dataB, resultB);
    ASSERT_TRUE(err.IsNone());

    StaticArray<InstanceNetworkStateInfo, cMaxNumInstances> smState;

    StaticArray<FirewallRule, cMaxNumFirewallRules> fwRules;
    FirewallRule                                    rule;
    rule.mDstIP   = resultB.mIP;
    rule.mDstPort = "8080";
    rule.mProto   = "tcp";
    rule.mSrcIP   = resultA.mIP;
    fwRules.PushBack(rule);

    smState.EmplaceBack(identA, networkID1, resultA.mIP, fwRules);

    EXPECT_CALL(*mStorage, GetAllPendingConnections(_))
        .WillRepeatedly(Invoke([&](Array<PendingConnection>& connections) -> Error {
            PendingConnection pending;
            pending.mRequesterIdent  = identA;
            pending.mNodeID          = nodeID1;
            pending.mNetworkID       = networkID1;
            pending.mRequesterIP     = resultA.mIP;
            pending.mRequesterSubnet = resultA.mSubnet;
            pending.mTarget          = "serviceB";
            pending.mPort            = "8080";
            pending.mProtocol        = "tcp";
            connections.PushBack(pending);
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mStorage, RemovePendingConnection(_)).Times(0);
    EXPECT_CALL(handler, OnPendingFirewallUpdate(_, _)).Times(0);

    err = mNetworkManager->SyncNetworkState(nodeID1, smState);
    EXPECT_TRUE(err.IsNone());
}

class CMHostnameConnectionTest : public CMNetworkManagerTest {
protected:
    void SetUp() override
    {
        CMNetworkManagerTest::SetUp();

        mRequester.mItemID    = "requester";
        mRequester.mSubjectID = "subject";
        mTarget.mItemID       = "target-id";
        mTarget.mSubjectID    = "subject";
        mTargetData.mHosts.PushBack("hostname-service");
        mTargetData.mHosts.PushBack("0.subject.target-id");
        mTargetData.mExposedPorts.PushBack("8080/tcp");
        mTargetData.mExposedPorts.PushBack("8081/tcp");
        mRequesterData.mAllowedConnections.PushBack("hostname-service/8080:8081/tcp");

        EXPECT_CALL(*mStorage, GetNetworks(_)).WillRepeatedly(Invoke([](Array<Network>& networks) -> Error {
            Network network;

            network.mNetworkID = "requester-net";
            network.mSubnet    = "172.17.0.0/16";
            network.mVlanID    = 1000;
            networks.PushBack(network);

            network.mNetworkID = "target-net";
            network.mSubnet    = "172.18.0.0/16";
            network.mVlanID    = 1001;
            networks.PushBack(network);

            network.mNetworkID = "target-net-2";
            network.mSubnet    = "172.19.0.0/16";
            network.mVlanID    = 1002;

            return networks.PushBack(network);
        }));

        EXPECT_CALL(*mStorage, GetHosts(_, _))
            .WillRepeatedly(Invoke([](const String& network, Array<Host>& hosts) -> Error {
                Host host;

                host.mNodeID = "node";
                host.mIP     = network == "requester-net" ? "172.17.0.1"
                        : network == "target-net"         ? "172.18.0.1"
                                                          : "172.19.0.1";

                return hosts.PushBack(host);
            }));

        EXPECT_CALL(*mStorage, GetInstances(_, _, _))
            .WillRepeatedly(
                Invoke([this](const String& network, const String& node, Array<Instance>& instances) -> Error {
                    for (const auto& instance : mSavedInstances) {
                        if (instance.mNetworkID == network && instance.mNodeID == node) {
                            instances.PushBack(instance);
                        }
                    }

                    return ErrorEnum::eNone;
                }));

        EXPECT_CALL(*mStorage, AddInstance(_)).WillRepeatedly(Invoke([this](const Instance& instance) -> Error {
            mSavedInstances.push_back(instance);

            return ErrorEnum::eNone;
        }));

        EXPECT_CALL(*mStorage, UpdateInstanceHosts(_, _))
            .WillRepeatedly(
                Invoke([this](const InstanceIdent& ident, const Array<StaticString<cHostNameLen>>& hosts) -> Error {
                    for (auto& instance : mSavedInstances) {
                        if (instance.mInstanceIdent == ident) {
                            instance.mHosts = hosts;
                        }
                    }

                    return ErrorEnum::eNone;
                }));

        EXPECT_CALL(*mStorage, AddPendingConnection(_))
            .WillRepeatedly(Invoke([this](const PendingConnection& pending) -> Error {
                mSavedPending.push_back(pending);

                return ErrorEnum::eNone;
            }));

        EXPECT_CALL(*mStorage, GetAllPendingConnections(_))
            .WillRepeatedly(Invoke([this](Array<PendingConnection>& pending) -> Error {
                for (const auto& connection : mSavedPending) {
                    pending.PushBack(connection);
                }

                return ErrorEnum::eNone;
            }));

        EXPECT_CALL(*mStorage, RemovePendingConnection(_))
            .WillRepeatedly(Invoke([this](const PendingConnection& pending) -> Error {
                mSavedPending.erase(
                    std::remove(mSavedPending.begin(), mSavedPending.end(), pending), mSavedPending.end());

                return ErrorEnum::eNone;
            }));

        EXPECT_CALL(*mStorage, RemovePendingConnections(_))
            .WillRepeatedly(Invoke([this](const InstanceIdent& requester) -> Error {
                mSavedPending.erase(std::remove_if(mSavedPending.begin(), mSavedPending.end(),
                                        [&](const auto& pending) { return pending.mRequesterIdent == requester; }),
                    mSavedPending.end());

                return ErrorEnum::eNone;
            }));

        EXPECT_CALL(*mStorage, RemoveNetworkInstance(_))
            .WillRepeatedly(Invoke([this](const InstanceIdent& ident) -> Error {
                mSavedInstances.erase(std::remove_if(mSavedInstances.begin(), mSavedInstances.end(),
                                          [&](const auto& instance) { return instance.mInstanceIdent == ident; }),
                    mSavedInstances.end());

                return ErrorEnum::eNone;
            }));

        EXPECT_CALL(*mStorage, RemoveHost(_, _)).WillRepeatedly(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mStorage, RemoveNetwork(_)).WillRepeatedly(Return(ErrorEnum::eNone));

        EXPECT_CALL(*mDNSServer, GetIP()).WillRepeatedly(Return("8.8.8.8"));
        EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));
        ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer, &mHandler).IsNone());
    }

    Error AllocateTarget(const String& network = "target-net")
    {
        mTargetResult = {};

        return mNetworkManager->AllocateInstanceNetwork(mTarget, network, "node", mTargetData, mTargetResult);
    }

    Error AllocateRequester()
    {
        mRequesterResult = {};

        return mNetworkManager->AllocateInstanceNetwork(
            mRequester, "requester-net", "node", mRequesterData, mRequesterResult);
    }

    void ExpectRequesterUpdates(size_t count)
    {
        EXPECT_CALL(mHandler, OnPendingFirewallUpdate(_, _))
            .Times(count)
            .WillRepeatedly(
                Invoke([this](const String& node, const aos::networkmanager::PendingFirewallUpdate& update) {
                    EXPECT_EQ(node, "node");
                    EXPECT_EQ(update.mInstanceIdent, mRequester);

                    mUpdates.push_back(update);
                }));
    }

    void ExpectSavedConnection(const char* target)
    {
        ASSERT_EQ(mSavedPending.size(), 1U);
        EXPECT_EQ(mSavedPending[0].mRequesterIdent, mRequester);
        EXPECT_EQ(mSavedPending[0].mRequesterIP, mRequesterResult.mIP);
        EXPECT_EQ(mSavedPending[0].mTarget, target);
        EXPECT_EQ(mSavedPending[0].mPort, "8080:8081");
        EXPECT_EQ(mSavedPending[0].mProtocol, "tcp");
    }

    void AllocateManyTargets(size_t count, std::vector<StaticString<cIPLen>>& ips)
    {
        UpdateItemNetworkParams data;

        data.mExposedPorts.PushBack("8080/tcp");

        for (size_t i = 0; i < count; ++i) {
            InstanceIdent             ident;
            InstanceNetworkAllocation result;

            ident.mItemID    = ("t" + std::to_string(i)).c_str();
            ident.mSubjectID = "subject";

            ASSERT_TRUE(mNetworkManager->AllocateInstanceNetwork(ident, "target-net", "node", data, result).IsNone());

            ips.push_back(result.mIP);
        }
    }

    void SetManyConnections(size_t count)
    {
        mRequesterData.mAllowedConnections.Clear();

        for (size_t i = 0; i < count; ++i) {
            ASSERT_TRUE(mRequesterData.mAllowedConnections.EmplaceBack(("t" + std::to_string(i) + "/8080/tcp").c_str())
                            .IsNone());
        }
    }

    void ExpectRequesterRule(const aos::networkmanager::PendingFirewallUpdate& update)
    {
        ASSERT_EQ(update.mFirewallRules.Size(), 1U);
        EXPECT_EQ(update.mFirewallRules[0].mSrcIP, mRequesterResult.mIP);
        EXPECT_EQ(update.mFirewallRules[0].mDstIP, mTargetResult.mIP);
        EXPECT_EQ(update.mFirewallRules[0].mDstPort, "8080:8081");
        EXPECT_EQ(update.mFirewallRules[0].mProto, "tcp");
    }

    void CheckTargetReallocatedWithNewIP()
    {
        ASSERT_TRUE(AllocateTarget().IsNone());
        ASSERT_TRUE(AllocateRequester().IsNone());
        ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);

        const auto oldTargetIP = mTargetResult.mIP;

        ExpectRequesterUpdates(2);
        ASSERT_TRUE(mNetworkManager->ReleaseInstanceNetwork(mTarget, "node").IsNone());
        ASSERT_TRUE(AllocateTarget("target-net-2").IsNone());
        ASSERT_NE(mTargetResult.mIP, oldTargetIP);

        ASSERT_EQ(mUpdates.size(), 2U);
        EXPECT_TRUE(mUpdates[0].mFirewallRules.IsEmpty());
        ExpectRequesterRule(mUpdates[1]);
    }

    void CheckTargetReleased()
    {
        ASSERT_TRUE(AllocateTarget().IsNone());
        ASSERT_TRUE(AllocateRequester().IsNone());
        ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);

        ExpectRequesterUpdates(1);
        ASSERT_TRUE(mNetworkManager->ReleaseInstanceNetwork(mTarget, "node").IsNone());

        ASSERT_EQ(mUpdates.size(), 1U);
        EXPECT_TRUE(mUpdates[0].mFirewallRules.IsEmpty());
    }

    void ExpectPendingUpdate()
    {
        EXPECT_CALL(mHandler, OnPendingFirewallUpdate(_, _))
            .WillOnce(Invoke([this](const String& node, const aos::networkmanager::PendingFirewallUpdate& update) {
                EXPECT_EQ(node, "node");
                EXPECT_EQ(update.mInstanceIdent, mRequester);
                ASSERT_EQ(update.mFirewallRules.Size(), 1U);
                EXPECT_EQ(update.mFirewallRules[0].mSrcIP, mRequesterResult.mIP);
                EXPECT_EQ(update.mFirewallRules[0].mDstIP, mTargetResult.mIP);
                EXPECT_EQ(update.mFirewallRules[0].mDstPort, "8080:8081");
                EXPECT_EQ(update.mFirewallRules[0].mProto, "tcp");
            }));
    }

    InstanceIdent                        mRequester;
    InstanceIdent                        mTarget;
    UpdateItemNetworkParams              mRequesterData;
    UpdateItemNetworkParams              mTargetData;
    InstanceNetworkAllocation            mRequesterResult;
    InstanceNetworkAllocation            mTargetResult;
    StrictMock<PendingUpdateHandlerMock> mHandler;
    std::vector<Instance>                mSavedInstances;
    std::vector<PendingConnection>       mSavedPending;

    std::vector<aos::networkmanager::PendingFirewallUpdate> mUpdates;
};

TEST_F(CMHostnameConnectionTest, ResolvesHostnameAliasAndItemID)
{
    ASSERT_TRUE(AllocateTarget().IsNone());

    for (const auto* target : {"hostname-service", "0.subject.target-id", "target-id"}) {
        mRequesterData.mAllowedConnections.Clear();

        const auto connection = std::string(target) + "/8080:8081/tcp";

        ASSERT_TRUE(mRequesterData.mAllowedConnections.EmplaceBack(connection.c_str()).IsNone());
        ASSERT_TRUE(AllocateRequester().IsNone());

        ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);
        EXPECT_EQ(mRequesterResult.mFirewallRules[0].mDstIP, mTargetResult.mIP);
        EXPECT_EQ(mRequesterResult.mFirewallRules[0].mSrcIP, mRequesterResult.mIP);
        EXPECT_EQ(mRequesterResult.mFirewallRules[0].mDstPort, "8080:8081");
    }
}

TEST_F(CMHostnameConnectionTest, MissingExposedPortOrProtocolDoesNotCreateRule)
{
    ASSERT_TRUE(AllocateTarget().IsNone());

    for (const auto* connection : {"hostname-service/8082:8090/tcp", "hostname-service/8080/udp"}) {
        mRequesterData.mAllowedConnections.Clear();
        mRequesterData.mAllowedConnections.PushBack(connection);
        ASSERT_TRUE(AllocateRequester().IsNone());

        EXPECT_TRUE(mRequesterResult.mFirewallRules.IsEmpty());
        ASSERT_EQ(mSavedPending.size(), 1U);
        EXPECT_EQ(mSavedPending[0].mTarget, "hostname-service");
    }
}

TEST_F(CMHostnameConnectionTest, PartiallyExposedRangeAllowsExposedPortsOnly)
{
    mTargetData.mExposedPorts.Clear();

    for (const auto* port : {"8096/tcp", "9000/tcp", "9001/tcp", "9002/tcp", "7400/udp", "7402/udp"}) {
        ASSERT_TRUE(mTargetData.mExposedPorts.PushBack(port).IsNone());
    }

    ASSERT_TRUE(AllocateTarget().IsNone());

    const std::vector<std::tuple<const char*, const char*, std::vector<const char*>>> testCases = {
        {"hostname-service/8096:8100/tcp", "tcp", {"8096"}},
        {"hostname-service/8090:8096/tcp", "tcp", {"8096"}},
        {"hostname-service/8999:9001/tcp", "tcp", {"9000:9001"}},
        {"hostname-service/9001:9005/tcp", "tcp", {"9001:9002"}},
        {"hostname-service/7400:7402/udp", "udp", {"7400", "7402"}},
    };

    for (const auto& [connection, protocol, ports] : testCases) {
        SCOPED_TRACE(connection);

        mRequesterData.mAllowedConnections.Clear();
        ASSERT_TRUE(mRequesterData.mAllowedConnections.PushBack(connection).IsNone());
        ASSERT_TRUE(AllocateRequester().IsNone());

        ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), ports.size());

        for (size_t i = 0; i < ports.size(); ++i) {
            EXPECT_EQ(mRequesterResult.mFirewallRules[i].mDstIP, mTargetResult.mIP);
            EXPECT_EQ(mRequesterResult.mFirewallRules[i].mSrcIP, mRequesterResult.mIP);
            EXPECT_EQ(mRequesterResult.mFirewallRules[i].mProto, protocol);
            EXPECT_EQ(mRequesterResult.mFirewallRules[i].mDstPort, ports[i]);
        }

        ASSERT_EQ(mSavedPending.size(), 1U);
    }
}

TEST_F(CMHostnameConnectionTest, PendingPartiallyExposedRangeResolvesWhenTargetStarts)
{
    mRequesterData.mAllowedConnections.Clear();
    mRequesterData.mAllowedConnections.PushBack("hostname-service/8079:8085/tcp");

    ASSERT_TRUE(AllocateRequester().IsNone());
    EXPECT_TRUE(mRequesterResult.mFirewallRules.IsEmpty());

    ExpectPendingUpdate();
    ASSERT_TRUE(AllocateTarget().IsNone());
}

TEST_F(CMHostnameConnectionTest, SameSubnetNeedsNoRule)
{
    ASSERT_TRUE(AllocateTarget("requester-net").IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());

    EXPECT_TRUE(mRequesterResult.mFirewallRules.IsEmpty());
    ExpectSavedConnection("hostname-service");
}

TEST_F(CMHostnameConnectionTest, ItemIDTakesPrecedenceOverHostname)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    mRequester.mItemID = "hostname-service";
    // The matching ID is in the requester's subnet and does not expose the ports.
    // Falling back to the other instance's hostname would incorrectly create a rule.
    ASSERT_TRUE(AllocateRequester().IsNone());

    EXPECT_TRUE(mRequesterResult.mFirewallRules.IsEmpty());
    ExpectSavedConnection("hostname-service");
}

TEST_F(CMHostnameConnectionTest, MatchingItemIDWithoutExposedPortsDoesNotFallBackToHostname)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    mTarget.mItemID = "hostname-service";
    mTargetData.mHosts.Clear();
    mTargetData.mExposedPorts.Clear();
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());

    EXPECT_TRUE(mRequesterResult.mFirewallRules.IsEmpty());
    ExpectSavedConnection("hostname-service");
}

TEST_F(CMHostnameConnectionTest, MatchingItemIDSelectsItsIPInsteadOfHostnameIP)
{
    ASSERT_TRUE(AllocateTarget().IsNone());

    const auto hostnameIP = mTargetResult.mIP;

    mTarget.mItemID = "hostname-service";
    mTargetData.mHosts.Clear();
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());

    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);
    EXPECT_EQ(mRequesterResult.mFirewallRules[0].mDstIP, mTargetResult.mIP);
    EXPECT_NE(mRequesterResult.mFirewallRules[0].mDstIP, hostnameIP);
}

TEST_F(CMHostnameConnectionTest, PendingHostnameResolvesWhenTargetStarts)
{
    ASSERT_TRUE(AllocateRequester().IsNone());

    ASSERT_EQ(mSavedPending.size(), 1U);
    EXPECT_EQ(mSavedPending[0].mTarget, "hostname-service");

    ExpectPendingUpdate();
    ASSERT_TRUE(AllocateTarget().IsNone());
}

TEST_F(CMHostnameConnectionTest, PendingHostnameResolvesWhenExistingTargetGetsName)
{
    mTargetData.mHosts.Clear();
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());
    mTargetData.mHosts.PushBack("hostname-service");
    ExpectPendingUpdate();
    ASSERT_TRUE(AllocateTarget().IsNone());

    EXPECT_EQ(mSavedInstances[0].mHosts, mTargetData.mHosts);
}

TEST_F(CMHostnameConnectionTest, RestoresHostnameAndPendingAfterRestartAndConfirmsRule)
{
    ASSERT_TRUE(AllocateRequester().IsNone());
    ExpectPendingUpdate();
    ASSERT_TRUE(AllocateTarget().IsNone());

    ASSERT_EQ(mSavedPending.size(), 1U);

    mNetworkManager = std::make_unique<NetworkManager>();
    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer, &mHandler).IsNone());

    auto                     states = std::make_unique<StaticArray<InstanceNetworkStateInfo, 2>>();
    InstanceNetworkStateInfo requester;

    requester.mInstanceIdent = mRequester;
    states->PushBack(requester);

    InstanceNetworkStateInfo target;

    target.mInstanceIdent = mTarget;
    states->PushBack(target);
    ExpectPendingUpdate();
    ASSERT_TRUE(mNetworkManager->SyncNetworkState("node", *states).IsNone());

    FirewallRule rule;

    rule.mSrcIP   = mRequesterResult.mIP;
    rule.mDstIP   = mTargetResult.mIP;
    rule.mDstPort = "8080:8081";
    rule.mProto   = "tcp";
    (*states)[0].mFirewallRules.PushBack(rule);
    ASSERT_TRUE(mNetworkManager->SyncNetworkState("node", *states).IsNone());

    EXPECT_EQ(mSavedPending.size(), 1U);

    ExpectPendingUpdate();
    ASSERT_TRUE(AllocateRequester().IsNone());

    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);
    EXPECT_EQ(mRequesterResult.mFirewallRules[0], rule);
}

TEST_F(CMHostnameConnectionTest, SupportsMaximumHostnameLengthInPendingConnection)
{
    const std::string hostname(cHostNameLen, 'h');

    mTargetData.mHosts.Clear();
    ASSERT_TRUE(mTargetData.mHosts.EmplaceBack(hostname.c_str()).IsNone());
    mRequesterData.mAllowedConnections.Clear();
    ASSERT_TRUE(mRequesterData.mAllowedConnections.EmplaceBack((hostname + "/8080:8081/tcp").c_str()).IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());

    ASSERT_EQ(mSavedPending.size(), 1U);
    EXPECT_EQ(mSavedPending[0].mTarget, hostname.c_str());

    ExpectPendingUpdate();
    ASSERT_TRUE(AllocateTarget().IsNone());
}

TEST_F(CMHostnameConnectionTest, RejectsTargetThatWouldBeTruncatedInPendingStorage)
{
    const std::string hostname(cConnectionTargetLen + 1, 'h');

    mRequesterData.mAllowedConnections.Clear();
    ASSERT_TRUE(mRequesterData.mAllowedConnections.EmplaceBack((hostname + "/80/tcp").c_str()).IsNone());

    EXPECT_FALSE(AllocateRequester().IsNone());
    EXPECT_TRUE(mSavedPending.empty());
}

TEST_F(CMHostnameConnectionTest, RenamingTargetRemovesOldHostname)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    mTargetData.mHosts.Clear();
    mTargetData.mHosts.PushBack("renamed-service");
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());

    EXPECT_TRUE(mRequesterResult.mFirewallRules.IsEmpty());

    mRequesterData.mAllowedConnections.Clear();
    mRequesterData.mAllowedConnections.PushBack("renamed-service/8080/tcp");
    ASSERT_TRUE(AllocateRequester().IsNone());

    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);
    EXPECT_EQ(mRequesterResult.mFirewallRules[0].mDstIP, mTargetResult.mIP);
}

TEST_F(CMHostnameConnectionTest, FailedHostnameUpdateKeepsPreviousLookup)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    mTargetData.mHosts.Clear();
    mTargetData.mHosts.PushBack("renamed-service");
    EXPECT_CALL(*mStorage, UpdateInstanceHosts(_, _)).WillOnce(Return(ErrorEnum::eRuntime));

    EXPECT_FALSE(AllocateTarget().IsNone());

    ASSERT_TRUE(AllocateRequester().IsNone());

    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);
}

TEST_F(CMHostnameConnectionTest, ReallocatedTargetMovesRequesterRuleToNewIPByHostname)
{
    CheckTargetReallocatedWithNewIP();
}

TEST_F(CMHostnameConnectionTest, ReallocatedTargetMovesRequesterRuleToNewIPByItemID)
{
    mRequesterData.mAllowedConnections.Clear();
    mRequesterData.mAllowedConnections.PushBack("target-id/8080:8081/tcp");

    CheckTargetReallocatedWithNewIP();
}

TEST_F(CMHostnameConnectionTest, ReleasedTargetRemovesRequesterRuleByHostname)
{
    CheckTargetReleased();
}

TEST_F(CMHostnameConnectionTest, ReleasedTargetRemovesRequesterRuleByItemID)
{
    mRequesterData.mAllowedConnections.Clear();
    mRequesterData.mAllowedConnections.PushBack("target-id/8080:8081/tcp");

    CheckTargetReleased();
}

TEST_F(CMHostnameConnectionTest, ReleasedTargetNodeNetworkRemovesRequesterRule)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());
    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);

    ExpectRequesterUpdates(1);
    ASSERT_TRUE(mNetworkManager->ReleaseNodeNetwork("target-net", "node").IsNone());

    ASSERT_EQ(mUpdates.size(), 1U);
    EXPECT_TRUE(mUpdates[0].mFirewallRules.IsEmpty());
}

TEST_F(CMHostnameConnectionTest, RenamedTargetRemovesRequesterRule)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());
    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);

    mTargetData.mHosts.Clear();
    mTargetData.mHosts.PushBack("renamed-service");

    ExpectRequesterUpdates(1);
    ASSERT_TRUE(AllocateTarget().IsNone());

    ASSERT_EQ(mUpdates.size(), 1U);
    EXPECT_TRUE(mUpdates[0].mFirewallRules.IsEmpty());
}

TEST_F(CMHostnameConnectionTest, ReallocatedTargetMovesRequesterRuleAfterRestart)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());
    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);

    mNetworkManager = std::make_unique<NetworkManager>();
    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer, &mHandler).IsNone());

    const auto oldTargetIP = mTargetResult.mIP;

    ExpectRequesterUpdates(2);
    ASSERT_TRUE(mNetworkManager->ReleaseInstanceNetwork(mTarget, "node").IsNone());
    ASSERT_TRUE(AllocateTarget("target-net-2").IsNone());
    ASSERT_NE(mTargetResult.mIP, oldTargetIP);

    ASSERT_EQ(mUpdates.size(), 2U);
    EXPECT_TRUE(mUpdates[0].mFirewallRules.IsEmpty());
    ExpectRequesterRule(mUpdates[1]);
}

TEST_F(CMHostnameConnectionTest, SyncNetworkStateRemovesStaleRequesterRule)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());
    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);

    EXPECT_CALL(mHandler, OnPendingFirewallUpdate(_, _));
    ASSERT_TRUE(mNetworkManager->ReleaseInstanceNetwork(mTarget, "node").IsNone());
    Mock::VerifyAndClearExpectations(&mHandler);

    auto                     states = std::make_unique<StaticArray<InstanceNetworkStateInfo, 1>>();
    InstanceNetworkStateInfo requester;

    requester.mInstanceIdent = mRequester;
    requester.mFirewallRules = mRequesterResult.mFirewallRules;
    states->PushBack(requester);

    ExpectRequesterUpdates(1);
    ASSERT_TRUE(mNetworkManager->SyncNetworkState("node", *states).IsNone());

    ASSERT_EQ(mUpdates.size(), 1U);
    EXPECT_TRUE(mUpdates[0].mFirewallRules.IsEmpty());
}

TEST_F(CMHostnameConnectionTest, TargetNetworkRecreatedWithNewSubnetMovesRequesterRule)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());
    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);

    const auto oldTargetIP = mTargetResult.mIP;

    ExpectRequesterUpdates(2);
    ASSERT_TRUE(mNetworkManager->ReleaseInstanceNetwork(mTarget, "node").IsNone());
    ASSERT_TRUE(mNetworkManager->ReleaseNodeNetwork("target-net", "node").IsNone());

    EXPECT_CALL(*mRandom, RandInt(_)).WillOnce(Return(RetWithError<uint64_t>(2000u, ErrorEnum::eNone)));
    EXPECT_CALL(*mStorage, AddNetwork(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddHost(_, _)).WillOnce(Return(ErrorEnum::eNone));

    NetworkParams networkParams;

    ASSERT_TRUE(mNetworkManager->GetNodeNetworkParams("target-net", "node", networkParams).IsNone());
    ASSERT_NE(networkParams.mSubnet, "172.18.0.0/16");

    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_FALSE(common::network::NetworkContainsIP(std::string("172.18.0.0/16"), mTargetResult.mIP.CStr()));

    ASSERT_EQ(mUpdates.size(), 2U);
    EXPECT_TRUE(mUpdates[0].mFirewallRules.IsEmpty());
    ExpectRequesterRule(mUpdates[1]);
    EXPECT_NE(mUpdates[1].mFirewallRules[0].mDstIP, oldTargetIP);
}

TEST_F(CMHostnameConnectionTest, AllocatedInstanceIsNotPushedToItself)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());

    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);
}

TEST_F(CMHostnameConnectionTest, ReallocatedRequesterGetsCurrentRulesAfterEarlierPush)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());

    ExpectRequesterUpdates(3);
    ASSERT_TRUE(mNetworkManager->ReleaseInstanceNetwork(mTarget, "node").IsNone());
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(mNetworkManager->ReleaseInstanceNetwork(mRequester, "node").IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());

    ASSERT_EQ(mUpdates.size(), 3U);
    ExpectRequesterRule(mUpdates[2]);
    EXPECT_EQ(mUpdates[2].mFirewallRules, mRequesterResult.mFirewallRules);
}

TEST_F(CMHostnameConnectionTest, TooManyRulesAreTruncatedOnAllocation)
{
    std::vector<StaticString<cIPLen>> ips;

    AllocateManyTargets(cMaxNumFirewallRules + 1, ips);
    SetManyConnections(cMaxNumFirewallRules + 1);

    ASSERT_TRUE(AllocateRequester().IsNone());

    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), cMaxNumFirewallRules);

    for (size_t i = 0; i < cMaxNumFirewallRules; ++i) {
        EXPECT_EQ(mRequesterResult.mFirewallRules[i].mDstIP, ips[i]);
    }
}

TEST_F(CMHostnameConnectionTest, TooManyRulesAreTruncatedIdenticallyOnPush)
{
    SetManyConnections(cMaxNumFirewallRules + 1);
    ASSERT_TRUE(AllocateRequester().IsNone());

    std::vector<StaticString<cIPLen>> ips;

    ExpectRequesterUpdates(cMaxNumFirewallRules + 2);
    AllocateManyTargets(cMaxNumFirewallRules + 1, ips);

    InstanceIdent first;

    first.mItemID    = "t0";
    first.mSubjectID = "subject";

    ASSERT_TRUE(mNetworkManager->ReleaseInstanceNetwork(first, "node").IsNone());

    ASSERT_EQ(mUpdates.size(), cMaxNumFirewallRules + 2);

    const auto& full = mUpdates[cMaxNumFirewallRules];

    ASSERT_EQ(full.mFirewallRules.Size(), cMaxNumFirewallRules);

    for (size_t i = 0; i < cMaxNumFirewallRules; ++i) {
        EXPECT_EQ(full.mFirewallRules[i].mDstIP, ips[i]);
    }

    const auto& afterRelease = mUpdates.back();

    ASSERT_EQ(afterRelease.mFirewallRules.Size(), cMaxNumFirewallRules);

    for (size_t i = 0; i < cMaxNumFirewallRules; ++i) {
        EXPECT_EQ(afterRelease.mFirewallRules[i].mDstIP, ips[i + 1]);
    }
}

TEST_F(CMHostnameConnectionTest, FailedReleaseUpdatesRequesterOnlyAfterRemoval)
{
    ASSERT_TRUE(AllocateTarget().IsNone());
    ASSERT_TRUE(AllocateRequester().IsNone());
    ASSERT_EQ(mRequesterResult.mFirewallRules.Size(), 1U);

    EXPECT_CALL(*mStorage, RemoveNetworkInstance(_)).WillOnce(Return(ErrorEnum::eFailed));
    EXPECT_FALSE(mNetworkManager->ReleaseInstanceNetwork(mTarget, "node").IsNone());

    EXPECT_FALSE(mNetworkManager->ReleaseNodeNetwork("unknown-net", "node").IsNone());

    EXPECT_CALL(*mStorage, RemoveNetworkInstance(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillOnce(Return(ErrorEnum::eFailed));

    ExpectRequesterUpdates(1);
    EXPECT_FALSE(mNetworkManager->ReleaseInstanceNetwork(mTarget, "node").IsNone());

    ASSERT_EQ(mUpdates.size(), 1U);
    EXPECT_TRUE(mUpdates[0].mFirewallRules.IsEmpty());
}

class CMUnitNetworksTest : public CMHostnameConnectionTest {
protected:
    using UnitNetworksUpdates = std::vector<std::pair<std::string, std::vector<std::string>>>;

    void SetUp() override
    {
        CMHostnameConnectionTest::SetUp();

        EXPECT_CALL(mHandler, OnUnitNetworksUpdate(_, _))
            .WillRepeatedly(Invoke([this](const String& nodeID, const Array<StaticString<cIDLen>>& networkIDs) {
                std::vector<std::string> ids;

                for (const auto& networkID : networkIDs) {
                    ids.emplace_back(networkID.CStr());
                }

                mUnitUpdates.emplace_back(nodeID.CStr(), std::move(ids));
            }));
    }

    Error Allocate(const char* itemID, const char* networkID)
    {
        InstanceIdent             ident;
        InstanceNetworkAllocation result;

        ident.mItemID    = itemID;
        ident.mSubjectID = "subject";

        return mNetworkManager->AllocateInstanceNetwork(ident, networkID, "node", {}, result);
    }

    Error Release(const char* itemID)
    {
        InstanceIdent ident;

        ident.mItemID    = itemID;
        ident.mSubjectID = "subject";

        return mNetworkManager->ReleaseInstanceNetwork(ident, "node");
    }

    UnitNetworksUpdates mUnitUpdates;
};

TEST_F(CMUnitNetworksTest, SubscribeWithoutNetworksPushesEmptySet)
{
    mNetworkManager->OnNodeSubscribed("node");

    EXPECT_EQ(mUnitUpdates, UnitNetworksUpdates({{"node", {}}}));
}

TEST_F(CMUnitNetworksTest, SubscribePushesRestoredNetworksWithInstances)
{
    ASSERT_TRUE(Allocate("a", "target-net").IsNone());

    mNetworkManager = std::make_unique<NetworkManager>();
    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer, &mHandler).IsNone());

    mNetworkManager->OnNodeSubscribed("node");

    EXPECT_EQ(mUnitUpdates, UnitNetworksUpdates({{"node", {"target-net"}}}));
}

TEST_F(CMUnitNetworksTest, FirstInstanceInNetworkPushesToSubscribedNodes)
{
    mNetworkManager->OnNodeSubscribed("node");
    mNetworkManager->OnNodeSubscribed("node2");
    mUnitUpdates.clear();

    ASSERT_TRUE(Allocate("a", "target-net").IsNone());
    ASSERT_TRUE(Allocate("b", "target-net").IsNone());

    EXPECT_EQ(mUnitUpdates, UnitNetworksUpdates({{"node", {"target-net"}}, {"node2", {"target-net"}}}));
}

TEST_F(CMUnitNetworksTest, ReleasingLastInstancePushesSetWithoutNetwork)
{
    ASSERT_TRUE(Allocate("a", "target-net").IsNone());
    ASSERT_TRUE(Allocate("b", "target-net").IsNone());
    ASSERT_TRUE(Allocate("c", "requester-net").IsNone());

    mNetworkManager->OnNodeSubscribed("node");

    EXPECT_EQ(mUnitUpdates, UnitNetworksUpdates({{"node", {"requester-net", "target-net"}}}));
    mUnitUpdates.clear();

    ASSERT_TRUE(Release("a").IsNone());
    EXPECT_TRUE(mUnitUpdates.empty());

    ASSERT_TRUE(Release("b").IsNone());
    EXPECT_EQ(mUnitUpdates, UnitNetworksUpdates({{"node", {"requester-net"}}}));
}

TEST_F(CMUnitNetworksTest, ReleaseNodeNetworkPushesSetWithoutNetwork)
{
    ASSERT_TRUE(Allocate("a", "target-net").IsNone());
    ASSERT_TRUE(Allocate("c", "requester-net").IsNone());

    mNetworkManager->OnNodeSubscribed("node");
    mUnitUpdates.clear();

    ASSERT_TRUE(mNetworkManager->ReleaseNodeNetwork("target-net", "node").IsNone());

    EXPECT_EQ(mUnitUpdates, UnitNetworksUpdates({{"node", {"requester-net"}}}));
}

TEST_F(CMUnitNetworksTest, SyncNetworkStatePushesSetWithoutStaleNetwork)
{
    ASSERT_TRUE(Allocate("a", "target-net").IsNone());

    mNetworkManager->OnNodeSubscribed("node");
    mUnitUpdates.clear();

    ASSERT_TRUE(mNetworkManager->SyncNetworkState("node", StaticArray<InstanceNetworkStateInfo, 1>()).IsNone());

    EXPECT_EQ(mUnitUpdates, UnitNetworksUpdates({{"node", {}}}));
}

TEST_F(CMUnitNetworksTest, UnsubscribedNodeGetsNoPushes)
{
    mNetworkManager->OnNodeSubscribed("node");
    mNetworkManager->OnNodeSubscribed("node2");
    mNetworkManager->OnNodeUnsubscribed("node2");
    mUnitUpdates.clear();

    ASSERT_TRUE(Allocate("a", "target-net").IsNone());

    EXPECT_EQ(mUnitUpdates, UnitNetworksUpdates({{"node", {"target-net"}}}));
}

class CMUnitNetworksRemoveTimeoutTest : public CMUnitNetworksTest {
protected:
    static constexpr auto cRemoveTimeout = std::chrono::milliseconds(400);
    static constexpr auto cWaitTimeout   = std::chrono::seconds(10);

    void SetUp() override
    {
        CMUnitNetworksTest::SetUp();

        EXPECT_CALL(*mRandom, RandInt(_)).WillRepeatedly(Return(RetWithError<uint64_t>(2000u, ErrorEnum::eNone)));
        EXPECT_CALL(*mStorage, AddNetwork(_)).WillRepeatedly(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mStorage, AddHost(_, _)).WillRepeatedly(Return(ErrorEnum::eNone));
        EXPECT_CALL(mHandler, OnUnitNetworksUpdate(_, _))
            .WillRepeatedly(Invoke([this](const String& nodeID, const Array<StaticString<cIDLen>>& networkIDs) {
                std::vector<std::string> ids;

                for (const auto& networkID : networkIDs) {
                    ids.emplace_back(networkID.CStr());
                }

                std::lock_guard lock {mUpdatesMutex};

                mUnitUpdates.emplace_back(nodeID.CStr(), std::move(ids));
                mUpdatesCondVar.notify_all();
            }));

        InitManager();
    }

    void TearDown() override { EXPECT_TRUE(mNetworkManager->Stop().IsNone()); }

    void InitManager()
    {
        mNetworkManager = std::make_unique<NetworkManager>();

        ASSERT_TRUE(
            mNetworkManager
                ->Init(*mStorage, *mRandom, *mDNSServer, &mHandler, std::chrono::nanoseconds(cRemoveTimeout).count())
                .IsNone());
    }

    bool WaitUpdates(size_t count, std::chrono::milliseconds timeout = cWaitTimeout)
    {
        std::unique_lock lock {mUpdatesMutex};

        return mUpdatesCondVar.wait_for(lock, timeout, [&]() { return mUnitUpdates.size() >= count; });
    }

    UnitNetworksUpdates TakeUpdates()
    {
        std::lock_guard lock {mUpdatesMutex};

        return std::exchange(mUnitUpdates, {});
    }

    void ExpireRestoredNetworks()
    {
        mNetworkManager->OnNodeSubscribed("node");

        ASSERT_TRUE(mNetworkManager->Start().IsNone());
        ASSERT_TRUE(WaitUpdates(2));
        EXPECT_EQ(TakeUpdates(),
            UnitNetworksUpdates({{"node", {"requester-net", "target-net", "target-net-2"}}, {"node", {}}}));
    }

    std::mutex              mUpdatesMutex;
    std::condition_variable mUpdatesCondVar;
};

TEST_F(CMUnitNetworksRemoveTimeoutTest, NewNetworkIsAnnouncedAndRemovedAfterTimeout)
{
    ExpireRestoredNetworks();

    NetworkParams params;

    const auto start = std::chrono::steady_clock::now();

    ASSERT_TRUE(mNetworkManager->GetNodeNetworkParams("new-net", "node", params).IsNone());
    EXPECT_EQ(TakeUpdates(), UnitNetworksUpdates({{"node", {"new-net"}}}));

    ASSERT_TRUE(WaitUpdates(1));
    EXPECT_GE(std::chrono::steady_clock::now() - start, cRemoveTimeout);
    EXPECT_EQ(TakeUpdates(), UnitNetworksUpdates({{"node", {}}}));
}

TEST_F(CMUnitNetworksRemoveTimeoutTest, ReleasingLastInstanceRemovesNetworkAfterTimeout)
{
    ExpireRestoredNetworks();

    ASSERT_TRUE(Allocate("a", "target-net").IsNone());
    EXPECT_EQ(TakeUpdates(), UnitNetworksUpdates({{"node", {"target-net"}}}));

    const auto start = std::chrono::steady_clock::now();

    ASSERT_TRUE(Release("a").IsNone());
    EXPECT_TRUE(TakeUpdates().empty());

    ASSERT_TRUE(WaitUpdates(1));
    EXPECT_GE(std::chrono::steady_clock::now() - start, cRemoveTimeout);
    EXPECT_EQ(TakeUpdates(), UnitNetworksUpdates({{"node", {}}}));
}

TEST_F(CMUnitNetworksRemoveTimeoutTest, AllocatingInstanceCancelsRemoval)
{
    ExpireRestoredNetworks();

    NetworkParams params;

    ASSERT_TRUE(mNetworkManager->GetNodeNetworkParams("new-net", "node", params).IsNone());
    ASSERT_TRUE(Allocate("a", "new-net").IsNone());
    ASSERT_TRUE(Release("a").IsNone());
    ASSERT_TRUE(Allocate("b", "new-net").IsNone());
    EXPECT_EQ(TakeUpdates(), UnitNetworksUpdates({{"node", {"new-net"}}}));

    EXPECT_FALSE(WaitUpdates(1, 3 * cRemoveTimeout));

    NetworkParams sameParams;

    ASSERT_TRUE(mNetworkManager->GetNodeNetworkParams("new-net", "node", sameParams).IsNone());
    EXPECT_EQ(sameParams.mVlanID, params.mVlanID);
    EXPECT_EQ(sameParams.mSubnet, params.mSubnet);
}

TEST_F(CMUnitNetworksRemoveTimeoutTest, RestoredNetworkWithoutInstancesRemovedAfterTimeout)
{
    ASSERT_TRUE(Allocate("a", "target-net").IsNone());

    InitManager();

    mNetworkManager->OnNodeSubscribed("node");
    EXPECT_EQ(TakeUpdates(), UnitNetworksUpdates({{"node", {"requester-net", "target-net", "target-net-2"}}}));

    ASSERT_TRUE(mNetworkManager->Start().IsNone());
    ASSERT_TRUE(WaitUpdates(1));
    EXPECT_EQ(TakeUpdates(), UnitNetworksUpdates({{"node", {"target-net"}}}));
}

TEST_F(CMUnitNetworksRemoveTimeoutTest, OtherNodeJoiningDoesNotExtendRemoval)
{
    ExpireRestoredNetworks();

    NetworkParams params;

    ASSERT_TRUE(mNetworkManager->GetNodeNetworkParams("new-net", "node", params).IsNone());
    EXPECT_EQ(TakeUpdates(), UnitNetworksUpdates({{"node", {"new-net"}}}));

    std::this_thread::sleep_for(cRemoveTimeout / 2);

    const auto joined = std::chrono::steady_clock::now();

    ASSERT_TRUE(mNetworkManager->GetNodeNetworkParams("new-net", "node2", params).IsNone());
    EXPECT_TRUE(TakeUpdates().empty());

    ASSERT_TRUE(WaitUpdates(1));
    EXPECT_LT(std::chrono::steady_clock::now() - joined, cRemoveTimeout);
    EXPECT_EQ(TakeUpdates(), UnitNetworksUpdates({{"node", {}}}));
}

TEST_F(CMUnitNetworksRemoveTimeoutTest, NoPushAfterStop)
{
    ExpireRestoredNetworks();

    NetworkParams params;

    ASSERT_TRUE(mNetworkManager->GetNodeNetworkParams("new-net", "node", params).IsNone());
    EXPECT_EQ(TakeUpdates(), UnitNetworksUpdates({{"node", {"new-net"}}}));

    ASSERT_TRUE(mNetworkManager->Stop().IsNone());

    EXPECT_FALSE(WaitUpdates(1, 3 * cRemoveTimeout));
}

/***********************************************************************************************************************
 * Error path tests
 **********************************************************************************************************************/

class CMNetworkManagerErrorTest : public CMNetworkManagerTest {
protected:
    void ExpectNetworkWithHost()
    {
        EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
            Network network;
            network.mNetworkID = "network1";
            network.mSubnet    = "172.17.0.0/16";
            network.mVlanID    = 1000;
            networks.PushBack(network);
            return ErrorEnum::eNone;
        }));

        EXPECT_CALL(*mStorage, GetHosts(String("network1"), _))
            .WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
                Host host;
                host.mNodeID = "node1";
                host.mIP     = "172.17.0.1";
                hosts.PushBack(host);
                return ErrorEnum::eNone;
            }));

        EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNone));
        EXPECT_CALL(*mDNSServer, GetIP()).WillRepeatedly(Return("8.8.8.8"));
    }

    static InstanceIdent MakeIdent(const char* itemID, uint64_t instance = 1)
    {
        InstanceIdent ident;

        ident.mItemID    = itemID;
        ident.mSubjectID = "subject1";
        ident.mInstance  = instance;

        return ident;
    }

    const String mNetworkID {"network1"};
    const String mNodeID {"node1"};
};

TEST_F(CMNetworkManagerErrorTest, InitFailsIfGetNetworksFails)
{
    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Return(Error(ErrorEnum::eFailed)));

    EXPECT_FALSE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());
}

TEST_F(CMNetworkManagerErrorTest, InitFailsIfGetHostsFails)
{
    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(*mStorage, GetHosts(_, _)).WillOnce(Return(Error(ErrorEnum::eFailed)));

    EXPECT_FALSE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());
}

TEST_F(CMNetworkManagerErrorTest, InitFailsIfGetInstancesFails)
{
    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/16";
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(*mStorage, GetHosts(_, _)).WillOnce(Invoke([](const String&, Array<Host>& hosts) -> Error {
        Host host;
        host.mNodeID = "node1";
        host.mIP     = "172.17.0.1";
        hosts.PushBack(host);
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(*mStorage, GetInstances(_, _, _)).WillOnce(Return(Error(ErrorEnum::eFailed)));

    EXPECT_FALSE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());
}

TEST_F(CMNetworkManagerErrorTest, InitFailsIfGetPendingConnectionsFails)
{
    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, GetAllPendingConnections(_)).WillOnce(Return(Error(ErrorEnum::eFailed)));

    EXPECT_FALSE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());
}

TEST_F(CMNetworkManagerErrorTest, StartWithoutRemoveTimeoutDoesNothing)
{
    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Return(ErrorEnum::eNone));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    EXPECT_TRUE(mNetworkManager->Start().IsNone());
    EXPECT_TRUE(mNetworkManager->Start().IsNone());
    EXPECT_TRUE(mNetworkManager->Stop().IsNone());
}

TEST_F(CMNetworkManagerErrorTest, StartTwiceFails)
{
    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Return(ErrorEnum::eNone));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer, nullptr, Time::cHours).IsNone());

    ASSERT_TRUE(mNetworkManager->Start().IsNone());
    EXPECT_TRUE(mNetworkManager->Start().Is(ErrorEnum::eWrongState));
    EXPECT_TRUE(mNetworkManager->Stop().IsNone());
}

TEST_F(CMNetworkManagerErrorTest, AllocateFailsIfStorageAddInstanceFails)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_))
        .WillOnce(Return(Error(ErrorEnum::eFailed)))
        .WillOnce(Return(ErrorEnum::eNone));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    UpdateItemNetworkParams   data;
    InstanceNetworkAllocation result;

    EXPECT_FALSE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());

    // The failed allocation is rolled back, so the instance can be allocated again.
    EXPECT_TRUE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());
}

TEST_F(CMNetworkManagerErrorTest, AllocateFailsIfDNSUpdateOrRestartFails)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_))
        .WillOnce(Return(Error(ErrorEnum::eFailed)))
        .WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart())
        .WillOnce(Return(Error(ErrorEnum::eRuntime)))
        .WillRepeatedly(Return(ErrorEnum::eNone));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    UpdateItemNetworkParams   data;
    InstanceNetworkAllocation result;

    EXPECT_TRUE(mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result)
                    .Is(ErrorEnum::eFailed));
    EXPECT_TRUE(mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result)
                    .Is(ErrorEnum::eRuntime));
}

TEST_F(CMNetworkManagerErrorTest, AllocateFailsIfHostnameAlreadyUsed)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillOnce(Return(ErrorEnum::eNone));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    UpdateItemNetworkParams data;

    data.mHosts.PushBack("web");

    InstanceNetworkAllocation result;

    ASSERT_TRUE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());

    EXPECT_TRUE(mNetworkManager->AllocateInstanceNetwork(MakeIdent("service2"), mNetworkID, mNodeID, data, result)
                    .Is(ErrorEnum::eAlreadyExist));
}

TEST_F(CMNetworkManagerErrorTest, AllocateFailsIfHostnameUpdateIsNotStored)
{
    ExpectNetworkWithHost();

    // First allocation, update and the DNS restore after the failed hostname storing.
    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_))
        .WillOnce(Return(ErrorEnum::eNone))
        .WillOnce(Return(ErrorEnum::eNone))
        .WillOnce(Return(Error(ErrorEnum::eFailed)));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, UpdateInstanceHosts(_, _)).WillOnce(Return(Error(ErrorEnum::eRuntime)));
    EXPECT_CALL(*mStorage, RemovePendingConnections(_)).WillRepeatedly(Return(Error(ErrorEnum::eFailed)));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    UpdateItemNetworkParams   data;
    InstanceNetworkAllocation result;

    ASSERT_TRUE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());

    data.mHosts.PushBack("renamed");

    // Hostnames are changed for the allocated instance: storing fails, the failed restore of DNS is only logged.
    EXPECT_TRUE(mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result)
                    .Is(ErrorEnum::eRuntime));
}

TEST_F(CMNetworkManagerErrorTest, ReallocateFailsIfDNSUpdateFails)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_))
        .WillOnce(Return(ErrorEnum::eNone))
        .WillOnce(Return(Error(ErrorEnum::eFailed)));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillOnce(Return(ErrorEnum::eNone));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    UpdateItemNetworkParams   data;
    InstanceNetworkAllocation result;

    ASSERT_TRUE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());

    EXPECT_TRUE(mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result)
                    .Is(ErrorEnum::eFailed));
}

TEST_F(CMNetworkManagerErrorTest, ReallocateFailsOnInvalidAllowedConnection)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillOnce(Return(ErrorEnum::eNone));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    UpdateItemNetworkParams   data;
    InstanceNetworkAllocation result;

    ASSERT_TRUE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());

    data.mAllowedConnections.PushBack("service2");

    EXPECT_FALSE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());
}

TEST_F(CMNetworkManagerErrorTest, AllocateKeepsInstanceIfStoringPendingConnectionFails)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddPendingConnection(_)).WillOnce(Return(Error(ErrorEnum::eFailed)));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    UpdateItemNetworkParams data;

    // The target is unknown, so the connection is kept pending.
    data.mAllowedConnections.PushBack("unknown/8080/tcp");

    InstanceNetworkAllocation result;

    EXPECT_TRUE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());
    EXPECT_TRUE(result.mFirewallRules.IsEmpty());
}

TEST_F(CMNetworkManagerErrorTest, AllocateFailsOnInvalidExposedPorts)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    InstanceNetworkAllocation result;

    for (const char* port : {"", "80-90/tcp", "abc/tcp", "80/tcp/extra/more"}) {
        UpdateItemNetworkParams data;

        data.mExposedPorts.PushBack(port);

        EXPECT_FALSE(
            mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone())
            << port;
    }
}

TEST_F(CMNetworkManagerErrorTest, ReleaseInstanceFailsIfStorageRemoveFails)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, RemoveNetworkInstance(_)).WillOnce(Return(Error(ErrorEnum::eFailed)));
    EXPECT_CALL(*mStorage, RemovePendingConnections(_)).WillRepeatedly(Return(Error(ErrorEnum::eFailed)));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    UpdateItemNetworkParams   data;
    InstanceNetworkAllocation result;

    ASSERT_TRUE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());

    EXPECT_FALSE(mNetworkManager->ReleaseInstanceNetwork(MakeIdent("service1"), mNodeID).IsNone());
}

TEST_F(CMNetworkManagerErrorTest, ReleaseOfUnknownInstanceAndNodeIsHandled)
{
    ExpectNetworkWithHost();

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    EXPECT_TRUE(mNetworkManager->ReleaseInstanceNetwork(MakeIdent("unknown"), mNodeID).IsNone());
    EXPECT_TRUE(mNetworkManager->ReleaseInstanceNetwork(MakeIdent("unknown"), "unknown-node").IsNone());
    EXPECT_TRUE(mNetworkManager->ReleaseNodeNetwork("unknown-network", mNodeID).Is(ErrorEnum::eRuntime));
    EXPECT_TRUE(mNetworkManager->ReleaseNodeNetwork(mNetworkID, "unknown-node").Is(ErrorEnum::eRuntime));
}

TEST_F(CMNetworkManagerErrorTest, ReleaseNodeFailsIfStorageFails)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mStorage, RemoveHost(_, _))
        .WillOnce(Return(Error(ErrorEnum::eFailed)))
        .WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, RemoveNetwork(_)).WillOnce(Return(Error(ErrorEnum::eRuntime)));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    EXPECT_FALSE(mNetworkManager->ReleaseNodeNetwork(mNetworkID, mNodeID).IsNone());
    EXPECT_FALSE(mNetworkManager->ReleaseNodeNetwork(mNetworkID, mNodeID).IsNone());
}

TEST_F(CMNetworkManagerErrorTest, ReleaseNodeFailsIfInstanceRemovalFails)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, RemoveNetworkInstance(_)).WillOnce(Return(Error(ErrorEnum::eFailed)));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    UpdateItemNetworkParams   data;
    InstanceNetworkAllocation result;

    ASSERT_TRUE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());

    EXPECT_FALSE(mNetworkManager->ReleaseNodeNetwork(mNetworkID, mNodeID).IsNone());
}

TEST_F(CMNetworkManagerErrorTest, SyncNetworkStateToleratesFailedStaleInstanceRelease)
{
    ExpectNetworkWithHost();

    EXPECT_CALL(*mDNSServer, UpdateHostsFile(_)).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mDNSServer, Restart()).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, AddInstance(_)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, RemoveNetworkInstance(_)).WillOnce(Return(Error(ErrorEnum::eFailed)));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    UpdateItemNetworkParams   data;
    InstanceNetworkAllocation result;

    ASSERT_TRUE(
        mNetworkManager->AllocateInstanceNetwork(MakeIdent("service1"), mNetworkID, mNodeID, data, result).IsNone());

    StaticArray<InstanceNetworkStateInfo, cMaxNumInstances> smState;

    EXPECT_TRUE(mNetworkManager->SyncNetworkState(mNodeID, smState).IsNone());
}

TEST_F(CMNetworkManagerErrorTest, GetNodeNetworkParamsFailsIfNoIPAvailable)
{
    EXPECT_CALL(*mStorage, GetNetworks(_)).WillOnce(Invoke([](Array<Network>& networks) -> Error {
        Network network;
        network.mNetworkID = "network1";
        network.mSubnet    = "172.17.0.0/30";
        networks.PushBack(network);
        return ErrorEnum::eNone;
    }));
    EXPECT_CALL(*mStorage, GetHosts(_, _)).WillOnce(Return(ErrorEnum::eNone));

    ASSERT_TRUE(mNetworkManager->Init(*mStorage, *mRandom, *mDNSServer).IsNone());

    NetworkParams result;

    EXPECT_FALSE(mNetworkManager->GetNodeNetworkParams(mNetworkID, "node1", result).IsNone());
}

} // namespace aos::cm::networkmanager
