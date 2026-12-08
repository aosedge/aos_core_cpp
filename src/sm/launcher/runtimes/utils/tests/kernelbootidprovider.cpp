/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <filesystem>

#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <common/utils/filesystem.hpp>

#include <sm/launcher/runtimes/utils/kernelbootidprovider.hpp>

using namespace testing;

namespace aos::sm::launcher::utils {

namespace {

const auto cTestDir = std::filesystem::path("testBootID");

} // namespace

class KernelBootIDProviderTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        std::filesystem::remove_all(cTestDir);
        std::filesystem::create_directories(cTestDir);
    }

    void TearDown() override { std::filesystem::remove_all(cTestDir); }
};

TEST_F(KernelBootIDProviderTest, KernelBootID)
{
    if (!std::filesystem::exists(KernelBootIDProvider::cBootIDPath)) {
        GTEST_SKIP() << "Kernel boot ID is not available";
    }

    auto [bootID, err] = KernelBootIDProvider().GetBootID();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_FALSE(bootID.empty());
}

TEST_F(KernelBootIDProviderTest, BootIDFile)
{
    const auto path = cTestDir / "boot_id";

    ASSERT_TRUE(common::utils::WriteFile(path, "boot-1\n").IsNone());

    auto [bootID, err] = KernelBootIDProvider(path.string()).GetBootID();
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);
    EXPECT_EQ(bootID, "boot-1");
}

TEST_F(KernelBootIDProviderTest, MissingOrEmptyBootID)
{
    const auto path = cTestDir / "boot_id";

    EXPECT_TRUE(KernelBootIDProvider(path.string()).GetBootID().mError.Is(ErrorEnum::eNotFound));

    ASSERT_TRUE(common::utils::WriteFile(path, "").IsNone());

    EXPECT_TRUE(KernelBootIDProvider(path.string()).GetBootID().mError.Is(ErrorEnum::eFailed));

    ASSERT_TRUE(common::utils::WriteFile(path, " \n").IsNone());

    EXPECT_TRUE(KernelBootIDProvider(path.string()).GetBootID().mError.Is(ErrorEnum::eFailed));
}

} // namespace aos::sm::launcher::utils
