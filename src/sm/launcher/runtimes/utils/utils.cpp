/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fstream>

#include <Poco/String.h>
#include <Poco/StringTokenizer.h>

#include <common/utils/utils.hpp>

#include "utils.hpp"

namespace aos::sm::launcher::utils {

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

Error CreateRuntimeInfo(
    const std::string& runtimeType, const NodeInfo& nodeInfo, size_t maxInstances, RuntimeInfo& runtimeInfo)
{
    const auto runtimeID = std::string(runtimeType).append("-").append(nodeInfo.mNodeID.CStr());

    if (auto err = runtimeInfo.mRuntimeID.Assign(common::utils::NameUUID(runtimeID).c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    if (auto err = runtimeInfo.mRuntimeType.Assign(runtimeType.c_str()); !err.IsNone()) {
        return AOS_ERROR_WRAP(err);
    }

    runtimeInfo.mOSInfo = nodeInfo.mOSInfo;

    if (nodeInfo.mCPUs.IsEmpty()) {
        return AOS_ERROR_WRAP(Error(ErrorEnum::eInvalidArgument, "can't define runtime arch info"));
    }

    runtimeInfo.mArchInfo     = nodeInfo.mCPUs[0].mArchInfo;
    runtimeInfo.mMaxInstances = maxInstances;

    return ErrorEnum::eNone;
}

RetWithError<StaticString<cVersionLen>> GetCurrentVersion(const std::string& versionFilePath)
{
    std::ifstream versionFile(versionFilePath); // NOSONAR
    if (!versionFile.is_open()) {
        return {{}, Error(ErrorEnum::eNotFound, "version file not found")};
    }

    std::string versionFileContent;
    (void)std::getline(versionFile, versionFileContent);

    const Poco::StringTokenizer tokenizer(versionFileContent, "=", Poco::StringTokenizer::TOK_TRIM);

    if (tokenizer.count() != 2 || tokenizer[0] != "VERSION") {
        return {{}, Error(ErrorEnum::eInvalidArgument, "invalid version file format")};
    }

    std::string version = tokenizer[1];
    (void)Poco::removeInPlace(version, '"');

    StaticString<cVersionLen> versionStr;

    if (auto err = versionStr.Assign(version.c_str()); !err.IsNone()) {
        return {{}, AOS_ERROR_WRAP(err)};
    }

    return versionStr;
}

} // namespace aos::sm::launcher::utils
