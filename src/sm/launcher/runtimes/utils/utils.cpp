/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fstream>
#include <string_view>

#include <Poco/String.h>

#include <core/common/tools/semver.hpp>

#include <common/utils/utils.hpp>

#include "utils.hpp"

namespace aos::sm::launcher::utils {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto cVersionKey    = "VERSION";
constexpr auto cVersionQuotes = "\"'";

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

bool IsQuoted(const std::string& value)
{
    return value.size() > 1 && std::string_view(cVersionQuotes).find(value.front()) != std::string_view::npos
        && value.back() == value.front();
}

} // namespace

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

    std::string line;
    (void)std::getline(versionFile, line);

    const auto separator = line.find('=');

    if (separator == std::string::npos || Poco::trim(line.substr(0, separator)) != cVersionKey) {
        return {{}, Error(ErrorEnum::eInvalidArgument, "invalid version file format")};
    }

    auto version = Poco::trim(line.substr(separator + 1));

    if (IsQuoted(version)) {
        version = version.substr(1, version.size() - 2);
    }

    StaticString<cVersionLen> versionStr;

    if (auto err = versionStr.Assign(version.c_str()); !err.IsNone()) {
        return {{}, AOS_ERROR_WRAP(err)};
    }

    if (auto err = semver::ValidateSemver(versionStr); !err.IsNone()) {
        return {{}, Error(ErrorEnum::eInvalidArgument, "invalid semantic version")};
    }

    return versionStr;
}

} // namespace aos::sm::launcher::utils
