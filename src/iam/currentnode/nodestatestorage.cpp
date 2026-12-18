/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <unistd.h>

#include <core/common/tools/logger.hpp>

#include "nodestatestorage.hpp"

namespace aos::iam::currentnode {

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

Error NodeStateStorage::Init(
    certhandler::HSMDataStorageItf& hsmDataStorage, const std::string& storageID, const std::string& markerPath)
{
    LOG_DBG() << "Init node state storage" << Log::Field("storageID", storageID.c_str())
              << Log::Field("markerPath", markerPath.c_str());

    mHSMDataStorage = &hsmDataStorage;
    mStorageID      = storageID;
    mMarkerPath     = markerPath;

    return ErrorEnum::eNone;
}

RetWithError<NodeState> NodeStateStorage::Load()
{
    auto [markerExists, err] = IsMarkerExist();
    if (!err.IsNone()) {
        return {NodeStateEnum::eError, err};
    }

    StaticString<cNodeStateLen> value;
    NodeState                   storedState;
    bool                        isStored = true;

    if (err = mHSMDataStorage->GetHSMData(mStorageID.c_str(), cNodeStateLabel, value); !err.IsNone()) {
        if (!err.Is(ErrorEnum::eNotFound)) {
            return {NodeStateEnum::eError, AOS_ERROR_WRAP(err)};
        }

        isStored = false;
    }

    if (isStored) {
        if (err = storedState.FromString(value); !err.IsNone()) {
            return {NodeStateEnum::eError, AOS_ERROR_WRAP(Error(err, "invalid stored node state"))};
        }

        if (storedState == NodeStateEnum::eUnprovisioned || storedState == NodeStateEnum::eError) {
            return {
                NodeStateEnum::eError, AOS_ERROR_WRAP(Error(ErrorEnum::eInvalidArgument, "invalid stored node state"))};
        }
    }

    LOG_DBG() << "Load node state" << Log::Field("isStored", isStored) << Log::Field("storedState", storedState)
              << Log::Field("markerExists", markerExists);

    if (!isStored && markerExists) {
        return NodeState(NodeStateEnum::eUnprovisioned);
    }

    if (isStored && !markerExists) {
        return storedState;
    }

    if (isStored) {
        return {NodeStateEnum::eError,
            AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "node state is stored but unprovisioned marker exists"))};
    }

    return {NodeStateEnum::eError,
        AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "node state is not stored but unprovisioned marker is missing"))};
}

Error NodeStateStorage::Store(NodeState state)
{
    LOG_DBG() << "Store node state" << Log::Field("state", state);

    if (state == NodeStateEnum::eError) {
        return AOS_ERROR_WRAP(Error(ErrorEnum::eInvalidArgument, "error state can't be stored"));
    }

    if (state == NodeStateEnum::eUnprovisioned) {
        // Create the marker first: if the state object removal fails or is interrupted, the node is reset anyway.
        if (auto err = CreateMarker(); !err.IsNone()) {
            return err;
        }

        if (auto err = mHSMDataStorage->RemoveHSMData(mStorageID.c_str(), cNodeStateLabel); !err.IsNone()) {
            return AOS_ERROR_WRAP(err);
        }

        return ErrorEnum::eNone;
    }

    // Store the state first: the marker is removed only when the state is stored.
    if (auto err = mHSMDataStorage->SetHSMData(mStorageID.c_str(), cNodeStateLabel, state.ToString()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = RemoveMarker(); !err.IsNone()) {
        return err;
    }

    return ErrorEnum::eNone;
}

/***********************************************************************************************************************
 * Private
 **********************************************************************************************************************/

RetWithError<bool> NodeStateStorage::IsMarkerExist() const
{
    std::error_code ec;

    auto exists = std::filesystem::exists(mMarkerPath, ec);
    if (ec) {
        return {false, AOS_ERROR_WRAP(Error(ec.value(), "can't check unprovisioned marker"))};
    }

    return exists;
}

Error NodeStateStorage::CreateMarker() const
{
    LOG_DBG() << "Create unprovisioned marker" << Log::Field("path", mMarkerPath.c_str());

    auto fd = open(mMarkerPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); // NOSONAR cppsecurity:S2083
    if (fd == -1) {
        return AOS_ERROR_WRAP(Error(errno, "can't create unprovisioned marker"));
    }

    Error err;

    if (fsync(fd) == -1) {
        err = AOS_ERROR_WRAP(Error(errno, "can't sync unprovisioned marker"));
    }

    (void)close(fd);

    if (!err.IsNone()) {
        return err;
    }

    return SyncMarkerDir();
}

Error NodeStateStorage::RemoveMarker() const
{
    if (unlink(mMarkerPath.c_str()) == -1) {
        if (errno == ENOENT) {
            return ErrorEnum::eNone;
        }

        return AOS_ERROR_WRAP(Error(errno, "can't remove unprovisioned marker"));
    }

    LOG_DBG() << "Unprovisioned marker removed" << Log::Field("path", mMarkerPath.c_str());

    return SyncMarkerDir();
}

Error NodeStateStorage::SyncMarkerDir() const
{
    auto dir = std::filesystem::path(mMarkerPath).parent_path();
    if (dir.empty()) {
        dir = ".";
    }

    auto fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd == -1) {
        return AOS_ERROR_WRAP(Error(errno, "can't open unprovisioned marker dir"));
    }

    Error err;

    if (fsync(fd) == -1) {
        err = AOS_ERROR_WRAP(Error(errno, "can't sync unprovisioned marker dir"));
    }

    (void)close(fd);

    return err;
}

} // namespace aos::iam::currentnode
