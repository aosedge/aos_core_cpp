/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <core/common/tools/logger.hpp>

#include <common/utils/exception.hpp>

#include "currentnodehandler.hpp"
#include "systeminfo.hpp"

namespace aos::iam::currentnode {

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

Error CurrentNodeHandler::Init(const iam::config::NodeInfoConfig& config, NodeIDProviderItf& nodeIDProvider,
    certhandler::HSMDataStorageItf& hsmDataStorage, const std::string& stateStorageID)
{
    LOG_DBG() << "Init current node handler";

    if (auto err = nodeIDProvider.GetNodeID(mNodeInfo.mNodeID); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = InitOSInfo(config); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    mNodeInfo.mNodeType = config.mNodeType.c_str();
    mNodeInfo.mTitle    = config.mNodeName.c_str();
    mNodeInfo.mMaxDMIPS = config.mMaxDMIPS;

    Error err;

    if (err = mNodeStateStorage.Init(hsmDataStorage, stateStorageID, config.mUnprovisionedMarkerPath); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    // cppcheck-suppress unusedScopedObject
    Tie(mNodeInfo.mTotalRAM, err) = utils::GetMemTotal(config.mMemInfoPath);
    if (!err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (err = InitAtrributesInfo(config); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (err = InitCPUInfo(config); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (err = InitPartitionInfo(config); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    mNodeInfo.mError = ErrorEnum::eNone;

    // eError is a runtime state: it is not stored and doesn't change the stored state.
    // cppcheck-suppress unusedScopedObject
    Tie(mNodeInfo.mState, err) = mNodeStateStorage.Load();
    if (!err.IsNone()) {
        LOG_ERR() << "Failed to load node state" << Log::Field(err);

        mNodeInfo.mState = NodeStateEnum::eError;
        mNodeInfo.mError = err;
    }

    LOG_INF() << "Node state" << Log::Field("state", mNodeInfo.mState);

    return ErrorEnum::eNone;
}

Error CurrentNodeHandler::GetCurrentNodeInfo(NodeInfo& nodeInfo) const
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Get current node info" << Log::Field("nodeID", mNodeInfo.mNodeID)
              << Log::Field("state", mNodeInfo.mState) << Log::Field("isConnected", mNodeInfo.mIsConnected);

    nodeInfo = mNodeInfo;

    return ErrorEnum::eNone;
}

Error CurrentNodeHandler::SubscribeListener(iamclient::CurrentNodeInfoListenerItf& listener)
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Subscribe current node info changed listener";

    try {
        (void)mListeners.insert(&listener);
    } catch (const std::exception& e) {
        return common::utils::ToAosError(e);
    }

    return ErrorEnum::eNone;
}

Error CurrentNodeHandler::UnsubscribeListener(iamclient::CurrentNodeInfoListenerItf& listener)
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Unsubscribe current node info changed listener";

    (void)mListeners.erase(&listener);

    return ErrorEnum::eNone;
}

Error CurrentNodeHandler::SetState(NodeState state) // NOSONAR cpp:S1238 - interface signature
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Set current node state" << Log::Field("nodeID", mNodeInfo.mNodeID) << Log::Field("state", state);

    if (mNodeInfo.mState == state) {
        LOG_DBG() << "Node is already in the requested state" << Log::Field("state", state);

        return ErrorEnum::eNone;
    }

    if (auto err = mNodeStateStorage.Store(state); !err.IsNone()) {
        LOG_ERR() << "Failed to store node state" << Log::Field("state", state) << Log::Field(err);

        return err;
    }

    mNodeInfo.mState = state;
    mNodeInfo.mError = ErrorEnum::eNone;

    NotifyNodeInfoChanged();

    return ErrorEnum::eNone;
}

Error CurrentNodeHandler::SetConnected(bool isConnected)
{
    std::lock_guard lock {mMutex};

    LOG_DBG() << "Set current node connected" << Log::Field("nodeID", mNodeInfo.mNodeID)
              << Log::Field("connected", isConnected);

    if (mNodeInfo.mIsConnected == isConnected) {
        LOG_DBG() << "Node is already in the requested connected state" << Log::Field("isConnected", isConnected);

        return ErrorEnum::eNone;
    }

    mNodeInfo.mIsConnected = isConnected;

    NotifyNodeInfoChanged();

    return ErrorEnum::eNone;
}

/***********************************************************************************************************************
 * Private
 **********************************************************************************************************************/

Error CurrentNodeHandler::InitCPUInfo(const iam::config::NodeInfoConfig& config)
{
    if (auto err = utils::GetCPUInfo(config.mCPUInfoPath, mNodeInfo.mCPUs); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    for (auto& cpu : mNodeInfo.mCPUs) {
        if (config.mArchitecture.has_value()) {
            if (auto err = cpu.mArchInfo.mArchitecture.Assign(config.mArchitecture->c_str()); !err.IsNone()) {
                return AOS_ERROR_WRAP(err);
            }
        }

        if (config.mArchitectureVariant.has_value()) {
            cpu.mArchInfo.mVariant.EmplaceValue();

            if (auto err = cpu.mArchInfo.mVariant->Assign(config.mArchitectureVariant->c_str()); !err.IsNone()) {
                return AOS_ERROR_WRAP(err);
            }
        }
    }

    return ErrorEnum::eNone;
}

Error CurrentNodeHandler::InitOSInfo(const iam::config::NodeInfoConfig& config)
{
    if (config.mOS.has_value()) {
        if (auto err = mNodeInfo.mOSInfo.mOS.Assign(config.mOS->c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    if (config.mOSVersion.has_value()) {
        mNodeInfo.mOSInfo.mVersion.EmplaceValue();

        if (auto err = mNodeInfo.mOSInfo.mVersion->Assign(config.mOSVersion->c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    return ErrorEnum::eNone;
}

Error CurrentNodeHandler::InitAtrributesInfo(const iam::config::NodeInfoConfig& config)
{
    for (const auto& [name, value] : config.mAttrs) {
        if (auto err = mNodeInfo.mAttrs.PushBack(NodeAttribute {name.c_str(), value.c_str()}); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }
    }

    return ErrorEnum::eNone;
}

Error CurrentNodeHandler::InitPartitionInfo(const iam::config::NodeInfoConfig& config)
{
    for (const auto& partition : config.mPartitions) {
        if (auto err = mNodeInfo.mPartitions.EmplaceBack(); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        PartitionInfo& partitionInfo = mNodeInfo.mPartitions.Back();

        if (auto err = partitionInfo.mName.Assign(partition.mName.c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        if (auto err = partitionInfo.mPath.Assign(partition.mPath.c_str()); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        Error err;

        // cppcheck-suppress unusedScopedObject
        Tie(partitionInfo.mTotalSize, err) = utils::GetMountFSTotalSize(partition.mPath);
        if (!err.IsNone()) {
            LOG_WRN() << "Failed to get total size for partition" << Log::Field("path", partition.mPath.c_str())
                      << Log::Field(err);
        }

        for (const auto& type : partition.mTypes) {
            if (err = partitionInfo.mTypes.EmplaceBack(type.c_str()); !err.IsNone()) {
                return AOS_ERROR_WRAP(err);
            }
        }
    }

    return ErrorEnum::eNone;
}

void CurrentNodeHandler::NotifyNodeInfoChanged() const
{
    for (auto listener : mListeners) {
        LOG_DBG() << "Notify node info changed listeners" << Log::Field("nodeID", mNodeInfo.mNodeID)
                  << Log::Field("state", mNodeInfo.mState);

        listener->OnCurrentNodeInfoChanged(mNodeInfo);
    }
}

} // namespace aos::iam::currentnode
