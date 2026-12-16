/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_COMMON_PBCONVERT_SM_HPP_
#define AOS_COMMON_PBCONVERT_SM_HPP_

#include <servicemanager/v5/network.grpc.pb.h>
#include <servicemanager/v5/servicemanager.grpc.pb.h>

#include <core/cm/nodeinfoprovider/itf/sminforeceiver.hpp>
#include <core/common/monitoring/itf/monitoringdata.hpp>
#include <core/common/monitoring/monitoring.hpp>
#include <core/common/networkmanager/itf/pendingupdatehandler.hpp>
#include <core/common/types/alerts.hpp>
#include <core/common/types/blobs.hpp>
#include <core/common/types/common.hpp>
#include <core/common/types/envvars.hpp>
#include <core/common/types/instance.hpp>
#include <core/common/types/log.hpp>
#include <core/common/types/monitoring.hpp>
#include <core/common/types/network.hpp>
#include <core/common/types/unitconfig.hpp>

#include <servicemanager/v5/servicemanager.grpc.pb.h>

namespace aos::common::pbconvert {

/**
 * Converts ErrorInfo from grpc to Aos.
 *
 * @param grpcError grpc error info.
 * @return Error.
 */
Error ConvertFromProto(const ::common::v2::ErrorInfo& grpcError);

/**
 * Converts NodeConfigStatus from grpc to Aos.
 *
 * @param grpcStatus grpc node config status.
 * @param aosStatus Aos node config status.
 */
Error ConvertFromProto(const servicemanager::v5::NodeConfigStatus& grpcStatus, NodeConfigStatus& aosStatus);

/**
 * Converts Aos node config to grpc check node config message.
 *
 * @param config node config.
 * @param result check node config message.
 * @return Error.
 */
Error ConvertToProto(const NodeConfig& config, servicemanager::v5::CheckNodeConfig& result);

/**
 * Converts Aos node config to grpc set node config message.
 *
 * @param config node config.
 * @param result check node config message.
 * @return Error.
 */
Error ConvertToProto(const NodeConfig& config, servicemanager::v5::SetNodeConfig& result);

/**
 * Converts grpc alert to Aos alert item.
 *
 * @param grpcAlert grpc alert.
 * @param nodeID node ID.
 * @param alertItem Aos alert item.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::Alert& grpcAlert, const String& nodeID, AlertVariant& alertItem);

/**
 * Converts Aos request log to grpc system log request.
 *
 * @param log Aos request log.
 * @param result grpc system log request.
 * @return Error.
 */
Error ConvertToProto(const RequestLog& log, servicemanager::v5::SystemLogRequest& result);

/**
 * Converts Aos request log to grpc instance log request.
 *
 * @param log Aos request log.
 * @param result grpc instance log request.
 * @return Error.
 */
Error ConvertToProto(const RequestLog& log, servicemanager::v5::InstanceLogRequest& result);

/**
 * Converts Aos request log to grpc instance crash log request.
 *
 * @param log Aos request log.
 * @param result grpc instance crash log request.
 * @return Error.
 */
Error ConvertToProto(const RequestLog& log, servicemanager::v5::InstanceCrashLogRequest& result);

/**
 * Converts grpc system log request to Aos request log.
 *
 * @param src grpc system log request.
 * @param[out] dst Aos request log.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::SystemLogRequest& src, RequestLog& dst);

/**
 * Converts grpc instance log request to Aos request log.
 *
 * @param src grpc instance log request.
 * @param[out] dst Aos request log.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::InstanceLogRequest& src, RequestLog& dst);

/**
 * Converts grpc instance crash log request to Aos request log.
 *
 * @param src grpc instance crash log request.
 * @param[out] dst Aos request log.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::InstanceCrashLogRequest& src, RequestLog& dst);

/**
 * Converts grpc log data to Aos push log.
 *
 * @param grpcLogData grpc log data.
 * @param nodeID node ID.
 * @param aosPushLog Aos push log.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::LogData& grpcLogData, const String& nodeID, PushLog& aosPushLog);

/**
 * Converts Aos instance infos to grpc run instances request.
 *
 * @param instances Aos instances to run.
 * @param[out] result grpc run instances request.
 * @return Error.
 */
Error ConvertToProto(const Array<aos::InstanceInfo>& instances, servicemanager::v5::RunInstancesRequest& result);

/**
 * Converts grpc run instances request to Aos instance infos.
 *
 * @param src grpc run instances request.
 * @param[out] instances Aos instances to run.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::RunInstancesRequest& src, Array<InstanceInfo>& instances);

/**
 * Converts Aos instance statuses to grpc run instances response.
 *
 * @param statuses Aos instance statuses.
 * @param[out] result grpc run instances response.
 */
void ConvertToProto(const Array<InstanceStatus>& statuses, servicemanager::v5::RunInstancesResponse& result);

/**
 * Converts grpc run instances response to Aos instance statuses.
 *
 * @param src grpc run instances response.
 * @param nodeID node ID to set in the result.
 * @param[out] statuses Aos instance statuses.
 * @return Error.
 */
Error ConvertFromProto(
    const servicemanager::v5::RunInstancesResponse& src, const String& nodeID, Array<InstanceStatus>& statuses);

/**
 * Converts grpc average monitoring to Aos node monitoring data.
 *
 * @param src grpc average monitoring.
 * @param nodeID node ID.
 * @param dst Aos node monitoring data.
 * @return Error.
 */
Error ConvertFromProto(
    const servicemanager::v5::AverageMonitoring& src, const String& nodeID, aos::monitoring::NodeMonitoringData& dst);

/**
 * Converts grpc instance status to Aos instance status.
 *
 * @param src grpc instance status.
 * @param nodeID node ID to set in the result if the grpc instance status has no node ID.
 * @param dst Aos instance status.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::InstanceStatus& src, const String& nodeID, aos::InstanceStatus& dst);

/**
 * Converts grpc instant monitoring to Aos node monitoring data.
 *
 * @param src grpc instant monitoring.
 * @param nodeID node ID to set in the result.
 * @param dst Aos node monitoring data.
 * @return Error.
 */
Error ConvertFromProto(
    const servicemanager::v5::InstantMonitoring& src, const String& nodeID, aos::monitoring::NodeMonitoringData& dst);

/**
 * Converts grpc SM info to Aos SM info.
 *
 * @param src grpc SM info.
 * @param dst Aos SM info.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::SMInfo& src, aos::cm::nodeinfoprovider::SMInfo& dst);

/**
 * Converts aos node config status to protobuf.
 *
 * @param src aos node config status.
 * @param[out] dst protobuf node config status.
 */
void ConvertToProto(const NodeConfigStatus& src, servicemanager::v5::NodeConfigStatus& dst);

/**
 * Converts aos runtime info to protobuf.
 *
 * @param src aos runtime info.
 * @param[out] dst protobuf runtime info.
 */
void ConvertToProto(const RuntimeInfo& src, servicemanager::v5::RuntimeInfo& dst);

/**
 * Converts aos resource info to protobuf.
 *
 * @param src aos resource info.
 * @param[out] dst protobuf resource info.
 */
void ConvertToProto(const ResourceInfo& src, servicemanager::v5::ResourceInfo& dst);

/**
 * Converts aos instance status to protobuf.
 *
 * @param src aos instance status.
 * @param[out] dst protobuf instance status.
 */
void ConvertToProto(const InstanceStatus& src, servicemanager::v5::InstanceStatus& dst);

/**
 * Converts aos monitoring data to protobuf.
 *
 * @param src aos monitoring data.
 * @param[out] dst protobuf monitoring data.
 */
void ConvertToProto(const MonitoringData& src, servicemanager::v5::MonitoringData& dst);

/**
 * Converts aos node monitoring data to protobuf instant monitoring.
 *
 * @param src aos node monitoring data.
 * @param[out] dst protobuf instant monitoring.
 */
void ConvertToProto(const monitoring::NodeMonitoringData& src, servicemanager::v5::InstantMonitoring& dst);

/**
 * Converts aos node monitoring data to protobuf average monitoring.
 *
 * @param src aos node monitoring data.
 * @param[out] dst protobuf average monitoring.
 */
void ConvertToProto(const monitoring::NodeMonitoringData& src, servicemanager::v5::AverageMonitoring& dst);

/**
 * Converts aos push log to protobuf log data.
 *
 * @param src aos push log.
 * @param[out] dst protobuf log data.
 */
void ConvertToProto(const PushLog& src, servicemanager::v5::LogData& dst);

/**
 * Converts aos alert variant to protobuf alert.
 *
 * @param src aos alert variant.
 * @param[out] dst protobuf alert.
 */
void ConvertToProto(const AlertVariant& src, servicemanager::v5::Alert& dst);

/**
 * Converts grpc UpdateItemNetworkParams to Aos.
 *
 * @param src grpc network service data.
 * @param[out] dst Aos network service data.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::UpdateItemNetworkParams& src, UpdateItemNetworkParams& dst);

/**
 * Converts Aos network parameters to grpc GetNodeNetworkParamsResponse.
 *
 * @param src Aos network parameters.
 * @param[out] dst grpc response.
 * @return Error.
 */
Error ConvertToProto(const NetworkParams& src, servicemanager::v5::GetNodeNetworkParamsResponse& dst);

/**
 * Converts Aos instance network parameters to grpc AllocateInstanceNetworkResponse.
 *
 * @param src Aos instance network parameters.
 * @param[out] dst grpc response.
 * @return Error.
 */
Error ConvertToProto(const InstanceNetworkAllocation& src, servicemanager::v5::AllocateInstanceNetworkResponse& dst);

/**
 * Converts AllocateInstanceNetworkResponse from proto to Aos.
 *
 * @param src proto response.
 * @param[out] dst Aos instance network allocation.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::AllocateInstanceNetworkResponse& src, InstanceNetworkAllocation& dst);

/**
 * Converts PendingFirewallUpdate to proto.
 *
 * @param src Aos pending firewall update.
 * @param[out] dst proto pending firewall update.
 * @return Error.
 */
Error ConvertToProto(
    const aos::networkmanager::PendingFirewallUpdate& src, servicemanager::v5::PendingFirewallUpdate& dst);

/**
 * Converts PendingFirewallUpdate from proto.
 *
 * @param src proto pending firewall update.
 * @param[out] dst Aos pending firewall update.
 * @return Error.
 */
Error ConvertFromProto(
    const servicemanager::v5::PendingFirewallUpdate& src, aos::networkmanager::PendingFirewallUpdate& dst);

/**
 * Converts InstanceNetworkStateInfo to proto.
 *
 * @param src Aos instance network state info.
 * @param[out] dst proto instance network state info.
 * @return Error.
 */
Error ConvertToProto(const InstanceNetworkStateInfo& src, servicemanager::v5::InstanceNetworkStateInfo& dst);

/**
 * Converts InstanceNetworkStateInfo from proto.
 *
 * @param src proto instance network state info.
 * @param[out] dst Aos instance network state info.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::InstanceNetworkStateInfo& src, InstanceNetworkStateInfo& dst);

/**
 * Converts Aos blob info to grpc BlobInfo.
 *
 * @param src Aos blob info.
 * @param[out] dst grpc blob info.
 */
void ConvertToProto(const BlobInfo& src, servicemanager::v5::BlobInfo& dst);

/**
 * Converts grpc BlobInfo to Aos.
 *
 * @param src grpc blob info.
 * @param digest blob digest.
 * @param[out] dst Aos blob info.
 * @return Error.
 */
Error ConvertFromProto(const servicemanager::v5::BlobInfo& src, const String& digest, BlobInfo& dst);

} // namespace aos::common::pbconvert

#endif
