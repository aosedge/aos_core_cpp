/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_SM_LAUNCHER_RUNTIMES_UTILS_UTILS_HPP_
#define AOS_SM_LAUNCHER_RUNTIMES_UTILS_UTILS_HPP_

#include <string>

#include <core/common/types/common.hpp>

namespace aos::sm::launcher::utils {

/**
 * Creates runtime info.
 *
 * @param runtimeType runtime type.
 * @param nodeInfo node info.
 * @param maxInstances max number of instances.
 * @param[out] runtimeInfo runtime info.
 * @return Error.
 */
Error CreateRuntimeInfo(
    const std::string& runtimeType, const NodeInfo& nodeInfo, size_t maxInstances, RuntimeInfo& runtimeInfo);

/**
 * Returns version from the first line of version file: VERSION="<version>".
 *
 * Whitespace around the key, the separator and the value is ignored. The version may be enclosed in a pair of double
 * or single quotes and must be a valid semantic version. Any other first line is an invalid format.
 *
 * @param versionFilePath version file path.
 * @return RetWithError<StaticString<cVersionLen>>.
 */
RetWithError<StaticString<cVersionLen>> GetCurrentVersion(const std::string& versionFilePath);

} // namespace aos::sm::launcher::utils

#endif
