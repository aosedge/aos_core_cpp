/*
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>

#include <sm/networkmanager/trafficmonitor.hpp>

#include <core/sm/tests/mocks/storagemock.hpp>
#include <sm/tests/mocks/firewallbackendmock.hpp>

using namespace aos;
using namespace aos::sm::nftables;
using namespace aos::sm::networkmanager;
using namespace testing;

namespace {

// Returns the current time, but never from the last seconds of a minute. The traffic monitor compares the stored
// timestamp with its own current time, so the update that follows has to happen in the same minute (and hence in the
// same hour, day, month and year) as the returned time.
Time NowWithinPeriod()
{
    constexpr auto cBoundaryGuardSec = 55;

    for (;;) {
        const auto sinceEpoch = std::chrono::system_clock::now().time_since_epoch();
        const auto secOfMin   = std::chrono::duration_cast<std::chrono::seconds>(sinceEpoch).count() % 60;

        if (secOfMin < cBoundaryGuardSec) {
            return Time::Now();
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

constexpr auto cTable          = "aos-traffic";
constexpr auto cForwardChain   = "forward";
constexpr auto cInputChain     = "input";
constexpr auto cOutputChain    = "output";
constexpr auto cInSystemChain  = "in_system";
constexpr auto cOutSystemChain = "out_system";

FWListedRule MakeCounterRule(uint64_t bytes, FWRuleHandle handle = 1)
{
    FWListedRule r {};

    r.mRule.mCounter = true;
    r.mRule.mAction  = FWActionEnum::eAccept;
    r.mBytes         = bytes;
    r.mHandle        = handle;

    return r;
}

MATCHER_P(JumpTo, target, "")
{
    return arg.mAction == FWActionEnum::eJump && arg.mJumpTarget == target;
}

} // namespace

class TrafficMonitorTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        tests::utils::InitLog();

        mStorage = std::make_unique<NiceMock<StorageMock>>();
        mBackend = std::make_unique<NiceMock<MockFWBackend>>();
        mMonitor = std::make_unique<TrafficMonitor>();
    }

    void TearDown() override
    {
        EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(MakeTxn())));

        EXPECT_EQ(mMonitor->Stop(), ErrorEnum::eNone);
    }

    std::unique_ptr<NiceMock<MockFWTxn>> MakeTxn()
    {
        auto txn = std::make_unique<NiceMock<MockFWTxn>>();

        ON_CALL(*txn, Commit()).WillByDefault(Return(ErrorEnum::eNone));

        return txn;
    }

    void ExpectInit()
    {
        EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(MakeTxn()))).WillOnce(Return(ByMove(MakeTxn())));

        EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(cInSystemChain), _, _))
            .WillOnce(Return(ErrorEnum::eNotFound));
        EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(cOutSystemChain), _, _))
            .WillOnce(Return(ErrorEnum::eNotFound));
    }

    // Helpers for tests driving the periodic update. The timer is started with a minimal period and the tests wait
    // on condition variable events produced by the mocks, never on wall-clock delays.

    void Record(const std::string& op)
    {
        std::lock_guard lock {mObsMutex};

        mOps.push_back(op);
        mObsCV.notify_all();
    }

    size_t CountOps(const std::string& op)
    {
        std::lock_guard lock {mObsMutex};

        return static_cast<size_t>(std::count(mOps.begin(), mOps.end(), op));
    }

    bool WaitUntil(const std::function<bool()>& predicate)
    {
        std::unique_lock lock {mObsMutex};

        return mObsCV.wait_for(lock, std::chrono::seconds(10), predicate);
    }

    bool WaitForOps(const std::string& op, size_t count)
    {
        return WaitUntil([&] { return std::count(mOps.begin(), mOps.end(), op) >= static_cast<long>(count); });
    }

    bool WaitForStores(const std::string& chain, size_t count)
    {
        return WaitUntil([&] { return mStoreCount[chain] >= count; });
    }

    std::unique_ptr<NiceMock<MockFWTxn>> MakeRecordingTxn()
    {
        auto txn = std::make_unique<NiceMock<MockFWTxn>>();

        ON_CALL(*txn, FlushChain(_, _)).WillByDefault([this](const std::string&, const std::string& chain) {
            Record("flush:" + chain);
        });

        ON_CALL(*txn, AddRule(_, _, _))
            .WillByDefault([this](const std::string&, const std::string& chain, const FWRule& rule) {
                if (mFailAddRule && chain == cFailChain) {
                    return Error(ErrorEnum::eFailed);
                }

                Record("rule:" + chain + ":" + (rule.mAction == FWActionEnum::eDrop ? "drop" : "other"));

                return Error(ErrorEnum::eNone);
            });

        ON_CALL(*txn, Commit()).WillByDefault([this]() {
            Record("commit");

            return mFailCommit ? Error(ErrorEnum::eFailed) : Error(ErrorEnum::eNone);
        });

        return txn;
    }

    // Prepares mocks so that all backend/storage interactions of the periodic update are recorded.
    void SetupUpdateMocks()
    {
        ON_CALL(*mBackend, NewTxn()).WillByDefault([this]() -> std::unique_ptr<FWTxnItf> {
            return MakeRecordingTxn();
        });

        ON_CALL(*mBackend, ListChainRules(_, _, _))
            .WillByDefault([this](const std::string&, const std::string& chain, std::vector<FWListedRule>& rules) {
                if (mListFailChains.count(chain) != 0) {
                    return Error(ErrorEnum::eRuntime);
                }

                rules.clear();

                if (auto it = mBytes.find(chain); it != mBytes.end()) {
                    rules.push_back(MakeCounterRule(it->second));
                }

                return Error(ErrorEnum::eNone);
            });

        ON_CALL(*mStorage, GetTrafficMonitorData(_, _, _))
            .WillByDefault([this](const String& chain, Time& time, uint64_t& value) {
                if (auto it = mStored.find(chain.CStr()); it != mStored.end()) {
                    time  = it->second.first;
                    value = it->second.second;

                    return Error(ErrorEnum::eNone);
                }

                return Error(ErrorEnum::eNotFound);
            });

        ON_CALL(*mStorage, SetTrafficMonitorData(_, _, _))
            .WillByDefault([this](const String& chain, const Time&, uint64_t value) {
                std::lock_guard lock {mObsMutex};

                mFirstValue.emplace(chain.CStr(), value);
                ++mStoreCount[chain.CStr()];
                mObsCV.notify_all();

                return chain == String(mStoreFailChain.c_str()) ? Error(ErrorEnum::eFailed) : Error(ErrorEnum::eNone);
            });
    }

    // Runs the periodic update until the system input chain is stored and returns the first stored value.
    uint64_t RunFirstUpdate(TrafficPeriod period, const Time& lastUpdate)
    {
        SetupUpdateMocks();

        mStored[cInSystemChain] = {lastUpdate, 1000};
        mBytes[cInSystemChain]  = 50;

        EXPECT_EQ(mMonitor->Init(*mStorage, *mBackend, Time::cMilliseconds * 2), ErrorEnum::eNone);

        mMonitor->SetPeriod(period);

        EXPECT_EQ(mMonitor->Start(), ErrorEnum::eNone);
        EXPECT_TRUE(WaitForStores(cInSystemChain, 1));

        std::lock_guard lock {mObsMutex};

        return mFirstValue[cInSystemChain];
    }

    static constexpr auto cFailChain = "in_inst";

    std::unique_ptr<NiceMock<StorageMock>>   mStorage;
    std::unique_ptr<NiceMock<MockFWBackend>> mBackend;
    std::unique_ptr<TrafficMonitor>          mMonitor;

    std::mutex                                       mObsMutex;
    std::condition_variable                          mObsCV;
    std::vector<std::string>                         mOps;
    std::map<std::string, uint64_t>                  mFirstValue;
    std::map<std::string, size_t>                    mStoreCount;
    std::map<std::string, uint64_t>                  mBytes;
    std::map<std::string, std::pair<Time, uint64_t>> mStored;
    std::set<std::string>                            mListFailChains;
    std::string                                      mStoreFailChain;
    std::atomic<bool>                                mFailCommit {false};
    std::atomic<bool>                                mFailAddRule {false};
};

TEST_F(TrafficMonitorTest, Init)
{
    ExpectInit();

    EXPECT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, InitIgnoresMissingTrafficTable)
{
    auto staleTxn = std::make_unique<NiceMock<MockFWTxn>>();

    ON_CALL(*staleTxn, Commit()).WillByDefault(Return(Error(ErrorEnum::eNotFound)));

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(staleTxn)))).WillOnce(Return(ByMove(MakeTxn())));

    EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(cInSystemChain), _, _)).WillOnce(Return(ErrorEnum::eNotFound));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(cOutSystemChain), _, _)).WillOnce(Return(ErrorEnum::eNotFound));

    EXPECT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, StartInstanceMonitoring)
{
    ExpectInit();

    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    const std::string expectedInChain  = "in_test_instance";
    const std::string expectedOutChain = "out_test_instance";

    auto txn = MakeTxn();
    EXPECT_CALL(*txn, AddChain(_)).Times(2);
    EXPECT_CALL(*txn, AddRule(std::string(cTable), expectedInChain, _)).Times(AtLeast(1));
    EXPECT_CALL(*txn, AddRule(std::string(cTable), expectedOutChain, _)).Times(AtLeast(1));
    EXPECT_CALL(*txn, AddRule(std::string(cTable), std::string(cForwardChain), JumpTo(expectedInChain)));
    EXPECT_CALL(*txn, AddRule(std::string(cTable), std::string(cForwardChain), JumpTo(expectedOutChain)));

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(txn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(expectedInChain.c_str()), _, _))
        .WillOnce(Return(ErrorEnum::eNotFound));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(expectedOutChain.c_str()), _, _))
        .WillOnce(Return(ErrorEnum::eNotFound));

    EXPECT_EQ(mMonitor->StartInstanceMonitoring("test-instance", "192.168.1.100", 1000000, 500000), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, StopInstanceMonitoring)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    const std::string expectedInChain  = "in_test_instance";
    const std::string expectedOutChain = "out_test_instance";

    {
        auto txn = MakeTxn();
        EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(txn))));
        EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(expectedInChain.c_str()), _, _))
            .WillOnce(Return(ErrorEnum::eNotFound));
        EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(expectedOutChain.c_str()), _, _))
            .WillOnce(Return(ErrorEnum::eNotFound));

        ASSERT_EQ(
            mMonitor->StartInstanceMonitoring("test-instance", "192.168.1.100", 1000000, 500000), ErrorEnum::eNone);
    }

    std::vector<FWListedRule> forwardRules;
    FWListedRule              jumpIn = {};
    jumpIn.mRule.mAction             = FWActionEnum::eJump;
    jumpIn.mRule.mJumpTarget         = expectedInChain;
    jumpIn.mHandle                   = 10;
    FWListedRule jumpOut             = {};
    jumpOut.mRule.mAction            = FWActionEnum::eJump;
    jumpOut.mRule.mJumpTarget        = expectedOutChain;
    jumpOut.mHandle                  = 11;
    forwardRules                     = {jumpIn, jumpOut};

    auto txn = MakeTxn();
    EXPECT_CALL(*txn, DeleteRuleByHandle(std::string(cTable), std::string(cForwardChain), FWRuleHandle {10}));
    EXPECT_CALL(*txn, DeleteRuleByHandle(std::string(cTable), std::string(cForwardChain), FWRuleHandle {11}));
    EXPECT_CALL(*txn, FlushChain(std::string(cTable), expectedInChain));
    EXPECT_CALL(*txn, FlushChain(std::string(cTable), expectedOutChain));
    EXPECT_CALL(*txn, DeleteChain(std::string(cTable), expectedInChain));
    EXPECT_CALL(*txn, DeleteChain(std::string(cTable), expectedOutChain));

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), std::string(cForwardChain), _))
        .WillOnce(DoAll(SetArgReferee<2>(forwardRules), Return(ErrorEnum::eNone)));
    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(txn))));

    EXPECT_CALL(*mStorage, SetTrafficMonitorData(String(expectedInChain.c_str()), _, _))
        .WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mStorage, SetTrafficMonitorData(String(expectedOutChain.c_str()), _, _))
        .WillOnce(Return(ErrorEnum::eNone));

    EXPECT_EQ(mMonitor->StopInstanceMonitoring("test-instance"), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, BatchStagesInstancesIntoSingleCommit)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto txn = MakeTxn();
    EXPECT_CALL(*txn, AddChain(_)).Times(4);
    EXPECT_CALL(*txn, AddRule(std::string(cTable), std::string("in_inst1"), _)).Times(AtLeast(1));
    EXPECT_CALL(*txn, AddRule(std::string(cTable), std::string("out_inst1"), _)).Times(AtLeast(1));
    EXPECT_CALL(*txn, AddRule(std::string(cTable), std::string("in_inst2"), _)).Times(AtLeast(1));
    EXPECT_CALL(*txn, AddRule(std::string(cTable), std::string("out_inst2"), _)).Times(AtLeast(1));
    EXPECT_CALL(*txn, AddRule(std::string(cTable), std::string(cForwardChain), JumpTo(std::string("in_inst1"))));
    EXPECT_CALL(*txn, AddRule(std::string(cTable), std::string(cForwardChain), JumpTo(std::string("out_inst1"))));
    EXPECT_CALL(*txn, AddRule(std::string(cTable), std::string(cForwardChain), JumpTo(std::string("in_inst2"))));
    EXPECT_CALL(*txn, AddRule(std::string(cTable), std::string(cForwardChain), JumpTo(std::string("out_inst2"))));
    EXPECT_CALL(*txn, Commit()).Times(0);
    EXPECT_CALL(*txn, Commit(An<std::vector<FWListedRule>&>())).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(txn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    ASSERT_EQ(mMonitor->BeginBatch(), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StartInstanceMonitoring("inst1", "192.168.1.100", 0, 0), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StartInstanceMonitoring("inst2", "192.168.1.101", 0, 0), ErrorEnum::eNone);

    EXPECT_EQ(mMonitor->FlushBatch(), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, BatchStagesStopInstanceDeletes)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    const std::string inChain  = "in_test_instance";
    const std::string outChain = "out_test_instance";

    auto startTxn = MakeTxn();
    auto batchTxn = MakeTxn();

    auto* batchPtr = batchTxn.get();

    EXPECT_CALL(*mBackend, NewTxn())
        .WillOnce(Return(ByMove(std::move(startTxn))))
        .WillOnce(Return(ByMove(std::move(batchTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    ASSERT_EQ(mMonitor->StartInstanceMonitoring("test-instance", "192.168.1.100", 0, 0), ErrorEnum::eNone);

    std::vector<FWListedRule> forwardRules;
    forwardRules.push_back({{"", "", "", 0, 0, "", FWActionEnum::eJump, inChain}, FWRuleHandle {10}});
    forwardRules.push_back({{"", "", "", 0, 0, "", FWActionEnum::eJump, outChain}, FWRuleHandle {11}});

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), std::string(cForwardChain), _))
        .WillOnce(DoAll(SetArgReferee<2>(forwardRules), Return(ErrorEnum::eNone)));
    EXPECT_CALL(*batchPtr, DeleteRuleByHandle(std::string(cTable), std::string(cForwardChain), FWRuleHandle {10}));
    EXPECT_CALL(*batchPtr, DeleteRuleByHandle(std::string(cTable), std::string(cForwardChain), FWRuleHandle {11}));
    EXPECT_CALL(*batchPtr, FlushChain(std::string(cTable), inChain));
    EXPECT_CALL(*batchPtr, DeleteChain(std::string(cTable), inChain));
    EXPECT_CALL(*batchPtr, FlushChain(std::string(cTable), outChain));
    EXPECT_CALL(*batchPtr, DeleteChain(std::string(cTable), outChain));
    EXPECT_CALL(*batchPtr, Commit()).Times(0);
    EXPECT_CALL(*batchPtr, Commit(An<std::vector<FWListedRule>&>())).WillOnce(Return(ErrorEnum::eNone));

    ASSERT_EQ(mMonitor->BeginBatch(), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StopInstanceMonitoring("test-instance"), ErrorEnum::eNone);

    EXPECT_EQ(mMonitor->FlushBatch(), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, RevertDeletesFlushedHandlesAndClearsInstanceState)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    const std::string inChain  = "in_inst1";
    const std::string outChain = "out_inst1";

    auto batchTxn  = MakeTxn();
    auto revertTxn = MakeTxn();
    auto retryTxn  = MakeTxn();

    auto* batchPtr  = batchTxn.get();
    auto* revertPtr = revertTxn.get();
    auto* retryPtr  = retryTxn.get();

    EXPECT_CALL(*mBackend, NewTxn())
        .WillOnce(Return(ByMove(std::move(batchTxn))))
        .WillOnce(Return(ByMove(std::move(revertTxn))))
        .WillOnce(Return(ByMove(std::move(retryTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));
    EXPECT_CALL(*mStorage, SetTrafficMonitorData(_, _, _)).Times(0);

    EXPECT_CALL(*batchPtr, Commit(An<std::vector<FWListedRule>&>()))
        .WillOnce([inChain, outChain](std::vector<FWListedRule>& added) {
            added = {
                {{"", "", "", 0, 0, "", FWActionEnum::eJump, inChain}, FWRuleHandle {20}},
                {{"", "", "", 0, 0, "", FWActionEnum::eJump, outChain}, FWRuleHandle {21}},
            };

            return Error(ErrorEnum::eNone);
        });

    ASSERT_EQ(mMonitor->BeginBatch(), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StartInstanceMonitoring("inst1", "192.168.1.100", 0, 0), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->FlushBatch(), ErrorEnum::eNone);

    std::vector<FWListedRule> forwardRules;
    forwardRules.push_back({{"", "", "", 0, 0, "", FWActionEnum::eJump, inChain}, FWRuleHandle {20}});
    forwardRules.push_back({{"", "", "", 0, 0, "", FWActionEnum::eJump, outChain}, FWRuleHandle {21}});
    forwardRules.push_back({{"", "", "", 0, 0, "", FWActionEnum::eJump, "in_other"}, FWRuleHandle {9}});

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), std::string(cForwardChain), _))
        .WillOnce(DoAll(SetArgReferee<2>(forwardRules), Return(ErrorEnum::eNone)));
    EXPECT_CALL(*revertPtr, DeleteRuleByHandle(std::string(cTable), std::string(cForwardChain), FWRuleHandle {20}));
    EXPECT_CALL(*revertPtr, DeleteRuleByHandle(std::string(cTable), std::string(cForwardChain), FWRuleHandle {21}));
    EXPECT_CALL(*revertPtr, FlushChain(std::string(cTable), inChain));
    EXPECT_CALL(*revertPtr, DeleteChain(std::string(cTable), inChain));
    EXPECT_CALL(*revertPtr, FlushChain(std::string(cTable), outChain));
    EXPECT_CALL(*revertPtr, DeleteChain(std::string(cTable), outChain));

    ASSERT_EQ(mMonitor->Revert(), ErrorEnum::eNone);

    uint64_t inputTraffic = 0, outputTraffic = 0;

    EXPECT_EQ(mMonitor->GetInstanceTraffic("inst1", inputTraffic, outputTraffic), ErrorEnum::eNotFound);

    // The instance is unknown again, so the per-instance retry really re-applies.
    EXPECT_CALL(*retryPtr, AddChain(_)).Times(2);
    EXPECT_CALL(*retryPtr, AddRule(std::string(cTable), inChain, _)).Times(AtLeast(1));
    EXPECT_CALL(*retryPtr, AddRule(std::string(cTable), outChain, _)).Times(AtLeast(1));
    EXPECT_CALL(*retryPtr, AddRule(std::string(cTable), std::string(cForwardChain), JumpTo(inChain)));
    EXPECT_CALL(*retryPtr, AddRule(std::string(cTable), std::string(cForwardChain), JumpTo(outChain)));

    EXPECT_EQ(mMonitor->StartInstanceMonitoring("inst1", "192.168.1.100", 0, 0), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, FailedFlushClearsStagedInstanceState)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    const std::string inChain  = "in_inst1";
    const std::string outChain = "out_inst1";

    auto batchTxn = MakeTxn();
    auto retryTxn = MakeTxn();

    auto* batchPtr = batchTxn.get();
    auto* retryPtr = retryTxn.get();

    EXPECT_CALL(*mBackend, NewTxn())
        .WillOnce(Return(ByMove(std::move(batchTxn))))
        .WillOnce(Return(ByMove(std::move(retryTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    EXPECT_CALL(*batchPtr, Commit(An<std::vector<FWListedRule>&>())).WillOnce(Return(Error(ErrorEnum::eFailed)));

    ASSERT_EQ(mMonitor->BeginBatch(), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StartInstanceMonitoring("inst1", "192.168.1.100", 0, 0), ErrorEnum::eNone);

    EXPECT_FALSE(mMonitor->FlushBatch().IsNone());

    // Nothing was applied, so the per-instance retry must build and commit its
    // own transaction instead of returning early for a known instance.
    EXPECT_CALL(*retryPtr, AddChain(_)).Times(2);
    EXPECT_CALL(*retryPtr, AddRule(std::string(cTable), inChain, _)).Times(AtLeast(1));
    EXPECT_CALL(*retryPtr, AddRule(std::string(cTable), outChain, _)).Times(AtLeast(1));
    EXPECT_CALL(*retryPtr, AddRule(std::string(cTable), std::string(cForwardChain), JumpTo(inChain)));
    EXPECT_CALL(*retryPtr, AddRule(std::string(cTable), std::string(cForwardChain), JumpTo(outChain)));
    EXPECT_CALL(*retryPtr, Commit()).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_EQ(mMonitor->StartInstanceMonitoring("inst1", "192.168.1.100", 0, 0), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, FlushBatchAndRevertWithoutBeginAreNoOp)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    EXPECT_CALL(*mBackend, ListChainRules(_, _, _)).Times(0);

    EXPECT_EQ(mMonitor->FlushBatch(), ErrorEnum::eNone);
    EXPECT_EQ(mMonitor->Revert(), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, GetSystemData)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend, Time::cSeconds), ErrorEnum::eNone);

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), std::string(cInSystemChain), _))
        .WillOnce(DoAll(SetArgReferee<2>(std::vector<FWListedRule> {MakeCounterRule(200)}), Return(ErrorEnum::eNone)))
        .WillRepeatedly(
            DoAll(SetArgReferee<2>(std::vector<FWListedRule> {MakeCounterRule(300)}), Return(ErrorEnum::eNone)));

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), std::string(cOutSystemChain), _))
        .WillOnce(DoAll(SetArgReferee<2>(std::vector<FWListedRule> {MakeCounterRule(400)}), Return(ErrorEnum::eNone)))
        .WillRepeatedly(
            DoAll(SetArgReferee<2>(std::vector<FWListedRule> {MakeCounterRule(600)}), Return(ErrorEnum::eNone)));

    ASSERT_EQ(mMonitor->Start(), ErrorEnum::eNone);

    std::this_thread::sleep_for(std::chrono::seconds(3));

    uint64_t inputTraffic = 0, outputTraffic = 0;

    EXPECT_EQ(mMonitor->GetSystemTraffic(inputTraffic, outputTraffic), ErrorEnum::eNone);
    EXPECT_EQ(inputTraffic, 100u);
    EXPECT_EQ(outputTraffic, 200u);
}

TEST_F(TrafficMonitorTest, GetInstanceTraffic)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend, Time::cSeconds), ErrorEnum::eNone);

    const std::string expectedInChain  = "in_test_instance";
    const std::string expectedOutChain = "out_test_instance";

    {
        auto txn = MakeTxn();
        EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(txn))));
        EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(expectedInChain.c_str()), _, _))
            .WillOnce(Return(ErrorEnum::eNotFound));
        EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(expectedOutChain.c_str()), _, _))
            .WillOnce(Return(ErrorEnum::eNotFound));

        ASSERT_EQ(
            mMonitor->StartInstanceMonitoring("test-instance", "192.168.1.100", 1000000, 500000), ErrorEnum::eNone);
    }

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), std::string(cInSystemChain), _))
        .WillRepeatedly(
            DoAll(SetArgReferee<2>(std::vector<FWListedRule> {MakeCounterRule(300)}), Return(ErrorEnum::eNone)));

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), std::string(cOutSystemChain), _))
        .WillRepeatedly(
            DoAll(SetArgReferee<2>(std::vector<FWListedRule> {MakeCounterRule(600)}), Return(ErrorEnum::eNone)));

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), expectedInChain, _))
        .WillOnce(DoAll(SetArgReferee<2>(std::vector<FWListedRule> {MakeCounterRule(200)}), Return(ErrorEnum::eNone)))
        .WillRepeatedly(
            DoAll(SetArgReferee<2>(std::vector<FWListedRule> {MakeCounterRule(400)}), Return(ErrorEnum::eNone)));

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), expectedOutChain, _))
        .WillOnce(DoAll(SetArgReferee<2>(std::vector<FWListedRule> {MakeCounterRule(200)}), Return(ErrorEnum::eNone)))
        .WillRepeatedly(
            DoAll(SetArgReferee<2>(std::vector<FWListedRule> {MakeCounterRule(600)}), Return(ErrorEnum::eNone)));

    ASSERT_EQ(mMonitor->Start(), ErrorEnum::eNone);

    std::this_thread::sleep_for(std::chrono::seconds(3));

    uint64_t inputTraffic = 0, outputTraffic = 0;

    EXPECT_EQ(mMonitor->GetInstanceTraffic("test-instance", inputTraffic, outputTraffic), ErrorEnum::eNone);
    EXPECT_EQ(inputTraffic, 200u);
    EXPECT_EQ(outputTraffic, 400u);

    EXPECT_EQ(mMonitor->GetInstanceTraffic("non-existent", inputTraffic, outputTraffic), ErrorEnum::eNotFound);
}

/***********************************************************************************************************************
 * Init / Stop error tests
 **********************************************************************************************************************/

TEST_F(TrafficMonitorTest, InitIgnoresStaleTableCleanupFailure)
{
    auto staleTxn = MakeTxn();

    ON_CALL(*staleTxn, Commit()).WillByDefault(Return(Error(ErrorEnum::eFailed)));

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(staleTxn)))).WillOnce(Return(ByMove(MakeTxn())));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    EXPECT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, InitFailsIfCommitFails)
{
    auto createTxn = MakeTxn();

    ON_CALL(*createTxn, Commit()).WillByDefault(Return(Error(ErrorEnum::eFailed)));

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(MakeTxn()))).WillOnce(Return(ByMove(std::move(createTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    EXPECT_FALSE(mMonitor->Init(*mStorage, *mBackend).IsNone());
}

TEST_F(TrafficMonitorTest, InitFailsIfStorageFails)
{
    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(MakeTxn()))).WillOnce(Return(ByMove(MakeTxn())));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(String(cInSystemChain), _, _)).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_FALSE(mMonitor->Init(*mStorage, *mBackend).IsNone());
}

TEST_F(TrafficMonitorTest, InitFailsIfSystemChainRuleFails)
{
    // Failing chains: counter rules of the input chain, jump from the input base chain, jump from the output base
    // chain.
    for (const auto* failChain : {cInSystemChain, cInputChain, cOutputChain}) {
        auto createTxn = MakeTxn();

        ON_CALL(*createTxn, AddRule(_, std::string(failChain), _)).WillByDefault(Return(Error(ErrorEnum::eFailed)));

        EXPECT_CALL(*mBackend, NewTxn())
            .WillOnce(Return(ByMove(MakeTxn())))
            .WillOnce(Return(ByMove(std::move(createTxn))));
        EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

        EXPECT_FALSE(mMonitor->Init(*mStorage, *mBackend).IsNone()) << failChain;
    }
}

TEST_F(TrafficMonitorTest, StopFailsIfTableDeleteFails)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto txn = MakeTxn();

    ON_CALL(*txn, Commit()).WillByDefault(Return(Error(ErrorEnum::eFailed)));

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(txn))));

    EXPECT_FALSE(mMonitor->Stop().IsNone());
}

/***********************************************************************************************************************
 * Instance monitoring error tests
 **********************************************************************************************************************/

TEST_F(TrafficMonitorTest, StartInstanceMonitoringIgnoresEmptyArguments)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    EXPECT_CALL(*mBackend, NewTxn()).Times(0);

    EXPECT_EQ(mMonitor->StartInstanceMonitoring("", "192.168.1.100", 0, 0), ErrorEnum::eNone);
    EXPECT_EQ(mMonitor->StartInstanceMonitoring("instance", "", 0, 0), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, StartInstanceMonitoringTwiceIsNoop)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(MakeTxn())));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    ASSERT_EQ(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0), ErrorEnum::eNone);
    EXPECT_EQ(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, StartInstanceMonitoringFailsIfRuleFails)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto txn = MakeTxn();

    ON_CALL(*txn, AddRule(_, _, _)).WillByDefault(Return(Error(ErrorEnum::eFailed)));

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(txn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    EXPECT_FALSE(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0).IsNone());

    uint64_t in = 0, out = 0;

    EXPECT_EQ(mMonitor->GetInstanceTraffic("instance", in, out), ErrorEnum::eNotFound);
}

TEST_F(TrafficMonitorTest, StartInstanceMonitoringFailsIfCommitFails)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto txn = MakeTxn();

    ON_CALL(*txn, Commit()).WillByDefault(Return(Error(ErrorEnum::eFailed)));

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(txn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    EXPECT_FALSE(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0).IsNone());

    uint64_t in = 0, out = 0;

    EXPECT_EQ(mMonitor->GetInstanceTraffic("instance", in, out), ErrorEnum::eNotFound);
}

TEST_F(TrafficMonitorTest, StartInstanceMonitoringFailsIfStorageFails)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(MakeTxn())));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(String("in_instance"), _, _)).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_FALSE(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0).IsNone());
}

TEST_F(TrafficMonitorTest, StartInstanceMonitoringInBatchFailsIfRuleFails)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto batchTxn = MakeTxn();

    ON_CALL(*batchTxn, AddRule(_, _, _)).WillByDefault(Return(Error(ErrorEnum::eFailed)));

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(batchTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    ASSERT_EQ(mMonitor->BeginBatch(), ErrorEnum::eNone);

    EXPECT_FALSE(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0).IsNone());
    EXPECT_EQ(mMonitor->AbortBatch(), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, StopInstanceMonitoringIgnoresEmptyAndUnknownInstance)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    EXPECT_CALL(*mBackend, NewTxn()).Times(0);
    EXPECT_CALL(*mBackend, ListChainRules(_, _, _)).Times(0);

    EXPECT_EQ(mMonitor->StopInstanceMonitoring(""), ErrorEnum::eNone);
    EXPECT_EQ(mMonitor->StopInstanceMonitoring("unknown"), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, StopInstanceMonitoringFailsIfListFails)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(MakeTxn())));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    ASSERT_EQ(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0), ErrorEnum::eNone);

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), std::string(cForwardChain), _))
        .WillOnce(Return(ErrorEnum::eRuntime));

    EXPECT_FALSE(mMonitor->StopInstanceMonitoring("instance").IsNone());

    uint64_t in = 0, out = 0;

    EXPECT_EQ(mMonitor->GetInstanceTraffic("instance", in, out), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, StopInstanceMonitoringFailsIfCommitFails)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto stopTxn = MakeTxn();

    ON_CALL(*stopTxn, Commit()).WillByDefault(Return(Error(ErrorEnum::eFailed)));

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(MakeTxn()))).WillOnce(Return(ByMove(std::move(stopTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));
    EXPECT_CALL(*mBackend, ListChainRules(_, _, _)).WillOnce(Return(ErrorEnum::eNone));

    ASSERT_EQ(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0), ErrorEnum::eNone);

    EXPECT_FALSE(mMonitor->StopInstanceMonitoring("instance").IsNone());

    uint64_t in = 0, out = 0;

    EXPECT_EQ(mMonitor->GetInstanceTraffic("instance", in, out), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, StopInstanceMonitoringUsesHandlesFromFlushedBatch)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto batchTxn = MakeTxn();
    auto stopTxn  = MakeTxn();

    auto* stopPtr = stopTxn.get();

    EXPECT_CALL(*batchTxn, Commit(An<std::vector<FWListedRule>&>())).WillOnce([](std::vector<FWListedRule>& added) {
        added = {
            {{"", "", "", 0, 0, "", FWActionEnum::eJump, "in_instance"}, FWRuleHandle {30}},
            {{"", "", "", 0, 0, "", FWActionEnum::eJump, "out_instance"}, FWRuleHandle {31}},
        };

        return Error(ErrorEnum::eNone);
    });

    EXPECT_CALL(*mBackend, NewTxn())
        .WillOnce(Return(ByMove(std::move(batchTxn))))
        .WillOnce(Return(ByMove(std::move(stopTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));
    EXPECT_CALL(*mBackend, ListChainRules(_, _, _)).Times(0);

    ASSERT_EQ(mMonitor->BeginBatch(), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->FlushBatch(), ErrorEnum::eNone);

    EXPECT_CALL(*stopPtr, DeleteRuleByHandle(std::string(cTable), std::string(cForwardChain), FWRuleHandle {30}));
    EXPECT_CALL(*stopPtr, DeleteRuleByHandle(std::string(cTable), std::string(cForwardChain), FWRuleHandle {31}));
    EXPECT_CALL(*stopPtr, Commit()).WillOnce(Return(ErrorEnum::eNone));

    // Storage failure is logged and does not fail the stop.
    EXPECT_CALL(*mStorage, SetTrafficMonitorData(_, _, _)).Times(2).WillRepeatedly(Return(ErrorEnum::eFailed));

    EXPECT_EQ(mMonitor->StopInstanceMonitoring("instance"), ErrorEnum::eNone);

    uint64_t in = 0, out = 0;

    EXPECT_EQ(mMonitor->GetInstanceTraffic("instance", in, out), ErrorEnum::eNotFound);
}

/***********************************************************************************************************************
 * Batch tests
 **********************************************************************************************************************/

TEST_F(TrafficMonitorTest, AbortBatchDropsStagedInstances)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto batchTxn = MakeTxn();

    EXPECT_CALL(*batchTxn, Commit()).Times(0);
    EXPECT_CALL(*batchTxn, Commit(An<std::vector<FWListedRule>&>())).Times(0);

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(batchTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    ASSERT_EQ(mMonitor->BeginBatch(), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0), ErrorEnum::eNone);

    uint64_t in = 0, out = 0;

    EXPECT_EQ(mMonitor->GetInstanceTraffic("instance", in, out), ErrorEnum::eNone);

    EXPECT_EQ(mMonitor->AbortBatch(), ErrorEnum::eNone);

    EXPECT_EQ(mMonitor->GetInstanceTraffic("instance", in, out), ErrorEnum::eNotFound);

    // The batch is gone: flush and revert are no-ops.
    EXPECT_CALL(*mBackend, ListChainRules(_, _, _)).Times(0);

    EXPECT_EQ(mMonitor->FlushBatch(), ErrorEnum::eNone);
    EXPECT_EQ(mMonitor->Revert(), ErrorEnum::eNone);
}

TEST_F(TrafficMonitorTest, FlushBatchSkipsInstanceStoppedInsideBatch)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto batchTxn = MakeTxn();

    EXPECT_CALL(*batchTxn, Commit(An<std::vector<FWListedRule>&>())).WillOnce([](std::vector<FWListedRule>& added) {
        added.clear();

        return Error(ErrorEnum::eNone);
    });

    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(batchTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));
    EXPECT_CALL(*mBackend, ListChainRules(_, _, _)).WillOnce(Return(ErrorEnum::eNone));

    ASSERT_EQ(mMonitor->BeginBatch(), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StopInstanceMonitoring("instance"), ErrorEnum::eNone);

    EXPECT_EQ(mMonitor->FlushBatch(), ErrorEnum::eNone);

    uint64_t in = 0, out = 0;

    EXPECT_EQ(mMonitor->GetInstanceTraffic("instance", in, out), ErrorEnum::eNotFound);
}

TEST_F(TrafficMonitorTest, RevertFailsIfListFails)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto batchTxn = MakeTxn();

    EXPECT_CALL(*batchTxn, Commit(An<std::vector<FWListedRule>&>())).WillOnce(Return(Error(ErrorEnum::eNone)));
    EXPECT_CALL(*mBackend, NewTxn()).WillOnce(Return(ByMove(std::move(batchTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));

    ASSERT_EQ(mMonitor->BeginBatch(), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->FlushBatch(), ErrorEnum::eNone);

    EXPECT_CALL(*mBackend, ListChainRules(std::string(cTable), std::string(cForwardChain), _))
        .WillOnce(Return(ErrorEnum::eRuntime));

    EXPECT_FALSE(mMonitor->Revert().IsNone());
}

TEST_F(TrafficMonitorTest, RevertFailsIfCommitFails)
{
    ExpectInit();
    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend), ErrorEnum::eNone);

    auto batchTxn  = MakeTxn();
    auto revertTxn = MakeTxn();

    ON_CALL(*revertTxn, Commit()).WillByDefault(Return(Error(ErrorEnum::eFailed)));

    EXPECT_CALL(*batchTxn, Commit(An<std::vector<FWListedRule>&>())).WillOnce(Return(Error(ErrorEnum::eNone)));
    EXPECT_CALL(*mBackend, NewTxn())
        .WillOnce(Return(ByMove(std::move(batchTxn))))
        .WillOnce(Return(ByMove(std::move(revertTxn))));
    EXPECT_CALL(*mStorage, GetTrafficMonitorData(_, _, _)).WillRepeatedly(Return(ErrorEnum::eNotFound));
    EXPECT_CALL(*mBackend, ListChainRules(_, _, _)).WillOnce(Return(ErrorEnum::eNone));

    ASSERT_EQ(mMonitor->BeginBatch(), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->StartInstanceMonitoring("instance", "192.168.1.100", 0, 0), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->FlushBatch(), ErrorEnum::eNone);

    EXPECT_FALSE(mMonitor->Revert().IsNone());

    // State is kept as the revert was not applied.
    uint64_t in = 0, out = 0;

    EXPECT_EQ(mMonitor->GetInstanceTraffic("instance", in, out), ErrorEnum::eNone);
}

/***********************************************************************************************************************
 * Periodic update tests
 **********************************************************************************************************************/

TEST_F(TrafficMonitorTest, UpdateKeepsStoredValueWithinPeriod)
{
    bool first = true;

    for (const auto period : {TrafficPeriodEnum::eMinutePeriod, TrafficPeriodEnum::eHourPeriod,
             TrafficPeriodEnum::eDayPeriod, TrafficPeriodEnum::eMonthPeriod, TrafficPeriodEnum::eYearPeriod}) {
        if (!first) {
            // Start over with a fresh monitor and mocks.
            TearDown();
            SetUp();

            mFirstValue.clear();
            mStoreCount.clear();
        }

        first = false;

        // Stored value 1000 plus 50 bytes counted since the stored timestamp.
        EXPECT_EQ(RunFirstUpdate(period, NowWithinPeriod()), 1050u) << static_cast<int>(period);
    }
}

TEST_F(TrafficMonitorTest, UpdateResetsValueOnNewPeriod)
{
    bool first = true;

    for (const auto period : {TrafficPeriodEnum::eMinutePeriod, TrafficPeriodEnum::eHourPeriod,
             TrafficPeriodEnum::eDayPeriod, TrafficPeriodEnum::eMonthPeriod, TrafficPeriodEnum::eYearPeriod}) {
        if (!first) {
            // Start over with a fresh monitor and mocks.
            TearDown();
            SetUp();

            mFirstValue.clear();
            mStoreCount.clear();
        }

        first = false;

        EXPECT_EQ(RunFirstUpdate(period, Time::Now().Add(-Time::cHours * 24 * 800)), 0u) << static_cast<int>(period);
    }
}

TEST_F(TrafficMonitorTest, UpdateResetsValueOnNewPeriodWithinYearBoundary)
{
    bool first = true;

    // 40 days back is always another month, day, hour and minute.
    for (const auto period : {TrafficPeriodEnum::eMinutePeriod, TrafficPeriodEnum::eHourPeriod,
             TrafficPeriodEnum::eDayPeriod, TrafficPeriodEnum::eMonthPeriod}) {
        if (!first) {
            // Start over with a fresh monitor and mocks.
            TearDown();
            SetUp();

            mFirstValue.clear();
            mStoreCount.clear();
        }

        first = false;

        EXPECT_EQ(RunFirstUpdate(period, Time::Now().Add(-Time::cHours * 24 * 40)), 0u) << static_cast<int>(period);
    }
}

TEST_F(TrafficMonitorTest, UpdateTreatsUnknownPeriodAsNewPeriod)
{
    EXPECT_EQ(RunFirstUpdate(static_cast<TrafficPeriodEnum>(100), Time::Now()), 0u);
}

TEST_F(TrafficMonitorTest, UpdateDisablesAndEnablesChainOnLimit)
{
    SetupUpdateMocks();

    mStored["in_inst"] = {NowWithinPeriod(), 5000};
    mBytes["in_inst"]  = 300;

    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend, Time::cMilliseconds * 2), ErrorEnum::eNone);

    mMonitor->SetPeriod(TrafficPeriodEnum::eYearPeriod);

    ASSERT_EQ(mMonitor->StartInstanceMonitoring("inst", "192.168.1.100", 1000, 0), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->Start(), ErrorEnum::eNone);

    // 5000 stored + 300 counted exceeds the limit: the chain is flushed and replaced with a drop rule.
    ASSERT_TRUE(WaitForOps("rule:in_inst:drop", 1));
    EXPECT_EQ(CountOps("flush:in_inst"), 1u);

    uint64_t in = 0, out = 0;

    ASSERT_EQ(mMonitor->GetInstanceTraffic("inst", in, out), ErrorEnum::eNone);
    EXPECT_EQ(in, 5300u);

    // An unknown period resets the counters, so the traffic falls below the limit and the chain is enabled back.
    mMonitor->SetPeriod(static_cast<TrafficPeriodEnum>(100));

    ASSERT_TRUE(WaitForOps("flush:in_inst", 2));

    ASSERT_EQ(mMonitor->GetInstanceTraffic("inst", in, out), ErrorEnum::eNone);
    EXPECT_EQ(in, 0u);
    EXPECT_EQ(CountOps("rule:in_inst:drop"), 1u);
}

TEST_F(TrafficMonitorTest, UpdateRetriesChainStateChangeIfCommitFails)
{
    SetupUpdateMocks();

    mStored["in_inst"] = {NowWithinPeriod(), 5000};
    mBytes["in_inst"]  = 300;

    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend, Time::cMilliseconds * 2), ErrorEnum::eNone);

    mMonitor->SetPeriod(TrafficPeriodEnum::eYearPeriod);

    ASSERT_EQ(mMonitor->StartInstanceMonitoring("inst", "192.168.1.100", 1000, 0), ErrorEnum::eNone);

    mFailCommit = true;

    ASSERT_EQ(mMonitor->Start(), ErrorEnum::eNone);

    // The chain state does not change on commit failure, so the update retries on each period.
    ASSERT_TRUE(WaitForOps("flush:in_inst", 2));
    ASSERT_TRUE(WaitForStores("in_inst", 2));
}

TEST_F(TrafficMonitorTest, UpdateRetriesChainStateChangeIfRuleFails)
{
    SetupUpdateMocks();

    mStored["in_inst"] = {NowWithinPeriod(), 5000};
    mBytes["in_inst"]  = 300;

    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend, Time::cMilliseconds * 2), ErrorEnum::eNone);

    mMonitor->SetPeriod(TrafficPeriodEnum::eYearPeriod);

    ASSERT_EQ(mMonitor->StartInstanceMonitoring("inst", "192.168.1.100", 1000, 0), ErrorEnum::eNone);

    mFailAddRule = true;

    ASSERT_EQ(mMonitor->Start(), ErrorEnum::eNone);

    ASSERT_TRUE(WaitForOps("flush:in_inst", 2));
    EXPECT_EQ(CountOps("rule:in_inst:drop"), 0u);
}

TEST_F(TrafficMonitorTest, UpdateContinuesOnReadErrors)
{
    SetupUpdateMocks();

    mListFailChains = {cInSystemChain, cOutSystemChain};

    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend, Time::cMilliseconds * 2), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->Start(), ErrorEnum::eNone);

    // Errors of one chain do not prevent updating of the others.
    ASSERT_TRUE(WaitForStores(cInSystemChain, 2));
    ASSERT_TRUE(WaitForStores(cOutSystemChain, 2));
}

TEST_F(TrafficMonitorTest, UpdateContinuesOnStorageErrors)
{
    SetupUpdateMocks();

    mStoreFailChain = cOutSystemChain;

    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend, Time::cMilliseconds * 2), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->Start(), ErrorEnum::eNone);

    ASSERT_TRUE(WaitForStores(cInSystemChain, 2));
    ASSERT_TRUE(WaitForStores(cOutSystemChain, 2));
}

TEST_F(TrafficMonitorTest, UpdateIgnoresChainWithoutCounterRule)
{
    SetupUpdateMocks();

    ASSERT_EQ(mMonitor->Init(*mStorage, *mBackend, Time::cMilliseconds * 2), ErrorEnum::eNone);
    ASSERT_EQ(mMonitor->Start(), ErrorEnum::eNone);

    ASSERT_TRUE(WaitForStores(cInSystemChain, 1));

    uint64_t in = 0, out = 0;

    EXPECT_EQ(mMonitor->GetSystemTraffic(in, out), ErrorEnum::eNone);
    EXPECT_EQ(in, 0u);
    EXPECT_EQ(out, 0u);
}
