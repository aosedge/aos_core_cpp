/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <common/jsonprovider/jsonprovider.hpp>
#include <common/pbconvert/common.hpp>

#include "sm.hpp"

namespace aos::common::pbconvert {

namespace {

/***********************************************************************************************************************
 * Statics
 **********************************************************************************************************************/

void ConvertFirewallRuleToProto(const FirewallRule& src, servicemanager::v5::FirewallRule& dst)
{
    dst.set_dst_ip(src.mDstIP.CStr());
    dst.set_dst_port(src.mDstPort.CStr());
    dst.set_proto(src.mProto.CStr());
    dst.set_src_ip(src.mSrcIP.CStr());
}

Error ConvertFirewallRuleFromProto(const servicemanager::v5::FirewallRule& src, FirewallRule& dst)
{
    dst.mDstIP   = src.dst_ip().c_str();
    dst.mDstPort = src.dst_port().c_str();
    dst.mProto   = src.proto().c_str();
    dst.mSrcIP   = src.src_ip().c_str();

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::PartitionUsage& src, aos::PartitionUsage& dst)
{
    if (auto err = dst.mName.Assign(src.name().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    dst.mUsedSize = static_cast<size_t>(src.used_size());

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::MonitoringData& src, aos::MonitoringData& dst)
{
    if (auto ts = pbconvert::ConvertToAos(src.timestamp()); ts.HasValue()) {
        dst.mTimestamp = ts.GetValue();
    }

    dst.mRAM = static_cast<size_t>(src.ram());
    dst.mCPU = static_cast<double>(src.cpu());

    for (const auto& part : src.partitions()) {
        if (auto err = dst.mPartitions.EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = ConvertFromProto(part, dst.mPartitions.Back()); !err.IsNone()) {
            return err;
        }
    }

    dst.mDownload = static_cast<size_t>(src.download());
    dst.mUpload   = static_cast<size_t>(src.upload());

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::InstanceMonitoring& src, aos::monitoring::InstanceMonitoringData& dst)
{
    dst.mInstanceIdent = pbconvert::ConvertToAos(src.instance());

    if (auto err = dst.mRuntimeID.Assign(src.runtime_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    return ConvertFromProto(src.monitoring_data(), dst.mMonitoringData);
}

Error ConvertFromProto(const servicemanager::v5::SystemQuotaAlert& protoAlert,
    const google::protobuf::Timestamp& timestamp, const String& nodeID, AlertVariant& alertItem)
{
    auto alert = std::make_unique<SystemQuotaAlert>();

    alert->mTimestamp = Time::Unix(timestamp.seconds(), timestamp.nanos());
    alert->mValue     = protoAlert.value();

    if (auto err = alert->mNodeID.Assign(nodeID.CStr()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = alert->mParameter.Assign(protoAlert.parameter().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = alert->mState.FromString(protoAlert.status().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    alertItem.SetValue(*alert);

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::InstanceQuotaAlert& protoAlert,
    const google::protobuf::Timestamp& timestamp, AlertVariant& alertItem)
{
    auto alert = std::make_unique<InstanceQuotaAlert>();

    alert->mTimestamp                   = Time::Unix(timestamp.seconds(), timestamp.nanos());
    alert->mValue                       = protoAlert.value();
    static_cast<InstanceIdent&>(*alert) = ConvertToAos(protoAlert.instance());

    if (auto err = alert->mParameter.Assign(protoAlert.parameter().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = alert->mState.FromString(protoAlert.status().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    alertItem.SetValue(*alert);

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::ResourceAllocateAlert& protoAlert,
    const google::protobuf::Timestamp& timestamp, const String& nodeID, AlertVariant& alertItem)
{
    auto alert = std::make_unique<ResourceAllocateAlert>();

    alert->mTimestamp                   = Time::Unix(timestamp.seconds(), timestamp.nanos());
    static_cast<InstanceIdent&>(*alert) = ConvertToAos(protoAlert.instance());

    if (auto err = alert->mNodeID.Assign(nodeID.CStr()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = alert->mResource.Assign(protoAlert.resource().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = alert->mMessage.Assign(protoAlert.message().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    alertItem.SetValue(*alert);

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::SystemAlert& protoAlert, const google::protobuf::Timestamp& timestamp,
    const String& nodeID, AlertVariant& alertItem)
{
    auto alert = std::make_unique<SystemAlert>();

    alert->mTimestamp = Time::Unix(timestamp.seconds(), timestamp.nanos());

    if (auto err = alert->mNodeID.Assign(nodeID.CStr()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = alert->mMessage.Assign(protoAlert.message().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    alertItem.SetValue(*alert);

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::CoreAlert& protoAlert, const google::protobuf::Timestamp& timestamp,
    const String& nodeID, AlertVariant& alertItem)
{
    auto alert = std::make_unique<CoreAlert>();

    alert->mTimestamp = Time::Unix(timestamp.seconds(), timestamp.nanos());

    if (auto err = alert->mNodeID.Assign(nodeID.CStr()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = alert->mCoreComponent.FromString(protoAlert.core_component().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = alert->mMessage.Assign(protoAlert.message().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    alertItem.SetValue(*alert);

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::InstanceAlert& protoAlert,
    const google::protobuf::Timestamp& timestamp, AlertVariant& alertItem)
{
    auto alert = std::make_unique<InstanceAlert>();

    alert->mTimestamp                   = Time::Unix(timestamp.seconds(), timestamp.nanos());
    static_cast<InstanceIdent&>(*alert) = ConvertToAos(protoAlert.instance());

    if (auto err = alert->mMessage.Assign(protoAlert.message().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    alertItem.SetValue(*alert);

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::EnvVarStatus& grpcEnvStatus, EnvVarStatus& result)
{
    if (auto err = result.mName.Assign(grpcEnvStatus.name().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }
    result.mError = pbconvert::ConvertFromProto(grpcEnvStatus.error());

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::ResourceInfo& src, aos::ResourceInfo& dst)
{
    if (auto err = dst.mName.Assign(src.name().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    dst.mSharedCount = static_cast<size_t>(src.shared_count());

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::RuntimeInfo& src, aos::RuntimeInfo& dst)
{
    if (auto err = dst.mRuntimeID.Assign(src.runtime_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = dst.mRuntimeType.Assign(src.type().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (src.max_dmips() > 0) {
        dst.mMaxDMIPS.SetValue(src.max_dmips());
    }

    if (src.allowed_dmips() > 0) {
        dst.mAllowedDMIPS.SetValue(src.allowed_dmips());
    }

    if (src.total_ram() > 0) {
        dst.mTotalRAM.SetValue(src.total_ram());
    }

    if (src.allowed_ram() > 0) {
        dst.mAllowedRAM.SetValue(src.allowed_ram());
    }

    dst.mMaxInstances = static_cast<size_t>(src.max_instances());

    if (auto err = ConvertToAos(src.os_info(), dst.mOSInfo); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = ConvertToAos(src.arch_info(), dst.mArchInfo); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(const EnvVar& src, servicemanager::v5::EnvVarInfo& dst)
{
    dst.set_name(src.mName.CStr());
    dst.set_value(src.mValue.CStr());

    return ErrorEnum::eNone;
}

Error ConvertToProto(const AlertRulePercents& src, servicemanager::v5::AlertRulePercents& dst)
{
    dst.set_min_threshold(src.mMinThreshold);
    dst.set_max_threshold(src.mMaxThreshold);

    if (src.mMinTimeout > Duration()) {
        auto* duration = dst.mutable_duration();
        duration->set_seconds(static_cast<int64_t>(src.mMinTimeout.Seconds()));
        duration->set_nanos(static_cast<int32_t>(src.mMinTimeout.Nanoseconds() % 1000000000));
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(const AlertRulePoints& src, servicemanager::v5::AlertRulePoints& dst)
{
    dst.set_min_threshold(src.mMinThreshold);
    dst.set_max_threshold(src.mMaxThreshold);

    if (src.mMinTimeout > Duration()) {
        auto* duration = dst.mutable_duration();
        duration->set_seconds(static_cast<int64_t>(src.mMinTimeout.Seconds()));
        duration->set_nanos(static_cast<int32_t>(src.mMinTimeout.Nanoseconds() % 1000000000));
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(const PartitionAlertRule& src, servicemanager::v5::PartitionAlertRule& dst)
{
    dst.set_name(src.mName.CStr());
    dst.set_min_threshold(src.mMinThreshold);
    dst.set_max_threshold(src.mMaxThreshold);

    if (src.mMinTimeout > Duration()) {
        auto* duration = dst.mutable_duration();
        duration->set_seconds(static_cast<int64_t>(src.mMinTimeout.Seconds()));
        duration->set_nanos(static_cast<int32_t>(src.mMinTimeout.Nanoseconds() % 1000000000));
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(const InstanceMonitoringParams& src, servicemanager::v5::MonitoringParameters& dst)
{
    if (!src.mAlertRules.HasValue()) {
        return ErrorEnum::eNone;
    }

    auto* alertRules = dst.mutable_alert_rules();

    const auto& rules = src.mAlertRules.GetValue();

    if (rules.mRAM.HasValue()) {
        if (auto err = ConvertToProto(rules.mRAM.GetValue(), *alertRules->mutable_ram()); !err.IsNone()) {
            return err;
        }
    }

    if (rules.mCPU.HasValue()) {
        if (auto err = ConvertToProto(rules.mCPU.GetValue(), *alertRules->mutable_cpu()); !err.IsNone()) {
            return err;
        }
    }

    if (rules.mDownload.HasValue()) {
        if (auto err = ConvertToProto(rules.mDownload.GetValue(), *alertRules->mutable_download()); !err.IsNone()) {
            return err;
        }
    }

    if (rules.mUpload.HasValue()) {
        if (auto err = ConvertToProto(rules.mUpload.GetValue(), *alertRules->mutable_upload()); !err.IsNone()) {
            return err;
        }
    }

    for (const auto& partition : rules.mPartitions) {
        if (auto err = ConvertToProto(partition, *alertRules->add_partitions()); !err.IsNone()) {
            return err;
        }
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(const aos::InstanceInfo& src, servicemanager::v5::InstanceInfo& dst)
{
    auto* instance = dst.mutable_instance();
    *instance      = pbconvert::ConvertToProto(static_cast<const InstanceIdent&>(src));

    dst.set_manifest_digest(src.mManifestDigest.CStr());
    dst.set_owner_id(src.mOwnerID.CStr());
    dst.set_runtime_id(src.mRuntimeID.CStr());
    dst.set_uid(src.mUID);
    dst.set_gid(src.mGID);
    dst.set_priority(src.mPriority);
    dst.set_storage_path(src.mStoragePath.CStr());
    dst.set_state_path(src.mStatePath.CStr());

    for (const auto& envVar : src.mEnvVars) {
        auto* grpcEnvVar = dst.mutable_env_vars()->Add();

        if (auto err = ConvertToProto(envVar, *grpcEnvVar); !err.IsNone()) {
            return err;
        }
    }

    if (src.mMonitoringParams.HasValue()) {
        auto err = ConvertToProto(src.mMonitoringParams.GetValue(), *dst.mutable_monitoring_parameters());
        if (!err.IsNone()) {
            return err;
        }
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::AlertRulePercents& src, AlertRulePercents& dst)
{
    dst.mMinThreshold = src.min_threshold();
    dst.mMaxThreshold = src.max_threshold();

    if (src.has_duration()) {
        dst.mMinTimeout = src.duration().seconds() * Time::cSeconds + Duration(src.duration().nanos());
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::AlertRulePoints& src, AlertRulePoints& dst)
{
    dst.mMinThreshold = src.min_threshold();
    dst.mMaxThreshold = src.max_threshold();

    if (src.has_duration()) {
        dst.mMinTimeout = src.duration().seconds() * Time::cSeconds + Duration(src.duration().nanos());
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::PartitionAlertRule& src, PartitionAlertRule& dst)
{

    if (auto err = dst.mName.Assign(src.name().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    dst.mMinThreshold = src.min_threshold();
    dst.mMaxThreshold = src.max_threshold();

    if (src.has_duration()) {
        dst.mMinTimeout = src.duration().seconds() * Time::cSeconds + Duration(src.duration().nanos());
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::MonitoringParameters& src, InstanceMonitoringParams& dst)
{
    if (!src.has_alert_rules()) {
        return ErrorEnum::eNone;
    }

    dst.mAlertRules.EmplaceValue();

    if (src.alert_rules().has_ram()) {
        dst.mAlertRules->mRAM.EmplaceValue();

        if (auto err = ConvertFromProto(src.alert_rules().ram(), *dst.mAlertRules->mRAM); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    if (src.alert_rules().has_cpu()) {
        dst.mAlertRules->mCPU.EmplaceValue();

        if (auto err = ConvertFromProto(src.alert_rules().cpu(), *dst.mAlertRules->mCPU); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    for (const auto& partitionRule : src.alert_rules().partitions()) {
        if (auto err = dst.mAlertRules->mPartitions.EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = ConvertFromProto(partitionRule, dst.mAlertRules->mPartitions.Back()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    if (src.alert_rules().has_download()) {
        dst.mAlertRules->mDownload.EmplaceValue();

        if (auto err = ConvertFromProto(src.alert_rules().download(), *dst.mAlertRules->mDownload); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    if (src.alert_rules().has_upload()) {
        dst.mAlertRules->mUpload.EmplaceValue();

        if (auto err = ConvertFromProto(src.alert_rules().upload(), *dst.mAlertRules->mUpload); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::InstanceInfo& src, InstanceInfo& dst)
{
    static_cast<InstanceIdent&>(dst) = ConvertToAos(src.instance());

    if (auto err = dst.mManifestDigest.Assign(src.manifest_digest().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = dst.mOwnerID.Assign(src.owner_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = dst.mRuntimeID.Assign(src.runtime_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    dst.mUID      = src.uid();
    dst.mGID      = src.gid();
    dst.mPriority = src.priority();

    if (auto err = dst.mStoragePath.Assign(src.storage_path().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = dst.mStatePath.Assign(src.state_path().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    for (const auto& envVar : src.env_vars()) {
        if (auto err = dst.mEnvVars.EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = dst.mEnvVars.Back().mName.Assign(envVar.name().c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = dst.mEnvVars.Back().mValue.Assign(envVar.value().c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    if (src.has_monitoring_parameters()) {
        dst.mMonitoringParams.EmplaceValue();

        if (auto err = ConvertFromProto(src.monitoring_parameters(), *dst.mMonitoringParams); !err.IsNone()) {
            return err;
        }
    }

    return ErrorEnum::eNone;
}

} // namespace

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

Error ConvertFromProto(const ::common::v2::ErrorInfo& grpcError)
{
    return Error(static_cast<ErrorEnum>(grpcError.aos_code()), grpcError.exit_code(), grpcError.message().c_str());
}

Error ConvertFromProto(const servicemanager::v5::NodeConfigStatus& grpcStatus, NodeConfigStatus& aosStatus)
{
    if (auto err = aosStatus.mVersion.Assign(grpcStatus.version().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = aosStatus.mState.FromString(grpcStatus.state().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    aosStatus.mError = pbconvert::ConvertFromProto(grpcStatus.error());

    return ErrorEnum::eNone;
}

void ConvertToProto(const NodeConfigStatus& src, servicemanager::v5::NodeConfigStatus& dst)
{
    dst.set_state(src.mState.ToString().CStr());
    dst.set_version(src.mVersion.CStr());
    dst.mutable_error()->CopyFrom(ConvertAosErrorToProto(src.mError));
}

Error ConvertToProto(const NodeConfig& config, servicemanager::v5::CheckNodeConfig& result)
{
    result.set_version(config.mVersion.CStr());

    common::jsonprovider::JSONProvider jsonProvider;
    auto nodeConfigJSON = std::make_unique<StaticString<nodeconfig::cNodeConfigJSONLen>>();

    if (auto err = jsonProvider.NodeConfigToJSON(config, *nodeConfigJSON); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    result.set_node_config(nodeConfigJSON->CStr());

    return ErrorEnum::eNone;
}

Error ConvertToProto(const NodeConfig& config, servicemanager::v5::SetNodeConfig& result)
{
    result.set_version(config.mVersion.CStr());

    common::jsonprovider::JSONProvider jsonProvider;
    auto nodeConfigJSON = std::make_unique<StaticString<nodeconfig::cNodeConfigJSONLen>>();

    if (auto err = jsonProvider.NodeConfigToJSON(config, *nodeConfigJSON); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    result.set_node_config(nodeConfigJSON->CStr());

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::Alert& grpcAlert, const String& nodeID, AlertVariant& alertItem)
{
    if (grpcAlert.has_system_quota_alert()) {
        return ConvertFromProto(grpcAlert.system_quota_alert(), grpcAlert.timestamp(), nodeID, alertItem);
    } else if (grpcAlert.has_instance_quota_alert()) {
        return ConvertFromProto(grpcAlert.instance_quota_alert(), grpcAlert.timestamp(), alertItem);
    } else if (grpcAlert.has_resource_allocate_alert()) {
        return ConvertFromProto(grpcAlert.resource_allocate_alert(), grpcAlert.timestamp(), nodeID, alertItem);
    } else if (grpcAlert.has_system_alert()) {
        return ConvertFromProto(grpcAlert.system_alert(), grpcAlert.timestamp(), nodeID, alertItem);
    } else if (grpcAlert.has_core_alert()) {
        return ConvertFromProto(grpcAlert.core_alert(), grpcAlert.timestamp(), nodeID, alertItem);
    } else if (grpcAlert.has_instance_alert()) {
        return ConvertFromProto(grpcAlert.instance_alert(), grpcAlert.timestamp(), alertItem);
    } else {
        return AOS_ERROR_WRAP(Error(ErrorEnum::eNotSupported, "Unknown alert type"));
    }
}

Error ConvertToProto(const RequestLog& log, servicemanager::v5::SystemLogRequest& result)
{
    result.set_correlation_id(log.mCorrelationID.CStr());

    if (log.mFilter.mFrom.HasValue()) {
        *result.mutable_from() = TimestampToPB(log.mFilter.mFrom.GetValue());
    }

    if (log.mFilter.mTill.HasValue()) {
        *result.mutable_till() = TimestampToPB(log.mFilter.mTill.GetValue());
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(const RequestLog& log, servicemanager::v5::InstanceLogRequest& result)
{
    result.set_correlation_id(log.mCorrelationID.CStr());

    if (log.mFilter.mItemID.HasValue()) {
        result.mutable_filter()->set_item_id(log.mFilter.mItemID.GetValue().CStr());
    }

    if (log.mFilter.mVersion.HasValue()) {
        result.mutable_filter()->set_version(log.mFilter.mVersion.GetValue().CStr());
    }

    if (log.mFilter.mSubjectID.HasValue()) {
        result.mutable_filter()->set_subject_id(log.mFilter.mSubjectID.GetValue().CStr());
    }

    if (log.mFilter.mInstance.HasValue()) {
        result.mutable_filter()->set_instance(log.mFilter.mInstance.GetValue());
    }

    if (log.mFilter.mFrom.HasValue()) {
        *result.mutable_from() = TimestampToPB(log.mFilter.mFrom.GetValue());
    }

    if (log.mFilter.mTill.HasValue()) {
        *result.mutable_till() = TimestampToPB(log.mFilter.mTill.GetValue());
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(const RequestLog& log, servicemanager::v5::InstanceCrashLogRequest& result)
{
    result.set_correlation_id(log.mCorrelationID.CStr());

    if (log.mFilter.mItemID.HasValue()) {
        result.mutable_filter()->set_item_id(log.mFilter.mItemID.GetValue().CStr());
    }

    if (log.mFilter.mVersion.HasValue()) {
        result.mutable_filter()->set_version(log.mFilter.mVersion.GetValue().CStr());
    }

    if (log.mFilter.mSubjectID.HasValue()) {
        result.mutable_filter()->set_subject_id(log.mFilter.mSubjectID.GetValue().CStr());
    }

    if (log.mFilter.mInstance.HasValue()) {
        result.mutable_filter()->set_instance(log.mFilter.mInstance.GetValue());
    }

    if (log.mFilter.mFrom.HasValue()) {
        *result.mutable_from() = TimestampToPB(log.mFilter.mFrom.GetValue());
    }

    if (log.mFilter.mTill.HasValue()) {
        *result.mutable_till() = TimestampToPB(log.mFilter.mTill.GetValue());
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::SystemLogRequest& src, RequestLog& dst)
{
    dst.mLogType = LogTypeEnum::eSystemLog;

    if (auto err = dst.mCorrelationID.Assign(src.correlation_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (src.has_from()) {
        dst.mFilter.mFrom.EmplaceValue(pbconvert::ConvertToAos(src.from()).GetValue());
    }

    if (src.has_till()) {
        dst.mFilter.mTill.EmplaceValue(pbconvert::ConvertToAos(src.till()).GetValue());
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::InstanceLogRequest& src, RequestLog& dst)
{
    dst.mLogType = LogTypeEnum::eInstanceLog;

    if (auto err = dst.mCorrelationID.Assign(src.correlation_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (src.has_filter()) {
        pbconvert::ConvertToAos(src.filter(), dst.mFilter);
    }

    if (src.has_from()) {
        dst.mFilter.mFrom.EmplaceValue(pbconvert::ConvertToAos(src.from()).GetValue());
    }

    if (src.has_till()) {
        dst.mFilter.mTill.EmplaceValue(pbconvert::ConvertToAos(src.till()).GetValue());
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::InstanceCrashLogRequest& src, RequestLog& dst)
{
    dst.mLogType = LogTypeEnum::eCrashLog;

    if (auto err = dst.mCorrelationID.Assign(src.correlation_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (src.has_filter()) {
        pbconvert::ConvertToAos(src.filter(), dst.mFilter);
    }

    if (src.has_from()) {
        dst.mFilter.mFrom.EmplaceValue(pbconvert::ConvertToAos(src.from()).GetValue());
    }

    if (src.has_till()) {
        dst.mFilter.mTill.EmplaceValue(pbconvert::ConvertToAos(src.till()).GetValue());
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::LogData& grpcLogData, const String& nodeID, PushLog& aosPushLog)
{
    if (auto err = aosPushLog.mCorrelationID.Assign(grpcLogData.correlation_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = aosPushLog.mNodeID.Assign(nodeID.CStr()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    aosPushLog.mPartsCount = grpcLogData.part_count();
    aosPushLog.mPart       = grpcLogData.part();

    if (auto err = aosPushLog.mContent.Assign(String(grpcLogData.data().c_str(), grpcLogData.data().size()));
        !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = aosPushLog.mStatus.FromString(grpcLogData.status().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (grpcLogData.has_error()) {
        aosPushLog.mError = pbconvert::ConvertFromProto(grpcLogData.error());
    } else {
        aosPushLog.mError = ErrorEnum::eNone;
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(const Array<aos::InstanceInfo>& instances, servicemanager::v5::RunInstancesRequest& result)
{
    for (const auto& instance : instances) {
        if (auto err = ConvertToProto(instance, *result.add_instances()); !err.IsNone()) {
            return err;
        }
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::RunInstancesRequest& src, Array<InstanceInfo>& instances)
{
    for (const auto& instance : src.instances()) {
        if (auto err = instances.EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = ConvertFromProto(instance, instances.Back()); !err.IsNone()) {
            return err;
        }
    }

    return ErrorEnum::eNone;
}

void ConvertToProto(const Array<InstanceStatus>& statuses, servicemanager::v5::RunInstancesResponse& result)
{
    for (const auto& status : statuses) {
        ConvertToProto(status, *result.add_instances());
    }
}

Error ConvertFromProto(
    const servicemanager::v5::RunInstancesResponse& src, const String& nodeID, Array<InstanceStatus>& statuses)
{
    for (const auto& status : src.instances()) {
        if (auto err = statuses.EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = ConvertFromProto(status, nodeID, statuses.Back()); !err.IsNone()) {
            return err;
        }
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(
    const servicemanager::v5::AverageMonitoring& src, const String& nodeID, aos::monitoring::NodeMonitoringData& dst)
{
    // Set node ID
    if (auto err = dst.mNodeID.Assign(nodeID.CStr()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    // Set timestamp from node_monitoring data
    if (auto ts = pbconvert::ConvertToAos(src.node_monitoring().timestamp()); ts.HasValue()) {
        dst.mMonitoringData.mTimestamp = ts.GetValue();
    }

    // Convert node monitoring data
    if (auto err = ConvertFromProto(src.node_monitoring(), dst.mMonitoringData); !err.IsNone()) {
        return err;
    }

    // Convert instances monitoring data
    for (const auto& inst : src.instances_monitoring()) {
        if (auto err = dst.mInstances.EmplaceBack(); !err.IsNone()) {
            return err;
        }

        if (auto err = ConvertFromProto(inst, dst.mInstances.Back()); !err.IsNone()) {
            return err;
        }
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::InstanceStatus& src, const String& nodeID, aos::InstanceStatus& dst)
{
    static_cast<InstanceIdent&>(dst) = pbconvert::ConvertToAos(src.instance());
    dst.mPersistent                  = src.persistent();

    if (auto err = dst.mNodeID.Assign(src.node_id().empty() ? nodeID.CStr() : src.node_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = dst.mRuntimeID.Assign(src.runtime_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = dst.mManifestDigest.Assign(src.manifest_digest().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    for (const auto& protoEnvVarStatus : src.env_vars()) {
        if (auto err = dst.mEnvVarsStatuses.EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = ConvertFromProto(protoEnvVarStatus, dst.mEnvVarsStatuses.Back()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    if (auto err = dst.mState.FromString(src.state().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    dst.mError = pbconvert::ConvertFromProto(src.error());

    return ErrorEnum::eNone;
}

Error ConvertFromProto(
    const servicemanager::v5::InstantMonitoring& src, const String& nodeID, aos::monitoring::NodeMonitoringData& dst)
{
    // Set node ID
    if (auto err = dst.mNodeID.Assign(nodeID.CStr()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    // Set timestamp from node_monitoring data
    if (auto ts = pbconvert::ConvertToAos(src.node_monitoring().timestamp()); ts.HasValue()) {
        dst.mMonitoringData.mTimestamp = ts.GetValue();
    }

    // Convert node monitoring data
    if (auto err = ConvertFromProto(src.node_monitoring(), dst.mMonitoringData); !err.IsNone()) {
        return err;
    }

    // Convert instances monitoring data
    for (const auto& inst : src.instances_monitoring()) {
        if (auto err = dst.mInstances.EmplaceBack(); !err.IsNone()) {
            return err;
        }

        if (auto err = ConvertFromProto(inst, dst.mInstances.Back()); !err.IsNone()) {
            return err;
        }
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::SMInfo& src, aos::cm::nodeinfoprovider::SMInfo& dst)
{
    if (auto err = dst.mNodeID.Assign(src.node_id().c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    for (const auto& grpcResource : src.resources()) {
        if (auto err = dst.mResources.EmplaceBack(); !err.IsNone()) {
            return err;
        }

        if (auto err = ConvertFromProto(grpcResource, dst.mResources.Back()); !err.IsNone()) {
            return err;
        }
    }

    for (const auto& grpcRuntime : src.runtimes()) {
        if (auto err = dst.mRuntimes.EmplaceBack(); !err.IsNone()) {
            return err;
        }

        if (auto err = ConvertFromProto(grpcRuntime, dst.mRuntimes.Back()); !err.IsNone()) {
            return err;
        }
    }

    return ErrorEnum::eNone;
}

void ConvertToProto(const RuntimeInfo& src, servicemanager::v5::RuntimeInfo& dst)
{
    dst.set_runtime_id(src.mRuntimeID.CStr());
    dst.set_type(src.mRuntimeType.CStr());

    if (src.mMaxDMIPS.HasValue()) {
        dst.set_max_dmips(*src.mMaxDMIPS);
    }

    if (src.mAllowedDMIPS.HasValue()) {
        dst.set_allowed_dmips(*src.mAllowedDMIPS);
    }

    if (src.mTotalRAM.HasValue()) {
        dst.set_total_ram(*src.mTotalRAM);
    }

    if (src.mAllowedRAM.HasValue()) {
        dst.set_allowed_ram(*src.mAllowedRAM);
    }

    dst.set_max_instances(src.mMaxInstances);

    ConvertToProto(src.mOSInfo, *dst.mutable_os_info());
    ConvertToProto(src.mArchInfo, *dst.mutable_arch_info());
}

void ConvertToProto(const ResourceInfo& src, servicemanager::v5::ResourceInfo& dst)
{
    dst.set_name(src.mName.CStr());
    dst.set_shared_count(src.mSharedCount);
}

void ConvertToProto(const InstanceStatus& src, servicemanager::v5::InstanceStatus& dst)
{
    dst.mutable_instance()->CopyFrom(ConvertToProto(static_cast<const InstanceIdent&>(src)));
    dst.set_persistent(src.mPersistent);
    dst.set_runtime_id(src.mRuntimeID.CStr());
    dst.set_manifest_digest(src.mManifestDigest.CStr());

    for (const auto& envVarStatus : src.mEnvVarsStatuses) {
        auto* protoEnvVarStatus = dst.add_env_vars();
        protoEnvVarStatus->set_name(envVarStatus.mName.CStr());
        protoEnvVarStatus->mutable_error()->CopyFrom(ConvertAosErrorToProto(envVarStatus.mError));
    }

    dst.set_state(src.mState.ToString().CStr());
    dst.mutable_error()->CopyFrom(ConvertAosErrorToProto(src.mError));
    dst.set_node_id(src.mNodeID.CStr());
}

void ConvertToProto(const MonitoringData& src, servicemanager::v5::MonitoringData& dst)
{
    dst.mutable_timestamp()->CopyFrom(TimestampToPB(src.mTimestamp));
    dst.set_ram(src.mRAM);
    dst.set_cpu(static_cast<uint64_t>(src.mCPU));
    dst.set_download(src.mDownload);
    dst.set_upload(src.mUpload);

    for (const auto& partition : src.mPartitions) {
        auto* protoPartition = dst.add_partitions();
        protoPartition->set_name(partition.mName.CStr());
        protoPartition->set_used_size(partition.mUsedSize);
    }
}

void ConvertToProto(const monitoring::NodeMonitoringData& src, servicemanager::v5::InstantMonitoring& dst)
{
    ConvertToProto(src.mMonitoringData, *dst.mutable_node_monitoring());

    for (const auto& instance : src.mInstances) {
        auto* instanceMonitoring = dst.add_instances_monitoring();
        instanceMonitoring->mutable_instance()->CopyFrom(ConvertToProto(instance.mInstanceIdent));
        instanceMonitoring->set_runtime_id(instance.mRuntimeID.CStr());
        ConvertToProto(instance.mMonitoringData, *instanceMonitoring->mutable_monitoring_data());
    }
}

void ConvertToProto(const monitoring::NodeMonitoringData& src, servicemanager::v5::AverageMonitoring& dst)
{
    ConvertToProto(src.mMonitoringData, *dst.mutable_node_monitoring());

    for (const auto& instance : src.mInstances) {
        auto* instanceMonitoring = dst.add_instances_monitoring();
        instanceMonitoring->mutable_instance()->CopyFrom(ConvertToProto(instance.mInstanceIdent));
        instanceMonitoring->set_runtime_id(instance.mRuntimeID.CStr());
        ConvertToProto(instance.mMonitoringData, *instanceMonitoring->mutable_monitoring_data());
    }
}

void ConvertToProto(const PushLog& src, servicemanager::v5::LogData& dst)
{
    dst.set_correlation_id(src.mCorrelationID.CStr());
    dst.set_part_count(src.mPartsCount);
    dst.set_part(src.mPart);
    dst.set_data(src.mContent.CStr(), src.mContent.Size());
    dst.set_status(src.mStatus.ToString().CStr());
    dst.mutable_error()->CopyFrom(ConvertAosErrorToProto(src.mError));
}

/***********************************************************************************************************************
 * Alert conversion
 **********************************************************************************************************************/

class AlertVisitor : public aos::StaticVisitor<void> {
public:
    explicit AlertVisitor(servicemanager::v5::Alert& alert)
        : mAlert(alert)
    {
    }

    void Visit(const aos::SystemAlert& val) const
    {
        mAlert.mutable_timestamp()->CopyFrom(TimestampToPB(val.mTimestamp));
        mAlert.mutable_system_alert()->set_message(val.mMessage.CStr());
    }

    void Visit(const aos::CoreAlert& val) const
    {
        mAlert.mutable_timestamp()->CopyFrom(TimestampToPB(val.mTimestamp));

        auto* coreAlert = mAlert.mutable_core_alert();

        coreAlert->set_core_component(val.mCoreComponent.ToString().CStr());
        coreAlert->set_message(val.mMessage.CStr());
    }

    void Visit(const aos::SystemQuotaAlert& val) const
    {
        mAlert.mutable_timestamp()->CopyFrom(TimestampToPB(val.mTimestamp));

        auto* quotaAlert = mAlert.mutable_system_quota_alert();

        quotaAlert->set_parameter(val.mParameter.CStr());
        quotaAlert->set_value(val.mValue);
        quotaAlert->set_status(val.mState.ToString().CStr());
    }

    void Visit(const aos::InstanceQuotaAlert& val) const
    {
        mAlert.mutable_timestamp()->CopyFrom(TimestampToPB(val.mTimestamp));

        auto* quotaAlert = mAlert.mutable_instance_quota_alert();

        quotaAlert->mutable_instance()->CopyFrom(ConvertToProto(static_cast<const aos::InstanceIdent&>(val)));
        quotaAlert->set_parameter(val.mParameter.CStr());
        quotaAlert->set_value(val.mValue);
        quotaAlert->set_status(val.mState.ToString().CStr());
    }

    void Visit(const aos::ResourceAllocateAlert& val) const
    {
        mAlert.mutable_timestamp()->CopyFrom(TimestampToPB(val.mTimestamp));

        auto* resourceAlert = mAlert.mutable_resource_allocate_alert();

        resourceAlert->mutable_instance()->CopyFrom(ConvertToProto(static_cast<const aos::InstanceIdent&>(val)));
        resourceAlert->set_resource(val.mResource.CStr());
        resourceAlert->set_message(val.mMessage.CStr());
    }

    void Visit([[maybe_unused]] const aos::DownloadAlert& val) const
    {
        // Download alert has no counterpart in the SM proto alert, nothing to convert.
    }

    void Visit(const aos::InstanceAlert& val) const
    {
        mAlert.mutable_timestamp()->CopyFrom(TimestampToPB(val.mTimestamp));

        auto* instanceAlert = mAlert.mutable_instance_alert();

        instanceAlert->mutable_instance()->CopyFrom(ConvertToProto(static_cast<const aos::InstanceIdent&>(val)));
        instanceAlert->set_message(val.mMessage.CStr());
    }

private:
    servicemanager::v5::Alert& mAlert;
};

void ConvertToProto(const AlertVariant& src, servicemanager::v5::Alert& dst)
{
    AlertVisitor visitor(dst);

    src.ApplyVisitor(visitor);
}

Error ConvertFromProto(const servicemanager::v5::UpdateItemNetworkParams& src, UpdateItemNetworkParams& dst)
{
    for (const auto& host : src.hosts()) {
        if (auto err = dst.mHosts.EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = dst.mHosts.Back().Assign(host.c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    for (const auto& connection : src.allowed_connections()) {
        if (auto err = dst.mAllowedConnections.EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = dst.mAllowedConnections.Back().Assign(connection.c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    for (const auto& port : src.exposed_ports()) {
        if (auto err = dst.mExposedPorts.EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = dst.mExposedPorts.Back().Assign(port.c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(const NetworkParams& src, servicemanager::v5::GetNodeNetworkParamsResponse& dst)
{
    dst.set_subnet(src.mSubnet.CStr());
    dst.set_ip(src.mIP.CStr());
    dst.set_vlan_id(src.mVlanID);

    return ErrorEnum::eNone;
}

Error ConvertToProto(const InstanceNetworkAllocation& src, servicemanager::v5::AllocateInstanceNetworkResponse& dst)
{
    dst.set_subnet(src.mSubnet.CStr());
    dst.set_ip(src.mIP.CStr());

    for (const auto& dnsServer : src.mDNSServers) {
        dst.add_dns_servers(dnsServer.CStr());
    }

    for (const auto& rule : src.mFirewallRules) {
        ConvertFirewallRuleToProto(rule, *dst.add_firewall_rules());
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::AllocateInstanceNetworkResponse& src, InstanceNetworkAllocation& dst)
{
    dst.mSubnet = src.subnet().c_str();
    dst.mIP     = src.ip().c_str();

    for (const auto& dnsServer : src.dns_servers()) {
        if (auto err = dst.mDNSServers.PushBack(dnsServer.c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    for (const auto& rule : src.firewall_rules()) {
        FirewallRule fwRule;

        if (auto err = ConvertFirewallRuleFromProto(rule, fwRule); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = dst.mFirewallRules.PushBack(fwRule); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(
    const aos::networkmanager::PendingFirewallUpdate& src, servicemanager::v5::PendingFirewallUpdate& dst)
{
    *dst.mutable_instance() = ConvertToProto(src.mInstanceIdent);

    for (const auto& rule : src.mFirewallRules) {
        ConvertFirewallRuleToProto(rule, *dst.add_firewall_rules());
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(
    const servicemanager::v5::PendingFirewallUpdate& src, aos::networkmanager::PendingFirewallUpdate& dst)
{
    dst.mInstanceIdent = ConvertToAos(src.instance());

    for (const auto& rule : src.firewall_rules()) {
        FirewallRule fwRule;

        if (auto err = ConvertFirewallRuleFromProto(rule, fwRule); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = dst.mFirewallRules.PushBack(fwRule); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    return ErrorEnum::eNone;
}

Error ConvertToProto(const InstanceNetworkStateInfo& src, servicemanager::v5::InstanceNetworkStateInfo& dst)
{
    *dst.mutable_instance() = ConvertToProto(src.mInstanceIdent);
    dst.set_network_id(src.mNetworkID.CStr());
    dst.set_ip(src.mIP.CStr());

    for (const auto& rule : src.mFirewallRules) {
        ConvertFirewallRuleToProto(rule, *dst.add_firewall_rules());
    }

    return ErrorEnum::eNone;
}

Error ConvertFromProto(const servicemanager::v5::InstanceNetworkStateInfo& src, InstanceNetworkStateInfo& dst)
{
    dst.mInstanceIdent = ConvertToAos(src.instance());
    dst.mNetworkID     = src.network_id().c_str();
    dst.mIP            = src.ip().c_str();

    for (const auto& rule : src.firewall_rules()) {
        FirewallRule fwRule;

        if (auto err = ConvertFirewallRuleFromProto(rule, fwRule); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = dst.mFirewallRules.PushBack(fwRule); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    return ErrorEnum::eNone;
}

void ConvertToProto(const BlobInfo& src, servicemanager::v5::BlobInfo& dst)
{
    for (const auto& url : src.mURLs) {
        dst.add_urls(url.CStr());
    }

    dst.set_sha256(
        std::string(reinterpret_cast<const char*>(src.mSHA256.Get()), // NOSONAR cpp:S3630 - bytes as char data
            src.mSHA256.Size()));
    dst.set_size(src.mSize);
}

Error ConvertFromProto(const servicemanager::v5::BlobInfo& src, const String& digest, BlobInfo& dst)
{
    if (auto err = dst.mDigest.Assign(digest); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    // The proto doesn't carry the decrypt and sign info, so the fields of a reused blob info are reset.
    dst.mURLs.Clear();
    dst.mDecryptInfo.Reset();
    dst.mSignInfo.Reset();

    for (const auto& url : src.urls()) {
        if (auto err = dst.mURLs.PushBack(url.c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    if (auto err = dst.mSHA256.Assign(Array<uint8_t>(
            reinterpret_cast<const uint8_t*>(src.sha256().data()), // NOSONAR cpp:S3630 - string bytes as uint8_t array
            src.sha256().size()));
        !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    dst.mSize = src.size();

    return ErrorEnum::eNone;
}

} // namespace aos::common::pbconvert
