/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <utility>

#include <Poco/String.h>

#include <common/utils/filesystem.hpp>

#include "kernelbootidprovider.hpp"

namespace aos::sm::launcher::utils {

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

KernelBootIDProvider::KernelBootIDProvider(std::string path)
    : mPath(std::move(path))
{
}

RetWithError<std::string> KernelBootIDProvider::GetBootID() const
{
    auto [content, err] = common::utils::ReadFile(mPath);
    if (!err.IsNone()) {
        return {"", AOS_ERROR_WRAP(err)};
    }

    auto bootID = Poco::trim(content);
    if (bootID.empty()) {
        return {"", AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "empty boot ID"))};
    }

    return bootID;
}

} // namespace aos::sm::launcher::utils
