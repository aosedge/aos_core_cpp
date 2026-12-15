/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AOS_SM_NETWORKMANAGER_DNSNAME_HPP_
#define AOS_SM_NETWORKMANAGER_DNSNAME_HPP_

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <Poco/Process.h>

#include <core/common/tools/noncopyable.hpp>
#include <core/sm/networkmanager/itf/dnsname.hpp>

#include <common/process/itf/processspawner.hpp>

#include "dnsserver.hpp"

namespace aos::sm::networkmanager {

/**
 * DNS name factory: owns one dnsmasq process per network. Thread-safe: instances on the same network start in
 * parallel and may create its server at the same time. Each network has its own lock, so a slow spawn or kill of
 * one network's dnsmasq does not delay the others.
 */
class DNSName : public DNSNameItf, private NonCopyable {
public:
    /**
     * Initializes the factory.
     *
     * @param dnsStoragePath per-SM DNS root.
     * @param spawner process spawner.
     * @return Error.
     */
    Error Init(const std::string& dnsStoragePath, aos::common::process::ProcessSpawnerItf& spawner);

    /**
     * Reaps DNS servers whose networkID is not in the known set.
     *
     * @param knownNetworkIDs networkIDs still present in storage.
     * @return Error.
     */
    Error RemoveOrphans(const Array<StaticString<cIDLen>>& knownNetworkIDs) override;

    /**
     * Creates or adopts the DNS server for a network.
     *
     * @param networkID network id.
     * @param params per-network DNS configuration.
     * @return RetWithError<DNSServerItf*>.
     */
    RetWithError<DNSServerItf*> CreateServer(const String& networkID, const DNSServerParams& params) override;

    /**
     * Tears down the DNS server for a network. The handle CreateServer() returned for it is invalid afterwards: the
     * caller must ensure nothing uses it anymore.
     *
     * @param networkID network id.
     * @return Error.
     */
    Error RemoveServer(const String& networkID) override;

private:
    static constexpr auto cDnsmasqBinary = "dnsmasq";
    static constexpr auto cPidFileName   = "pidfile";
    static constexpr auto cHostsFileName = "addnhosts";

    struct Entry {
        std::mutex                 mMutex;
        Poco::Process::PID         mPID {};
        std::unique_ptr<DNSServer> mServer;
    };

    std::shared_ptr<Entry>      GetOrAddEntry(const std::string& networkID);
    void                        EraseEntry(const std::string& networkID);
    bool                        IsCurrentEntry(const std::string& networkID, const std::shared_ptr<Entry>& entry);
    RetWithError<DNSServerItf*> StartServer(const std::string& networkID, const DNSServerParams& params, Entry& entry);

    std::string                      StorageDirFor(const std::string& networkID) const;
    Error                            EnsureStorageDir(const std::string& dir) const;
    void                             WipeStorageDir(const std::string& dir) const;
    std::vector<std::string>         BuildArgs(const std::string& storageDir, const DNSServerParams& params) const;
    RetWithError<Poco::Process::PID> ReadPidFile(const std::string& storageDir) const;
    bool                             IsDnsmasq(Poco::Process::PID pid, const std::string& storageDir) const;

    std::string                                                mDNSStoragePath;
    aos::common::process::ProcessSpawnerItf*                   mSpawner {};
    std::map<std::string, std::shared_ptr<Entry>, std::less<>> mServers;
    // Guards mServers only, never held while a network's dnsmasq is spawned or killed, except by RemoveOrphans() at
    // start. Taken after an entry's mutex, never before it.
    std::mutex mMutex;
};

} // namespace aos::sm::networkmanager

#endif
