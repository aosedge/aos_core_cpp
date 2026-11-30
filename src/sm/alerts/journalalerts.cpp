/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <Poco/RegularExpression.h>

#include <core/common/tools/logger.hpp>

#include <common/utils/exception.hpp>

#include "journalalerts.hpp"

namespace aos::sm::alerts {

/***********************************************************************************************************************
 * Statics
 **********************************************************************************************************************/

const std::unordered_map<std::string, CoreComponentType::Enum>
    JournalAlerts::cCoreComponentServices /* NOSONAR cpp:M23_388 */ = {
        {"aos-cm.service", CoreComponentType::Enum::eCM},
        {"aos-sm.service", CoreComponentType::Enum::eSM},
        {"aos-iam.service", CoreComponentType::Enum::eIAM},
};

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

Error JournalAlerts::Init(
    const common::config::JournalAlerts& config, StorageItf& storage, aos::alerts::SenderItf& sender)
{
    LOG_DBG() << "Init journal alerts";

    mConfig  = config;
    mStorage = &storage;
    mSender  = &sender;

    for (const auto& filter : config.mFilter) {
        if (filter.empty()) {
            LOG_WRN() << "Filter value has an empty string";
            continue;
        }

        // Keep strings instead of precompiled regex because,
        // Poco::RegularExpression suppresses copy/move semantic, consequently they are not supported by stl containers.
        (void)mAlertFilters.emplace_back(filter);
    }

    return ErrorEnum::eNone;
}

Error JournalAlerts::Start()
{
    LOG_DBG() << "Start journal alerts";

    try {
        SetupJournal();
    } catch (const std::exception& e) {
        return AOS_ERROR_WRAP(common::utils::ToAosError(e));
    }

    mStopped       = false;
    mMonitorThread = std::thread(&JournalAlerts::MonitorJournal, this);

    // Start cursor persist thread.
    Poco::TimerCallback callback(*this, &JournalAlerts::OnTimer);

    mCursorSaveTimer.setStartInterval(cCursorSavePeriod);
    mCursorSaveTimer.setPeriodicInterval(cCursorSavePeriod);
    mCursorSaveTimer.start(callback);

    return ErrorEnum::eNone;
}

Error JournalAlerts::Stop()
{
    try {
        {
            std::lock_guard lock {mMutex};

            if (mStopped) {
                return ErrorEnum::eNone;
            }

            LOG_DBG() << "Stop journal alerts";

            mStopped = true;

            mCursorSaveTimer.stop();
            mCondVar.notify_all();
        }

        if (mMonitorThread.joinable()) {
            mMonitorThread.join();
        }

        StoreCurrentCursor();

        mJournal.reset();
    } catch (const std::exception& e) {
        return AOS_ERROR_WRAP(common::utils::ToAosError(e));
    }

    return ErrorEnum::eNone;
}

std::shared_ptr<utils::JournalItf> JournalAlerts::CreateJournal()
{
    return std::make_shared<utils::Journal>();
}

void JournalAlerts::SetupJournal()
{
    mJournal = CreateJournal();

    for (int priorityLevel = 0; priorityLevel <= mConfig.mSystemAlertPriority; ++priorityLevel) {
        mJournal->AddMatch("PRIORITY=" + std::to_string(priorityLevel));
    }

    mJournal->AddDisjunction();
    mJournal->AddMatch("_SYSTEMD_UNIT=init.scope");
    mJournal->SeekTail();

    std::ignore = mJournal->Previous();
    StaticString<cJournalCursorLen> cursor;

    auto err = mStorage->GetJournalCursor(cursor);
    AOS_ERROR_CHECK_AND_THROW(err, "get journal cursor failed");

    if (!cursor.IsEmpty()) {
        mJournal->SeekCursor(cursor.CStr());
        (void)mJournal->Next();
    }
}

// cppcheck-suppress constParameterCallback
void JournalAlerts::OnTimer(Poco::Timer& timer) // NOSONAR cpp:S995 - Poco timer callback signature
{
    (void)timer;

    try {
        std::lock_guard lock {mMutex};

        StoreCurrentCursor();
    } catch (const std::exception& e) {
        LOG_WRN() << "Store cursor failed: err=" << AOS_ERROR_WRAP(common::utils::ToAosError(e));
    }
}

void JournalAlerts::StoreCurrentCursor()
{
    if (!mJournal) {
        return;
    }

    auto newCursor = mJournal->GetCursor();
    if (newCursor == mCursor) {
        return;
    }

    auto err = mStorage->SetJournalCursor(newCursor.c_str());
    AOS_ERROR_CHECK_AND_THROW(err, "set journal cursor failed");

    mCursor = newCursor;
}

void JournalAlerts::MonitorJournal()
{
    static constexpr auto cMaxWaitJournalTimeout = 10 * cWaitJournalTimeout;
    auto                  journalWaitTimeout     = cWaitJournalTimeout;

    while (true) {
        std::unique_lock lock {mMutex};

        try {
            const auto waitTimeout = std::chrono::duration_cast<std::chrono::microseconds>(journalWaitTimeout);
            const auto remaining   = mJournal->Wait(waitTimeout);

            if (auto stopped = mCondVar.wait_for(lock, remaining, [this] { return mStopped; }); stopped) {
                return;
            }

            ProcessJournal();
            journalWaitTimeout = cWaitJournalTimeout;
        } catch (const std::exception& e) {
            LOG_WRN() << "Journal process error: err=" << AOS_ERROR_WRAP(common::utils::ToAosError(e));

            RecoverJournalError();
            journalWaitTimeout = std::min(journalWaitTimeout * 2, cMaxWaitJournalTimeout);
        }
    }
}

void JournalAlerts::ProcessJournal()
{
    while (true) {
        if (!mJournal->Next()) {
            // get cursor to ensure the journal ctx is valid.
            std::ignore = mJournal->GetCursor();

            return;
        }

        auto entry = mJournal->GetEntry();
        auto unit  = entry.mSystemdUnit;

        if (ShouldFilterOutAlert(entry.mMessage)) {
            continue;
        }

        if (entry.mSystemdUnit == "init.scope") {
            if (entry.mPriority > mConfig.mServiceAlertPriority) {
                continue;
            }

            unit = entry.mUnit.value_or("");
        }

        // with cgroup v2 logs from container do not contains _SYSTEMD_UNIT due to restrictions
        // that's why id should be extracted from _SYSTEMD_CGROUP
        // format: /system.slice/system-aos@service.slice/AOS_INSTANCE_ID
        if (unit.empty()) {

            // add prefix 'aos-service@' and postfix '.service'
            // to service uuid and get proper service object from DB
            unit = entry.mSystemdCGroup;
        }

        AlertVariant item;

        if (auto compAlert = GetCoreComponentAlert(entry, unit); compAlert.has_value()) {
            item.SetValue<CoreAlert>(*compAlert);

            if (auto err = mSender->SendAlert(item); !err.IsNone()) {
                LOG_ERR() << "Failed to send core alert" << Log::Field(err);
            }

            continue;
        }

        if (auto systemAlert = GetSystemAlert(entry); systemAlert.has_value()) {
            item.SetValue<SystemAlert>(*systemAlert);

            if (auto err = mSender->SendAlert(item); !err.IsNone()) {
                LOG_ERR() << "Failed to send system alert" << Log::Field(err);
            }
        }
    }
}

void JournalAlerts::RecoverJournalError()
{
    try {
        auto err = mStorage->SetJournalCursor("");
        AOS_ERROR_CHECK_AND_THROW(err, "get journal cursor failed");

        mJournal.reset();
        SetupJournal();
    } catch (const std::exception& e) {
        LOG_ERR() << "Journal monitor recovery failed: err=" << AOS_ERROR_WRAP(common::utils::ToAosError(e));
    }
}

bool JournalAlerts::ShouldFilterOutAlert(const std::string& msg) const
{
    return std::any_of(mAlertFilters.begin(), mAlertFilters.end(), [&msg](const std::string& filter) {
        auto                           regex = Poco::RegularExpression(filter);
        Poco::RegularExpression::Match match;

        return regex.match(msg, match);
    });
}

std::optional<CoreAlert> JournalAlerts::GetCoreComponentAlert(const utils::JournalEntry& entry, const std::string& unit)
{
    auto it = std::find_if(cCoreComponentServices.begin(), cCoreComponentServices.end(),
        [&unit](const auto& it) { return unit.find(it.first) != std::string::npos; });
    if (it == cCoreComponentServices.end()) {
        return std::nullopt;
    }

    CoreAlert alert;

    alert.mTimestamp     = entry.mRealTime;
    alert.mCoreComponent = it->second;

    WriteAlertMsg(entry.mMessage, alert.mMessage);

    return alert;
}

std::optional<SystemAlert> JournalAlerts::GetSystemAlert(const utils::JournalEntry& entry)
{
    SystemAlert alert;

    alert.mTimestamp = entry.mRealTime;

    WriteAlertMsg(entry.mMessage, alert.mMessage);

    return alert;
}

void JournalAlerts::WriteAlertMsg(const std::string& src, String& dst) // NOSONAR cpp:S6009 - needs null-terminated
{
    dst = src.substr(0, dst.MaxSize() - 1).c_str();
}

} // namespace aos::sm::alerts
