/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <regex>
#include <vector>

extern "C" {
#include <efivar/efiboot.h>
}
#include <efivar/efivar.h>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <sm/launcher/runtimes/rootfs/rootfs.hpp>
#include <sm/tests/mocks/systemdconnmock.hpp>

#include <sm/launcher/runtimes/boot/efibootcontroller.hpp>
#include <sm/launcher/runtimes/boot/partitionmanager.hpp>

#include "partitionmanagermock.hpp"

using namespace testing;

namespace aos::sm::launcher {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

class MockEFIVar : public EFIVarItf {
public:
    MOCK_METHOD(
        Error, ReadVariable, (const std::string&, std::vector<uint8_t>&, uint32_t& attributes), (const, override));
    MOCK_METHOD(Error, WriteGlobalGuidVariable, (const std::string&, const std::vector<uint8_t>&), (override));
    MOCK_METHOD(RetWithError<std::string>, GetPartUUID, (const std::string& efiVarName), (const, override));
    MOCK_METHOD(RetWithError<std::vector<std::string>>, GetAllVariables, (), (const, override));
    MOCK_METHOD(Error, CreateBootEntry, (const std::string&, int, const std::string&, uint16_t), (override));
};

class TestEFIBootController : public EFIBootController {
public:
    TestEFIBootController(
        std::shared_ptr<MockEFIVar> efiVar, std::shared_ptr<PartitionManagerMock> partitionManagerMock)
        : mEFIVar(efiVar)
        , mPartitionManagerMock(partitionManagerMock)
    {
    }

private:
    std::shared_ptr<EFIVarItf>           CreateEFIVar() const override { return mEFIVar; }
    std::shared_ptr<PartitionManagerItf> CreatePartitionManager() const override { return mPartitionManagerMock; }

    std::shared_ptr<MockEFIVar>           mEFIVar;
    std::shared_ptr<PartitionManagerMock> mPartitionManagerMock;
};

struct TestParams {
    std::string           mVarName;
    std::optional<size_t> mBootID;
};

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class EFIBootControllerTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        mBootConfig.mDetectMode = BootDetectModeEnum::eNone;
        mBootConfig.mPartitions = {"/dev/sda1", "/dev/sda2"};
    }

    void TearDown() override { }

    void SetGetPartitionInfoExpectation(const std::vector<std::string>& efiVars = {"Boot000A", "Boot000B"})
    {
        EXPECT_CALL(*mEFIVar, GetAllVariables).WillOnce(Return(efiVars));

        EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda1", _))
            .WillOnce(Invoke([&](const std::string&, PartInfo& partInfo) {
                partInfo.mPartUUID        = "Boot000A-UUID";
                partInfo.mParentDevice    = "/dev/sda";
                partInfo.mPartitionNumber = 1;

                return ErrorEnum::eNone;
            }));
        EXPECT_CALL(*mEFIVar, GetPartUUID("Boot000A")).WillOnce(Return(RetWithError<std::string> {"Boot000A-UUID"}));

        EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda2", _))
            .WillOnce(Invoke([&](const std::string&, PartInfo& partInfo) {
                partInfo.mPartUUID        = "Boot000B-UUID";
                partInfo.mParentDevice    = "/dev/sda";
                partInfo.mPartitionNumber = 2;

                return ErrorEnum::eNone;
            }));
        EXPECT_CALL(*mEFIVar, GetPartUUID("Boot000B")).WillOnce(Return(RetWithError<std::string> {"Boot000B-UUID"}));
    }

    void ExpectReadVariable(const std::string& name, const std::vector<uint8_t>& value)
    {
        EXPECT_CALL(*mEFIVar, ReadVariable(name, _, _))
            .WillOnce(Invoke([value](const std::string&, std::vector<uint8_t>& data, uint32_t& attributes) {
                data       = value;
                attributes = 0;

                return ErrorEnum::eNone;
            }));
    }

    void InitController()
    {
        SetGetPartitionInfoExpectation();

        auto err = mBootController.Init(mBootConfig);
        ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    }

    BootConfig                            mBootConfig;
    std::shared_ptr<MockEFIVar>           mEFIVar               = std::make_shared<StrictMock<MockEFIVar>>();
    std::shared_ptr<PartitionManagerMock> mMockPartitionManager = std::make_shared<StrictMock<PartitionManagerMock>>();
    TestEFIBootController                 mBootController {mEFIVar, mMockPartitionManager};

    const std::vector<std::string> cExpectedDevices = {"/dev/sda1", "/dev/sda2"};
    const std::vector<TestParams>  cBootVars        = {
        {"Boot0001", 1},
        {"Boot0002", 2},
        {"Boot000A", 10},
        {"NotABootVar", std::nullopt},
        {"BootZZZZ", std::nullopt},
    };
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(EFIBootControllerTest, GetPartitionDevices)
{
    SetGetPartitionInfoExpectation();

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    std::vector<std::string> devices;

    err = mBootController.GetPartitionDevices(devices);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    ASSERT_EQ(cExpectedDevices, devices);
}

TEST_F(EFIBootControllerTest, GetCurrentBoot)
{
    SetGetPartitionInfoExpectation();

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mEFIVar, ReadVariable("BootCurrent", _, _))
        .WillOnce(Invoke([](const std::string&, std::vector<uint8_t>& data, uint32_t& attributes) {
            data       = {0x0B, 0x00};
            attributes = 0;

            return ErrorEnum::eNone;
        }));

    size_t currentBoot = 0;

    Tie(currentBoot, err) = mBootController.GetCurrentBoot();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(1, currentBoot);
}

TEST_F(EFIBootControllerTest, EFIBootEntriesAreCreatedOnInit)
{
    EXPECT_CALL(*mEFIVar, GetAllVariables).WillOnce(Return(std::vector<std::string> {"Boot0009"}));

    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda1", _))
        .WillOnce(Invoke([&](const std::string&, PartInfo& partInfo) {
            partInfo.mPartUUID        = "Boot000A-UUID";
            partInfo.mParentDevice    = "/dev/sda";
            partInfo.mPartitionNumber = 1;

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(*mEFIVar, GetPartUUID("Boot0009")).WillOnce(Return(RetWithError<std::string> {"Boot0009-UUID"}));

    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda2", _))
        .WillOnce(Invoke([&](const std::string&, PartInfo& partInfo) {
            partInfo.mPartUUID        = "Boot000B-UUID";
            partInfo.mParentDevice    = "/dev/sda";
            partInfo.mPartitionNumber = 2;

            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mEFIVar, CreateBootEntry(_, 1, "/EFI/BOOT/bootx64.efi", 10)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mEFIVar, CreateBootEntry(_, 2, "/EFI/BOOT/bootx64.efi", 11)).WillOnce(Return(ErrorEnum::eNone));

    EXPECT_CALL(*mEFIVar, ReadVariable("BootOrder", _, _))
        .WillOnce(Invoke([](const std::string&, std::vector<uint8_t>& data, uint32_t& attributes) {
            data       = {0x09, 0x00}; // Boot Order: 9
            attributes = 0;
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(
        *mEFIVar, WriteGlobalGuidVariable("BootOrder", std::vector<uint8_t> {0x0A, 0x00, 0x0B, 0x00, 0x09, 0x00}))
        .WillOnce(Return(ErrorEnum::eNone));

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, GetMainBootReturnsErrorIfFirstBootEntryIsUnknown)
{
    SetGetPartitionInfoExpectation();

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mEFIVar, ReadVariable("BootOrder", _, _))
        .WillOnce(Invoke([](const std::string&, std::vector<uint8_t>& data, uint32_t& attributes) {
            data       = {0x01, 0x00, 0x0A, 0x00, 0x0B, 0x00}; // Boot Order: 1, 10, 11
            attributes = 0;

            return ErrorEnum::eNone;
        }));

    size_t mainBoot = 0;

    Tie(mainBoot, err) = mBootController.GetMainBoot();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, GetMainBoot)
{
    SetGetPartitionInfoExpectation();

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mEFIVar, ReadVariable("BootOrder", _, _))
        .WillOnce(Invoke([](const std::string&, std::vector<uint8_t>& data, uint32_t& attributes) {
            data       = {0x0B, 0x00, 0x0A, 0x00, 0x01, 0x00}; // Boot Order: 11, 10, 1
            attributes = 0;

            return ErrorEnum::eNone;
        }));

    size_t mainBoot = 0;

    Tie(mainBoot, err) = mBootController.GetMainBoot();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(1, mainBoot);
}

TEST_F(EFIBootControllerTest, SetMainBootReturnsErrorOnInvalidIndex)
{
    SetGetPartitionInfoExpectation();

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mBootController.SetMainBoot(111);
    EXPECT_TRUE(err.Is(ErrorEnum::eOutOfRange)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, SetMainBoot)
{
    SetGetPartitionInfoExpectation();

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    const uint16_t bootID = 11;

    EXPECT_CALL(*mEFIVar,
        WriteGlobalGuidVariable("BootNext",
            std::vector<uint8_t> {
                reinterpret_cast<const uint8_t*>(&bootID), reinterpret_cast<const uint8_t*>(&bootID) + sizeof(bootID)}))
        .WillOnce(Return(ErrorEnum::eNone));

    err = mBootController.SetMainBoot(1);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, SetMainBootInvalidIndex)
{
    SetGetPartitionInfoExpectation();

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mBootController.SetMainBoot(100);
    EXPECT_TRUE(err.Is(ErrorEnum::eOutOfRange)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, SetBootOK)
{
    SetGetPartitionInfoExpectation();

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mEFIVar, ReadVariable("BootOrder", _, _))
        .WillOnce(Invoke([](const std::string&, std::vector<uint8_t>& data, uint32_t& attributes) {
            data       = {0x01, 0x00, 0x0A, 0x00, 0x02, 0x00}; // Boot Order: 1, 10, 2
            attributes = 0;
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mEFIVar, ReadVariable("BootCurrent", _, _))
        .WillOnce(Invoke([](const std::string&, std::vector<uint8_t>& data, uint32_t& attributes) {
            data       = {0x0A, 0x00}; // Boot ID 10
            attributes = 0;
            return ErrorEnum::eNone;
        }));

    std::vector<uint16_t> uint16Order {10, 1, 2};
    std::vector<uint8_t>  newBootOrder {reinterpret_cast<uint8_t*>(uint16Order.data()),
        reinterpret_cast<uint8_t*>(uint16Order.data()) + sizeof(uint16_t) * uint16Order.size()};

    EXPECT_CALL(*mEFIVar, WriteGlobalGuidVariable("BootOrder", newBootOrder)).WillOnce(Return(ErrorEnum::eNone));

    err = mBootController.SetBootOK();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, SetBootOKAlreadyHasCorrectOrder)
{
    SetGetPartitionInfoExpectation();

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mEFIVar, ReadVariable("BootOrder", _, _))
        .WillOnce(Invoke([](const std::string&, std::vector<uint8_t>& data, uint32_t& attributes) {
            data       = {0x01, 0x00, 0x0A, 0x00, 0x02, 0x00}; // Boot Order: 1, 10, 2
            attributes = 0;
            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mEFIVar, ReadVariable("BootCurrent", _, _))
        .WillOnce(Invoke([](const std::string&, std::vector<uint8_t>& data, uint32_t& attributes) {
            data       = {0x01, 0x00}; // Boot ID 1
            attributes = 0;
            return ErrorEnum::eNone;
        }));

    std::vector<uint8_t> newBootOrder;

    EXPECT_CALL(*mEFIVar, WriteGlobalGuidVariable).Times(0);

    err = mBootController.SetBootOK();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, InitFailsOnReadEFIVariablesError)
{
    EXPECT_CALL(*mEFIVar, GetAllVariables)
        .WillOnce(Return(RetWithError<std::vector<std::string>> {{}, ErrorEnum::eFailed}));
    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda1", _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda2", _)).WillOnce(Return(ErrorEnum::eNone));

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, InitFailsOnGetPartInfoError)
{
    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda1", _)).WillOnce(Return(ErrorEnum::eNotFound));

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, InitFailsOnCreateBootEntryError)
{
    EXPECT_CALL(*mEFIVar, GetAllVariables).WillOnce(Return(std::vector<std::string> {}));
    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda1", _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda2", _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mEFIVar, CreateBootEntry(_, _, _, 0)).WillOnce(Return(ErrorEnum::eFailed));

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, InitFailsOnReadBootOrderError)
{
    EXPECT_CALL(*mEFIVar, GetAllVariables).WillOnce(Return(std::vector<std::string> {}));
    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda1", _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda2", _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mEFIVar, CreateBootEntry).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mEFIVar, ReadVariable("BootOrder", _, _)).WillOnce(Return(ErrorEnum::eNotFound));

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, InitSkipsNotBootVariablesAndEntriesWithPartUUIDError)
{
    EXPECT_CALL(*mEFIVar, GetAllVariables)
        .WillOnce(Return(std::vector<std::string> {"BootOrder", "Timeout", "Boot000A", "Boot000B", "Boot000C"}));

    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda1", _))
        .WillOnce(Invoke([](const std::string&, PartInfo& partInfo) {
            partInfo.mPartUUID = "Boot000A-UUID";

            return ErrorEnum::eNone;
        }));
    EXPECT_CALL(*mMockPartitionManager, GetPartInfo("/dev/sda2", _))
        .WillOnce(Invoke([](const std::string&, PartInfo& partInfo) {
            partInfo.mPartUUID = "Boot000B-UUID";

            return ErrorEnum::eNone;
        }));

    EXPECT_CALL(*mEFIVar, GetPartUUID("Boot000A")).WillOnce(Return(RetWithError<std::string> {"Boot000A-UUID"}));
    // Entry without partition UUID is used as is, the partition doesn't match it.
    EXPECT_CALL(*mEFIVar, GetPartUUID("Boot000B"))
        .WillOnce(Return(RetWithError<std::string> {"", ErrorEnum::eNotFound}));
    // Entry with unreadable partition UUID is ignored: its ID is taken by the next created entry.
    EXPECT_CALL(*mEFIVar, GetPartUUID("Boot000C")).WillOnce(Return(RetWithError<std::string> {"", ErrorEnum::eFailed}));

    EXPECT_CALL(*mEFIVar, CreateBootEntry(_, _, _, 12)).WillOnce(Return(ErrorEnum::eNone));

    ExpectReadVariable("BootOrder", {0x0A, 0x00, 0x0B, 0x00});
    EXPECT_CALL(
        *mEFIVar, WriteGlobalGuidVariable("BootOrder", std::vector<uint8_t> {0x0C, 0x00, 0x0A, 0x00, 0x0B, 0x00}))
        .WillOnce(Return(ErrorEnum::eNone));

    auto err = mBootController.Init(mBootConfig);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_CALL(*mEFIVar, ReadVariable("BootOrder", _, _))
        .WillOnce(Invoke([](const std::string&, std::vector<uint8_t>& data, uint32_t&) {
            data = {0x0C, 0x00};

            return ErrorEnum::eNone;
        }));

    size_t mainBoot = 0;

    Tie(mainBoot, err) = mBootController.GetMainBoot();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(mainBoot, 1u);
}

TEST_F(EFIBootControllerTest, InitDetectsPartitionPrefixFromCmdline)
{
    mBootConfig.mDetectMode = BootDetectModeEnum::eAuto;
    mBootConfig.mPartitions = {"1", "2"};

    // The result depends on /proc/cmdline of the host: the expectation follows its documented behaviour.
    std::string cmdline;

    if (std::ifstream file("/proc/cmdline"); file.is_open()) {
        std::getline(file, cmdline);
    } else {
        auto err = mBootController.Init(mBootConfig);
        EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

        return;
    }

    std::smatch match;

    if (const std::regex rootRegex(R"(root=([^ \t]+))"); !std::regex_search(cmdline, match, rootRegex)) {
        auto err = mBootController.Init(mBootConfig);
        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);

        return;
    }

    std::string prefix = match[1];

    while (!prefix.empty() && std::isdigit(static_cast<unsigned char>(prefix.back()))) {
        prefix.pop_back();
    }

    EXPECT_CALL(*mEFIVar, GetAllVariables).WillOnce(Return(std::vector<std::string> {}));
    EXPECT_CALL(*mMockPartitionManager, GetPartInfo(prefix + "1", _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mMockPartitionManager, GetPartInfo(prefix + "2", _)).WillOnce(Return(ErrorEnum::eNone));
    EXPECT_CALL(*mEFIVar, CreateBootEntry).Times(2).WillRepeatedly(Return(ErrorEnum::eNone));
    ExpectReadVariable("BootOrder", {});
    EXPECT_CALL(*mEFIVar, WriteGlobalGuidVariable("BootOrder", std::vector<uint8_t> {0x00, 0x00, 0x01, 0x00}))
        .WillOnce(Return(ErrorEnum::eNone));

    auto err = mBootController.Init(mBootConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    std::vector<std::string> devices;

    err = mBootController.GetPartitionDevices(devices);
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(devices, (std::vector<std::string> {prefix + "1", prefix + "2"}));
}

TEST_F(EFIBootControllerTest, InitWithRealDependenciesFailsForMissingPartitionDevice)
{
    EFIBootController controller;

    mBootConfig.mPartitions = {"/dev/aos-unit-test-missing-device"};

    auto err = controller.Init(mBootConfig);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, GetCurrentBootFailsOnReadError)
{
    InitController();

    EXPECT_CALL(*mEFIVar, ReadVariable("BootCurrent", _, _)).WillOnce(Return(ErrorEnum::eFailed));

    auto [currentBoot, err] = mBootController.GetCurrentBoot();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, GetCurrentBootFailsOnInvalidVariableSize)
{
    InitController();

    for (const auto& value : {std::vector<uint8_t> {}, std::vector<uint8_t> {0x0A, 0x00, 0x0B, 0x00}}) {
        ExpectReadVariable("BootCurrent", value);

        auto [currentBoot, err] = mBootController.GetCurrentBoot();
        EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << tests::utils::ErrorToStr(err);
    }
}

TEST_F(EFIBootControllerTest, GetCurrentBootFromUnknownPartitionReturnsFirst)
{
    InitController();

    ExpectReadVariable("BootCurrent", {0x01, 0x00});

    auto [currentBoot, err] = mBootController.GetCurrentBoot();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(currentBoot, 0u);
}

TEST_F(EFIBootControllerTest, GetMainBootFailsOnReadError)
{
    InitController();

    EXPECT_CALL(*mEFIVar, ReadVariable("BootOrder", _, _)).WillOnce(Return(ErrorEnum::eFailed));

    auto [mainBoot, err] = mBootController.GetMainBoot();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, GetMainBootFailsOnEmptyBootOrder)
{
    InitController();

    ExpectReadVariable("BootOrder", {});

    auto [mainBoot, err] = mBootController.GetMainBoot();
    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, SetMainBootFailsOnWriteError)
{
    InitController();

    EXPECT_CALL(*mEFIVar, WriteGlobalGuidVariable("BootNext", _)).WillOnce(Return(ErrorEnum::eFailed));

    auto err = mBootController.SetMainBoot(0);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, SetBootOKFailsOnReadBootOrderError)
{
    InitController();

    EXPECT_CALL(*mEFIVar, ReadVariable("BootOrder", _, _)).WillOnce(Return(ErrorEnum::eFailed));

    auto err = mBootController.SetBootOK();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, SetBootOKFailsOnReadBootCurrentError)
{
    InitController();

    ExpectReadVariable("BootOrder", {0x0A, 0x00});
    EXPECT_CALL(*mEFIVar, ReadVariable("BootCurrent", _, _)).WillOnce(Return(ErrorEnum::eFailed));

    auto err = mBootController.SetBootOK();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, SetBootOKDoesNothingIfCurrentIsNotInBootOrder)
{
    InitController();

    ExpectReadVariable("BootOrder", {0x01, 0x00, 0x0B, 0x00});
    ExpectReadVariable("BootCurrent", {0x0A, 0x00});

    EXPECT_CALL(*mEFIVar, WriteGlobalGuidVariable).Times(0);

    auto err = mBootController.SetBootOK();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, SetBootOKDoesNothingIfCurrentIsAlreadyFirst)
{
    InitController();

    ExpectReadVariable("BootOrder", {0x0A, 0x00, 0x01, 0x00, 0x0B, 0x00});
    ExpectReadVariable("BootCurrent", {0x0A, 0x00});

    EXPECT_CALL(*mEFIVar, WriteGlobalGuidVariable).Times(0);

    auto err = mBootController.SetBootOK();
    EXPECT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIBootControllerTest, SetBootOKFailsOnWriteError)
{
    InitController();

    ExpectReadVariable("BootOrder", {0x01, 0x00, 0x0A, 0x00});
    ExpectReadVariable("BootCurrent", {0x0A, 0x00});

    EXPECT_CALL(*mEFIVar, WriteGlobalGuidVariable("BootOrder", std::vector<uint8_t> {0x0A, 0x00, 0x01, 0x00}))
        .WillOnce(Return(ErrorEnum::eFailed));

    auto err = mBootController.SetBootOK();
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

} // namespace aos::sm::launcher
