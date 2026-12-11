/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_IAM_CURRENTNODE_NODESTATESTORAGE_HPP_
#define AOS_IAM_CURRENTNODE_NODESTATESTORAGE_HPP_

#include <string>

#include <core/common/types/common.hpp>
#include <core/iam/certhandler/itf/hsmdatastorage.hpp>

namespace aos::iam::currentnode {

/**
 * Stores the node state in the HSM and keeps the unprovisioned marker file for systemd in sync with it.
 *
 * The state is stored as an HSM data object in the token of the given certificate storage. No state object means
 * unprovisioned. The marker file exists only in the unprovisioned state, but it is not the source of the state: a
 * mismatch between the marker file and the state object is reported as an error.
 */
class NodeStateStorage {
public:
    /**
     * Initializes node state storage.
     *
     * @param hsmDataStorage HSM data storage.
     * @param storageID certificate storage ID which token keeps the state object.
     * @param markerPath unprovisioned marker file path.
     * @return Error.
     */
    Error Init(
        certhandler::HSMDataStorageItf& hsmDataStorage, const std::string& storageID, const std::string& markerPath);

    /**
     * Loads the stored node state and checks it against the unprovisioned marker file.
     *
     * @return RetWithError<NodeState>: error if the state can't be read or doesn't match the marker file.
     */
    RetWithError<NodeState> Load();

    /**
     * Stores node state.
     *
     * Unprovisioned: creates the marker file first, then removes the state object. Other states: stores the state
     * object first, then removes the marker file.
     *
     * @param state node state.
     * @return Error.
     */
    Error Store(NodeState state);

private:
    static constexpr auto cNodeStateLabel = "nodestate";
    static constexpr auto cNodeStateLen   = 32;

    RetWithError<bool> IsMarkerExist() const;
    Error              CreateMarker() const;
    Error              RemoveMarker() const;
    Error              SyncMarkerDir() const;

    certhandler::HSMDataStorageItf* mHSMDataStorage {};
    std::string                     mStorageID;
    std::string                     mMarkerPath;
};

} // namespace aos::iam::currentnode

#endif
