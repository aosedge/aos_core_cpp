/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <unistd.h>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>
#include <core/sm/tests/mocks/networkmanagermock.hpp>

#include <sm/launcher/runtimes/container/monitoring.hpp>

using namespace testing;

namespace aos::sm::launcher {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

// Instance ID that has no cgroup on any host.
std::string CreateInstanceID()
{
    return "aos-monitoring-test-" + std::to_string(getpid());
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class ContainerMonitoringTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        NodeInfo nodeInfo;

        nodeInfo.mNodeID   = "node0";
        nodeInfo.mMaxDMIPS = 10000;

        auto err = mMonitoring.Init(nodeInfo, mTrafficProvider);
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    }

    StrictMock<networkmanager::NetworkManagerMock> mTrafficProvider;
    Monitoring                                     mMonitoring;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ContainerMonitoringTest, GetMonitoringDataOfUnknownInstance)
{
    monitoring::InstanceMonitoringData monitoringData;

    auto err = mMonitoring.GetInstanceMonitoringData(CreateInstanceID(), monitoringData);

    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
}

TEST_F(ContainerMonitoringTest, GetMonitoringDataFailsWithoutCgroup)
{
    const auto instanceID = CreateInstanceID();

    PartitionInfo partition;

    partition.mName = "storages";
    partition.mPath = "/tmp";

    auto err = mMonitoring.StartInstanceMonitoring(instanceID, getuid(), {partition});
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    // Starting monitoring of the same instance again just replaces its data.
    err = mMonitoring.StartInstanceMonitoring(instanceID, getuid(), {partition});
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    monitoring::InstanceMonitoringData monitoringData;

    // The instance is known, but its cgroup CPU usage file doesn't exist: traffic is never requested.
    err = mMonitoring.GetInstanceMonitoringData(instanceID, monitoringData);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(monitoringData.mMonitoringData.mPartitions.IsEmpty());
}

TEST_F(ContainerMonitoringTest, StopInstanceMonitoring)
{
    const auto instanceID = CreateInstanceID();

    auto err = mMonitoring.StartInstanceMonitoring(instanceID, getuid(), {});
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mMonitoring.StopInstanceMonitoring(instanceID);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    // Stopping not monitored instance is not an error.
    err = mMonitoring.StopInstanceMonitoring(instanceID);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    monitoring::InstanceMonitoringData monitoringData;

    // After stop the instance is unknown again.
    err = mMonitoring.GetInstanceMonitoringData(instanceID, monitoringData);
    EXPECT_TRUE(err.Is(ErrorEnum::eRuntime)) << tests::utils::ErrorToStr(err);
}

} // namespace aos::sm::launcher
