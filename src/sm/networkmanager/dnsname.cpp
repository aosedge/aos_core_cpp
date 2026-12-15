/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <filesystem>
#include <fstream>
#include <set>
#include <system_error>

#include <Poco/Exception.h>
#include <Poco/NumberParser.h>
#include <Poco/String.h>

#include <core/common/tools/logger.hpp>
#include <core/common/tools/memory.hpp>

#include "dnsname.hpp"

namespace aos::sm::networkmanager {

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

Error DNSName::Init(const std::string& dnsStoragePath, aos::common::process::ProcessSpawnerItf& spawner)
{
    LOG_DBG() << "Init DNS name" << Log::Field("storagePath", dnsStoragePath.c_str());

    mDNSStoragePath = dnsStoragePath;
    mSpawner        = &spawner;

    return ErrorEnum::eNone;
}

Error DNSName::RemoveOrphans(const Array<StaticString<cIDLen>>& knownNetworkIDs)
{
    LOG_DBG() << "Remove orphan DNS servers";

    if (!std::filesystem::exists(mDNSStoragePath)) {
        return ErrorEnum::eNone;
    }

    std::set<std::string, std::less<>> known;

    for (const auto& id : knownNetworkIDs) {
        (void)known.emplace(id.CStr());
    }

    // Held for the whole scan: CreateServer() takes it to add its entry before it creates the storage dir, so a server
    // created meanwhile is either in the known set or its dir is not there yet. Runs once at start, so holding it
    // while orphans are killed delays nothing.
    std::lock_guard lock {mMutex};

    // Servers this factory runs are never orphans.
    for (const auto& [nid, _] : mServers) {
        (void)known.emplace(nid);
    }

    std::error_code ec;

    for (const auto& entry : std::filesystem::directory_iterator(mDNSStoragePath, ec)) {
        if (!entry.is_directory()) {
            continue;
        }

        const auto nid = entry.path().filename().string();

        if (known.count(nid) != 0) {
            continue;
        }

        LOG_WRN() << "Reap orphan DNS server" << Log::Field("networkID", nid.c_str());

        const auto storageDir = entry.path().string();

        if (auto [pid, err] = ReadPidFile(storageDir); err.IsNone()) {
            if (auto kerr = mSpawner->Kill(pid); !kerr.IsNone()) {
                LOG_ERR() << "Failed to kill orphan dnsmasq" << Log::Field("networkID", nid.c_str())
                          << Log::Field(kerr);
            }
        }

        WipeStorageDir(storageDir);
    }

    if (ec) {
        LOG_ERR() << "Failed to iterate DNS storage path" << Log::Field("err", ec.message().c_str());
    }

    return ErrorEnum::eNone;
}

RetWithError<DNSServerItf*> DNSName::CreateServer(const String& networkID, const DNSServerParams& params)
{
    const std::string nidStr = networkID.CStr();

    LOG_DBG() << "Create DNS server" << Log::Field("networkID", networkID) << Log::Field("bridgeIP", params.mBridgeIP)
              << Log::Field("bridgeIfName", params.mBridgeIfName);

    while (true) {
        auto entry = GetOrAddEntry(nidStr);

        // Held until the server is in the entry: a concurrent call for the same network must get this server, not
        // spawn another dnsmasq.
        std::lock_guard entryLock {entry->mMutex};

        // RemoveServer() dropped the entry while this call waited for it: retry with a fresh one.
        if (!IsCurrentEntry(nidStr, entry)) {
            continue;
        }

        if (entry->mServer) {
            return {entry->mServer.get(), ErrorEnum::eNone};
        }

        auto result = StartServer(nidStr, params, *entry);
        if (!result.mError.IsNone()) {
            // Callers waiting for this entry see it is gone and retry with a fresh one.
            EraseEntry(nidStr);
        }

        return result;
    }
}

Error DNSName::RemoveServer(const String& networkID)
{
    LOG_DBG() << "Remove DNS server" << Log::Field("networkID", networkID);

    const std::string nidStr = networkID.CStr();

    std::shared_ptr<Entry> entry;

    {
        std::lock_guard lock {mMutex};

        auto it = mServers.find(nidStr);
        if (it == mServers.end()) {
            return ErrorEnum::eNone;
        }

        entry = it->second;
    }

    // Waits for a CreateServer() of this network in progress. The entry stays in mServers until dnsmasq is killed and
    // its dir wiped, so a concurrent CreateServer() waits here instead of spawning into the dir being wiped.
    std::lock_guard entryLock {entry->mMutex};

    if (!IsCurrentEntry(nidStr, entry)) {
        return ErrorEnum::eNone;
    }

    Error err;

    if (entry->mServer) {
        const auto pid = entry->mPID;

        entry->mServer.reset();

        if (auto kerr = mSpawner->Kill(pid); !kerr.IsNone()) {
            LOG_ERR() << "Failed to kill dnsmasq" << Log::Field(kerr);
            err = AOS_ERROR_WRAP(kerr);
        }

        WipeStorageDir(StorageDirFor(nidStr));
    }

    EraseEntry(nidStr);

    return err;
}

/***********************************************************************************************************************
 * Private
 **********************************************************************************************************************/

std::shared_ptr<DNSName::Entry> DNSName::GetOrAddEntry(const std::string& networkID)
{
    std::lock_guard lock {mMutex};

    auto [it, _] = mServers.try_emplace(networkID, nullptr);
    if (!it->second) {
        it->second = std::make_shared<Entry>();
    }

    return it->second;
}

void DNSName::EraseEntry(const std::string& networkID)
{
    std::lock_guard lock {mMutex};

    (void)mServers.erase(networkID);
}

bool DNSName::IsCurrentEntry(const std::string& networkID, const std::shared_ptr<Entry>& entry)
{
    std::lock_guard lock {mMutex};

    auto it = mServers.find(networkID);

    return it != mServers.end() && it->second == entry;
}

RetWithError<DNSServerItf*> DNSName::StartServer(
    const std::string& networkID, const DNSServerParams& params, Entry& entry)
{
    const auto storageDir = StorageDirFor(networkID);

    if (auto err = EnsureStorageDir(storageDir); !err.IsNone()) {
        return {nullptr, err};
    }

    Poco::Process::PID pid {};

    auto [existingPID, readErr] = ReadPidFile(storageDir);

    if (readErr.IsNone() && mSpawner->IsAlive(existingPID) && IsDnsmasq(existingPID, storageDir)) {
        LOG_INF() << "Adopt running dnsmasq" << Log::Field("networkID", networkID.c_str())
                  << Log::Field("pid", existingPID);

        pid = existingPID;
    } else {
        auto [newPID, spawnErr] = mSpawner->Spawn(cDnsmasqBinary, BuildArgs(storageDir, params));
        if (!spawnErr.IsNone()) {
            WipeStorageDir(storageDir);

            return {nullptr, AOS_ERROR_WRAP(spawnErr)};
        }

        pid = newPID;
    }

    Error err;

    auto rollback = DeferRelease(&err, [this, pid, &storageDir](const Error* e) {
        if (e->IsNone()) {
            return;
        }

        if (auto kerr = mSpawner->Kill(pid); !kerr.IsNone()) {
            LOG_ERR() << "Failed to kill dnsmasq on rollback" << Log::Field(kerr);
        }

        WipeStorageDir(storageDir);
    });

    auto server = std::make_unique<DNSServer>();

    if (err = server->Init(networkID, storageDir, *mSpawner, pid); !err.IsNone()) {
        return {nullptr, err};
    }

    entry.mPID    = pid;
    entry.mServer = std::move(server);

    return {entry.mServer.get(), ErrorEnum::eNone};
}

std::string DNSName::StorageDirFor(const std::string& networkID) const
{
    return mDNSStoragePath + "/" + networkID;
}

Error DNSName::EnsureStorageDir(const std::string& dir) const
{
    std::error_code ec;

    (void)std::filesystem::create_directories(dir, ec);
    if (ec) {
        return Error(ErrorEnum::eRuntime, ec.message().c_str());
    }

    return ErrorEnum::eNone;
}

void DNSName::WipeStorageDir(const std::string& dir) const
{
    std::error_code ec;

    (void)std::filesystem::remove_all(dir, ec);
    if (ec) {
        LOG_ERR() << "Failed to wipe DNS storage dir" << Log::Field("dir", dir.c_str())
                  << Log::Field("err", ec.message().c_str());
    }
}

std::vector<std::string> DNSName::BuildArgs(const std::string& storageDir, const DNSServerParams& params) const
{
    return {
        "--keep-in-foreground",
        "--no-hosts",
        "--no-resolv",
        "--resolv-file=/etc/resolv.conf",
        "--bind-interfaces",
        std::string("--interface=") + params.mBridgeIfName.CStr(),
        std::string("--listen-address=") + params.mBridgeIP.CStr(),
        "--addn-hosts=" + storageDir + "/" + cHostsFileName,
        "--pid-file=" + storageDir + "/" + cPidFileName,
        "--conf-file=/dev/null",
    };
}

bool DNSName::IsDnsmasq(Poco::Process::PID pid, const std::string& storageDir) const
{
    auto [cmdline, err] = mSpawner->GetCmdLine(pid);
    if (!err.IsNone()) {
        return false;
    }

    const auto marker = std::string("--pid-file=") + storageDir + "/" + cPidFileName;

    return cmdline.find(marker) != std::string::npos;
}

RetWithError<Poco::Process::PID> DNSName::ReadPidFile(const std::string& storageDir) const
{
    const auto path = storageDir + "/" + cPidFileName;

    std::ifstream file(path);
    if (!file.is_open()) {
        return {0, Error(ErrorEnum::eNotFound, "pidfile not found")};
    }

    std::string content;
    (void)std::getline(file, content);
    (void)Poco::trimInPlace(content);

    if (content.empty()) {
        return {0, Error(ErrorEnum::eNotFound, "pidfile is empty")};
    }

    try {
        return {static_cast<Poco::Process::PID>(Poco::NumberParser::parse(content)), ErrorEnum::eNone};
    } catch (const Poco::Exception&) {
        return {0, Error(ErrorEnum::eInvalidArgument, "invalid pidfile content")};
    }
}

} // namespace aos::sm::networkmanager
