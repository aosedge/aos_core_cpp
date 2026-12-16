/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <sm/launcher/runtimes/boot/efivar.hpp>

using namespace testing;

namespace aos::sm::launcher {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto cGlobalGUID = "8be4df61-93ca-11d2-aa0d-00e098032b8c";
constexpr auto cVendorGUID = "11111111-2222-3333-4444-555555555555";

// Partition signature GUID in the EFI (mixed endian) binary representation.
const std::vector<uint8_t> cPartSignature
    = {0x78, 0x56, 0x34, 0x12, 0xbc, 0x9a, 0xf0, 0xde, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
constexpr auto cPartUUID = "12345678-9abc-def0-0123-456789abcdef";

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

void Append(std::vector<uint8_t>& dst, uint64_t value, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        dst.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }
}

// Device path node: type, subtype, length (header included), payload.
std::vector<uint8_t> CreateNode(uint8_t type, uint8_t subType, const std::vector<uint8_t>& payload)
{
    std::vector<uint8_t> node {type, subType};

    Append(node, payload.size() + 4, 2);
    node.insert(node.end(), payload.begin(), payload.end());

    return node;
}

std::vector<uint8_t> CreateACPINode()
{
    std::vector<uint8_t> payload;

    Append(payload, 0x0a0341d0, 4);
    Append(payload, 0, 4);

    return CreateNode(2, 1, payload);
}

std::vector<uint8_t> CreateHDNode(uint8_t signatureType)
{
    std::vector<uint8_t> payload;

    Append(payload, 1, 4); // partition number
    Append(payload, 2048, 8); // start
    Append(payload, 4096, 8); // size

    auto signature = cPartSignature;

    payload.insert(payload.end(), signature.begin(), signature.end());
    payload.push_back(2); // MBR type: GPT
    payload.push_back(signatureType); // signature type

    return CreateNode(4, 1, payload);
}

std::vector<uint8_t> CreateEndNode()
{
    return CreateNode(0x7f, 0xff, {});
}

// Boot load option: attributes, file path list length, description, device path.
std::vector<uint8_t> CreateLoadOption(const std::vector<std::vector<uint8_t>>& nodes)
{
    std::vector<uint8_t> path;

    for (const auto& node : nodes) {
        path.insert(path.end(), node.begin(), node.end());
    }

    std::vector<uint8_t> result;

    Append(result, 1, 4);
    Append(result, path.size(), 2);
    Append(result, 'A', 2);
    Append(result, 0, 2);

    result.insert(result.end(), path.begin(), path.end());

    return result;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

// Real EFIVar class works with a fake efivarfs directory. libefivar reads the directory from the EFIVARFS_PATH
// environment variable when it is loaded, so the variable is set by the test properties (see CMakeLists.txt). The tests
// are skipped if the variable is not set or points to the real efivarfs.
class EFIVarTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        const auto* path = std::getenv("EFIVARFS_PATH");

        if (path == nullptr || std::string(path).rfind("/sys/", 0) == 0) {
            GTEST_SKIP() << "EFIVARFS_PATH is not set to a fake efivarfs directory";
        }

        mVarsDir = path;

        ClearVarsDir();
    }

    void TearDown() override
    {
        if (!mVarsDir.empty()) {
            ClearVarsDir();
        }
    }

    // The directory itself is kept: libefivar checks it when it is loaded.
    void ClearVarsDir() const
    {
        std::error_code ec;

        for (const auto& entry : std::filesystem::directory_iterator(mVarsDir, ec)) {
            std::filesystem::remove_all(entry.path(), ec);
        }
    }

    std::filesystem::path GetVarPath(const std::string& name, const std::string& guid = cGlobalGUID) const
    {
        return mVarsDir / (name + "-" + guid);
    }

    // The file content is 4 bytes of attributes (little endian) followed by the data.
    void CreateVar(const std::string& name, uint32_t attributes, const std::vector<uint8_t>& data,
        const std::string& guid = cGlobalGUID) const
    {
        std::vector<uint8_t> content;

        Append(content, attributes, 4);
        content.insert(content.end(), data.begin(), data.end());

        std::ofstream file(GetVarPath(name, guid), std::ios::binary);

        file.write(reinterpret_cast<const char*>(content.data()), static_cast<std::streamsize>(content.size()));
    }

    std::vector<uint8_t> ReadVarFile(const std::string& name) const
    {
        std::ifstream file(GetVarPath(name), std::ios::binary);

        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    std::filesystem::path mVarsDir;
    EFIVar                mEFIVar;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(EFIVarTest, ReadVariable)
{
    CreateVar("BootCurrent", 7, {0x0b, 0x00});

    std::vector<uint8_t> data;
    uint32_t             attributes = 0;

    auto err = mEFIVar.ReadVariable("BootCurrent", data, attributes);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(data, (std::vector<uint8_t> {0x0b, 0x00}));
    EXPECT_EQ(attributes, 7u);
}

TEST_F(EFIVarTest, ReadMissingVariableFails)
{
    std::vector<uint8_t> data {1, 2, 3};
    uint32_t             attributes = 0;

    auto err = mEFIVar.ReadVariable("BootCurrent", data, attributes);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(data, (std::vector<uint8_t> {1, 2, 3}));
}

TEST_F(EFIVarTest, WriteVariable)
{
    auto err = mEFIVar.WriteGlobalGuidVariable("BootNext", {0x01, 0x00});
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    // Attributes: non-volatile, boot service and runtime access.
    EXPECT_EQ(ReadVarFile("BootNext"), (std::vector<uint8_t> {0x07, 0x00, 0x00, 0x00, 0x01, 0x00}));

    err = mEFIVar.WriteGlobalGuidVariable("BootNext", {0x02, 0x00, 0x03, 0x00});
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(ReadVarFile("BootNext"), (std::vector<uint8_t> {0x07, 0x00, 0x00, 0x00, 0x02, 0x00, 0x03, 0x00}));

    std::vector<uint8_t> data;
    uint32_t             attributes = 0;

    err = mEFIVar.ReadVariable("BootNext", data, attributes);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(data, (std::vector<uint8_t> {0x02, 0x00, 0x03, 0x00}));
}

TEST_F(EFIVarTest, WriteVariableFails)
{
    // Variable name with a path separator points to a not existing directory.
    auto err = mEFIVar.WriteGlobalGuidVariable("invalid/name", {1, 2});
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
}

TEST_F(EFIVarTest, GetAllVariables)
{
    CreateVar("BootOrder", 7, {0x01, 0x00});
    CreateVar("Boot0001", 7, {0x01, 0x00});
    CreateVar("VendorVar", 7, {0x01, 0x00}, cVendorGUID);

    auto [variables, err] = mEFIVar.GetAllVariables();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    std::sort(variables.begin(), variables.end());

    EXPECT_EQ(variables, (std::vector<std::string> {"Boot0001", "BootOrder", "VendorVar"}));
}

TEST_F(EFIVarTest, GetAllVariablesReturnsEmptyList)
{
    auto [variables, err] = mEFIVar.GetAllVariables();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(variables.empty());
}

TEST_F(EFIVarTest, GetPartUUID)
{
    CreateVar("Boot0001", 7, CreateLoadOption({CreateACPINode(), CreateHDNode(2), CreateEndNode()}));

    auto [uuid, err] = mEFIVar.GetPartUUID("Boot0001");
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(uuid, cPartUUID);
}

TEST_F(EFIVarTest, GetPartUUIDOfMissingVariableFails)
{
    auto [uuid, err] = mEFIVar.GetPartUUID("Boot0001");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
    EXPECT_TRUE(uuid.empty());
}

TEST_F(EFIVarTest, GetPartUUIDOfEmptyVariableReturnsNotFound)
{
    CreateVar("Boot0001", 7, {});

    auto [uuid, err] = mEFIVar.GetPartUUID("Boot0001");

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
    EXPECT_TRUE(uuid.empty());
}

TEST_F(EFIVarTest, GetPartUUIDWithoutPartitionNodeReturnsNotFound)
{
    CreateVar("Boot0001", 7, CreateLoadOption({CreateACPINode(), CreateEndNode()}));

    auto [uuid, err] = mEFIVar.GetPartUUID("Boot0001");

    EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
    EXPECT_TRUE(uuid.empty());
}

TEST_F(EFIVarTest, GetPartUUIDFailsOnInvalidDevicePath)
{
    // Device path without the end node is invalid.
    CreateVar("Boot0001", 7, CreateLoadOption({CreateACPINode()}));

    auto [uuid, err] = mEFIVar.GetPartUUID("Boot0001");

    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);
    EXPECT_TRUE(uuid.empty());
}

TEST_F(EFIVarTest, CreateBootEntryFailsForMissingDevice)
{
    auto err = mEFIVar.CreateBootEntry("/dev/aos-unit-test-missing-device", 1, "/EFI/BOOT/bootx64.efi", 1);
    EXPECT_TRUE(err.Is(ErrorEnum::eFailed)) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(std::filesystem::is_empty(mVarsDir));
}

} // namespace aos::sm::launcher
