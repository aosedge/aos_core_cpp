/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

#include <gmock/gmock.h>

#include <core/common/tests/utils/log.hpp>
#include <core/iam/tests/mocks/certhandlermock.hpp>

#include <iam/currentnode/nodestatestorage.hpp>

using namespace testing;

namespace aos::iam::currentnode {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto cTestDir    = "nodestatestorage-test";
constexpr auto cMarkerPath = "nodestatestorage-test/.unprovisioned";
constexpr auto cStorageID  = "iam";
constexpr auto cLabel      = "nodestate";

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class NodeStateStorageTest : public Test {
protected:
    void SetUp() override
    {
        tests::utils::InitLog();

        std::filesystem::remove_all(cTestDir);
        std::filesystem::create_directories(cTestDir);

        ON_CALL(mHSMDataStorage, GetHSMData(String(cStorageID), String(cLabel), _))
            .WillByDefault(Invoke([this](const String&, const String&, String& value) -> Error {
                if (!mStoredValue.has_value()) {
                    return ErrorEnum::eNotFound;
                }

                return value.Assign(mStoredValue->c_str());
            }));

        ON_CALL(mHSMDataStorage, SetHSMData(String(cStorageID), String(cLabel), _))
            .WillByDefault(Invoke([this](const String&, const String&, const String& value) -> Error {
                mStoredValue = value.CStr();

                return ErrorEnum::eNone;
            }));

        ON_CALL(mHSMDataStorage, RemoveHSMData(String(cStorageID), String(cLabel)))
            .WillByDefault(Invoke([this](const String&, const String&) -> Error {
                mStoredValue.reset();

                return ErrorEnum::eNone;
            }));

        ASSERT_TRUE(mStorage.Init(mHSMDataStorage, cStorageID, cMarkerPath).IsNone());
    }

    void TearDown() override { std::filesystem::remove_all(cTestDir); }

    static void SetMarker(bool exists)
    {
        if (exists) {
            std::ofstream file(cMarkerPath);

            return;
        }

        std::filesystem::remove(cMarkerPath);
    }

    static bool MarkerExists() { return std::filesystem::exists(cMarkerPath); }

    NiceMock<certhandler::HSMDataStorageMock> mHSMDataStorage;
    std::optional<std::string>                mStoredValue;
    NodeStateStorage                          mStorage;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(NodeStateStorageTest, Load)
{
    struct TestCase {
        std::optional<std::string> mStoredValue;
        bool                       mMarkerExists;
        NodeState                  mExpectedState;
        bool                       mExpectError;
    };

    const std::vector<TestCase> testCases = {
        {std::nullopt, true, NodeStateEnum::eUnprovisioned, false},
        {std::nullopt, false, NodeStateEnum::eError, true},
        {"provisioned", false, NodeStateEnum::eProvisioned, false},
        {"attached", false, NodeStateEnum::eAttached, false},
        {"paused", false, NodeStateEnum::ePaused, false},
        {"attached", true, NodeStateEnum::eError, true},
        {"unprovisioned", false, NodeStateEnum::eError, true},
        {"unprovisioned", true, NodeStateEnum::eError, true},
        {"error", false, NodeStateEnum::eError, true},
        {"garbage", false, NodeStateEnum::eError, true},
    };

    for (size_t i = 0; i < testCases.size(); ++i) {
        const auto& testCase = testCases[i];

        LOG_DBG() << "Test case" << Log::Field("index", i);

        mStoredValue = testCase.mStoredValue;
        SetMarker(testCase.mMarkerExists);

        auto [state, err] = mStorage.Load();

        EXPECT_EQ(!err.IsNone(), testCase.mExpectError) << "test case: " << i;
        EXPECT_EQ(state, testCase.mExpectedState) << "test case: " << i;

        // Load doesn't change the stored state and the marker
        EXPECT_EQ(mStoredValue, testCase.mStoredValue) << "test case: " << i;
        EXPECT_EQ(MarkerExists(), testCase.mMarkerExists) << "test case: " << i;
    }
}

TEST_F(NodeStateStorageTest, LoadFailsOnHSMReadError)
{
    SetMarker(false);

    EXPECT_CALL(mHSMDataStorage, GetHSMData).WillOnce(Return(ErrorEnum::eFailed));

    auto [state, err] = mStorage.Load();

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed));
    EXPECT_EQ(state, NodeStateEnum::eError);
}

TEST_F(NodeStateStorageTest, StoreProvisionedStoresStateBeforeMarkerRemoval)
{
    SetMarker(true);

    EXPECT_CALL(mHSMDataStorage, SetHSMData(String(cStorageID), String(cLabel), String("attached")))
        .WillOnce(Invoke([this](const String&, const String&, const String& value) -> Error {
            EXPECT_TRUE(MarkerExists());

            mStoredValue = value.CStr();

            return ErrorEnum::eNone;
        }));

    ASSERT_TRUE(mStorage.Store(NodeStateEnum::eAttached).IsNone());

    EXPECT_EQ(mStoredValue, "attached");
    EXPECT_FALSE(MarkerExists());

    auto [state, err] = mStorage.Load();

    ASSERT_TRUE(err.IsNone());
    EXPECT_EQ(state, NodeStateEnum::eAttached);
}

TEST_F(NodeStateStorageTest, StoreReplacesState)
{
    SetMarker(false);

    mStoredValue = "attached";

    ASSERT_TRUE(mStorage.Store(NodeStateEnum::ePaused).IsNone());

    EXPECT_EQ(mStoredValue, "paused");
    EXPECT_FALSE(MarkerExists());
}

TEST_F(NodeStateStorageTest, StoreUnprovisionedCreatesMarkerBeforeStateRemoval)
{
    SetMarker(false);

    mStoredValue = "paused";

    EXPECT_CALL(mHSMDataStorage, RemoveHSMData(String(cStorageID), String(cLabel)))
        .WillOnce(Invoke([this](const String&, const String&) -> Error {
            EXPECT_TRUE(MarkerExists());

            mStoredValue.reset();

            return ErrorEnum::eNone;
        }));

    ASSERT_TRUE(mStorage.Store(NodeStateEnum::eUnprovisioned).IsNone());

    EXPECT_FALSE(mStoredValue.has_value());
    EXPECT_TRUE(MarkerExists());

    auto [state, err] = mStorage.Load();

    ASSERT_TRUE(err.IsNone());
    EXPECT_EQ(state, NodeStateEnum::eUnprovisioned);
}

TEST_F(NodeStateStorageTest, StoreFailsOnHSMError)
{
    SetMarker(true);

    EXPECT_CALL(mHSMDataStorage, SetHSMData).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_TRUE(mStorage.Store(NodeStateEnum::eAttached).Is(ErrorEnum::eFailed));

    // the marker is kept if the state is not stored
    EXPECT_TRUE(MarkerExists());
    EXPECT_FALSE(mStoredValue.has_value());

    SetMarker(false);

    mStoredValue = "attached";

    EXPECT_CALL(mHSMDataStorage, RemoveHSMData).WillOnce(Return(ErrorEnum::eFailed));

    EXPECT_TRUE(mStorage.Store(NodeStateEnum::eUnprovisioned).Is(ErrorEnum::eFailed));

    EXPECT_TRUE(MarkerExists());
    EXPECT_EQ(mStoredValue, "attached");
}

TEST_F(NodeStateStorageTest, StoreFailsOnMarkerError)
{
    ASSERT_TRUE(mStorage.Init(mHSMDataStorage, cStorageID, "nodestatestorage-test/absent/.unprovisioned").IsNone());

    mStoredValue = "attached";

    EXPECT_CALL(mHSMDataStorage, RemoveHSMData).Times(0);

    EXPECT_FALSE(mStorage.Store(NodeStateEnum::eUnprovisioned).IsNone());
    EXPECT_EQ(mStoredValue, "attached");
}

TEST_F(NodeStateStorageTest, StoreErrorStateFails)
{
    EXPECT_CALL(mHSMDataStorage, SetHSMData).Times(0);
    EXPECT_CALL(mHSMDataStorage, RemoveHSMData).Times(0);

    EXPECT_TRUE(mStorage.Store(NodeStateEnum::eError).Is(ErrorEnum::eInvalidArgument));
}

} // namespace aos::iam::currentnode
