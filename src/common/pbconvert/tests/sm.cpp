/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gmock/gmock.h>

#include <core/common/tests/utils/log.hpp>

#include <common/pbconvert/common.hpp>
#include <common/pbconvert/sm.hpp>

using namespace testing;

namespace aos::common::pbconvert {

namespace {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

servicemanager::v5::Alert CreateSystemQuotaAlert()
{
    servicemanager::v5::Alert alert;

    alert.mutable_timestamp()->set_seconds(1000);
    alert.mutable_timestamp()->set_nanos(500);

    auto* systemQuota = alert.mutable_system_quota_alert();
    systemQuota->set_parameter("ram");
    systemQuota->set_value(85);
    systemQuota->set_status("raise");

    return alert;
}

servicemanager::v5::Alert CreateInstanceQuotaAlert()
{
    servicemanager::v5::Alert alert;

    alert.mutable_timestamp()->set_seconds(2000);
    alert.mutable_timestamp()->set_nanos(100);

    auto* instanceQuota = alert.mutable_instance_quota_alert();
    instanceQuota->mutable_instance()->set_item_id("service1");
    instanceQuota->mutable_instance()->set_subject_id("user1");
    instanceQuota->mutable_instance()->set_instance(0);
    instanceQuota->set_parameter("cpu");
    instanceQuota->set_value(95.0);
    instanceQuota->set_status("continue");

    return alert;
}

servicemanager::v5::Alert CreateResourceAllocateAlert()
{
    servicemanager::v5::Alert alert;

    alert.mutable_timestamp()->set_seconds(3000);

    auto* resourceAlert = alert.mutable_resource_allocate_alert();
    resourceAlert->mutable_instance()->set_item_id("service2");
    resourceAlert->mutable_instance()->set_subject_id("user2");
    resourceAlert->mutable_instance()->set_instance(1);
    resourceAlert->set_resource("gpu");
    resourceAlert->set_message("resource allocation failed");

    return alert;
}

servicemanager::v5::Alert CreateSystemAlert()
{
    servicemanager::v5::Alert alert;

    alert.mutable_timestamp()->set_seconds(4000);

    auto* systemAlert = alert.mutable_system_alert();
    systemAlert->set_message("system error occurred");

    return alert;
}

servicemanager::v5::Alert CreateCoreAlert()
{
    servicemanager::v5::Alert alert;

    alert.mutable_timestamp()->set_seconds(5000);

    auto* coreAlert = alert.mutable_core_alert();
    coreAlert->set_core_component("CM");
    coreAlert->set_message("core component error");

    return alert;
}

servicemanager::v5::Alert CreateInstanceAlert()
{
    servicemanager::v5::Alert alert;

    alert.mutable_timestamp()->set_seconds(6000);

    auto* instanceAlert = alert.mutable_instance_alert();
    instanceAlert->mutable_instance()->set_item_id("service3");
    instanceAlert->mutable_instance()->set_subject_id("user3");
    instanceAlert->mutable_instance()->set_instance(2);
    instanceAlert->mutable_instance()->set_version("3.0.0");
    instanceAlert->set_message("instance crashed");

    return alert;
}

} // namespace

class PBConvertSMTest : public Test {
public:
    void SetUp() override { tests::utils::InitLog(); }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(PBConvertSMTest, ConvertErrorInfoFromProto)
{
    ::common::v2::ErrorInfo grpcError;

    grpcError.set_aos_code(static_cast<int32_t>(ErrorEnum::eFailed));
    grpcError.set_exit_code(0);
    grpcError.set_message("test error message");

    auto result = ConvertFromProto(grpcError);

    EXPECT_EQ(result.Value(), ErrorEnum::eFailed);
    EXPECT_EQ(String(result.Message()), String("test error message"));
}

TEST_F(PBConvertSMTest, ConvertErrorInfoRoundTrip)
{
    struct TestParams {
        Error       mError;
        std::string mExpected;
    };

    const TestParams params[] = {
        {AOS_ERROR_WRAP(Error(ENOENT, "blob file not found")), "blob file not found [code: 2]"},
        {AOS_ERROR_WRAP(Error(ENOENT)), std::string(Error(ENOENT).StrValue()) + " [code: 2]"},
        {AOS_ERROR_WRAP(Error(ErrorEnum::eNotFound, "not found")), "not found"},
    };

    for (const auto& param : params) {
        auto result = ConvertFromProto(ConvertAosErrorToProto(param.mError));

        EXPECT_EQ(result.Value(), param.mError.Value());
        EXPECT_EQ(result.Code(), param.mError.Code());

        StaticString<cErrorMessageLen> message;

        ASSERT_TRUE(message.Convert(result).IsNone());

        // Only the message is sent: the code is formatted once and the sender location is not passed.
        EXPECT_EQ(std::string(message.CStr()), param.mExpected);
    }
}

TEST_F(PBConvertSMTest, ConvertErrorInfoFromProtoWithoutAosCode)
{
    ::common::v2::ErrorInfo grpcError;

    grpcError.set_aos_code(0);
    grpcError.set_exit_code(42);
    grpcError.set_message("exit code error");

    auto result = ConvertFromProto(grpcError);

    EXPECT_EQ(result.Value(), ErrorEnum::eNone);
    EXPECT_EQ(result.Code(), 42);
    EXPECT_EQ(String(result.Message()), String("exit code error"));
}

TEST_F(PBConvertSMTest, ConvertErrorInfoFromProtoWithAosCodeAndExitCode)
{
    ::common::v2::ErrorInfo grpcError;

    grpcError.set_aos_code(static_cast<int32_t>(ErrorEnum::eFailed));
    grpcError.set_exit_code(7);
    grpcError.set_message("container exited");

    auto result = ConvertFromProto(grpcError);

    EXPECT_EQ(result.Value(), ErrorEnum::eFailed);
    EXPECT_EQ(result.Code(), 7);
    EXPECT_EQ(String(result.Message()), String("container exited"));
}

TEST_F(PBConvertSMTest, ConvertNodeConfigStatusFromProto)
{
    servicemanager::v5::NodeConfigStatus grpcStatus;

    grpcStatus.set_version("1.0.0");
    grpcStatus.set_state("installed");

    NodeConfigStatus aosStatus;

    auto err = ConvertFromProto(grpcStatus, aosStatus);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(aosStatus.mVersion, String("1.0.0"));
    EXPECT_EQ(aosStatus.mState, UnitConfigStateEnum::eInstalled);
    EXPECT_TRUE(aosStatus.mError.IsNone());
}

TEST_F(PBConvertSMTest, ConvertNodeConfigStatusFromProtoWithError)
{
    servicemanager::v5::NodeConfigStatus grpcStatus;

    grpcStatus.set_version("2.0.0");
    grpcStatus.set_state("failed");

    auto* error = grpcStatus.mutable_error();
    error->set_aos_code(static_cast<int32_t>(ErrorEnum::eRuntime));
    error->set_message("config error");

    NodeConfigStatus aosStatus;

    auto err = ConvertFromProto(grpcStatus, aosStatus);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(aosStatus.mVersion, String("2.0.0"));
    EXPECT_EQ(aosStatus.mState, UnitConfigStateEnum::eFailed);
    EXPECT_FALSE(aosStatus.mError.IsNone());
    EXPECT_EQ(aosStatus.mError.Value(), ErrorEnum::eRuntime);
}

TEST_F(PBConvertSMTest, ConvertInstanceStatusFromProto)
{
    servicemanager::v5::InstanceStatus grpcStatus;

    grpcStatus.mutable_instance()->set_item_id("service1");
    grpcStatus.mutable_instance()->set_subject_id("user1");
    grpcStatus.mutable_instance()->set_instance(0);
    grpcStatus.mutable_instance()->set_version("2.0.0");
    grpcStatus.set_persistent(true);
    grpcStatus.set_runtime_id("runc");
    grpcStatus.set_state("active");
    grpcStatus.set_manifest_digest("sha256:deadbeef");

    auto* envVarStatus1 = grpcStatus.add_env_vars();
    envVarStatus1->set_name("VAR1");
    auto* error1 = envVarStatus1->mutable_error();
    error1->set_aos_code(0);

    auto* envVarStatus2 = grpcStatus.add_env_vars();
    envVarStatus2->set_name("VAR2");
    auto* error2 = envVarStatus2->mutable_error();
    error2->set_aos_code(static_cast<int32_t>(ErrorEnum::eFailed));
    error2->set_message("env var error");

    InstanceStatus aosStatus;

    auto err = ConvertFromProto(grpcStatus, String("node1"), aosStatus);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(aosStatus.mItemID, String("service1"));
    EXPECT_EQ(aosStatus.mSubjectID, String("user1"));
    EXPECT_EQ(aosStatus.mInstance, 0);
    EXPECT_EQ(aosStatus.mVersion, String("2.0.0"));
    EXPECT_EQ(aosStatus.mNodeID, String("node1"));
    EXPECT_EQ(aosStatus.mRuntimeID, String("runc"));
    EXPECT_EQ(aosStatus.mState, InstanceStateEnum::eActive);
    EXPECT_TRUE(aosStatus.mPersistent);
    EXPECT_STREQ(aosStatus.mManifestDigest.CStr(), "sha256:deadbeef");
    EXPECT_TRUE(aosStatus.mError.IsNone());

    ASSERT_EQ(aosStatus.mEnvVarsStatuses.Size(), 2);
    EXPECT_EQ(aosStatus.mEnvVarsStatuses[0].mName, String("VAR1"));
    EXPECT_TRUE(aosStatus.mEnvVarsStatuses[0].mError.IsNone());
    EXPECT_EQ(aosStatus.mEnvVarsStatuses[1].mName, String("VAR2"));
    EXPECT_FALSE(aosStatus.mEnvVarsStatuses[1].mError.IsNone());
    EXPECT_EQ(aosStatus.mEnvVarsStatuses[1].mError.Value(), ErrorEnum::eFailed);
}

TEST_F(PBConvertSMTest, ConvertAverageMonitoringFromProto)
{
    servicemanager::v5::AverageMonitoring grpcMonitoring;

    auto* nodeData = grpcMonitoring.mutable_node_monitoring();
    nodeData->set_ram(2048);
    nodeData->set_cpu(75);
    nodeData->set_download(300);
    nodeData->set_upload(400);

    auto* partition = nodeData->add_partitions();
    partition->set_name("part1");
    partition->set_used_size(1024);

    auto* inst = grpcMonitoring.add_instances_monitoring();
    inst->mutable_instance()->set_item_id("item1");
    inst->mutable_instance()->set_subject_id("subj1");
    inst->mutable_instance()->set_instance(5);
    inst->set_runtime_id("crun");
    inst->mutable_monitoring_data()->set_ram(512);
    inst->mutable_monitoring_data()->set_cpu(25.0);

    monitoring::NodeMonitoringData aosMonitoring;

    auto err = ConvertFromProto(grpcMonitoring, String("node1"), aosMonitoring);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(aosMonitoring.mNodeID, String("node1"));
    EXPECT_EQ(aosMonitoring.mMonitoringData.mRAM, 2048);
    EXPECT_EQ(aosMonitoring.mMonitoringData.mCPU, 75);
    ASSERT_EQ(aosMonitoring.mMonitoringData.mPartitions.Size(), 1);
    EXPECT_EQ(aosMonitoring.mMonitoringData.mPartitions[0].mName, String("part1"));

    ASSERT_EQ(aosMonitoring.mInstances.Size(), 1);
    EXPECT_EQ(aosMonitoring.mInstances[0].mInstanceIdent.mItemID, String("item1"));
    EXPECT_EQ(aosMonitoring.mInstances[0].mRuntimeID, String("crun"));
}

TEST_F(PBConvertSMTest, ConvertInstantMonitoringFromProto)
{
    servicemanager::v5::InstantMonitoring grpcMonitoring;

    auto* nodeData = grpcMonitoring.mutable_node_monitoring();
    nodeData->set_ram(4096);
    nodeData->set_cpu(80.0);

    monitoring::NodeMonitoringData aosMonitoring;

    auto err = ConvertFromProto(grpcMonitoring, String("node2"), aosMonitoring);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(aosMonitoring.mNodeID, String("node2"));
    EXPECT_EQ(aosMonitoring.mMonitoringData.mRAM, 4096);
    EXPECT_EQ(aosMonitoring.mMonitoringData.mCPU, 80.0);
}

TEST_F(PBConvertSMTest, ConvertLogDataFromProto)
{
    servicemanager::v5::LogData grpcLog;

    grpcLog.set_correlation_id("log-123");
    grpcLog.set_part_count(5);
    grpcLog.set_part(2);
    grpcLog.set_data("log content data");
    grpcLog.set_status("ok");

    PushLog aosPushLog;

    auto err = ConvertFromProto(grpcLog, String("node-1"), aosPushLog);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(aosPushLog.mCorrelationID, String("log-123"));
    EXPECT_EQ(aosPushLog.mNodeID, String("node-1"));
    EXPECT_EQ(aosPushLog.mPartsCount, 5);
    EXPECT_EQ(aosPushLog.mPart, 2);
    EXPECT_EQ(aosPushLog.mContent, String("log content data"));
    EXPECT_EQ(aosPushLog.mStatus, LogStatusType::Enum::eOK);
    EXPECT_TRUE(aosPushLog.mError.IsNone());
}

TEST_F(PBConvertSMTest, ConvertLogDataFromProtoWithError)
{
    servicemanager::v5::LogData grpcLog;

    grpcLog.set_correlation_id("log-456");
    grpcLog.set_part_count(1);
    grpcLog.set_part(1);
    grpcLog.set_data("");
    grpcLog.set_status("error");

    auto* error = grpcLog.mutable_error();

    error->set_aos_code(static_cast<int32_t>(ErrorEnum::eFailed));
    error->set_message("log retrieval failed");

    PushLog aosPushLog;

    auto err = ConvertFromProto(grpcLog, String("node-2"), aosPushLog);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(aosPushLog.mStatus, LogStatusEnum::eError);
    EXPECT_FALSE(aosPushLog.mError.IsNone());
    EXPECT_EQ(aosPushLog.mError.Value(), ErrorEnum::eFailed);
}

TEST_F(PBConvertSMTest, ConvertRequestLogToSystemLogRequest)
{
    RequestLog log;

    log.mCorrelationID = "log-id-1";
    log.mFilter.mFrom.SetValue(Time::Unix(1000, 0));
    log.mFilter.mTill.SetValue(Time::Unix(2000, 0));

    servicemanager::v5::SystemLogRequest result;

    auto err = ConvertToProto(log, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(result.correlation_id(), "log-id-1");
    EXPECT_TRUE(result.has_from());
    EXPECT_EQ(result.from().seconds(), 1000);
    EXPECT_TRUE(result.has_till());
    EXPECT_EQ(result.till().seconds(), 2000);
}

TEST_F(PBConvertSMTest, ConvertRequestLogToInstanceLogRequest)
{
    RequestLog log;

    log.mCorrelationID = "log-id-2";
    log.mFilter.mItemID.SetValue("item1");
    log.mFilter.mVersion.SetValue("1.0.0");
    log.mFilter.mSubjectID.SetValue("subject1");
    log.mFilter.mInstance.SetValue(3);

    servicemanager::v5::InstanceLogRequest result;

    auto err = ConvertToProto(log, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(result.correlation_id(), "log-id-2");
    EXPECT_TRUE(result.has_filter());
    EXPECT_EQ(result.filter().item_id(), "item1");
    EXPECT_EQ(result.filter().version(), "1.0.0");
    EXPECT_EQ(result.filter().subject_id(), "subject1");
    EXPECT_EQ(result.filter().instance(), 3);
}

TEST_F(PBConvertSMTest, ConvertRequestLogToInstanceCrashLogRequest)
{
    RequestLog log;

    log.mCorrelationID = "crash-log-1";
    log.mFilter.mItemID.SetValue("crashed-service");
    log.mFilter.mFrom.SetValue(Time::Unix(5000, 0));

    servicemanager::v5::InstanceCrashLogRequest result;

    auto err = ConvertToProto(log, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(result.correlation_id(), "crash-log-1");
    EXPECT_TRUE(result.has_filter());
    EXPECT_EQ(result.filter().item_id(), "crashed-service");
    EXPECT_TRUE(result.has_from());
    EXPECT_EQ(result.from().seconds(), 5000);
}

TEST_F(PBConvertSMTest, ConvertRequestLogWithFullFilterToInstanceLogRequest)
{
    RequestLog log;

    log.mCorrelationID = "log-id-3";
    log.mFilter.mItemID.SetValue("item1");
    log.mFilter.mVersion.SetValue("1.0.0");
    log.mFilter.mSubjectID.SetValue("subject1");
    log.mFilter.mInstance.SetValue(3);
    log.mFilter.mFrom.SetValue(Time::Unix(1000, 0));
    log.mFilter.mTill.SetValue(Time::Unix(2000, 0));

    servicemanager::v5::InstanceLogRequest result;

    auto err = ConvertToProto(log, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(result.filter().item_id(), "item1");
    EXPECT_TRUE(result.has_from());
    EXPECT_EQ(result.from().seconds(), 1000);
    EXPECT_TRUE(result.has_till());
    EXPECT_EQ(result.till().seconds(), 2000);
}

TEST_F(PBConvertSMTest, ConvertRequestLogWithFullFilterToInstanceCrashLogRequest)
{
    RequestLog log;

    log.mCorrelationID = "crash-log-2";
    log.mFilter.mItemID.SetValue("item1");
    log.mFilter.mVersion.SetValue("2.0.0");
    log.mFilter.mSubjectID.SetValue("subject2");
    log.mFilter.mInstance.SetValue(4);
    log.mFilter.mFrom.SetValue(Time::Unix(3000, 0));
    log.mFilter.mTill.SetValue(Time::Unix(4000, 0));

    servicemanager::v5::InstanceCrashLogRequest result;

    auto err = ConvertToProto(log, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(result.filter().item_id(), "item1");
    EXPECT_EQ(result.filter().version(), "2.0.0");
    EXPECT_EQ(result.filter().subject_id(), "subject2");
    EXPECT_EQ(result.filter().instance(), 4);
    EXPECT_EQ(result.from().seconds(), 3000);
    EXPECT_EQ(result.till().seconds(), 4000);
}

TEST_F(PBConvertSMTest, ConvertSystemQuotaAlertFromProto)
{
    auto         grpcAlert = CreateSystemQuotaAlert();
    AlertVariant alertItem;

    auto err = ConvertFromProto(grpcAlert, String("test-node"), alertItem);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    const auto& alert = alertItem.GetValue<SystemQuotaAlert>();
    EXPECT_EQ(alert.mTimestamp.UnixTime().tv_sec, 1000);
    EXPECT_EQ(alert.mNodeID, String("test-node"));
    EXPECT_EQ(alert.mParameter, String("ram"));
    EXPECT_EQ(alert.mValue, 85);
    EXPECT_EQ(alert.mState, QuotaAlertStateEnum::eRaise);
}

TEST_F(PBConvertSMTest, ConvertInstanceQuotaAlertFromProto)
{
    auto         grpcAlert = CreateInstanceQuotaAlert();
    AlertVariant alertItem;

    auto err = ConvertFromProto(grpcAlert, String("test-node"), alertItem);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    const auto& alert = alertItem.GetValue<InstanceQuotaAlert>();
    EXPECT_EQ(alert.mTimestamp.UnixTime().tv_sec, 2000);
    EXPECT_EQ(alert.mItemID, String("service1"));
    EXPECT_EQ(alert.mSubjectID, String("user1"));
    EXPECT_EQ(alert.mInstance, 0);
    EXPECT_EQ(alert.mParameter, String("cpu"));
    EXPECT_EQ(alert.mValue, 95.0);
    EXPECT_EQ(alert.mState, QuotaAlertStateEnum::eContinue);
}

TEST_F(PBConvertSMTest, ConvertResourceAllocateAlertFromProto)
{
    auto         grpcAlert = CreateResourceAllocateAlert();
    AlertVariant alertItem;

    auto err = ConvertFromProto(grpcAlert, String("test-node"), alertItem);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    const auto& alert = alertItem.GetValue<ResourceAllocateAlert>();
    EXPECT_EQ(alert.mTimestamp.UnixTime().tv_sec, 3000);
    EXPECT_EQ(alert.mNodeID, String("test-node"));
    EXPECT_EQ(alert.mItemID, String("service2"));
    EXPECT_EQ(alert.mSubjectID, String("user2"));
    EXPECT_EQ(alert.mInstance, 1);
    EXPECT_EQ(alert.mResource, String("gpu"));
    EXPECT_EQ(alert.mMessage, String("resource allocation failed"));
}

TEST_F(PBConvertSMTest, ConvertSystemAlertFromProto)
{
    auto         grpcAlert = CreateSystemAlert();
    AlertVariant alertItem;

    auto err = ConvertFromProto(grpcAlert, String("test-node"), alertItem);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    const auto& alert = alertItem.GetValue<SystemAlert>();
    EXPECT_EQ(alert.mTimestamp.UnixTime().tv_sec, 4000);
    EXPECT_EQ(alert.mNodeID, String("test-node"));
    EXPECT_EQ(alert.mMessage, String("system error occurred"));
}

TEST_F(PBConvertSMTest, ConvertCoreAlertFromProto)
{
    auto         grpcAlert = CreateCoreAlert();
    AlertVariant alertItem;

    auto err = ConvertFromProto(grpcAlert, String("test-node"), alertItem);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    const auto& alert = alertItem.GetValue<CoreAlert>();
    EXPECT_EQ(alert.mTimestamp.UnixTime().tv_sec, 5000);
    EXPECT_EQ(alert.mNodeID, String("test-node"));
    EXPECT_EQ(alert.mCoreComponent, CoreComponentEnum::eCM);
    EXPECT_EQ(alert.mMessage, String("core component error"));
}

TEST_F(PBConvertSMTest, ConvertInstanceAlertFromProto)
{
    auto         grpcAlert = CreateInstanceAlert();
    AlertVariant alertItem;

    auto err = ConvertFromProto(grpcAlert, String("test-node"), alertItem);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    const auto& alert = alertItem.GetValue<InstanceAlert>();
    EXPECT_EQ(alert.mTimestamp.UnixTime().tv_sec, 6000);
    EXPECT_EQ(alert.mItemID, String("service3"));
    EXPECT_EQ(alert.mSubjectID, String("user3"));
    EXPECT_EQ(alert.mInstance, 2);
    EXPECT_EQ(alert.mVersion, String("3.0.0"));
    EXPECT_EQ(alert.mMessage, String("instance crashed"));
}

TEST_F(PBConvertSMTest, ConvertRunInstancesRequestToProto)
{
    InstanceInfo start1;

    start1.mItemID      = "new-service";
    start1.mVersion     = "2.0.0";
    start1.mSubjectID   = "user1";
    start1.mInstance    = 0;
    start1.mRuntimeID   = "runc";
    start1.mOwnerID     = "owner1";
    start1.mUID         = 1000;
    start1.mGID         = 1000;
    start1.mPriority    = 50;
    start1.mStoragePath = "/storage";
    start1.mStatePath   = "/state";

    EnvVar envVar1;
    envVar1.mName  = "ENV_VAR1";
    envVar1.mValue = "value1";
    start1.mEnvVars.PushBack(envVar1);

    EnvVar envVar2;
    envVar2.mName  = "ENV_VAR2";
    envVar2.mValue = "value2";
    start1.mEnvVars.PushBack(envVar2);

    InstanceMonitoringParams monitoringParams;

    monitoringParams.mAlertRules.EmplaceValue();
    monitoringParams.mAlertRules->mRAM.EmplaceValue(AlertRulePercents {120 * Time::cSeconds, 80.0, 95.0});
    monitoringParams.mAlertRules->mCPU.EmplaceValue(AlertRulePercents {20 * Time::cSeconds, 80.0, 95.0});
    monitoringParams.mAlertRules->mPartitions.EmplaceBack(
        PartitionAlertRule {300 * Time::cSeconds, 70.0, 90.0, "part1"});
    monitoringParams.mAlertRules->mPartitions.EmplaceBack(
        PartitionAlertRule {300 * Time::cSeconds, 70.0, 90.0, "part2"});
    monitoringParams.mAlertRules->mDownload.EmplaceValue(AlertRulePoints {180 * Time::cSeconds, 1000, 2000});
    monitoringParams.mAlertRules->mUpload.EmplaceValue(AlertRulePoints {10 * Time::cSeconds, 2000, 3000});
    start1.mMonitoringParams.SetValue(monitoringParams);

    StaticArray<InstanceInfo, 2> instances;

    instances.PushBack(start1);

    servicemanager::v5::RunInstancesRequest result;

    auto err = ConvertToProto(instances, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_EQ(result.instances_size(), 1);
    EXPECT_EQ(result.instances(0).instance().item_id(), "new-service");
    EXPECT_EQ(result.instances(0).instance().version(), "2.0.0");
    EXPECT_EQ(result.instances(0).instance().subject_id(), "user1");
    EXPECT_EQ(result.instances(0).instance().instance(), 0);
    EXPECT_EQ(result.instances(0).owner_id(), "owner1");
    EXPECT_EQ(result.instances(0).runtime_id(), "runc");
    EXPECT_EQ(result.instances(0).uid(), 1000);

    ASSERT_EQ(result.instances(0).env_vars_size(), 2);
    EXPECT_EQ(result.instances(0).env_vars(0).name(), "ENV_VAR1");
    EXPECT_EQ(result.instances(0).env_vars(0).value(), "value1");
    EXPECT_EQ(result.instances(0).env_vars(1).name(), "ENV_VAR2");
    EXPECT_EQ(result.instances(0).env_vars(1).value(), "value2");

    ASSERT_TRUE(result.instances(0).has_monitoring_parameters());
    ASSERT_TRUE(result.instances(0).monitoring_parameters().has_alert_rules());
    ASSERT_TRUE(result.instances(0).monitoring_parameters().alert_rules().has_ram());
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().ram().duration().seconds(), 120);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().ram().min_threshold(), 80.0);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().ram().max_threshold(), 95.0);
    ASSERT_TRUE(result.instances(0).monitoring_parameters().alert_rules().has_cpu());
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().cpu().duration().seconds(), 20);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().cpu().min_threshold(), 80.0);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().cpu().max_threshold(), 95.0);
    ASSERT_TRUE(result.instances(0).monitoring_parameters().alert_rules().has_download());
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().download().duration().seconds(), 180);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().download().min_threshold(), 1000);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().download().max_threshold(), 2000);
    ASSERT_TRUE(result.instances(0).monitoring_parameters().alert_rules().has_upload());
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().upload().duration().seconds(), 10);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().upload().min_threshold(), 2000);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().upload().max_threshold(), 3000);
    ASSERT_EQ(result.instances(0).monitoring_parameters().alert_rules().partitions_size(), 2);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().partitions(0).name(), "part1");
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().partitions(0).duration().seconds(), 300);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().partitions(0).min_threshold(), 70.0);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().partitions(0).max_threshold(), 90.0);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().partitions(1).name(), "part2");
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().partitions(1).duration().seconds(), 300);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().partitions(1).min_threshold(), 70.0);
    EXPECT_EQ(result.instances(0).monitoring_parameters().alert_rules().partitions(1).max_threshold(), 90.0);
}

TEST_F(PBConvertSMTest, ConvertRunInstancesRequestRoundTrip)
{
    StaticArray<InstanceInfo, 2> instances;

    for (const auto& itemID : {"service1", "service2"}) {
        InstanceInfo info;

        info.mItemID         = itemID;
        info.mVersion        = "1.0.0";
        info.mSubjectID      = "user1";
        info.mRuntimeID      = "runc";
        info.mManifestDigest = "sha256:manifest";
        info.mUID            = 1000;
        info.mPriority       = 50;

        instances.PushBack(info);
    }

    servicemanager::v5::RunInstancesRequest request;

    ASSERT_TRUE(ConvertToProto(instances, request).IsNone());
    ASSERT_EQ(request.instances_size(), 2);

    StaticArray<InstanceInfo, 2> result;

    ASSERT_TRUE(ConvertFromProto(request, result).IsNone());
    EXPECT_EQ(result, instances);

    StaticArray<InstanceInfo, 1> small;

    EXPECT_TRUE(ConvertFromProto(request, small).Is(ErrorEnum::eNoMemory));
}

TEST_F(PBConvertSMTest, ConvertRunInstancesResponseRoundTrip)
{
    StaticArray<InstanceStatus, 2> statuses;

    InstanceStatus status1;

    status1.mItemID         = "service1";
    status1.mVersion        = "1.0.0";
    status1.mSubjectID      = "user1";
    status1.mNodeID         = "node1";
    status1.mRuntimeID      = "runc";
    status1.mManifestDigest = "sha256:manifest";
    status1.mState          = InstanceStateEnum::eActive;
    statuses.PushBack(status1);

    InstanceStatus status2 = status1;

    status2.mItemID     = "component1";
    status2.mType       = UpdateItemTypeEnum::eComponent;
    status2.mPersistent = true;
    status2.mState      = InstanceStateEnum::eActivating;
    statuses.PushBack(status2);

    servicemanager::v5::RunInstancesResponse response;

    ConvertToProto(statuses, response);
    ASSERT_EQ(response.instances_size(), 2);

    StaticArray<InstanceStatus, 2> result;

    ASSERT_TRUE(ConvertFromProto(response, "node1", result).IsNone());
    EXPECT_EQ(result, statuses);
}

TEST_F(PBConvertSMTest, ConvertSMInfoFromProto)
{
    servicemanager::v5::SMInfo grpcInfo;

    grpcInfo.set_node_id("sm-node-1");

    auto* resource = grpcInfo.add_resources();
    resource->set_name("disk");
    resource->set_shared_count(2);

    auto* runtime = grpcInfo.add_runtimes();
    runtime->set_runtime_id("runc");
    runtime->set_type("container");
    runtime->set_max_dmips(1000);
    runtime->set_allowed_dmips(800);
    runtime->set_total_ram(4096);
    runtime->set_allowed_ram(2048);
    runtime->set_max_instances(10);
    auto* archInfo = runtime->mutable_arch_info();
    archInfo->set_architecture("arm64");
    archInfo->set_variant("v7");
    auto* osInfo = runtime->mutable_os_info();
    osInfo->set_os("linux");
    osInfo->set_version("5.10");

    cm::nodeinfoprovider::SMInfo aosInfo;

    auto err = ConvertFromProto(grpcInfo, aosInfo);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(aosInfo.mNodeID, String("sm-node-1"));
    ASSERT_EQ(aosInfo.mResources.Size(), 1);
    EXPECT_EQ(aosInfo.mResources[0].mName, String("disk"));
    EXPECT_EQ(aosInfo.mResources[0].mSharedCount, 2);
    ASSERT_EQ(aosInfo.mRuntimes.Size(), 1);
    EXPECT_EQ(aosInfo.mRuntimes[0].mRuntimeID, String("runc"));
    EXPECT_EQ(aosInfo.mRuntimes[0].mRuntimeType, String("container"));
    EXPECT_EQ(aosInfo.mRuntimes[0].mMaxDMIPS, 1000);
    EXPECT_EQ(aosInfo.mRuntimes[0].mMaxInstances, 10);
    EXPECT_EQ(aosInfo.mRuntimes[0].mArchInfo.mArchitecture, "arm64");
    EXPECT_EQ(*aosInfo.mRuntimes[0].mArchInfo.mVariant, "v7");
    EXPECT_EQ(aosInfo.mRuntimes[0].mOSInfo.mOS, "linux");
    EXPECT_EQ(*aosInfo.mRuntimes[0].mOSInfo.mVersion, "5.10");
}

TEST_F(PBConvertSMTest, ConvertNodeConfigToCheckNodeConfigProto)
{
    static constexpr auto cExpectedNodeConfigJSON = R"({"version":"2.5.0","node":{"codename":"config-node"},)"
                                                    R"("nodeGroupSubject":{"codename":"main"},"priority":0})";

    NodeConfig config;

    config.mNodeID   = "config-node";
    config.mNodeType = "main";
    config.mVersion  = "2.5.0";

    servicemanager::v5::CheckNodeConfig result;

    auto err = ConvertToProto(config, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(result.version(), "2.5.0");
    EXPECT_EQ(result.node_config(), cExpectedNodeConfigJSON);
}

TEST_F(PBConvertSMTest, ConvertNodeConfigToSetNodeConfigProto)
{
    static constexpr auto cExpectedNodeConfigJSON = R"({"version":"3.0.0","node":{"codename":"config-node"},)"
                                                    R"("nodeGroupSubject":{"codename":"main"},"priority":0})";

    NodeConfig config;

    config.mNodeID   = "config-node";
    config.mNodeType = "main";
    config.mVersion  = "3.0.0";

    servicemanager::v5::SetNodeConfig result;

    auto err = ConvertToProto(config, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(result.version(), "3.0.0");
    EXPECT_EQ(result.node_config(), cExpectedNodeConfigJSON);
}

TEST_F(PBConvertSMTest, ConvertUpdateItemNetworkParamsFromProto)
{
    servicemanager::v5::UpdateItemNetworkParams grpcData;

    grpcData.add_hosts("host1.local");
    grpcData.add_hosts("host2.local");
    grpcData.add_allowed_connections("service1:8080/tcp");
    grpcData.add_allowed_connections("service2:9090/tcp");
    grpcData.add_exposed_ports("80/tcp");
    grpcData.add_exposed_ports("443/tcp");

    UpdateItemNetworkParams aosData;

    auto err = ConvertFromProto(grpcData, aosData);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    ASSERT_EQ(aosData.mHosts.Size(), 2);
    EXPECT_EQ(aosData.mHosts[0], String("host1.local"));
    EXPECT_EQ(aosData.mHosts[1], String("host2.local"));

    ASSERT_EQ(aosData.mAllowedConnections.Size(), 2);
    EXPECT_EQ(aosData.mAllowedConnections[0], String("service1:8080/tcp"));
    EXPECT_EQ(aosData.mAllowedConnections[1], String("service2:9090/tcp"));

    ASSERT_EQ(aosData.mExposedPorts.Size(), 2);
    EXPECT_EQ(aosData.mExposedPorts[0], String("80/tcp"));
    EXPECT_EQ(aosData.mExposedPorts[1], String("443/tcp"));
}

TEST_F(PBConvertSMTest, ConvertUpdateItemNetworkParamsFromProtoEmpty)
{
    servicemanager::v5::UpdateItemNetworkParams grpcData;

    UpdateItemNetworkParams aosData;

    auto err = ConvertFromProto(grpcData, aosData);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(aosData.mHosts.Size(), 0);
    EXPECT_EQ(aosData.mAllowedConnections.Size(), 0);
    EXPECT_EQ(aosData.mExposedPorts.Size(), 0);
}

TEST_F(PBConvertSMTest, ConvertNetworkParamsToGetNodeNetworkParamsResponse)
{
    NetworkParams params;

    params.mSubnet = "10.0.1.0/24";
    params.mIP     = "10.0.1.5";
    params.mVlanID = 42;

    servicemanager::v5::GetNodeNetworkParamsResponse result;

    auto err = ConvertToProto(params, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(result.subnet(), "10.0.1.0/24");
    EXPECT_EQ(result.ip(), "10.0.1.5");
    EXPECT_EQ(result.vlan_id(), 42);
}

TEST_F(PBConvertSMTest, ConvertInstanceNetworkParamsToAllocateInstanceNetworkResponse)
{
    InstanceNetworkAllocation params;

    params.mSubnet = "10.0.2.0/24";
    params.mIP     = "10.0.2.10";
    params.mDNSServers.PushBack("8.8.8.8");
    params.mDNSServers.PushBack("8.8.4.4");

    servicemanager::v5::AllocateInstanceNetworkResponse result;

    auto err = ConvertToProto(params, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(result.subnet(), "10.0.2.0/24");
    EXPECT_EQ(result.ip(), "10.0.2.10");
    ASSERT_EQ(result.dns_servers_size(), 2);
    EXPECT_EQ(result.dns_servers(0), "8.8.8.8");
    EXPECT_EQ(result.dns_servers(1), "8.8.4.4");
}

TEST_F(PBConvertSMTest, ConvertInstanceNetworkParamsToAllocateInstanceNetworkResponseEmpty)
{
    InstanceNetworkAllocation params;

    params.mSubnet = "10.0.3.0/24";
    params.mIP     = "10.0.3.1";

    servicemanager::v5::AllocateInstanceNetworkResponse result;

    auto err = ConvertToProto(params, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(result.subnet(), "10.0.3.0/24");
    EXPECT_EQ(result.ip(), "10.0.3.1");
    EXPECT_EQ(result.dns_servers_size(), 0);
}

TEST_F(PBConvertSMTest, ConvertBlobInfoToProto)
{
    const uint8_t cSHA256[] = {0x01, 0x02, 0x03, 0x04};

    auto blobInfo = std::make_unique<BlobInfo>();

    blobInfo->mDigest = "sha256:blob";
    blobInfo->mSize   = 1024;

    ASSERT_TRUE(blobInfo->mURLs.PushBack("https://example.com/blob1").IsNone());
    ASSERT_TRUE(blobInfo->mURLs.PushBack("https://example.com/blob2").IsNone());
    ASSERT_TRUE(blobInfo->mSHA256.Assign(Array<uint8_t>(cSHA256, sizeof(cSHA256))).IsNone());

    servicemanager::v5::BlobInfo result;

    ConvertToProto(*blobInfo, result);

    ASSERT_EQ(result.urls_size(), 2);
    EXPECT_EQ(result.urls(0), "https://example.com/blob1");
    EXPECT_EQ(result.urls(1), "https://example.com/blob2");
    EXPECT_EQ(result.sha256(), std::string("\x01\x02\x03\x04"));
    EXPECT_EQ(result.size(), 1024);
    EXPECT_FALSE(result.has_error());
}

TEST_F(PBConvertSMTest, ConvertBlobInfoFromProto)
{
    const uint8_t cSHA256[] = {0x01, 0x02, 0x03, 0x04};

    servicemanager::v5::BlobInfo grpcData;

    grpcData.add_urls("https://example.com/blob1");
    grpcData.add_urls("https://example.com/blob2");
    grpcData.set_sha256(std::string("\x01\x02\x03\x04"));
    grpcData.set_size(1024);

    auto blobInfo = std::make_unique<BlobInfo>();

    ASSERT_TRUE(blobInfo->mURLs.PushBack("https://example.com/stale").IsNone());

    auto err = ConvertFromProto(grpcData, "sha256:blob", *blobInfo);
    ASSERT_TRUE(err.IsNone()) << err.Message();

    EXPECT_EQ(blobInfo->mDigest, "sha256:blob");
    ASSERT_EQ(blobInfo->mURLs.Size(), 2);
    EXPECT_EQ(blobInfo->mURLs[0], "https://example.com/blob1");
    EXPECT_EQ(blobInfo->mURLs[1], "https://example.com/blob2");
    EXPECT_EQ(blobInfo->mSHA256, Array<uint8_t>(cSHA256, sizeof(cSHA256)));
    EXPECT_EQ(blobInfo->mSize, 1024);
    EXPECT_FALSE(blobInfo->mDecryptInfo.HasValue());
    EXPECT_FALSE(blobInfo->mSignInfo.HasValue());
}

/***********************************************************************************************************************
 * Additional coverage tests
 **********************************************************************************************************************/

namespace {

const std::string cTooLong(100000, 'x');

servicemanager::v5::InstanceInfo CreateFullInstanceInfo()
{
    servicemanager::v5::InstanceInfo info;

    info.mutable_instance()->set_item_id("item");
    info.mutable_instance()->set_subject_id("subject");
    info.mutable_instance()->set_instance(1);
    info.set_manifest_digest("sha256:manifest");
    info.set_owner_id("owner");
    info.set_runtime_id("runc");
    info.set_uid(1000);
    info.set_gid(1001);
    info.set_priority(7);
    info.set_storage_path("/storage");
    info.set_state_path("/state");

    auto* env = info.add_env_vars();
    env->set_name("NAME");
    env->set_value("VALUE");

    auto* rules = info.mutable_monitoring_parameters()->mutable_alert_rules();

    rules->mutable_ram()->set_min_threshold(10.5);
    rules->mutable_ram()->set_max_threshold(20.5);
    rules->mutable_ram()->mutable_duration()->set_seconds(5);
    rules->mutable_ram()->mutable_duration()->set_nanos(100);
    rules->mutable_cpu()->set_min_threshold(30);
    rules->mutable_cpu()->set_max_threshold(40);
    rules->mutable_download()->set_min_threshold(1);
    rules->mutable_download()->set_max_threshold(2);
    rules->mutable_download()->mutable_duration()->set_seconds(1);
    rules->mutable_upload()->set_min_threshold(3);
    rules->mutable_upload()->set_max_threshold(4);

    auto* part = rules->add_partitions();
    part->set_name("part");
    part->set_min_threshold(50);
    part->set_max_threshold(60);
    part->mutable_duration()->set_seconds(10);

    return info;
}

} // namespace

TEST_F(PBConvertSMTest, ConvertRunInstancesRequestFromProtoFull)
{
    servicemanager::v5::RunInstancesRequest request;

    *request.add_instances() = CreateFullInstanceInfo();

    StaticArray<InstanceInfo, 2> result;

    auto err = ConvertFromProto(request, result);
    ASSERT_TRUE(err.IsNone()) << err.Message();
    ASSERT_EQ(result.Size(), 1);

    const auto& info = result[0];

    EXPECT_EQ(info.mItemID, "item");
    EXPECT_EQ(info.mSubjectID, "subject");
    EXPECT_EQ(info.mInstance, 1);
    EXPECT_EQ(info.mManifestDigest, "sha256:manifest");
    EXPECT_EQ(info.mOwnerID, "owner");
    EXPECT_EQ(info.mRuntimeID, "runc");
    EXPECT_EQ(info.mUID, 1000);
    EXPECT_EQ(info.mGID, 1001);
    EXPECT_EQ(info.mPriority, 7);
    EXPECT_EQ(info.mStoragePath, "/storage");
    EXPECT_EQ(info.mStatePath, "/state");

    ASSERT_EQ(info.mEnvVars.Size(), 1);
    EXPECT_EQ(info.mEnvVars[0].mName, "NAME");
    EXPECT_EQ(info.mEnvVars[0].mValue, "VALUE");

    ASSERT_TRUE(info.mMonitoringParams.HasValue());
    ASSERT_TRUE(info.mMonitoringParams->mAlertRules.HasValue());

    const auto& rules = *info.mMonitoringParams->mAlertRules;

    ASSERT_TRUE(rules.mRAM.HasValue());
    EXPECT_EQ(rules.mRAM->mMinThreshold, 10.5);
    EXPECT_EQ(rules.mRAM->mMaxThreshold, 20.5);
    EXPECT_EQ(rules.mRAM->mMinTimeout, 5 * Time::cSeconds + Duration(100));

    ASSERT_TRUE(rules.mCPU.HasValue());
    EXPECT_EQ(rules.mCPU->mMinThreshold, 30);
    EXPECT_EQ(rules.mCPU->mMaxThreshold, 40);
    EXPECT_EQ(rules.mCPU->mMinTimeout, Duration());

    ASSERT_TRUE(rules.mDownload.HasValue());
    EXPECT_EQ(rules.mDownload->mMinThreshold, 1);
    EXPECT_EQ(rules.mDownload->mMaxThreshold, 2);
    EXPECT_EQ(rules.mDownload->mMinTimeout, 1 * Time::cSeconds);

    ASSERT_TRUE(rules.mUpload.HasValue());
    EXPECT_EQ(rules.mUpload->mMinThreshold, 3);
    EXPECT_EQ(rules.mUpload->mMaxThreshold, 4);

    ASSERT_EQ(rules.mPartitions.Size(), 1);
    EXPECT_EQ(rules.mPartitions[0].mName, "part");
    EXPECT_EQ(rules.mPartitions[0].mMinThreshold, 50);
    EXPECT_EQ(rules.mPartitions[0].mMaxThreshold, 60);
    EXPECT_EQ(rules.mPartitions[0].mMinTimeout, 10 * Time::cSeconds);

    // Round trip back to proto.

    servicemanager::v5::RunInstancesRequest roundTrip;

    ASSERT_TRUE(ConvertToProto(result, roundTrip).IsNone());
    ASSERT_EQ(roundTrip.instances_size(), 1);

    const auto& rtRules = roundTrip.instances(0).monitoring_parameters().alert_rules();

    EXPECT_EQ(rtRules.ram().duration().seconds(), 5);
    EXPECT_EQ(rtRules.ram().duration().nanos(), 100);
    EXPECT_FALSE(rtRules.cpu().has_duration());
    EXPECT_EQ(rtRules.partitions(0).duration().seconds(), 10);
}

TEST_F(PBConvertSMTest, ConvertRunInstancesRequestFromProtoWithoutAlertRules)
{
    servicemanager::v5::RunInstancesRequest request;

    auto* info = request.add_instances();
    info->mutable_instance()->set_item_id("item");
    info->mutable_monitoring_parameters();

    StaticArray<InstanceInfo, 2> result;

    ASSERT_TRUE(ConvertFromProto(request, result).IsNone());
    ASSERT_EQ(result.Size(), 1);
    ASSERT_TRUE(result[0].mMonitoringParams.HasValue());
    EXPECT_FALSE(result[0].mMonitoringParams->mAlertRules.HasValue());
}

TEST_F(PBConvertSMTest, ConvertRunInstancesRequestFromProtoErrors)
{
    using Mutator = std::function<void(servicemanager::v5::InstanceInfo&)>;

    const std::vector<Mutator> mutators = {
        [](auto& i) { i.set_manifest_digest(cTooLong); },
        [](auto& i) { i.set_owner_id(cTooLong); },
        [](auto& i) { i.set_runtime_id(cTooLong); },
        [](auto& i) { i.set_storage_path(cTooLong); },
        [](auto& i) { i.set_state_path(cTooLong); },
        [](auto& i) { i.mutable_env_vars(0)->set_name(cTooLong); },
        [](auto& i) { i.mutable_env_vars(0)->set_value(cTooLong); },
        [](auto& i) {
            for (int n = 0; n < 1000; ++n) {
                i.add_env_vars()->set_name("N");
            }
        },
        [](auto& i) { i.mutable_monitoring_parameters()->mutable_alert_rules()->add_partitions()->set_name(cTooLong); },
        [](auto& i) {
            for (int n = 0; n < 1000; ++n) {
                i.mutable_monitoring_parameters()->mutable_alert_rules()->add_partitions()->set_name("p");
            }
        },
    };

    for (size_t idx = 0; idx < mutators.size(); ++idx) {
        servicemanager::v5::RunInstancesRequest request;

        *request.add_instances() = CreateFullInstanceInfo();
        mutators[idx](*request.mutable_instances(0));

        StaticArray<InstanceInfo, 2> result;

        EXPECT_FALSE(ConvertFromProto(request, result).IsNone()) << "mutator " << idx;
    }
}

TEST_F(PBConvertSMTest, ConvertRequestLogFromProto)
{
    servicemanager::v5::SystemLogRequest system;

    system.set_correlation_id("sys");
    system.mutable_from()->set_seconds(10);
    system.mutable_till()->set_seconds(20);

    RequestLog log;

    ASSERT_TRUE(ConvertFromProto(system, log).IsNone());
    EXPECT_EQ(log.mLogType, LogTypeEnum::eSystemLog);
    EXPECT_EQ(log.mCorrelationID, "sys");
    ASSERT_TRUE(log.mFilter.mFrom.HasValue());
    EXPECT_EQ(log.mFilter.mFrom->UnixTime().tv_sec, 10);
    ASSERT_TRUE(log.mFilter.mTill.HasValue());
    EXPECT_EQ(log.mFilter.mTill->UnixTime().tv_sec, 20);

    servicemanager::v5::InstanceLogRequest instance;

    instance.set_correlation_id("inst");
    instance.mutable_filter()->set_item_id("item");
    instance.mutable_filter()->set_subject_id("subject");
    instance.mutable_filter()->set_instance(3);
    instance.mutable_from()->set_seconds(30);
    instance.mutable_till()->set_seconds(40);

    RequestLog instanceLog;

    ASSERT_TRUE(ConvertFromProto(instance, instanceLog).IsNone());
    EXPECT_EQ(instanceLog.mLogType, LogTypeEnum::eInstanceLog);
    EXPECT_EQ(instanceLog.mCorrelationID, "inst");
    ASSERT_TRUE(instanceLog.mFilter.mItemID.HasValue());
    EXPECT_EQ(*instanceLog.mFilter.mItemID, "item");
    ASSERT_TRUE(instanceLog.mFilter.mSubjectID.HasValue());
    EXPECT_EQ(*instanceLog.mFilter.mSubjectID, "subject");
    ASSERT_TRUE(instanceLog.mFilter.mInstance.HasValue());
    EXPECT_EQ(*instanceLog.mFilter.mInstance, 3);
    EXPECT_EQ(instanceLog.mFilter.mFrom->UnixTime().tv_sec, 30);
    EXPECT_EQ(instanceLog.mFilter.mTill->UnixTime().tv_sec, 40);

    servicemanager::v5::InstanceCrashLogRequest crash;

    crash.set_correlation_id("crash");
    crash.mutable_filter()->set_item_id("item2");
    crash.mutable_from()->set_seconds(50);
    crash.mutable_till()->set_seconds(60);

    RequestLog crashLog;

    ASSERT_TRUE(ConvertFromProto(crash, crashLog).IsNone());
    EXPECT_EQ(crashLog.mLogType, LogTypeEnum::eCrashLog);
    EXPECT_EQ(crashLog.mCorrelationID, "crash");
    EXPECT_EQ(*crashLog.mFilter.mItemID, "item2");
    EXPECT_EQ(crashLog.mFilter.mFrom->UnixTime().tv_sec, 50);
    EXPECT_EQ(crashLog.mFilter.mTill->UnixTime().tv_sec, 60);

    // Without optional parts.

    RequestLog empty;

    ASSERT_TRUE(ConvertFromProto(servicemanager::v5::InstanceLogRequest(), empty).IsNone());
    EXPECT_FALSE(empty.mFilter.mFrom.HasValue());
    EXPECT_FALSE(empty.mFilter.mTill.HasValue());
    EXPECT_FALSE(empty.mFilter.mItemID.HasValue());

    ASSERT_TRUE(ConvertFromProto(servicemanager::v5::InstanceCrashLogRequest(), empty).IsNone());
    ASSERT_TRUE(ConvertFromProto(servicemanager::v5::SystemLogRequest(), empty).IsNone());
}

TEST_F(PBConvertSMTest, ConvertRequestLogFromProtoCorrelationIDTooLong)
{
    RequestLog log;

    servicemanager::v5::SystemLogRequest system;
    system.set_correlation_id(cTooLong);
    EXPECT_FALSE(ConvertFromProto(system, log).IsNone());

    servicemanager::v5::InstanceLogRequest instance;
    instance.set_correlation_id(cTooLong);
    EXPECT_FALSE(ConvertFromProto(instance, log).IsNone());

    servicemanager::v5::InstanceCrashLogRequest crash;
    crash.set_correlation_id(cTooLong);
    EXPECT_FALSE(ConvertFromProto(crash, log).IsNone());
}

TEST_F(PBConvertSMTest, ConvertFirewallRulesRoundTrip)
{
    FirewallRule rule;

    rule.mDstIP   = "10.0.0.1";
    rule.mDstPort = "80";
    rule.mProto   = "tcp";
    rule.mSrcIP   = "10.0.0.2";

    // AllocateInstanceNetworkResponse

    InstanceNetworkAllocation allocation;

    allocation.mSubnet = "10.0.0.0/24";
    allocation.mIP     = "10.0.0.5";
    allocation.mDNSServers.PushBack("1.1.1.1");
    allocation.mFirewallRules.PushBack(rule);

    servicemanager::v5::AllocateInstanceNetworkResponse allocResponse;

    ASSERT_TRUE(ConvertToProto(allocation, allocResponse).IsNone());
    ASSERT_EQ(allocResponse.firewall_rules_size(), 1);
    EXPECT_EQ(allocResponse.firewall_rules(0).dst_ip(), "10.0.0.1");
    EXPECT_EQ(allocResponse.firewall_rules(0).dst_port(), "80");
    EXPECT_EQ(allocResponse.firewall_rules(0).proto(), "tcp");
    EXPECT_EQ(allocResponse.firewall_rules(0).src_ip(), "10.0.0.2");

    InstanceNetworkAllocation allocResult;

    ASSERT_TRUE(ConvertFromProto(allocResponse, allocResult).IsNone());
    EXPECT_EQ(allocResult.mSubnet, "10.0.0.0/24");
    EXPECT_EQ(allocResult.mIP, "10.0.0.5");
    ASSERT_EQ(allocResult.mDNSServers.Size(), 1);
    EXPECT_EQ(allocResult.mDNSServers[0], "1.1.1.1");
    ASSERT_EQ(allocResult.mFirewallRules.Size(), 1);
    EXPECT_EQ(allocResult.mFirewallRules[0].mDstIP, "10.0.0.1");
    EXPECT_EQ(allocResult.mFirewallRules[0].mDstPort, "80");
    EXPECT_EQ(allocResult.mFirewallRules[0].mProto, "tcp");
    EXPECT_EQ(allocResult.mFirewallRules[0].mSrcIP, "10.0.0.2");

    // PendingFirewallUpdate

    aos::networkmanager::PendingFirewallUpdate pending;

    pending.mInstanceIdent.mItemID    = "item";
    pending.mInstanceIdent.mSubjectID = "subject";
    pending.mInstanceIdent.mInstance  = 2;
    pending.mFirewallRules.PushBack(rule);

    servicemanager::v5::PendingFirewallUpdate pendingProto;

    ASSERT_TRUE(ConvertToProto(pending, pendingProto).IsNone());
    EXPECT_EQ(pendingProto.instance().item_id(), "item");
    ASSERT_EQ(pendingProto.firewall_rules_size(), 1);

    aos::networkmanager::PendingFirewallUpdate pendingResult;

    ASSERT_TRUE(ConvertFromProto(pendingProto, pendingResult).IsNone());
    EXPECT_EQ(pendingResult.mInstanceIdent, pending.mInstanceIdent);
    ASSERT_EQ(pendingResult.mFirewallRules.Size(), 1);
    EXPECT_EQ(pendingResult.mFirewallRules[0].mSrcIP, "10.0.0.2");

    // InstanceNetworkStateInfo

    InstanceNetworkStateInfo state;

    state.mInstanceIdent = pending.mInstanceIdent;
    state.mNetworkID     = "net";
    state.mIP            = "10.0.0.9";
    state.mFirewallRules.PushBack(rule);

    servicemanager::v5::InstanceNetworkStateInfo stateProto;

    ASSERT_TRUE(ConvertToProto(state, stateProto).IsNone());
    EXPECT_EQ(stateProto.network_id(), "net");
    EXPECT_EQ(stateProto.ip(), "10.0.0.9");
    ASSERT_EQ(stateProto.firewall_rules_size(), 1);

    InstanceNetworkStateInfo stateResult;

    ASSERT_TRUE(ConvertFromProto(stateProto, stateResult).IsNone());
    EXPECT_EQ(stateResult.mInstanceIdent, state.mInstanceIdent);
    EXPECT_EQ(stateResult.mNetworkID, "net");
    EXPECT_EQ(stateResult.mIP, "10.0.0.9");
    ASSERT_EQ(stateResult.mFirewallRules.Size(), 1);
    EXPECT_EQ(stateResult.mFirewallRules[0].mDstPort, "80");
}

TEST_F(PBConvertSMTest, ConvertFirewallRulesOverflow)
{
    const auto cRules = 1000;

    servicemanager::v5::AllocateInstanceNetworkResponse allocResponse;
    servicemanager::v5::PendingFirewallUpdate           pendingProto;
    servicemanager::v5::InstanceNetworkStateInfo        stateProto;

    for (int i = 0; i < cRules; ++i) {
        allocResponse.add_firewall_rules();
        pendingProto.add_firewall_rules();
        stateProto.add_firewall_rules();
    }

    auto allocResult   = std::make_unique<InstanceNetworkAllocation>();
    auto pendingResult = std::make_unique<aos::networkmanager::PendingFirewallUpdate>();
    auto stateResult   = std::make_unique<InstanceNetworkStateInfo>();

    EXPECT_FALSE(ConvertFromProto(allocResponse, *allocResult).IsNone());
    EXPECT_FALSE(ConvertFromProto(pendingProto, *pendingResult).IsNone());
    EXPECT_FALSE(ConvertFromProto(stateProto, *stateResult).IsNone());

    servicemanager::v5::AllocateInstanceNetworkResponse dnsResponse;

    for (int i = 0; i < cRules; ++i) {
        dnsResponse.add_dns_servers("8.8.8.8");
    }

    EXPECT_FALSE(ConvertFromProto(dnsResponse, *allocResult).IsNone());
}

TEST_F(PBConvertSMTest, ConvertUpdateItemNetworkParamsFromProtoErrors)
{
    UpdateItemNetworkParams result;

    servicemanager::v5::UpdateItemNetworkParams longHost;
    longHost.add_hosts(cTooLong);
    EXPECT_FALSE(ConvertFromProto(longHost, result).IsNone());

    servicemanager::v5::UpdateItemNetworkParams longConnection;
    longConnection.add_allowed_connections(cTooLong);
    EXPECT_FALSE(ConvertFromProto(longConnection, result).IsNone());

    servicemanager::v5::UpdateItemNetworkParams longPort;
    longPort.add_exposed_ports(cTooLong);
    EXPECT_FALSE(ConvertFromProto(longPort, result).IsNone());

    servicemanager::v5::UpdateItemNetworkParams manyHosts;
    servicemanager::v5::UpdateItemNetworkParams manyConnections;
    servicemanager::v5::UpdateItemNetworkParams manyPorts;

    for (int i = 0; i < 1000; ++i) {
        manyHosts.add_hosts("h");
        manyConnections.add_allowed_connections("c");
        manyPorts.add_exposed_ports("p");
    }

    UpdateItemNetworkParams overflow;

    EXPECT_FALSE(ConvertFromProto(manyHosts, overflow).IsNone());
    EXPECT_FALSE(ConvertFromProto(manyConnections, overflow).IsNone());
    EXPECT_FALSE(ConvertFromProto(manyPorts, overflow).IsNone());
}

TEST_F(PBConvertSMTest, ConvertMonitoringFromProtoWithPartitionsAndInstances)
{
    servicemanager::v5::InstantMonitoring instant;

    auto* node = instant.mutable_node_monitoring();

    node->mutable_timestamp()->set_seconds(100);
    node->set_ram(1);
    node->set_cpu(2);
    node->set_download(3);
    node->set_upload(4);

    auto* part = node->add_partitions();
    part->set_name("root");
    part->set_used_size(55);

    auto* inst = instant.add_instances_monitoring();
    inst->mutable_instance()->set_item_id("item");
    inst->set_runtime_id("runc");
    inst->mutable_monitoring_data()->set_ram(9);

    aos::monitoring::NodeMonitoringData result;

    ASSERT_TRUE(ConvertFromProto(instant, "node", result).IsNone());
    EXPECT_EQ(result.mNodeID, "node");
    EXPECT_EQ(result.mMonitoringData.mRAM, 1);
    EXPECT_EQ(result.mMonitoringData.mDownload, 3);
    ASSERT_EQ(result.mMonitoringData.mPartitions.Size(), 1);
    EXPECT_EQ(result.mMonitoringData.mPartitions[0].mName, "root");
    EXPECT_EQ(result.mMonitoringData.mPartitions[0].mUsedSize, 55);
    ASSERT_EQ(result.mInstances.Size(), 1);
    EXPECT_EQ(result.mInstances[0].mRuntimeID, "runc");
    EXPECT_EQ(result.mInstances[0].mMonitoringData.mRAM, 9);

    // Round trip

    servicemanager::v5::AverageMonitoring average;

    ConvertToProto(result, average);
    EXPECT_EQ(average.node_monitoring().partitions(0).name(), "root");
    EXPECT_EQ(average.instances_monitoring(0).runtime_id(), "runc");

    aos::monitoring::NodeMonitoringData avgResult;

    ASSERT_TRUE(ConvertFromProto(average, "node", avgResult).IsNone());
    EXPECT_EQ(avgResult.mMonitoringData.mPartitions.Size(), 1);
    EXPECT_EQ(avgResult.mInstances.Size(), 1);
}

TEST_F(PBConvertSMTest, ConvertMonitoringFromProtoErrors)
{
    auto result = std::make_unique<aos::monitoring::NodeMonitoringData>();

    servicemanager::v5::InstantMonitoring instant;
    servicemanager::v5::AverageMonitoring average;

    EXPECT_FALSE(ConvertFromProto(instant, cTooLong.c_str(), *result).IsNone());
    EXPECT_FALSE(ConvertFromProto(average, cTooLong.c_str(), *result).IsNone());

    // Partition name too long.
    instant.mutable_node_monitoring()->add_partitions()->set_name(cTooLong);
    average.mutable_node_monitoring()->add_partitions()->set_name(cTooLong);

    EXPECT_FALSE(ConvertFromProto(instant, "node", *result).IsNone());
    EXPECT_FALSE(ConvertFromProto(average, "node", *result).IsNone());

    // Too many partitions.
    instant.mutable_node_monitoring()->clear_partitions();
    average.mutable_node_monitoring()->clear_partitions();

    for (int i = 0; i < 1000; ++i) {
        instant.mutable_node_monitoring()->add_partitions()->set_name("p");
        average.mutable_node_monitoring()->add_partitions()->set_name("p");
    }

    EXPECT_FALSE(ConvertFromProto(instant, "node", *result).IsNone());
    EXPECT_FALSE(ConvertFromProto(average, "node", *result).IsNone());

    // Instance runtime ID too long and too many instances.
    instant.clear_node_monitoring();
    average.clear_node_monitoring();

    instant.add_instances_monitoring()->set_runtime_id(cTooLong);
    average.add_instances_monitoring()->set_runtime_id(cTooLong);

    EXPECT_FALSE(ConvertFromProto(instant, "node", *result).IsNone());
    EXPECT_FALSE(ConvertFromProto(average, "node", *result).IsNone());

    instant.clear_instances_monitoring();
    average.clear_instances_monitoring();

    for (int i = 0; i < 1000; ++i) {
        instant.add_instances_monitoring();
        average.add_instances_monitoring();
    }

    EXPECT_FALSE(ConvertFromProto(instant, "node", *result).IsNone());
    EXPECT_FALSE(ConvertFromProto(average, "node", *result).IsNone());
}

TEST_F(PBConvertSMTest, ConvertInstanceStatusFromProtoErrors)
{
    aos::InstanceStatus result;

    servicemanager::v5::InstanceStatus valid;

    valid.set_state("active");

    EXPECT_FALSE(ConvertFromProto(valid, cTooLong.c_str(), result).IsNone());

    auto status = valid;
    status.set_runtime_id(cTooLong);
    EXPECT_FALSE(ConvertFromProto(status, "node", result).IsNone());

    status = valid;
    status.set_manifest_digest(cTooLong);
    EXPECT_FALSE(ConvertFromProto(status, "node", result).IsNone());

    status = valid;
    status.add_env_vars()->set_name(cTooLong);
    EXPECT_FALSE(ConvertFromProto(status, "node", result).IsNone());

    status = valid;
    for (int i = 0; i < 1000; ++i) {
        status.add_env_vars()->set_name("n");
    }
    EXPECT_FALSE(ConvertFromProto(status, "node", result).IsNone());

    status = valid;
    status.set_state("unknown-state");
    EXPECT_FALSE(ConvertFromProto(status, "node", result).IsNone());

    // Response level overflow.
    servicemanager::v5::RunInstancesResponse response;

    for (int i = 0; i < 1000; ++i) {
        *response.add_instances() = valid;
    }

    StaticArray<aos::InstanceStatus, 2> statuses;

    EXPECT_FALSE(ConvertFromProto(response, "node", statuses).IsNone());

    response.clear_instances();
    *response.add_instances() = valid;
    response.mutable_instances(0)->set_runtime_id(cTooLong);

    EXPECT_FALSE(ConvertFromProto(response, "node", statuses).IsNone());
}

TEST_F(PBConvertSMTest, ConvertSMInfoFromProtoErrors)
{
    auto result = std::make_unique<aos::cm::nodeinfoprovider::SMInfo>();

    servicemanager::v5::SMInfo info;

    info.set_node_id(cTooLong);
    EXPECT_FALSE(ConvertFromProto(info, *result).IsNone());

    info.set_node_id("node");
    info.add_resources()->set_name(cTooLong);
    EXPECT_FALSE(ConvertFromProto(info, *result).IsNone());

    info.clear_resources();
    for (int i = 0; i < 1000; ++i) {
        info.add_resources()->set_name("r");
    }
    EXPECT_FALSE(ConvertFromProto(info, *result).IsNone());

    info.clear_resources();
    info.add_runtimes()->set_runtime_id(cTooLong);
    EXPECT_FALSE(ConvertFromProto(info, *result).IsNone());

    info.clear_runtimes();
    info.add_runtimes()->set_type(cTooLong);
    EXPECT_FALSE(ConvertFromProto(info, *result).IsNone());

    info.clear_runtimes();
    for (int i = 0; i < 1000; ++i) {
        info.add_runtimes()->set_runtime_id("r");
    }
    EXPECT_FALSE(ConvertFromProto(info, *result).IsNone());
}

TEST_F(PBConvertSMTest, ConvertRuntimeInfoFromProtoValues)
{
    servicemanager::v5::SMInfo info;

    info.set_node_id("node");

    auto* runtime = info.add_runtimes();

    runtime->set_runtime_id("runc");
    runtime->set_type("container");
    runtime->set_max_dmips(10);
    runtime->set_allowed_dmips(20);
    runtime->set_total_ram(30);
    runtime->set_allowed_ram(40);
    runtime->set_max_instances(5);

    auto result = std::make_unique<aos::cm::nodeinfoprovider::SMInfo>();

    ASSERT_TRUE(ConvertFromProto(info, *result).IsNone());
    ASSERT_EQ(result->mRuntimes.Size(), 1);

    const auto& rt = result->mRuntimes[0];

    EXPECT_EQ(*rt.mMaxDMIPS, 10);
    EXPECT_EQ(*rt.mAllowedDMIPS, 20);
    EXPECT_EQ(*rt.mTotalRAM, 30);
    EXPECT_EQ(*rt.mAllowedRAM, 40);
    EXPECT_EQ(rt.mMaxInstances, 5);

    servicemanager::v5::RuntimeInfo protoRuntime;

    ConvertToProto(rt, protoRuntime);
    EXPECT_EQ(protoRuntime.max_dmips(), 10);
    EXPECT_EQ(protoRuntime.allowed_ram(), 40);
}

TEST_F(PBConvertSMTest, ConvertAlertsFromProtoErrors)
{
    AlertVariant alert;

    {
        auto grpc = CreateSystemQuotaAlert();
        EXPECT_FALSE(ConvertFromProto(grpc, cTooLong.c_str(), alert).IsNone());

        grpc.mutable_system_quota_alert()->set_parameter(cTooLong);
        EXPECT_FALSE(ConvertFromProto(grpc, "node", alert).IsNone());

        grpc = CreateSystemQuotaAlert();
        grpc.mutable_system_quota_alert()->set_status("bad-status");
        EXPECT_FALSE(ConvertFromProto(grpc, "node", alert).IsNone());
    }

    {
        auto grpc = CreateInstanceQuotaAlert();
        grpc.mutable_instance_quota_alert()->set_parameter(cTooLong);
        EXPECT_FALSE(ConvertFromProto(grpc, "node", alert).IsNone());

        grpc = CreateInstanceQuotaAlert();
        grpc.mutable_instance_quota_alert()->set_status("bad-status");
        EXPECT_FALSE(ConvertFromProto(grpc, "node", alert).IsNone());
    }

    {
        auto grpc = CreateResourceAllocateAlert();
        EXPECT_FALSE(ConvertFromProto(grpc, cTooLong.c_str(), alert).IsNone());

        grpc.mutable_resource_allocate_alert()->set_resource(cTooLong);
        EXPECT_FALSE(ConvertFromProto(grpc, "node", alert).IsNone());

        grpc = CreateResourceAllocateAlert();
        grpc.mutable_resource_allocate_alert()->set_message(cTooLong);
        EXPECT_FALSE(ConvertFromProto(grpc, "node", alert).IsNone());
    }

    {
        auto grpc = CreateSystemAlert();
        EXPECT_FALSE(ConvertFromProto(grpc, cTooLong.c_str(), alert).IsNone());

        grpc.mutable_system_alert()->set_message(cTooLong);
        EXPECT_FALSE(ConvertFromProto(grpc, "node", alert).IsNone());
    }

    {
        auto grpc = CreateCoreAlert();
        EXPECT_FALSE(ConvertFromProto(grpc, cTooLong.c_str(), alert).IsNone());

        grpc.mutable_core_alert()->set_core_component("bad-component");
        EXPECT_FALSE(ConvertFromProto(grpc, "node", alert).IsNone());

        grpc = CreateCoreAlert();
        grpc.mutable_core_alert()->set_message(cTooLong);
        EXPECT_FALSE(ConvertFromProto(grpc, "node", alert).IsNone());
    }

    {
        auto grpc = CreateInstanceAlert();
        grpc.mutable_instance_alert()->set_message(cTooLong);
        EXPECT_FALSE(ConvertFromProto(grpc, "node", alert).IsNone());
    }

    EXPECT_TRUE(ConvertFromProto(servicemanager::v5::Alert(), "node", alert).Is(ErrorEnum::eNotSupported));
}

TEST_F(PBConvertSMTest, ConvertToProtoAlertVariantRoundTrip)
{
    for (const auto& grpc : {CreateSystemQuotaAlert(), CreateInstanceQuotaAlert(), CreateResourceAllocateAlert(),
             CreateSystemAlert(), CreateCoreAlert(), CreateInstanceAlert()}) {
        AlertVariant alert;

        ASSERT_TRUE(ConvertFromProto(grpc, "node", alert).IsNone());

        servicemanager::v5::Alert converted;

        ConvertToProto(alert, converted);

        EXPECT_EQ(converted.SerializeAsString(), grpc.SerializeAsString());
    }

    AlertVariant  download;
    DownloadAlert downloadAlert;

    download.SetValue(downloadAlert);

    servicemanager::v5::Alert converted;

    ConvertToProto(download, converted);
    EXPECT_EQ(converted.AlertItem_case(), 0);
}

TEST_F(PBConvertSMTest, ConvertLogDataFromProtoErrors)
{
    PushLog log;

    servicemanager::v5::LogData data;

    data.set_correlation_id(cTooLong);
    EXPECT_FALSE(ConvertFromProto(data, "node", log).IsNone());

    data.set_correlation_id("id");
    EXPECT_FALSE(ConvertFromProto(data, cTooLong.c_str(), log).IsNone());

    data.set_data(std::string(8 * 1024 * 1024, 'x'));
    data.set_status("ok");
    EXPECT_FALSE(ConvertFromProto(data, "node", log).IsNone());

    data.set_data("data");
    data.set_status("bad-status");
    EXPECT_FALSE(ConvertFromProto(data, "node", log).IsNone());
}

TEST_F(PBConvertSMTest, ConvertNodeConfigStatusFromProtoErrors)
{
    NodeConfigStatus status;

    servicemanager::v5::NodeConfigStatus grpc;

    grpc.set_version(cTooLong);
    EXPECT_FALSE(ConvertFromProto(grpc, status).IsNone());

    grpc.set_version("1.0.0");
    grpc.set_state("bad-state");
    EXPECT_FALSE(ConvertFromProto(grpc, status).IsNone());
}

TEST_F(PBConvertSMTest, ConvertNodeConfigStatusRoundTrip)
{
    NodeConfigStatus status;

    status.mVersion = "1.2.3";
    status.mState   = UnitConfigStateEnum::eInstalled;

    servicemanager::v5::NodeConfigStatus grpc;

    ConvertToProto(status, grpc);
    EXPECT_EQ(grpc.version(), "1.2.3");

    NodeConfigStatus result;

    ASSERT_TRUE(ConvertFromProto(grpc, result).IsNone());
    EXPECT_EQ(result.mVersion, "1.2.3");
    EXPECT_EQ(result.mState, UnitConfigStateEnum::eInstalled);
}

TEST_F(PBConvertSMTest, ConvertEnvVarStatusAndResourcesFromProtoErrors)
{
    aos::InstanceStatus result;

    servicemanager::v5::InstanceStatus status;

    status.set_state("active");
    status.add_env_vars()->mutable_error()->set_message("env error");
    status.mutable_env_vars(0)->set_name("ENV");

    ASSERT_TRUE(ConvertFromProto(status, "node", result).IsNone());
    ASSERT_EQ(result.mEnvVarsStatuses.Size(), 1);
    EXPECT_EQ(result.mEnvVarsStatuses[0].mName, "ENV");

    servicemanager::v5::InstanceStatus roundTrip;

    ConvertToProto(result, roundTrip);
    ASSERT_EQ(roundTrip.env_vars_size(), 1);
    EXPECT_EQ(roundTrip.env_vars(0).name(), "ENV");
}

} // namespace aos::common::pbconvert
