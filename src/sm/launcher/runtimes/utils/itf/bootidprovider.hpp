/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_SM_LAUNCHER_RUNTIMES_UTILS_ITF_BOOTIDPROVIDER_HPP_
#define AOS_SM_LAUNCHER_RUNTIMES_UTILS_ITF_BOOTIDPROVIDER_HPP_

#include <string>

#include <core/common/tools/error.hpp>

namespace aos::sm::launcher::utils {

/**
 * Boot ID provider interface.
 */
class BootIDProviderItf {
public:
    /**
     * Destructor.
     */
    virtual ~BootIDProviderItf() = default;

    /**
     * Returns ID of the current boot.
     *
     * @return RetWithError<std::string>.
     */
    virtual RetWithError<std::string> GetBootID() const = 0;
};

} // namespace aos::sm::launcher::utils

#endif
