/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_SM_LAUNCHER_RUNTIMES_UTILS_KERNELBOOTIDPROVIDER_HPP_
#define AOS_SM_LAUNCHER_RUNTIMES_UTILS_KERNELBOOTIDPROVIDER_HPP_

#include <string>

#include "itf/bootidprovider.hpp"

namespace aos::sm::launcher::utils {

/**
 * Kernel boot ID provider.
 */
class KernelBootIDProvider : public BootIDProviderItf {
public:
    /**
     * Kernel boot ID file path.
     */
    static constexpr auto cBootIDPath = "/proc/sys/kernel/random/boot_id";

    /**
     * Creates boot ID provider.
     *
     * @param path boot ID file path.
     */
    explicit KernelBootIDProvider(std::string path = cBootIDPath);

    /**
     * Returns ID of the current boot.
     *
     * @return RetWithError<std::string>.
     */
    RetWithError<std::string> GetBootID() const override;

private:
    std::string mPath;
};

} // namespace aos::sm::launcher::utils

#endif
