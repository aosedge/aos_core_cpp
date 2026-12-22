/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_COMMON_NETWORK_NAMESPACEMANAGER_HPP_
#define AOS_COMMON_NETWORK_NAMESPACEMANAGER_HPP_

#include <filesystem>
#include <string>

#include <core/sm/networkmanager/itf/interfacemanager.hpp>
#include <core/sm/networkmanager/itf/namespacemanager.hpp>

namespace aos::common::network {

/**
 * Namespace manager.
 */
class NamespaceManager : public sm::networkmanager::NamespaceManagerItf {
public:
    /**
     * Constructor.
     *
     * @param netNSDir directory where network namespaces are mounted.
     */
    explicit NamespaceManager(const std::string& netNSDir = cDefaultNetNSDir)
        : mNetNSDir(netNSDir)
    {
    }

    /**
     * Initializes namespace manager.
     *
     * @param netIf network interface manager.
     * @return Error.
     */
    Error Init(sm::networkmanager::InterfaceManagerItf& netIf);

    /**
     * Creates network namespace.
     * @param ns namespace name.
     * @return Error.
     */
    Error CreateNetworkNamespace(const String& ns) override;

    /**
     * Checks whether network namespace exists on the system.
     *
     * @param ns namespace name.
     * @return RetWithError<bool>.
     */
    RetWithError<bool> IsNetworkNamespaceExist(const String& ns) const override;

    /**
     * Returns network namespace path.
     *
     * @param ns namespace name.
     * @return RetWithError<StaticString<cFilePathLen>>.
     */
    RetWithError<StaticString<cFilePathLen>> GetNetworkNamespacePath(const String& ns) const override;

    /**
     * Deletes network namespace.
     *
     * @param ns namespace name.
     * @return Error.
     */
    Error DeleteNetworkNamespace(const String& ns) override;

private:
    static constexpr auto cDefaultNetNSDir = "/run/netns";
    static constexpr auto cNSLen           = 64;
    static constexpr auto cNSPathFormat    = "/proc/%d/task/%d/ns/net";

    std::filesystem::path                    mNetNSDir;
    sm::networkmanager::InterfaceManagerItf* mNetIf = nullptr;
};

} // namespace aos::common::network

#endif
