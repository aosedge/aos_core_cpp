/*
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <functional>
#include <memory>
#include <vector>

#include <Poco/JSON/Object.h>
#include <gtest/gtest.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>
#include <core/common/tools/fs.hpp>

#include <common/ocispec/ocispec.hpp>
#include <common/utils/json.hpp>

using namespace testing;

namespace {

std::atomic<int> sReadErrno {0};

} // namespace

// File read is intercepted to inject the read errors of the integrity checked storage, which can't be reproduced with a
// regular file.
extern "C" ssize_t read(int fd, void* buf, size_t count)
{
    if (const auto readErrno = sReadErrno.load(); readErrno != 0) {
        errno = readErrno;

        return -1;
    }

    return static_cast<ssize_t>(syscall(SYS_read, fd, buf, count));
}

namespace aos::common::jsonprovider {

namespace {

/***********************************************************************************************************************
 * Consts
 **********************************************************************************************************************/

constexpr auto cTestBaseDir       = "ocispec_test_dir";
const auto     cImageIndexPath    = fs::JoinPath(cTestBaseDir, "image_index.json");
constexpr auto cImageIndex        = R"({
    "schemaVersion": 2,
    "mediaType": "application/vnd.oci.image.index.v1+json",
    "manifests": [
        {
            "mediaType": "application/vnd.oci.image.manifest.v1+json",
            "digest": "sha256:129abeb509f55870ec19f24eba0caecccee3f0e055c467e1df8513bdcddc746f",
            "size": 1018,
            "platform": {
                "architecture": "amd64",
                "variant": "6",
                "os": "linux",
                "os.version": "6.0.8",
                "os.features": [
                    "feature1",
                    "feature2"
                ]
            }
        }
    ]
}
)";
const auto     cImageManifestPath = fs::JoinPath(cTestBaseDir, "image_manifest.json");
constexpr auto cImageManifest     = R"({
    "schemaVersion": 2,
    "config": {
        "mediaType": "application/vnd.oci.image.config.v1+json",
        "digest": "sha256:a9fd89f4f021b5cd92fc993506886c243f024d4e4d863bc4939114c05c0b5f60",
        "size": 288
    },
    "aosService": {
        "mediaType": "application/vnd.aos.service.config.v1+json",
        "digest": "sha256:7bcbb9f29c1dd8e1d8a61eccdcf7eeeb3ec6072effdf6723707b5f4ead062e9c",
        "size": 322
    },
    "layers": [
        {
            "mediaType": "application/vnd.oci.image.layer.v1.tar+gzip",
            "digest": "sha256:129abeb509f55870ec19f24eba0caecccee3f0e055c467e1df8513bdcddc746f",
            "size": 1018
        }
    ]
}
)";
const auto     cImageConfigPath   = fs::JoinPath(cTestBaseDir, "image_config.json");
constexpr auto cImageConfig       = R"(
{
    "architecture": "x86_64",
    "author": "gtest",
    "created": "2024-12-31T23:59:59Z",
    "os": "Linux",
    "osVersion": "6.0.8",
    "variant": "6",
    "config": {
        "exposedPorts": {
            "8080/tcp": {},
            "53/udp": {}
        },
        "cmd": [
            "test-cmd",
            "arg1",
            "arg2"
        ],
        "entrypoint": [
            "test-entrypoint",
            "arg1",
            "arg2"
        ],
        "env": [
            "env0",
            "env1",
            "env2",
            "env3",
            "env4",
            "env5"
        ],
        "workingDir": "/test-working-dir"
    },
    "rootfs": {
        "type": "layers",
        "diff_ids": [
            "sha256:129abeb509f55870ec19f24eba0caecccee3f0e055c467e1df8513bdcddc746f"
        ]
    }
}
)";
const auto     cItemConfigPath    = fs::JoinPath(cTestBaseDir, "item_config.json");
constexpr auto cItemConfig        = R"(
{
    "created": "2024-12-31T23:59:59Z",
    "author": "Aos cloud",
    "architecture": "x86",
    "balancingPolicy": "disabled",
    "hostname": "test-hostname",
    "runtimes": [
        {
            "codename": "crun"
        },
        {
            "codename": "runc"
        }
    ],
    "runParameters": {
        "startInterval": "PT1M",
        "startBurst": 0,
        "restartInterval": "PT5M"
    },
    "offlineTTL": "P1DT3H",
    "quotas": {
        "cpuLimit": 100,
        "ramLimit": 200,
        "storageLimit": 300,
        "stateLimit": 400,
        "tmpLimit": 500,
        "uploadSpeed": 600,
        "downloadSpeed": 700,
        "noFileLimit": 800,
        "pidsLimit": 900
    },
    "alertRules": {
        "ram": {
            "minTimeout": "PT1M",
            "minThreshold": 10,
            "maxThreshold": 20
        },
        "cpu": {
            "minTimeout": "PT2M",
            "minThreshold": 15,
            "maxThreshold": 25
        },
        "storage": {
            "name": "storage-name",
            "minTimeout": "PT3M",
            "minThreshold": 20,
            "maxThreshold": 30
        },
        "upload": {
            "minTimeout": "PT4M",
            "minThreshold": 250,
            "maxThreshold": 350
        },
        "download": {
            "minTimeout": "PT5M",
            "minThreshold": 300,
            "maxThreshold": 400
        }
    },
    "sysctl": {
        "key1": "value1",
        "key2": "value2"
    },
    "config": {
        "Entrypoint": [
            "python3"
        ],
        "Cmd": [
            "-u",
            "main.py"
        ],
        "WorkingDir": "/"
    },
    "allowedConnections": {
        "9931560c-be75-4f60-9abf-08297d905332/8087-8088/tcp": {},
        "9931560c-be75-4f60-9abf-08297d905332/1515/udp": {}
    },
    "resources": [
        {"name": "resource1", "mode": "rw"},
        {"name": "resource2", "mode": "ro"},
        {"name": "resource3", "mode": ""}
    ],
    "permissions":{
        "vis": {
            "Attribute.Body.Vehicle.VIN": "r",
            "Signal.Doors.*": "r"
        },
        "systemCore": {
            "Services.Restart": "w",
            "SomeRole": "rw",
            "AnotherRole": "r"
        }
    },
    "dependencies": [
        {
            "identity": {
                "id": "a1b2c3d4-0000-0000-0000-000000000001",
                "codename": "runtime1",
                "type": "service"
            },
            "versions": ">=1.0.0,<2.0.0",
            "includePreRelease": true,
            "condition": "completed"
        },
        {
            "identity": {
                "id": "a1b2c3d4-0000-0000-0000-000000000002"
            },
            "versions": "2.0.0-beta1"
        }
    ]
}
)";

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

aos::oci::LinuxDevice CreateLinuxDevice()
{
    return aos::oci::LinuxDevice {"/dev/device1", "rwm", 1, 2, {1}, {2}, {3}};
}

aos::oci::LinuxResources CreateLinuxResources()
{
    aos::oci::LinuxResources res;

    res.mDevices.EmplaceBack("device1", "rwm", false);

    res.mMemory.SetValue({1, 2, 3, 4, 5, 6, true, true, true});
    res.mCPU.SetValue({10, 11, 12, 13, 14, 15, StaticString<aos::oci::cMaxParamLen>("cpu0"),
        StaticString<aos::oci::cMaxParamLen>("mem0"), 16});
    res.mPids.SetValue({20});

    return res;
}

std::unique_ptr<aos::oci::RuntimeConfig> CreateRuntimeConfig()
{
    auto res = std::make_unique<aos::oci::RuntimeConfig>();

    aos::oci::CreateExampleRuntimeConfig(*res);

    aos::oci::Linux lnx;
    lnx.mResources.EmplaceValue(CreateLinuxResources());
    lnx.mDevices.EmplaceBack(CreateLinuxDevice());

    res->mLinux.SetValue(lnx);

    return res;
}

Poco::JSON::Object::Ptr ToJSON(const aos::RunParameters& params)
{
    Poco::JSON::Object object {Poco::JSON_PRESERVE_KEY_ORDER};

    if (params.mStartInterval.HasValue()) {
        object.set("startInterval", params.mStartInterval->ToISO8601String().CStr());
    }

    if (params.mStartBurst.HasValue()) {
        object.set("startBurst", *params.mStartBurst);
    }

    if (params.mRestartInterval.HasValue()) {
        object.set("restartInterval", params.mRestartInterval->ToISO8601String().CStr());
    }

    auto runParams = Poco::makeShared<Poco::JSON::Object>(object);

    runParams->set("runParameters", object);

    return runParams;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

std::string MakeImageConfigWithPorts(const std::string& ports)
{
    return R"(
{
    "architecture": "x86_64",
    "author": "gtest",
    "created": "2024-12-31T23:59:59Z",
    "os": "Linux",
    "osVersion": "6.0.8",
    "variant": "6",
    "config": {
        "exposedPorts": {
)" + ports
        + R"(
        },
        "workingDir": "/test-working-dir"
    },
    "rootfs": {
        "type": "layers",
        "diff_ids": [
            "sha256:129abeb509f55870ec19f24eba0caecccee3f0e055c467e1df8513bdcddc746f"
        ]
    }
}
)";
}

std::string MakeItemConfigWithPermissions(const std::string& permissions)
{
    return R"(
{
    "author": "gtest",
    "skipResourceLimits": false,
    "permissions": {
)" + permissions
        + R"(
    }
}
)";
}

using LoadFunc = std::function<Error(oci::OCISpec&, const String&)>;

template <typename T, typename Method>
LoadFunc MakeLoadFunc(Method method)
{
    return [method](oci::OCISpec& ociSpec, const String& path) {
        auto object = std::make_unique<T>();

        return (ociSpec.*method)(path, *object);
    };
}

std::vector<LoadFunc> GetLoadFuncs()
{
    return {
        MakeLoadFunc<aos::oci::ImageIndex>(&oci::OCISpec::LoadImageIndex),
        MakeLoadFunc<aos::oci::ImageManifest>(&oci::OCISpec::LoadImageManifest),
        MakeLoadFunc<aos::oci::ImageConfig>(&oci::OCISpec::LoadImageConfig),
        MakeLoadFunc<aos::oci::ItemConfig>(&oci::OCISpec::LoadItemConfig),
        MakeLoadFunc<aos::oci::RuntimeConfig>(&oci::OCISpec::LoadRuntimeConfig),
    };
}

class OCISpecTest : public Test {
public:
    void SetUp() override
    {
        tests::utils::InitLog();

        fs::ClearDir(cTestBaseDir);

        fs::WriteStringToFile(cImageIndexPath, cImageIndex, S_IRUSR | S_IWUSR);
        fs::WriteStringToFile(cImageManifestPath, cImageManifest, S_IRUSR | S_IWUSR);
        fs::WriteStringToFile(cImageConfigPath, cImageConfig, S_IRUSR | S_IWUSR);
        fs::WriteStringToFile(cItemConfigPath, cItemConfig, S_IRUSR | S_IWUSR);
    }

    void TearDown() override { sReadErrno = 0; }

    oci::OCISpec mOCISpec;
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(OCISpecTest, LoadAndSaveImageIndex)
{
    auto lhsImageIndex = std::make_unique<aos::oci::ImageIndex>();
    auto rhsImageIndex = std::make_unique<aos::oci::ImageIndex>();

    const auto cSavePath = fs::JoinPath(cTestBaseDir, "image-index-save.json");

    auto err = mOCISpec.LoadImageIndex(cImageIndexPath, *lhsImageIndex);

    ASSERT_TRUE(err.IsNone()) << "LoadImageIndex failed: " << tests::utils::ErrorToStr(err);
    ASSERT_TRUE(mOCISpec.SaveImageIndex(cSavePath, *lhsImageIndex).IsNone());
    ASSERT_TRUE(mOCISpec.LoadImageIndex(cSavePath, *rhsImageIndex).IsNone());

    ASSERT_EQ(*lhsImageIndex, *rhsImageIndex);
}

TEST_F(OCISpecTest, LoadAndSaveImageManifest)
{
    auto lhsManifest = std::make_unique<aos::oci::ImageManifest>();
    auto rhsManifest = std::make_unique<aos::oci::ImageManifest>();

    const auto cSavePath = fs::JoinPath(cTestBaseDir, "image-manifest-save.json");

    ASSERT_TRUE(mOCISpec.LoadImageManifest(cImageManifestPath, *lhsManifest).IsNone());
    ASSERT_TRUE(mOCISpec.SaveImageManifest(cSavePath, *lhsManifest).IsNone());
    ASSERT_TRUE(mOCISpec.LoadImageManifest(cSavePath, *rhsManifest).IsNone());

    ASSERT_EQ(*lhsManifest, *rhsManifest);
}

TEST_F(OCISpecTest, LoadAndSaveImageIndexWithArtifactType)
{
    const auto cLoadPath = fs::JoinPath(cTestBaseDir, "image-index-artifact.json");
    const auto cSavePath = fs::JoinPath(cTestBaseDir, "image-index-artifact-save.json");

    fs::WriteStringToFile(cLoadPath,
        R"({"schemaVersion": 2, "mediaType": "application/vnd.oci.image.index.v1+json",)"
        R"( "artifactType": "application/vnd.aos.item.v1"})",
        S_IRUSR | S_IWUSR);

    auto lhsImageIndex = std::make_unique<aos::oci::ImageIndex>();
    auto rhsImageIndex = std::make_unique<aos::oci::ImageIndex>();

    ASSERT_TRUE(mOCISpec.LoadImageIndex(cLoadPath, *lhsImageIndex).IsNone());

    EXPECT_STREQ(lhsImageIndex->mArtifactType.CStr(), "application/vnd.aos.item.v1");
    EXPECT_TRUE(lhsImageIndex->mManifests.IsEmpty());

    ASSERT_TRUE(mOCISpec.SaveImageIndex(cSavePath, *lhsImageIndex).IsNone());
    ASSERT_TRUE(mOCISpec.LoadImageIndex(cSavePath, *rhsImageIndex).IsNone());

    EXPECT_EQ(*lhsImageIndex, *rhsImageIndex);
}

TEST_F(OCISpecTest, LoadAndSaveImageManifestWithItemConfig)
{
    const auto cLoadPath = fs::JoinPath(cTestBaseDir, "image-manifest-item-config.json");
    const auto cSavePath = fs::JoinPath(cTestBaseDir, "image-manifest-item-config-save.json");

    fs::WriteStringToFile(cLoadPath, R"({
        "schemaVersion": 2,
        "config": {
            "mediaType": "application/vnd.oci.image.config.v1+json",
            "digest": "sha256:a9fd89f4f021b5cd92fc993506886c243f024d4e4d863bc4939114c05c0b5f60",
            "size": 288
        },
        "aosItemConfig": {
            "mediaType": "application/vnd.aos.item.config.v1+json",
            "digest": "sha256:7bcbb9f29c1dd8e1d8a61eccdcf7eeeb3ec6072effdf6723707b5f4ead062e9c",
            "size": 322
        }
    })",
        S_IRUSR | S_IWUSR);

    auto lhsManifest = std::make_unique<aos::oci::ImageManifest>();
    auto rhsManifest = std::make_unique<aos::oci::ImageManifest>();

    ASSERT_TRUE(mOCISpec.LoadImageManifest(cLoadPath, *lhsManifest).IsNone());

    ASSERT_TRUE(lhsManifest->mItemConfig.HasValue());
    EXPECT_EQ(lhsManifest->mItemConfig->mSize, 322U);
    EXPECT_TRUE(lhsManifest->mLayers.IsEmpty());

    ASSERT_TRUE(mOCISpec.SaveImageManifest(cSavePath, *lhsManifest).IsNone());
    ASSERT_TRUE(mOCISpec.LoadImageManifest(cSavePath, *rhsManifest).IsNone());

    EXPECT_EQ(*lhsManifest, *rhsManifest);
}

TEST_F(OCISpecTest, LoadAndSaveImageConfig)
{
    auto lhsImageConfig = std::make_unique<aos::oci::ImageConfig>();
    auto rhsImageConfig = std::make_unique<aos::oci::ImageConfig>();

    const auto cSavePath = fs::JoinPath(cTestBaseDir, "image-config-save.json");

    ASSERT_TRUE(mOCISpec.LoadImageConfig(cImageConfigPath, *lhsImageConfig).IsNone());
    ASSERT_TRUE(mOCISpec.SaveImageConfig(cSavePath, *lhsImageConfig).IsNone());
    ASSERT_TRUE(mOCISpec.LoadImageConfig(cSavePath, *rhsImageConfig).IsNone());

    ASSERT_EQ(*lhsImageConfig, *rhsImageConfig);
}

TEST_F(OCISpecTest, LoadImageConfigWithRTPSPortRange)
{
    const auto cPath = fs::JoinPath(cTestBaseDir, "image-config-rtps.json");

    std::string ports;

    for (uint16_t port = 7410; port <= 7450; ++port) {
        ports += (ports.empty() ? "" : ",\n") + std::string("            \"") + std::to_string(port) + "/udp\": {}";
    }

    fs::WriteStringToFile(cPath, MakeImageConfigWithPorts(ports).c_str(), S_IRUSR | S_IWUSR);

    auto imageConfig = std::make_unique<aos::oci::ImageConfig>();

    auto err = mOCISpec.LoadImageConfig(cPath, *imageConfig);

    ASSERT_TRUE(err.IsNone()) << "LoadImageConfig failed: " << tests::utils::ErrorToStr(err);

    ASSERT_EQ(imageConfig->mConfig.mExposedPorts.Size(), 41U);
    EXPECT_EQ(imageConfig->mConfig.mExposedPorts[0], "7410/udp");
    EXPECT_EQ(imageConfig->mConfig.mExposedPorts[40], "7450/udp");
}

TEST_F(OCISpecTest, LoadImageConfigWithMaxExposedPorts)
{
    const auto cPath = fs::JoinPath(cTestBaseDir, "image-config-max-ports.json");

    std::string ports;

    for (size_t i = 0; i < aos::cMaxNumExposedPorts; ++i) {
        ports += (ports.empty() ? "" : ",\n") + std::string("            \"") + std::to_string(7000 + i) + "/udp\": {}";
    }

    fs::WriteStringToFile(cPath, MakeImageConfigWithPorts(ports).c_str(), S_IRUSR | S_IWUSR);

    auto imageConfig = std::make_unique<aos::oci::ImageConfig>();

    auto err = mOCISpec.LoadImageConfig(cPath, *imageConfig);

    ASSERT_TRUE(err.IsNone()) << "LoadImageConfig failed: " << tests::utils::ErrorToStr(err);

    EXPECT_EQ(imageConfig->mConfig.mExposedPorts.Size(), aos::cMaxNumExposedPorts);
}

TEST_F(OCISpecTest, LoadImageConfigTooManyExposedPortsFails)
{
    const auto cPath = fs::JoinPath(cTestBaseDir, "image-config-too-many-ports.json");

    std::string ports;

    for (size_t i = 0; i < aos::cMaxNumExposedPorts + 1; ++i) {
        ports += (ports.empty() ? "" : ",\n") + std::string("            \"") + std::to_string(7000 + i) + "/udp\": {}";
    }

    fs::WriteStringToFile(cPath, MakeImageConfigWithPorts(ports).c_str(), S_IRUSR | S_IWUSR);

    auto imageConfig = std::make_unique<aos::oci::ImageConfig>();

    EXPECT_FALSE(mOCISpec.LoadImageConfig(cPath, *imageConfig).IsNone());
}

TEST_F(OCISpecTest, LoadAndSaveRuntimeConfig)
{
    auto lhsRuntimeConfig = CreateRuntimeConfig();
    auto rhsRuntimeConfig = std::make_unique<aos::oci::RuntimeConfig>();

    const auto cSavePath = fs::JoinPath(cTestBaseDir, "runtime-config-save.json");

    ASSERT_TRUE(mOCISpec.SaveRuntimeConfig(cSavePath, *lhsRuntimeConfig).IsNone());
    ASSERT_TRUE(mOCISpec.LoadRuntimeConfig(cSavePath, *rhsRuntimeConfig).IsNone());

    ASSERT_EQ(*lhsRuntimeConfig, *rhsRuntimeConfig);
}

TEST_F(OCISpecTest, LoadAndSaveItemConfig)
{
    auto lhsItemConfig = std::make_unique<aos::oci::ItemConfig>();
    auto rhsItemConfig = std::make_unique<aos::oci::ItemConfig>();

    const auto cSavePath = fs::JoinPath(cTestBaseDir, "item-config-save.json");

    auto err = mOCISpec.LoadItemConfig(cItemConfigPath, *lhsItemConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mOCISpec.SaveItemConfig(cSavePath, *lhsItemConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    err = mOCISpec.LoadItemConfig(cSavePath, *rhsItemConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    ASSERT_EQ(*lhsItemConfig, *rhsItemConfig);

    ASSERT_EQ(lhsItemConfig->mPermissions.Size(), 2);

    auto itVisPerms = lhsItemConfig->mPermissions.FindIf([](const auto& perm) { return perm.mName == "vis"; });
    ASSERT_TRUE(itVisPerms != lhsItemConfig->mPermissions.end());

    auto checkKeyAndValue = [](const auto& perms, const char* key, const char* value) {
        auto it = std::find_if(perms.begin(), perms.end(), [key](const auto& perm) { return perm.mFunction == key; });
        ASSERT_TRUE(it != perms.end());

        EXPECT_STREQ(it->mPermissions.CStr(), value);
    };

    ASSERT_EQ(itVisPerms->mPermissions.Size(), 2);
    checkKeyAndValue(itVisPerms->mPermissions, "Attribute.Body.Vehicle.VIN", "r");
    checkKeyAndValue(itVisPerms->mPermissions, "Signal.Doors.*", "r");

    auto itSystemCorePems
        = lhsItemConfig->mPermissions.FindIf([](const auto& perm) { return perm.mName == "systemCore"; });
    ASSERT_TRUE(itSystemCorePems != lhsItemConfig->mPermissions.end());

    ASSERT_EQ(itSystemCorePems->mPermissions.Size(), 3);
    checkKeyAndValue(itSystemCorePems->mPermissions, "Services.Restart", "w");
    checkKeyAndValue(itSystemCorePems->mPermissions, "SomeRole", "rw");
    checkKeyAndValue(itSystemCorePems->mPermissions, "AnotherRole", "r");

    // Check dependencies
    {
        ASSERT_EQ(lhsItemConfig->mDependencies.Size(), 2);

        auto& dep1 = lhsItemConfig->mDependencies[0];
        EXPECT_STREQ(dep1.mItemID.CStr(), "a1b2c3d4-0000-0000-0000-000000000001");
        EXPECT_STREQ(dep1.mVersions.CStr(), ">=1.0.0,<2.0.0");
        EXPECT_TRUE(dep1.mIncludePreRelease);
        EXPECT_STREQ(dep1.mCondition.ToString().CStr(), "completed");

        auto& dep2 = lhsItemConfig->mDependencies[1];
        EXPECT_STREQ(dep2.mItemID.CStr(), "a1b2c3d4-0000-0000-0000-000000000002");
        EXPECT_STREQ(dep2.mVersions.CStr(), "2.0.0-beta1");
        EXPECT_FALSE(dep2.mIncludePreRelease);
        EXPECT_STREQ(dep2.mCondition.ToString().CStr(), "started");
    }
}

TEST_F(OCISpecTest, LoadItemConfigWithLongPermissionKeys)
{
    const auto        cPath   = fs::JoinPath(cTestBaseDir, "item-config-long-permission-keys.json");
    const std::string cVSSKey = "Vehicle.CarlaSimulation.ChaosWheel.Row1.Left.LateralSlipAngle";
    const std::string cMaxLenKey(aos::cFunctionLen, 'k');

    fs::WriteStringToFile(cPath,
        MakeItemConfigWithPermissions(R"("kuksa": {")" + cVSSKey + R"(": "r", ")" + cMaxLenKey + R"(": "rw"})").c_str(),
        S_IRUSR | S_IWUSR);

    auto itemConfig = std::make_unique<aos::oci::ItemConfig>();

    auto err = mOCISpec.LoadItemConfig(cPath, *itemConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    ASSERT_EQ(itemConfig->mPermissions.Size(), 1);
    EXPECT_EQ(itemConfig->mPermissions[0].mName, "kuksa");

    const auto& perms = itemConfig->mPermissions[0].mPermissions;

    ASSERT_EQ(perms.Size(), 2);
    EXPECT_TRUE(perms.Contains(FunctionPermissions {cVSSKey.c_str(), "r"}));
    EXPECT_TRUE(perms.Contains(FunctionPermissions {cMaxLenKey.c_str(), "rw"}));
}

TEST_F(OCISpecTest, LoadItemConfigPermissionsExceedLimitsFails)
{
    struct TestCase {
        std::string mPermissions;
        std::string mErrMessage;
    };

    auto makeKeys = [](size_t count) {
        std::string keys;

        for (size_t i = 0; i < count; ++i) {
            keys += (keys.empty() ? "" : ", ") + std::string("\"key") + std::to_string(i) + "\": \"r\"";
        }

        return keys;
    };

    auto makeServers = [](size_t count) {
        std::string servers;

        for (size_t i = 0; i < count; ++i) {
            servers += (servers.empty() ? "" : ", ") + std::string("\"server") + std::to_string(i) + "\": {}";
        }

        return servers;
    };

    const auto longKey    = std::string(aos::cFunctionLen + 1, 'k');
    const auto longServer = std::string(aos::cFuncServiceLen + 1, 's');

    const std::vector<TestCase> testCases = {
        {R"("kuksa": {")" + longKey + R"(": "r"})", "permission key too long: " + longKey},
        {R"("kuksa": {"key": ")" + std::string(aos::cPermissionsLen + 1, 'r') + R"("})",
            "permission value too long: key"},
        {R"(")" + longServer + R"(": {"key": "r"})", "functional server name too long: " + longServer},
        {R"("kuksa": {)" + makeKeys(aos::cFunctionsMaxCount + 1) + "}", "too many permission keys: kuksa"},
        {makeServers(aos::cFuncServiceMaxCount + 1), "too many functional servers"},
    };

    for (size_t i = 0; i < testCases.size(); ++i) {
        LOG_DBG() << "Running test case #" << i;

        const auto cPath = fs::JoinPath(cTestBaseDir, "item-config-permissions-limits.json");

        fs::WriteStringToFile(
            cPath, MakeItemConfigWithPermissions(testCases[i].mPermissions).c_str(), S_IRUSR | S_IWUSR);

        auto itemConfig = std::make_unique<aos::oci::ItemConfig>();

        auto err = mOCISpec.LoadItemConfig(cPath, *itemConfig);

        EXPECT_TRUE(err.Is(ErrorEnum::eNoMemory)) << tests::utils::ErrorToStr(err);
        EXPECT_EQ(std::string(err.Message()), testCases[i].mErrMessage.substr(0, AOS_CONFIG_TOOLS_ERROR_MESSAGE_LEN));
    }
}

TEST_F(OCISpecTest, LoadItemConfigInvalidDependencyFails)
{
    const std::vector<std::string> dependencies = {
        R"({"versions": "1.0.0"})",
        R"({"identity": {"codename": "runtime1", "type": "service"}, "versions": "1.0.0"})",
        R"({"identity": {"id": ""}, "versions": "1.0.0"})",
        R"({"identity": {"id": "item1"}})",
        R"({"identity": {"id": "item1"}, "versions": "1.0.0", "condition": "after"})",
        R"({"identity": {"id": ")" + std::string(aos::cIDLen + 1, 'a') + R"("}, "versions": "1.0.0"})",
        R"({"identity": {"id": "item1"}, "versions": ")" + std::string(aos::oci::cVersionsDepsLen + 1, '1') + R"("})",
    };

    for (const auto& dependency : dependencies) {
        LOG_DBG() << "Running test case" << Log::Field("dependency", dependency.c_str());

        const auto cPath = fs::JoinPath(cTestBaseDir, "item-config-invalid-dependency.json");

        fs::WriteStringToFile(cPath, (R"({"dependencies": [)" + dependency + "]}").c_str(), S_IRUSR | S_IWUSR);

        auto itemConfig = std::make_unique<aos::oci::ItemConfig>();

        auto err = mOCISpec.LoadItemConfig(cPath, *itemConfig);

        EXPECT_FALSE(err.IsNone()) << dependency;
    }
}

TEST_F(OCISpecTest, LoadItemConfigDependenciesExceedLimitFails)
{
    const auto cPath = fs::JoinPath(cTestBaseDir, "item-config-dependencies-exceed-limit.json");

    std::string dependencies;

    for (size_t i = 0; i <= aos::oci::cMaxNumRuntimeDeps; ++i) {
        if (!dependencies.empty()) {
            dependencies += ",";
        }

        dependencies += R"({"identity": {"id": "item)" + std::to_string(i) + R"("}, "versions": "1.0.0"})";
    }

    fs::WriteStringToFile(cPath, (R"({"dependencies": [)" + dependencies + "]}").c_str(), S_IRUSR | S_IWUSR);

    auto itemConfig = std::make_unique<aos::oci::ItemConfig>();

    EXPECT_TRUE(mOCISpec.LoadItemConfig(cPath, *itemConfig).Is(ErrorEnum::eNoMemory));
}

TEST_F(OCISpecTest, LoadReadErrorIsIntegrity)
{
    for (const auto readErrno : {EIO, EBADMSG}) {
        for (const auto& load : GetLoadFuncs()) {
            sReadErrno     = readErrno;
            const auto err = load(mOCISpec, cImageIndexPath);
            sReadErrno     = 0;

            EXPECT_TRUE(err.Is(ErrorEnum::eIntegrity))
                << "errno: " << readErrno << ", error: " << tests::utils::ErrorToStr(err);
        }
    }
}

TEST_F(OCISpecTest, LoadOtherReadErrorIsReturnedAsIs)
{
    for (const auto& load : GetLoadFuncs()) {
        sReadErrno     = EPERM;
        const auto err = load(mOCISpec, cImageIndexPath);
        sReadErrno     = 0;

        EXPECT_EQ(err.Value(), ErrorEnum::eRuntime) << tests::utils::ErrorToStr(err);
        EXPECT_EQ(err.Code(), EPERM) << tests::utils::ErrorToStr(err);
    }
}

TEST_F(OCISpecTest, LoadMissingFileIsNotFound)
{
    const auto cMissingPath = fs::JoinPath(cTestBaseDir, "missing.json");

    for (const auto& load : GetLoadFuncs()) {
        const auto err = load(mOCISpec, cMissingPath);

        EXPECT_TRUE(err.Is(ErrorEnum::eNotFound)) << tests::utils::ErrorToStr(err);
    }
}

TEST_F(OCISpecTest, LoadMalformedFileIsNotIntegrity)
{
    const auto cMalformedPath = fs::JoinPath(cTestBaseDir, "malformed.json");

    ASSERT_TRUE(fs::WriteStringToFile(cMalformedPath, "{\"schemaVersion\": ", S_IRUSR | S_IWUSR).IsNone());

    for (const auto& load : GetLoadFuncs()) {
        const auto err = load(mOCISpec, cMalformedPath);

        EXPECT_TRUE(err.Is(ErrorEnum::eInvalidArgument)) << tests::utils::ErrorToStr(err);
    }
}

TEST_F(OCISpecTest, ServiceConfigFromFileRunParams)
{
    const std::vector<aos::RunParameters> runParams = {
        {{0}, {}, {}},
        {{}, {0}, {}},
        {{}, {}, {0}},
        {{}, {}, {}},
        {{1 * aos::Time::cSeconds}, {1 * aos::Time::cSeconds}, {1}},
    };

    for (size_t i = 0; i < runParams.size(); ++i) {
        LOG_DBG() << "Running test case #" << i;

        auto configPath = fs::JoinPath(cTestBaseDir, "run-params-config-");
        configPath.Append(std::to_string(i).c_str()).Append(".json");

        EXPECT_EQ(common::utils::WriteJsonToFile(ToJSON(runParams[i]), configPath.CStr()), ErrorEnum::eNone);

        auto expectedItemConfig            = std::make_unique<aos::oci::ItemConfig>();
        expectedItemConfig->mRunParameters = runParams[i];
        auto parsedItemConfig              = std::make_unique<aos::oci::ItemConfig>();

        ASSERT_EQ(mOCISpec.LoadItemConfig(configPath, *parsedItemConfig), ErrorEnum::eNone);
        ASSERT_EQ(expectedItemConfig->mRunParameters, parsedItemConfig->mRunParameters);
    }
}

TEST_F(OCISpecTest, ItemConfigAllFieldsRoundTrip)
{
    constexpr auto cJSON = R"({
        "created": "2024-12-31T23:59:59Z",
        "author": "gtest",
        "skipResourceLimits": true,
        "hostname": "my-host",
        "balancingPolicy": "disabled",
        "runtimes": [{"codename": "runc"}, {"codename": "crun"}],
        "runParameters": {"startBurst": 3, "startInterval": "PT10S", "restartInterval": "PT20S"},
        "sysctl": {"net.ipv4.ip_forward": "1", "kernel.msgmax": 8192},
        "offlineTTL": "P1D",
        "quotas": {
            "cpuDMIPSLimit": 1, "ramLimit": 2, "pidsLimit": 3, "noFileLimit": 4, "tmpLimit": 5, "stateLimit": 6,
            "storageLimit": 7, "uploadSpeed": 8, "downloadSpeed": 9, "uploadLimit": 10, "downloadLimit": 11
        },
        "requestedResources": {"cpu": 100, "ram": 200, "storage": 300, "state": 400},
        "allowedConnections": {"service1/8080-tcp": {}, "service2/9090-tcp": {}},
        "resources": [{"name": "res1", "mode": "rw"}, {"name": "res2"}],
        "permissions": {"vis": {"Signal.Doors": "r"}},
        "alertRules": {
            "ram": {"minTimeout": "PT30S", "minThreshold": 10.5, "maxThreshold": 90.5},
            "cpu": {"minThreshold": 20, "maxThreshold": 80},
            "partitions": [{"name": "storage", "minTimeout": "PT1M", "minThreshold": 30, "maxThreshold": 70}],
            "download": {"minTimeout": "PT5S", "minThreshold": 100, "maxThreshold": 200},
            "upload": {"minThreshold": 300, "maxThreshold": 400}
        }
    })";

    const auto cLoadPath = fs::JoinPath(cTestBaseDir, "item-config-all.json");
    const auto cSavePath = fs::JoinPath(cTestBaseDir, "item-config-all-save.json");

    fs::WriteStringToFile(cLoadPath, cJSON, S_IRUSR | S_IWUSR);

    auto itemConfig = std::make_unique<aos::oci::ItemConfig>();

    auto err = mOCISpec.LoadItemConfig(cLoadPath, *itemConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_TRUE(itemConfig->mSkipResourceLimits);
    ASSERT_TRUE(itemConfig->mHostname.HasValue());
    EXPECT_EQ(*itemConfig->mHostname, "my-host");
    ASSERT_EQ(itemConfig->mRuntimes.Size(), 2);
    EXPECT_EQ(itemConfig->mRuntimes[1], "crun");

    ASSERT_TRUE(itemConfig->mRunParameters.mStartBurst.HasValue());
    EXPECT_EQ(*itemConfig->mRunParameters.mStartBurst, 3);
    ASSERT_TRUE(itemConfig->mRunParameters.mStartInterval.HasValue());
    ASSERT_TRUE(itemConfig->mRunParameters.mRestartInterval.HasValue());
    EXPECT_EQ(itemConfig->mSysctl.Size(), 2);

    EXPECT_EQ(*itemConfig->mQuotas.mCPUDMIPSLimit, 1);
    EXPECT_EQ(*itemConfig->mQuotas.mRAMLimit, 2);
    EXPECT_EQ(*itemConfig->mQuotas.mPIDsLimit, 3);
    EXPECT_EQ(*itemConfig->mQuotas.mNoFileLimit, 4);
    EXPECT_EQ(*itemConfig->mQuotas.mTmpLimit, 5);
    EXPECT_EQ(*itemConfig->mQuotas.mStateLimit, 6);
    EXPECT_EQ(*itemConfig->mQuotas.mStorageLimit, 7);
    EXPECT_EQ(*itemConfig->mQuotas.mUploadSpeed, 8);
    EXPECT_EQ(*itemConfig->mQuotas.mDownloadSpeed, 9);
    EXPECT_EQ(*itemConfig->mQuotas.mUploadLimit, 10);
    EXPECT_EQ(*itemConfig->mQuotas.mDownloadLimit, 11);

    ASSERT_TRUE(itemConfig->mRequestedResources.HasValue());
    EXPECT_EQ(*itemConfig->mRequestedResources->mCPU, 100);
    EXPECT_EQ(*itemConfig->mRequestedResources->mRAM, 200);
    EXPECT_EQ(*itemConfig->mRequestedResources->mStorage, 300);
    EXPECT_EQ(*itemConfig->mRequestedResources->mState, 400);

    EXPECT_EQ(itemConfig->mAllowedConnections.Size(), 2);
    ASSERT_EQ(itemConfig->mResources.Size(), 2);
    EXPECT_EQ(itemConfig->mResources[0].mMode, "rw");
    EXPECT_TRUE(itemConfig->mResources[1].mMode.IsEmpty());

    ASSERT_TRUE(itemConfig->mAlertRules.HasValue());
    ASSERT_TRUE(itemConfig->mAlertRules->mRAM.HasValue());
    EXPECT_EQ(itemConfig->mAlertRules->mRAM->mMinThreshold, 10.5);
    EXPECT_EQ(itemConfig->mAlertRules->mRAM->mMaxThreshold, 90.5);
    EXPECT_EQ(itemConfig->mAlertRules->mRAM->mMinTimeout, 30 * Time::cSeconds);
    ASSERT_TRUE(itemConfig->mAlertRules->mCPU.HasValue());
    ASSERT_EQ(itemConfig->mAlertRules->mPartitions.Size(), 1);
    EXPECT_EQ(itemConfig->mAlertRules->mPartitions[0].mName, "storage");
    EXPECT_EQ(itemConfig->mAlertRules->mPartitions[0].mMinTimeout, 1 * Time::cMinutes);
    ASSERT_TRUE(itemConfig->mAlertRules->mDownload.HasValue());
    EXPECT_EQ(itemConfig->mAlertRules->mDownload->mMinTimeout, 5 * Time::cSeconds);
    ASSERT_TRUE(itemConfig->mAlertRules->mUpload.HasValue());
    EXPECT_EQ(itemConfig->mAlertRules->mUpload->mMaxThreshold, 400);

    err = mOCISpec.SaveItemConfig(cSavePath, *itemConfig);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    auto reloaded = std::make_unique<aos::oci::ItemConfig>();

    err = mOCISpec.LoadItemConfig(cSavePath, *reloaded);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(*itemConfig, *reloaded);
}

TEST_F(OCISpecTest, LoadItemConfigMalformedFails)
{
    const std::string cLong(100000, 'x');

    const std::vector<std::string> cases = {
        R"("created": "bad")",
        R"("balancingPolicy": "bad")",
        R"("runtimes": [{"codename": ")" + cLong + R"("}])",
        R"("runParameters": {"startInterval": "bad"})",
        R"("runParameters": {"restartInterval": "bad"})",
        R"("offlineTTL": "bad")",
        R"("resources": [{"name": ")" + cLong + R"(", "mode": "r"}])",
        R"("resources": [{"name": "n", "mode": ")" + cLong + R"("}])",
        R"("alertRules": {"ram": {"minTimeout": "bad", "minThreshold": 1, "maxThreshold": 2}})",
        R"("alertRules": {"download": {"minTimeout": "bad", "minThreshold": 1, "maxThreshold": 2}})",
        R"("permissions": 5)",
    };

    for (const auto& field : cases) {
        const auto cPath = fs::JoinPath(cTestBaseDir, "item-config-malformed.json");

        fs::WriteStringToFile(
            cPath, (R"({"author": "gtest", "skipResourceLimits": false, )" + field + "}").c_str(), S_IRUSR | S_IWUSR);

        auto itemConfig = std::make_unique<aos::oci::ItemConfig>();

        EXPECT_FALSE(mOCISpec.LoadItemConfig(cPath, *itemConfig).IsNone()) << field.substr(0, 200);
    }
}

TEST_F(OCISpecTest, LoadItemConfigOverflowFails)
{
    auto build = [](const std::string& key, const std::string& element, size_t count) {
        std::string result = R"({"author": "gtest", "skipResourceLimits": false, ")" + key + R"(": )";

        const bool isObject = element.front() == '"' && key == "allowedConnections";

        result += isObject ? "{" : "[";

        for (size_t i = 0; i < count; ++i) {
            result += (i ? "," : "") + (isObject ? "\"c" + std::to_string(i) + "\": {}" : element);
        }

        result += isObject ? "}" : "]";

        return result + "}";
    };

    const std::vector<std::string> cases = {
        build("runtimes", R"({"codename": "r"})", 1000),
        build("resources", R"({"name": "n", "mode": "r"})", 1000),
        build("allowedConnections", R"("x")", 1000),
        build("alertRules\": {\"partitions", R"({"name": "n", "minThreshold": 1, "maxThreshold": 2})", 1000) + "}",
    };

    for (const auto& body : cases) {
        const auto cPath = fs::JoinPath(cTestBaseDir, "item-config-overflow.json");

        fs::WriteStringToFile(cPath, body.c_str(), S_IRUSR | S_IWUSR);

        auto itemConfig = std::make_unique<aos::oci::ItemConfig>();

        auto err = mOCISpec.LoadItemConfig(cPath, *itemConfig);

        EXPECT_FALSE(err.IsNone()) << body.substr(0, 100);
    }
}

TEST_F(OCISpecTest, RuntimeConfigFullJSONRoundTrip)
{
    constexpr auto cJSON = R"({
        "ociVersion": "1.0.2",
        "hostname": "host",
        "process": {
            "terminal": true,
            "noNewPrivileges": true,
            "user": {"uid": 1, "gid": 2, "umask": 18, "additionalGids": [3, 4], "username": "user"},
            "args": ["/bin/app", "--flag"],
            "env": ["A=B", "C=D"],
            "cwd": "/",
            "capabilities": {
                "bounding": ["CAP_A"], "effective": ["CAP_B"], "inheritable": ["CAP_C"],
                "permitted": ["CAP_D"], "ambient": ["CAP_E"]
            },
            "rlimits": [{"type": "RLIMIT_NOFILE", "hard": 2048, "soft": 1024}]
        },
        "root": {"path": "rootfs", "readonly": true},
        "mounts": [{"destination": "/proc", "type": "proc", "source": "proc", "options": ["nosuid", "noexec"]}],
        "linux": {
            "sysctl": {"net.ipv4.ip_forward": "1"},
            "resources": {
                "devices": [{"allow": true, "type": "c", "access": "rwm", "major": 1, "minor": 3}],
                "memory": {
                    "limit": 1, "reservation": 2, "swap": 3, "kernel": 4, "kernelTCP": 5, "swappiness": 6,
                    "disableOOMKiller": true, "useHierarchy": false, "checkBeforeUpdate": true
                },
                "cpu": {
                    "shares": 1, "quota": 2, "burst": 3, "period": 4, "realtimeRuntime": 5, "realtimePeriod": 6,
                    "cpus": "0-1", "mems": "0", "idle": 1
                },
                "pids": {"limit": 100}
            },
            "cgroupsPath": "/cg",
            "namespaces": [{"type": "pid"}, {"type": "network", "path": "/proc/1/ns/net"}],
            "devices": [{"path": "/dev/x", "type": "c", "major": 1, "minor": 2, "fileMode": 438, "uid": 3, "gid": 4}],
            "maskedPaths": ["/proc/kcore"],
            "readonlyPaths": ["/proc/sys"]
        },
        "vm": {
            "hypervisor": {"path": "/usr/bin/xl", "parameters": ["-v"]},
            "kernel": {"path": "/boot/vmlinuz", "parameters": ["quiet"]},
            "hwConfig": {
                "deviceTree": "/boot/dt", "vCPUs": 2, "memKB": 4096, "dtDevs": ["dev1"], "irqs": [1, 2],
                "iomems": [{"firstGFN": 1, "firstMFN": 2, "nrMFNs": 3}]
            }
        }
    })";

    const auto cLoadPath = fs::JoinPath(cTestBaseDir, "runtime-config-full.json");
    const auto cSavePath = fs::JoinPath(cTestBaseDir, "runtime-config-full-save.json");

    fs::WriteStringToFile(cLoadPath, cJSON, S_IRUSR | S_IWUSR);

    auto config = std::make_unique<aos::oci::RuntimeConfig>();

    auto err = mOCISpec.LoadRuntimeConfig(cLoadPath, *config);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(config->mHostname, "host");
    ASSERT_TRUE(config->mProcess.HasValue());
    EXPECT_TRUE(config->mProcess->mTerminal);
    EXPECT_EQ(config->mProcess->mUser.mAdditionalGIDs.Size(), 2);
    EXPECT_EQ(config->mProcess->mUser.mUsername, "user");
    ASSERT_TRUE(config->mProcess->mCapabilities.HasValue());
    EXPECT_EQ(config->mProcess->mCapabilities->mAmbient.Size(), 1);
    EXPECT_EQ(config->mProcess->mRlimits.Size(), 1);

    ASSERT_TRUE(config->mLinux.HasValue());
    EXPECT_EQ(config->mLinux->mNamespaces.Size(), 2);
    EXPECT_EQ(config->mLinux->mDevices.Size(), 1);
    EXPECT_EQ(config->mLinux->mMaskedPaths.Size(), 1);
    EXPECT_EQ(config->mLinux->mReadonlyPaths.Size(), 1);
    EXPECT_EQ(config->mLinux->mSysctl.Size(), 1);
    ASSERT_TRUE(config->mLinux->mResources.HasValue());
    ASSERT_TRUE(config->mLinux->mResources->mMemory.HasValue());
    EXPECT_EQ(*config->mLinux->mResources->mMemory->mSwappiness, 6);
    ASSERT_TRUE(config->mLinux->mResources->mCPU.HasValue());
    EXPECT_EQ(*config->mLinux->mResources->mCPU->mCpus, "0-1");
    ASSERT_TRUE(config->mLinux->mResources->mPids.HasValue());
    EXPECT_EQ(config->mLinux->mResources->mPids->mLimit, 100);

    ASSERT_TRUE(config->mVM.HasValue());
    EXPECT_EQ(config->mVM->mHypervisor.mPath, "/usr/bin/xl");
    EXPECT_EQ(config->mVM->mKernel.mParameters.Size(), 1);
    EXPECT_EQ(config->mVM->mHWConfig.mVCPUs, 2);
    EXPECT_EQ(config->mVM->mHWConfig.mIRQs.Size(), 2);
    EXPECT_EQ(config->mVM->mHWConfig.mIOMEMs.Size(), 1);

    err = mOCISpec.SaveRuntimeConfig(cSavePath, *config);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    auto reloaded = std::make_unique<aos::oci::RuntimeConfig>();

    err = mOCISpec.LoadRuntimeConfig(cSavePath, *reloaded);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(*config, *reloaded);
}

TEST_F(OCISpecTest, LoadRuntimeConfigMalformedFails)
{
    auto many = [](const std::string& element) {
        std::string result = "[";

        for (int i = 0; i < 3000; ++i) {
            result += (i ? "," : "") + element;
        }

        return result + "]";
    };

    const std::string cProcess = R"("process": {"terminal": false, "noNewPrivileges": false, "cwd": "/", )";

    const std::vector<std::string> cases = {
        cProcess + R"("user": {"uid": 1, "gid": 1, "additionalGids": )" + many("1") + "}}",
        cProcess + R"("args": )" + many(R"("a")") + "}",
        cProcess + R"("env": )" + many(R"("a")") + "}",
        cProcess + R"("capabilities": {"bounding": )" + many(R"("a")") + "}}",
        cProcess + R"("capabilities": {"effective": )" + many(R"("a")") + "}}",
        cProcess + R"("capabilities": {"inheritable": )" + many(R"("a")") + "}}",
        cProcess + R"("capabilities": {"permitted": )" + many(R"("a")") + "}}",
        cProcess + R"("capabilities": {"ambient": )" + many(R"("a")") + "}}",
        cProcess + R"("rlimits": )" + many(R"({"type": "t", "hard": 1, "soft": 1})") + "}",
        R"("mounts": )" + many(R"({"destination": "d", "type": "t", "source": "s"})"),
        R"("mounts": [{"destination": "d", "type": "t", "source": "s", "options": )" + many(R"("o")") + "}]",
        R"("linux": {"namespaces": [{"type": "bad"}]})",
        R"("linux": {"namespaces": )" + many(R"({"type": "pid"})") + "}",
        R"("linux": {"devices": )" + many(R"({"path": "p", "type": "c", "major": 1, "minor": 1})") + "}",
        R"("linux": {"maskedPaths": )" + many(R"("p")") + "}",
        R"("linux": {"readonlyPaths": )" + many(R"("p")") + "}",
        R"("linux": {"resources": {"devices": )" + many(R"({"allow": true, "type": "c", "access": "r"})") + "}}}",
        R"("vm": {"hypervisor": {"path": "p", "parameters": )" + many(R"("a")") + "}}",
        R"("vm": {"kernel": {"path": "p", "parameters": )" + many(R"("a")") + "}}",
        R"("vm": {"hwConfig": {"dtDevs": )" + many(R"("a")") + "}}",
        R"("vm": {"hwConfig": {"irqs": )" + many("1") + "}}",
        R"("vm": {"hwConfig": {"iomems": )" + many(R"({"firstGFN": 1, "firstMFN": 2, "nrMFNs": 3})") + "}}",
    };

    for (const auto& field : cases) {
        const auto cPath = fs::JoinPath(cTestBaseDir, "runtime-config-malformed.json");

        fs::WriteStringToFile(
            cPath, (R"({"ociVersion": "1.0.2", "hostname": "h", )" + field + "}").c_str(), S_IRUSR | S_IWUSR);

        auto config = std::make_unique<aos::oci::RuntimeConfig>();

        EXPECT_FALSE(mOCISpec.LoadRuntimeConfig(cPath, *config).IsNone()) << field.substr(0, 200);
    }
}

} // namespace aos::common::jsonprovider
