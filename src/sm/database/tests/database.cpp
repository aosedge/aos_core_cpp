/*
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fstream>
#include <iostream>

#include <gmock/gmock.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <sm/database/database.hpp>

using namespace testing;

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

namespace {

aos::InstanceIdent CreateInstanceIdent(const std::string& itemID, const std::string& subjectID, uint32_t instance,
    aos::UpdateItemType type = aos::UpdateItemTypeEnum::eService, const std::string& version = "1.0.0")
{
    aos::InstanceIdent ident;

    ident.mItemID    = itemID.c_str();
    ident.mSubjectID = subjectID.c_str();
    ident.mInstance  = instance;
    ident.mType      = type;
    ident.mVersion   = version.c_str();

    return ident;
}

aos::InstanceInfo CreateInstanceInfo(
    const std::string& itemID, const std::string& subjectID, uint32_t instance, uint32_t uid = 10)
{
    aos::InstanceInfo info;

    info.mItemID         = itemID.c_str();
    info.mSubjectID      = subjectID.c_str();
    info.mInstance       = instance;
    info.mType           = aos::UpdateItemTypeEnum::eService;
    info.mVersion        = "1.0.0";
    info.mManifestDigest = "sha256:digest123";
    info.mRuntimeID      = "runtime-1";
    info.mOwnerID        = "owner-1";
    info.mSubjectType    = aos::SubjectTypeEnum::eUser;
    info.mUID            = uid;
    info.mGID            = uid + 1;
    info.mPriority       = 20;
    info.mStoragePath    = "storage-path";
    info.mStatePath      = "state-path";

    return info;
}

aos::common::imagemanager::DeployableItemInfo CreateDeployableItem(const char* itemID, const char* version)
{
    aos::common::imagemanager::DeployableItemInfo item;

    item.mItemID     = itemID;
    item.mType       = aos::UpdateItemTypeEnum::eService;
    item.mVersion    = version;
    item.mState      = aos::ItemStateEnum::eInstalled;
    item.mRootDigest = "sha256:root";
    item.mTimestamp  = aos::Time::Now();

    return item;
}

aos::common::imagemanager::ItemBlobInfo CreateItemBlob(const char* digest, bool isLayer, const char* diffID)
{
    aos::common::imagemanager::ItemBlobInfo blob;

    blob.mMediaType
        = isLayer ? "application/vnd.oci.image.layer.v1.tar+gzip" : "application/vnd.oci.image.manifest.v1+json";
    blob.mDigest  = digest;
    blob.mSize    = 1024;
    blob.mIsLayer = isLayer;
    blob.mDiffID  = diffID;

    return blob;
}

aos::sm::launcher::runtimes::RuntimeInstanceData CreateRuntimeInstance(const std::string& runtimeID,
    const std::string& version, aos::InstanceState state = aos::InstanceStateEnum::eActive,
    const aos::Error& error = aos::ErrorEnum::eNone)
{
    aos::sm::launcher::runtimes::RuntimeInstanceData instance;
    const auto                                       manifestDigest = "sha256:" + version;

    static_cast<aos::InstanceIdent&>(instance)
        = CreateInstanceIdent("rootfs", "nodeType", 0, aos::UpdateItemTypeEnum::eComponent);
    instance.mRuntimeID      = runtimeID.c_str();
    instance.mManifestDigest = manifestDigest.c_str();
    instance.mVersion        = version.c_str();
    instance.mState          = state;
    instance.mError          = error;

    return instance;
}

bool HasColumn(const std::string& dbPath, const std::string& tableName, const std::string& columnName)
{
    Poco::Data::Session session("SQLite", dbPath);
    size_t              count = 0;

    session << "SELECT COUNT(*) FROM pragma_table_info(?) WHERE name = ?;", Poco::Data::Keywords::bind(tableName),
        Poco::Data::Keywords::bind(columnName), Poco::Data::Keywords::into(count), Poco::Data::Keywords::now;

    return count != 0;
}

int GetSchemaVersion(const std::string& dbPath)
{
    Poco::Data::Session session("SQLite", dbPath);
    int                 version = 0;

    session << "SELECT version FROM SchemaVersion LIMIT 1;", Poco::Data::Keywords::into(version),
        Poco::Data::Keywords::now;

    return version;
}

std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream file(path);

    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

void ExecSQL(const std::string& dbPath, const std::string& sql)
{
    Poco::Data::Session session("SQLite", dbPath);

    session << sql, Poco::Data::Keywords::now;
}

aos::sm::networkmanager::InstanceNetworkInfo CreateFullInstanceNetworkInfo()
{
    aos::sm::networkmanager::InstanceNetworkInfo info;

    info.mInstanceID = "instance-1";
    info.mNetworkID  = "network-1";
    info.mHostIfName = "veth-1";

    auto& config = info.mNetworkConfig;

    config.mInstanceIdent = CreateInstanceIdent("service-1", "subject-1", 2);
    config.mHostname      = "hostname";
    config.mIngressKbit   = 100;
    config.mEgressKbit    = 200;
    config.mUploadLimit   = 300;
    config.mDownloadLimit = 400;

    EXPECT_TRUE(config.mAliases.PushBack("alias-1").IsNone());
    EXPECT_TRUE(config.mAliases.PushBack("alias-2").IsNone());
    EXPECT_TRUE(config.mExposedPorts.PushBack("8080/tcp").IsNone());
    EXPECT_TRUE(config.mAllowedConnections.PushBack("service-2/9000/udp").IsNone());
    EXPECT_TRUE(config.mHosts.PushBack(aos::Host("10.0.0.5", "host-1")).IsNone());
    EXPECT_TRUE(config.mHosts.PushBack(aos::Host("10.0.0.6", "host-2")).IsNone());

    auto& params = info.mAllocatedParams;

    params.mNetworkID = "network-1";
    params.mSubnet    = "172.17.0.0/16";
    params.mIP        = "172.17.0.2";

    EXPECT_TRUE(params.mDNSServers.PushBack("8.8.8.8").IsNone());
    EXPECT_TRUE(params.mDNSServers.PushBack("1.1.1.1").IsNone());

    aos::FirewallRule rule;

    rule.mDstIP   = "172.18.0.2";
    rule.mDstPort = "9000";
    rule.mProto   = "udp";
    rule.mSrcIP   = "172.17.0.2";

    EXPECT_TRUE(params.mFirewallRules.PushBack(rule).IsNone());

    return info;
}

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class DatabaseTest : public Test {
protected:
    void SetUp() override
    {
        aos::tests::utils::InitLog();

        namespace fs = std::filesystem;

        // Use source directory for migration files (next to test source file)
        fs::path sourceDir = fs::path(__FILE__).parent_path();
        mWorkingDir        = sourceDir / "database_test";

        // Clean up on start (after mWorkingDir is set)
        fs::remove_all(mWorkingDir);
        fs::create_directories(mWorkingDir);

        // Point directly to source migration directory
        auto migrationDir = fs::canonical(sourceDir / ".." / "migration");

        mMigrationConfig.mMigrationPath       = migrationDir.string();
        mMigrationConfig.mMergedMigrationPath = (mWorkingDir / "merged-migration").string();
    }

    void TearDown() override { std::filesystem::remove_all(mWorkingDir); }

protected:
    std::filesystem::path          mWorkingDir;
    aos::common::config::Migration mMigrationConfig;
    aos::sm::database::Database    mDB;
};

/***********************************************************************************************************************
 * Tests - imagemanager::StorageItf
 **********************************************************************************************************************/

TEST_F(DatabaseTest, DeployableItems)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    const auto item1 = CreateDeployableItem("item1", "1.0.0");
    const auto item2 = CreateDeployableItem("item2", "1.0.0");

    auto err = mDB.AddDeployableItem(item1);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    err = mDB.AddDeployableItem(item2);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    err = mDB.AddItemBlob(item1.mItemID, item1.mVersion, CreateItemBlob("sha256:manifest", false, ""));
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    auto items = std::make_unique<aos::StaticArray<aos::common::imagemanager::DeployableItemInfo, 2>>();

    err = mDB.GetAllDeployableItems(*items);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    ASSERT_EQ(items->Size(), 2);
    EXPECT_EQ((*items)[0], item1);
    EXPECT_EQ((*items)[1], item2);

    auto [used, usedErr] = mDB.IsBlobUsed("sha256:manifest");
    ASSERT_TRUE(usedErr.IsNone()) << aos::tests::utils::ErrorToStr(usedErr);
    EXPECT_TRUE(used);

    err = mDB.RemoveDeployableItem(item1.mItemID, item1.mVersion);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    size_t count = 0;

    Tie(count, err) = mDB.GetDeployableItemsCount();
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);
    EXPECT_EQ(count, 1);
}

TEST_F(DatabaseTest, IsLayerUsed)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    const auto item1 = CreateDeployableItem("item1", "1.0.0");
    const auto item2 = CreateDeployableItem("item2", "1.0.0");

    ASSERT_TRUE(mDB.AddDeployableItem(item1).IsNone());
    ASSERT_TRUE(mDB.AddDeployableItem(item2).IsNone());

    // Both items reference the same layer through different blobs.
    ASSERT_TRUE(
        mDB.AddItemBlob(item1.mItemID, item1.mVersion, CreateItemBlob("sha256:layer1", true, "sha256:diff")).IsNone());
    ASSERT_TRUE(
        mDB.AddItemBlob(item2.mItemID, item2.mVersion, CreateItemBlob("sha256:layer2", true, "sha256:diff")).IsNone());

    // A blob which is not a layer doesn't reference a layer even if its diff ID matches.
    ASSERT_TRUE(mDB.AddItemBlob(item2.mItemID, item2.mVersion, CreateItemBlob("sha256:config", false, "sha256:other"))
                    .IsNone());

    auto [used, err] = mDB.IsLayerUsed("sha256:diff");
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);
    EXPECT_TRUE(used);

    Tie(used, err) = mDB.IsLayerUsed("sha256:other");
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);
    EXPECT_FALSE(used);

    ASSERT_TRUE(mDB.RemoveDeployableItem(item1.mItemID, item1.mVersion).IsNone());

    Tie(used, err) = mDB.IsLayerUsed("sha256:diff");
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);
    EXPECT_TRUE(used);

    ASSERT_TRUE(mDB.RemoveDeployableItem(item2.mItemID, item2.mVersion).IsNone());

    Tie(used, err) = mDB.IsLayerUsed("sha256:diff");
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);
    EXPECT_FALSE(used);
}

/***********************************************************************************************************************
 * Tests - launcher::StorageItf
 **********************************************************************************************************************/

TEST_F(DatabaseTest, UpdateInstanceInfo)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    auto instanceInfo = CreateInstanceInfo("service-1", "subject-1", 1);

    auto err = mDB.UpdateInstanceInfo(instanceInfo);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    err = mDB.UpdateInstanceInfo(instanceInfo);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);
}

TEST_F(DatabaseTest, RemoveInstanceInfo)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    auto ident = CreateInstanceIdent("unknown", "unknown", 0);

    ASSERT_TRUE(mDB.RemoveInstanceInfo(ident).Is(aos::ErrorEnum::eNotFound));

    auto instanceInfo = CreateInstanceInfo("service-1", "subject-1", 1);

    ASSERT_TRUE(mDB.UpdateInstanceInfo(instanceInfo).IsNone());

    ident = CreateInstanceIdent("service-1", "subject-1", 1);

    ASSERT_TRUE(mDB.RemoveInstanceInfo(ident).IsNone());
}

TEST_F(DatabaseTest, GetAllInstancesInfos)
{
    auto err = mDB.Init(mWorkingDir.string(), mMigrationConfig);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    auto instanceInfo        = CreateInstanceInfo("service-1", "subject-1", 1);
    instanceInfo.mPersistent = true;

    err = mDB.UpdateInstanceInfo(instanceInfo);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    // aos::InstanceInfoArray result;
    auto result = std::make_unique<aos::InstanceInfoArray>();

    err = mDB.GetAllInstancesInfos(*result);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    ASSERT_EQ(result->Size(), 1);

    auto& resultRef = result->Back();

    EXPECT_EQ(resultRef.mItemID, instanceInfo.mItemID);
    EXPECT_EQ(resultRef.mSubjectID, instanceInfo.mSubjectID);
    EXPECT_EQ(resultRef.mInstance, instanceInfo.mInstance);
    EXPECT_EQ(resultRef.mType, instanceInfo.mType);
    EXPECT_TRUE(resultRef.mPersistent);
    EXPECT_EQ(resultRef.mManifestDigest, instanceInfo.mManifestDigest);
    EXPECT_EQ(resultRef.mRuntimeID, instanceInfo.mRuntimeID);
    EXPECT_EQ(resultRef.mSubjectType, instanceInfo.mSubjectType);
    EXPECT_EQ(resultRef.mUID, instanceInfo.mUID);
    EXPECT_EQ(resultRef.mGID, instanceInfo.mGID);
    EXPECT_EQ(resultRef.mPriority, instanceInfo.mPriority);
    EXPECT_EQ(resultRef.mStoragePath, instanceInfo.mStoragePath);
    EXPECT_EQ(resultRef.mStatePath, instanceInfo.mStatePath);
}

TEST_F(DatabaseTest, GetAllInstancesInfosWithComplexFields)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::InstanceInfo instanceInfo;

    instanceInfo.mItemID         = "service-1";
    instanceInfo.mSubjectID      = "subject-1";
    instanceInfo.mInstance       = 1;
    instanceInfo.mType           = aos::UpdateItemTypeEnum::eService;
    instanceInfo.mManifestDigest = "sha256:digest123";
    instanceInfo.mRuntimeID      = "runtime-1";
    instanceInfo.mSubjectType    = aos::SubjectTypeEnum::eUser;
    instanceInfo.mUID            = 1000;
    instanceInfo.mGID            = 1001;
    instanceInfo.mPriority       = 10;
    instanceInfo.mStoragePath    = "/storage";
    instanceInfo.mStatePath      = "/state";

    // Add env vars
    aos::EnvVar envVar1;
    envVar1.mName  = "VAR1";
    envVar1.mValue = "value1";
    instanceInfo.mEnvVars.PushBack(envVar1);

    aos::EnvVar envVar2;
    envVar2.mName  = "VAR2";
    envVar2.mValue = "value2";
    instanceInfo.mEnvVars.PushBack(envVar2);

    // Add monitoring params
    instanceInfo.mMonitoringParams.EmplaceValue();
    instanceInfo.mMonitoringParams.GetValue().mAlertRules.EmplaceValue();
    instanceInfo.mMonitoringParams.GetValue().mAlertRules.GetValue().mRAM.EmplaceValue();
    instanceInfo.mMonitoringParams.GetValue().mAlertRules.GetValue().mRAM.GetValue().mMinThreshold = 50;
    instanceInfo.mMonitoringParams.GetValue().mAlertRules.GetValue().mRAM.GetValue().mMaxThreshold = 90;
    instanceInfo.mMonitoringParams.GetValue().mAlertRules.GetValue().mRAM.GetValue().mMinTimeout
        = aos::Duration(1000000000);

    ASSERT_TRUE(mDB.UpdateInstanceInfo(instanceInfo).IsNone());

    auto result = std::make_unique<aos::InstanceInfoArray>();

    ASSERT_TRUE(mDB.GetAllInstancesInfos(*result).IsNone());

    ASSERT_EQ(result->Size(), 1);
    EXPECT_EQ((*result)[0], instanceInfo);
}

TEST_F(DatabaseTest, GetAllInstancesInfosExceedsLimit)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    for (size_t i = 0; i < aos::cMaxNumInstances + 1; ++i) {
        auto instanceInfo = CreateInstanceInfo("service-1", "subject-1", i);

        ASSERT_TRUE(mDB.UpdateInstanceInfo(instanceInfo).IsNone());
    }

    // aos::InstanceInfoArray result;
    auto result = std::make_unique<aos::InstanceInfoArray>();

    EXPECT_TRUE(mDB.GetAllInstancesInfos(*result).Is(aos::ErrorEnum::eNoMemory));
}

/***********************************************************************************************************************
 * Tests - networkmanager::StorageItf
 **********************************************************************************************************************/

TEST_F(DatabaseTest, AddNetworkInfoSucceeds)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::sm::networkmanager::NetworkInfo networkParams {"networkID", "subnet", "ip", 1, "vlanIfName", "bridgeIfName"};

    ASSERT_TRUE(mDB.AddNetworkInfo(networkParams).IsNone());
    ASSERT_TRUE(mDB.AddNetworkInfo(networkParams).Is(aos::ErrorEnum::eFailed));

    ASSERT_TRUE(mDB.RemoveNetworkInfo(networkParams.mNetworkID).IsNone());
}

TEST_F(DatabaseTest, RemoveNetworkInfoReturnsNotFound)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    ASSERT_TRUE(mDB.RemoveNetworkInfo("unknown").Is(aos::ErrorEnum::eNotFound));
}

TEST_F(DatabaseTest, GetNetworksInfoSucceeds)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::StaticArray<aos::sm::networkmanager::NetworkInfo, 2> networks;
    aos::StaticArray<aos::sm::networkmanager::NetworkInfo, 2> expectedNetworks;

    networks.PushBack({"networkID-1", "subnet", "ip", 1, "vlanIfName", "bridgeIfName"});
    networks.PushBack({"networkID-2", "subnet", "ip", 1, "vlanIfName", "bridgeIfName"});

    for (const auto& network : networks) {
        ASSERT_TRUE(mDB.AddNetworkInfo(network).IsNone());
    }

    ASSERT_TRUE(mDB.GetNetworksInfo(expectedNetworks).IsNone());

    EXPECT_EQ(networks, expectedNetworks) << "expected networks are not equal to the result";
}

TEST_F(DatabaseTest, AddInstanceNetworkInfo)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::sm::networkmanager::InstanceNetworkInfo info;
    info.mInstanceID = "instance-1";
    info.mNetworkID  = "network-1";

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info).IsNone());
    EXPECT_TRUE(mDB.AddInstanceNetworkInfo(info).Is(aos::ErrorEnum::eFailed));
}

TEST_F(DatabaseTest, RemoveInstanceNetworkInfo)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::sm::networkmanager::InstanceNetworkInfo info;
    info.mInstanceID = "instance-1";
    info.mNetworkID  = "network-1";

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info).IsNone());
    ASSERT_TRUE(mDB.RemoveInstanceNetworkInfo(info.mInstanceID).IsNone());
    EXPECT_TRUE(mDB.RemoveInstanceNetworkInfo(info.mInstanceID).Is(aos::ErrorEnum::eNotFound));
}

TEST_F(DatabaseTest, GetInstanceNetworksInfo)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::sm::networkmanager::InstanceNetworkInfo info1;
    info1.mInstanceID = "instance-1";
    info1.mNetworkID  = "network-1";
    info1.mHostIfName = "veth-host-1";

    aos::sm::networkmanager::InstanceNetworkInfo info2;
    info2.mInstanceID = "instance-2";
    info2.mNetworkID  = "network-2";
    info2.mHostIfName = "veth-host-2";

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info1).IsNone());
    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info2).IsNone());

    aos::StaticArray<aos::sm::networkmanager::InstanceNetworkInfo, 2> result;

    ASSERT_TRUE(mDB.GetInstanceNetworksInfo(result).IsNone());

    ASSERT_EQ(result.Size(), 2);

    EXPECT_EQ(result[0].mInstanceID, info1.mInstanceID);
    EXPECT_EQ(result[0].mNetworkID, info1.mNetworkID);
    EXPECT_EQ(result[0].mHostIfName, info1.mHostIfName);
    EXPECT_EQ(result[1].mInstanceID, info2.mInstanceID);
    EXPECT_EQ(result[1].mNetworkID, info2.mNetworkID);
    EXPECT_EQ(result[1].mHostIfName, info2.mHostIfName);
}

TEST_F(DatabaseTest, UpdateInstanceNetworkInfoPersistsHostIfName)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::sm::networkmanager::InstanceNetworkInfo info;
    info.mInstanceID = "instance-1";
    info.mNetworkID  = "network-1";
    info.mHostIfName = "veth-initial";

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info).IsNone());

    info.mHostIfName = "veth-updated";

    ASSERT_TRUE(mDB.UpdateInstanceNetworkInfo(info).IsNone());

    aos::StaticArray<aos::sm::networkmanager::InstanceNetworkInfo, 1> result;

    ASSERT_TRUE(mDB.GetInstanceNetworksInfo(result).IsNone());

    ASSERT_EQ(result.Size(), 1);

    EXPECT_EQ(result[0].mInstanceID, info.mInstanceID);
    EXPECT_EQ(result[0].mNetworkID, info.mNetworkID);
    EXPECT_EQ(result[0].mHostIfName, info.mHostIfName);
}

TEST_F(DatabaseTest, GetInstanceNetworksInfoEmpty)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::StaticArray<aos::sm::networkmanager::InstanceNetworkInfo, 2> result;

    ASSERT_TRUE(mDB.GetInstanceNetworksInfo(result).IsNone());
    EXPECT_TRUE(result.IsEmpty());
}

TEST_F(DatabaseTest, SetUpdateAndRemoveTrafficMonitorDataSucceeds)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    const aos::String chain = "chain";
    aos::Time         time  = aos::Time::Now();
    uint64_t          value = 100;

    ASSERT_TRUE(mDB.SetTrafficMonitorData(chain, time, value).IsNone());

    time  = aos::Time::Now();
    value = 200;

    ASSERT_TRUE(mDB.SetTrafficMonitorData(chain, time, value).IsNone());

    aos::Time resTime;
    uint64_t  resValue;

    ASSERT_TRUE(mDB.GetTrafficMonitorData(chain, resTime, resValue).IsNone());

    EXPECT_EQ(resValue, value) << "expected value is not equal to the result";
    EXPECT_EQ(resTime, time) << "expected time is not equal to the result";

    ASSERT_TRUE(mDB.RemoveTrafficMonitorData(chain).IsNone());
    ASSERT_TRUE(mDB.GetTrafficMonitorData(chain, resTime, resValue).Is(aos::ErrorEnum::eNotFound));
}

TEST_F(DatabaseTest, TransactionCommitPersistsWrites)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::sm::networkmanager::InstanceNetworkInfo info1;
    info1.mInstanceID = "instance-1";
    info1.mNetworkID  = "network-1";
    info1.mHostIfName = "veth-initial";

    aos::sm::networkmanager::InstanceNetworkInfo info2;
    info2.mInstanceID = "instance-2";
    info2.mNetworkID  = "network-2";

    ASSERT_TRUE(mDB.BeginTransaction().IsNone());

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info1).IsNone());

    info1.mHostIfName = "veth-updated";

    ASSERT_TRUE(mDB.UpdateInstanceNetworkInfo(info1).IsNone());
    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info2).IsNone());

    ASSERT_TRUE(mDB.CommitTransaction().IsNone());

    aos::StaticArray<aos::sm::networkmanager::InstanceNetworkInfo, 2> result;

    ASSERT_TRUE(mDB.GetInstanceNetworksInfo(result).IsNone());

    ASSERT_EQ(result.Size(), 2);

    EXPECT_EQ(result[0].mInstanceID, info1.mInstanceID);
    EXPECT_EQ(result[0].mHostIfName, info1.mHostIfName);
    EXPECT_EQ(result[1].mInstanceID, info2.mInstanceID);
}

TEST_F(DatabaseTest, TransactionRollbackDiscardsWrites)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::sm::networkmanager::InstanceNetworkInfo committed;
    committed.mInstanceID = "instance-0";
    committed.mNetworkID  = "network-0";

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(committed).IsNone());

    aos::sm::networkmanager::InstanceNetworkInfo staged;
    staged.mInstanceID = "instance-1";
    staged.mNetworkID  = "network-1";

    ASSERT_TRUE(mDB.BeginTransaction().IsNone());

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(staged).IsNone());
    ASSERT_TRUE(mDB.SetTrafficMonitorData("chain", aos::Time::Now(), 100).IsNone());

    ASSERT_TRUE(mDB.RollbackTransaction().IsNone());

    aos::StaticArray<aos::sm::networkmanager::InstanceNetworkInfo, 2> result;

    ASSERT_TRUE(mDB.GetInstanceNetworksInfo(result).IsNone());

    ASSERT_EQ(result.Size(), 1);
    EXPECT_EQ(result[0].mInstanceID, committed.mInstanceID);

    aos::Time resTime;
    uint64_t  resValue = 0;

    EXPECT_TRUE(mDB.GetTrafficMonitorData("chain", resTime, resValue).Is(aos::ErrorEnum::eNotFound));
}

TEST_F(DatabaseTest, TransactionCommitAndRollbackWithoutBeginAreNoOp)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    EXPECT_TRUE(mDB.CommitTransaction().IsNone());
    EXPECT_TRUE(mDB.RollbackTransaction().IsNone());

    aos::sm::networkmanager::InstanceNetworkInfo info;
    info.mInstanceID = "instance-1";
    info.mNetworkID  = "network-1";

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info).IsNone());

    ASSERT_TRUE(mDB.BeginTransaction().IsNone());
    ASSERT_TRUE(mDB.CommitTransaction().IsNone());

    EXPECT_TRUE(mDB.CommitTransaction().IsNone());
    EXPECT_TRUE(mDB.RollbackTransaction().IsNone());

    aos::StaticArray<aos::sm::networkmanager::InstanceNetworkInfo, 1> result;

    ASSERT_TRUE(mDB.GetInstanceNetworksInfo(result).IsNone());

    ASSERT_EQ(result.Size(), 1);
    EXPECT_EQ(result[0].mInstanceID, info.mInstanceID);
}

/***********************************************************************************************************************
 * Tests - alerts::StorageItf
 **********************************************************************************************************************/

TEST_F(DatabaseTest, JournalCursor)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::StaticString<32> journalCursor;

    ASSERT_TRUE(mDB.GetJournalCursor(journalCursor).IsNone());
    EXPECT_TRUE(journalCursor.IsEmpty());

    ASSERT_TRUE(mDB.SetJournalCursor("cursor").IsNone());

    ASSERT_TRUE(mDB.GetJournalCursor(journalCursor).IsNone());
    EXPECT_EQ(journalCursor, aos::String("cursor"));
}

/***********************************************************************************************************************
 * Tests - launcher::runtimes::StorageItf
 **********************************************************************************************************************/

TEST_F(DatabaseTest, AddAndGetRuntimeInstances)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    // Current and pending instances have the same ident and differ by version.
    const auto current = CreateRuntimeInstance("rootfs-runtime", "1.0.0");
    const auto pending = CreateRuntimeInstance("rootfs-runtime", "2.0.0", aos::InstanceStateEnum::eFailed,
        aos::Error(aos::ErrorEnum::eFailed, EIO, "health check failed"));
    const auto other   = CreateRuntimeInstance("boot-runtime", "1.0.0");

    ASSERT_TRUE(mDB.AddRuntimeInstance(current).IsNone());
    ASSERT_TRUE(mDB.AddRuntimeInstance(pending).IsNone());
    ASSERT_TRUE(mDB.AddRuntimeInstance(other).IsNone());

    aos::StaticArray<aos::sm::launcher::runtimes::RuntimeInstanceData, 4> result;

    ASSERT_TRUE(mDB.GetRuntimeInstances("rootfs-runtime", result).IsNone());

    ASSERT_EQ(result.Size(), 2);
    EXPECT_EQ(result[0], current);
    EXPECT_EQ(result[1], pending);
    EXPECT_STREQ(result[1].mError.Message(), "health check failed");
    EXPECT_EQ(result[1].mError.Code(), EIO);

    result.Clear();

    ASSERT_TRUE(mDB.GetRuntimeInstances("boot-runtime", result).IsNone());

    ASSERT_EQ(result.Size(), 1);
    EXPECT_EQ(result[0], other);

    result.Clear();

    ASSERT_TRUE(mDB.GetRuntimeInstances("unknown-runtime", result).IsNone());
    EXPECT_TRUE(result.IsEmpty());
}

TEST_F(DatabaseTest, AddRuntimeInstanceAlreadyExists)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    auto instance = CreateRuntimeInstance("rootfs-runtime", "1.0.0");

    ASSERT_TRUE(mDB.AddRuntimeInstance(instance).IsNone());

    // The persistent flag and the manifest digest are not part of the key.

    instance.mPersistent     = !instance.mPersistent;
    instance.mManifestDigest = "sha256:other";

    auto err = mDB.AddRuntimeInstance(instance);
    EXPECT_TRUE(err.Is(aos::ErrorEnum::eAlreadyExist)) << aos::tests::utils::ErrorToStr(err);
}

TEST_F(DatabaseTest, UpdateRuntimeInstance)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    auto instance = CreateRuntimeInstance("rootfs-runtime", "2.0.0", aos::InstanceStateEnum::eActivating);

    ASSERT_TRUE(mDB.AddRuntimeInstance(instance).IsNone());

    instance.mPersistent     = true;
    instance.mManifestDigest = "sha256:updated";
    instance.mState          = aos::InstanceStateEnum::eFailed;
    instance.mError          = aos::Error(aos::ErrorEnum::eFailed, "rootfs version mismatch");

    ASSERT_TRUE(mDB.UpdateRuntimeInstance(instance).IsNone());

    aos::StaticArray<aos::sm::launcher::runtimes::RuntimeInstanceData, 1> result;

    ASSERT_TRUE(mDB.GetRuntimeInstances("rootfs-runtime", result).IsNone());

    ASSERT_EQ(result.Size(), 1);
    EXPECT_EQ(result[0], instance);

    // Error is cleared.

    instance.mState = aos::InstanceStateEnum::eActive;
    instance.mError = aos::ErrorEnum::eNone;

    ASSERT_TRUE(mDB.UpdateRuntimeInstance(instance).IsNone());

    result.Clear();

    ASSERT_TRUE(mDB.GetRuntimeInstances("rootfs-runtime", result).IsNone());

    ASSERT_EQ(result.Size(), 1);
    EXPECT_EQ(result[0], instance);
    EXPECT_TRUE(result[0].mError.IsNone());

    // Instance with another version is not found.

    auto err = mDB.UpdateRuntimeInstance(CreateRuntimeInstance("rootfs-runtime", "3.0.0"));
    EXPECT_TRUE(err.Is(aos::ErrorEnum::eNotFound)) << aos::tests::utils::ErrorToStr(err);
}

TEST_F(DatabaseTest, RemoveRuntimeInstance)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    const auto current = CreateRuntimeInstance("rootfs-runtime", "1.0.0");
    const auto pending = CreateRuntimeInstance("rootfs-runtime", "2.0.0", aos::InstanceStateEnum::eActivating);

    ASSERT_TRUE(mDB.AddRuntimeInstance(current).IsNone());
    ASSERT_TRUE(mDB.AddRuntimeInstance(pending).IsNone());

    ASSERT_TRUE(mDB.RemoveRuntimeInstance(current.mRuntimeID, current).IsNone());

    aos::StaticArray<aos::sm::launcher::runtimes::RuntimeInstanceData, 2> result;

    ASSERT_TRUE(mDB.GetRuntimeInstances("rootfs-runtime", result).IsNone());

    ASSERT_EQ(result.Size(), 1);
    EXPECT_EQ(result[0], pending);

    auto err = mDB.RemoveRuntimeInstance(current.mRuntimeID, current);
    EXPECT_TRUE(err.Is(aos::ErrorEnum::eNotFound)) << aos::tests::utils::ErrorToStr(err);
}

TEST_F(DatabaseTest, GetRuntimeInstancesExceedsLimit)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    ASSERT_TRUE(mDB.AddRuntimeInstance(CreateRuntimeInstance("rootfs-runtime", "1.0.0")).IsNone());
    ASSERT_TRUE(mDB.AddRuntimeInstance(CreateRuntimeInstance("rootfs-runtime", "2.0.0")).IsNone());

    aos::StaticArray<aos::sm::launcher::runtimes::RuntimeInstanceData, 1> result;

    auto err = mDB.GetRuntimeInstances("rootfs-runtime", result);
    EXPECT_TRUE(err.Is(aos::ErrorEnum::eNoMemory)) << aos::tests::utils::ErrorToStr(err);
}

/***********************************************************************************************************************
 * Tests - serialization of optional and nested fields
 **********************************************************************************************************************/

TEST_F(DatabaseTest, InstanceInfoWithAllMonitoringRulesRoundTrip)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    auto instanceInfo = CreateInstanceInfo("service-1", "subject-1", 1);

    instanceInfo.mMonitoringParams.EmplaceValue();
    instanceInfo.mMonitoringParams.GetValue().mAlertRules.EmplaceValue();

    auto& rules = instanceInfo.mMonitoringParams.GetValue().mAlertRules.GetValue();

    rules.mCPU.EmplaceValue();
    rules.mCPU.GetValue().mMinThreshold = 10;
    rules.mCPU.GetValue().mMaxThreshold = 80;
    rules.mCPU.GetValue().mMinTimeout   = aos::Time::cSeconds * 2;

    rules.mDownload.EmplaceValue();
    rules.mDownload.GetValue().mMinThreshold = 1000;
    rules.mDownload.GetValue().mMaxThreshold = 5000000000;
    rules.mDownload.GetValue().mMinTimeout   = aos::Time::cSeconds * 3;

    rules.mUpload.EmplaceValue();
    rules.mUpload.GetValue().mMinThreshold = 2000;
    rules.mUpload.GetValue().mMaxThreshold = 6000;
    rules.mUpload.GetValue().mMinTimeout   = aos::Time::cSeconds * 4;

    aos::PartitionAlertRule partition;

    partition.mName         = "storage";
    partition.mMinThreshold = 20;
    partition.mMaxThreshold = 90;
    partition.mMinTimeout   = aos::Time::cSeconds * 5;

    ASSERT_TRUE(rules.mPartitions.PushBack(partition).IsNone());

    partition.mName         = "state";
    partition.mMinThreshold = 30;
    partition.mMaxThreshold = 95;

    ASSERT_TRUE(rules.mPartitions.PushBack(partition).IsNone());

    // Second instance has monitoring params without alert rules.
    auto noRulesInfo = CreateInstanceInfo("service-2", "subject-1", 1);

    noRulesInfo.mMonitoringParams.EmplaceValue();

    ASSERT_TRUE(mDB.UpdateInstanceInfo(instanceInfo).IsNone());
    ASSERT_TRUE(mDB.UpdateInstanceInfo(noRulesInfo).IsNone());

    auto result = std::make_unique<aos::StaticArray<aos::InstanceInfo, 2>>();

    auto err = mDB.GetAllInstancesInfos(*result);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    ASSERT_EQ(result->Size(), 2);
    EXPECT_EQ((*result)[0], instanceInfo);
    EXPECT_EQ((*result)[1], noRulesInfo);
    ASSERT_TRUE((*result)[1].mMonitoringParams.HasValue());
    EXPECT_FALSE((*result)[1].mMonitoringParams.GetValue().mAlertRules.HasValue());
}

TEST_F(DatabaseTest, InstanceInfoWithEmptyStoredEnvVars)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    auto withEnv = CreateInstanceInfo("service-1", "subject-1", 1);

    aos::EnvVar envVar;

    envVar.mName  = "VAR1";
    envVar.mValue = "value1";

    ASSERT_TRUE(withEnv.mEnvVars.PushBack(envVar).IsNone());

    auto withoutEnv = CreateInstanceInfo("service-2", "subject-1", 1);

    ASSERT_TRUE(mDB.UpdateInstanceInfo(withEnv).IsNone());
    ASSERT_TRUE(mDB.UpdateInstanceInfo(withoutEnv).IsNone());

    // Rows written by older versions may have empty env vars column.
    ExecSQL(
        (mWorkingDir / "servicemanager.db").string(), "UPDATE instances SET envVars = '' WHERE itemID = 'service-2';");

    auto result = std::make_unique<aos::StaticArray<aos::InstanceInfo, 2>>();

    auto err = mDB.GetAllInstancesInfos(*result);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    ASSERT_EQ(result->Size(), 2);
    EXPECT_EQ((*result)[0], withEnv);
    EXPECT_EQ((*result)[1].mItemID, withoutEnv.mItemID);
    EXPECT_TRUE((*result)[1].mEnvVars.IsEmpty());
}

TEST_F(DatabaseTest, InstanceNetworkInfoWithAllFieldsRoundTrip)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    const auto info = CreateFullInstanceNetworkInfo();

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info).IsNone());

    aos::StaticArray<aos::sm::networkmanager::InstanceNetworkInfo, 1> result;

    auto err = mDB.GetInstanceNetworksInfo(result);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    ASSERT_EQ(result.Size(), 1);

    const auto& config   = result[0].mNetworkConfig;
    const auto& expected = info.mNetworkConfig;

    EXPECT_EQ(result[0].mInstanceID, info.mInstanceID);
    EXPECT_EQ(result[0].mNetworkID, info.mNetworkID);
    EXPECT_EQ(result[0].mHostIfName, info.mHostIfName);
    EXPECT_EQ(config.mInstanceIdent.mItemID, expected.mInstanceIdent.mItemID);
    EXPECT_EQ(config.mInstanceIdent.mSubjectID, expected.mInstanceIdent.mSubjectID);
    EXPECT_EQ(config.mInstanceIdent.mInstance, expected.mInstanceIdent.mInstance);
    EXPECT_EQ(config.mHostname, expected.mHostname);
    EXPECT_EQ(config.mIngressKbit, expected.mIngressKbit);
    EXPECT_EQ(config.mEgressKbit, expected.mEgressKbit);
    EXPECT_EQ(config.mUploadLimit, expected.mUploadLimit);
    EXPECT_EQ(config.mDownloadLimit, expected.mDownloadLimit);
    EXPECT_EQ(config.mAliases, expected.mAliases);
    EXPECT_EQ(config.mExposedPorts, expected.mExposedPorts);
    EXPECT_EQ(config.mAllowedConnections, expected.mAllowedConnections);
    EXPECT_EQ(config.mHosts, expected.mHosts);
    EXPECT_EQ(result[0].mAllocatedParams, info.mAllocatedParams);
}

TEST_F(DatabaseTest, InstanceNetworkInfoWithEmptyStoredConfig)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    const auto info = CreateFullInstanceNetworkInfo();

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info).IsNone());

    ExecSQL((mWorkingDir / "servicemanager.db").string(),
        "UPDATE instancenetwork SET networkConfig = '', allocatedParams = '';");

    aos::StaticArray<aos::sm::networkmanager::InstanceNetworkInfo, 1> result;

    auto err = mDB.GetInstanceNetworksInfo(result);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    ASSERT_EQ(result.Size(), 1);
    EXPECT_EQ(result[0].mInstanceID, info.mInstanceID);
    EXPECT_EQ(result[0].mNetworkConfig, aos::sm::networkmanager::InstanceNetworkConfig {});
    EXPECT_EQ(result[0].mAllocatedParams, aos::InstanceNetworkAllocation {});
}

/***********************************************************************************************************************
 * Tests - limits and not found
 **********************************************************************************************************************/

TEST_F(DatabaseTest, GetNetworksInfoExceedsLimit)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    ASSERT_TRUE(mDB.AddNetworkInfo({"networkID-1", "subnet", "ip", 1, "vlanIfName", "bridgeIfName"}).IsNone());
    ASSERT_TRUE(mDB.AddNetworkInfo({"networkID-2", "subnet", "ip", 2, "vlanIfName", "bridgeIfName"}).IsNone());

    aos::StaticArray<aos::sm::networkmanager::NetworkInfo, 1> networks;

    auto err = mDB.GetNetworksInfo(networks);
    EXPECT_TRUE(err.Is(aos::ErrorEnum::eNoMemory)) << aos::tests::utils::ErrorToStr(err);
}

TEST_F(DatabaseTest, GetInstanceNetworksInfoExceedsLimit)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    aos::sm::networkmanager::InstanceNetworkInfo info;

    info.mNetworkID  = "network-1";
    info.mInstanceID = "instance-1";

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info).IsNone());

    info.mInstanceID = "instance-2";

    ASSERT_TRUE(mDB.AddInstanceNetworkInfo(info).IsNone());

    aos::StaticArray<aos::sm::networkmanager::InstanceNetworkInfo, 1> result;

    auto err = mDB.GetInstanceNetworksInfo(result);
    EXPECT_TRUE(err.Is(aos::ErrorEnum::eNoMemory)) << aos::tests::utils::ErrorToStr(err);
}

TEST_F(DatabaseTest, RemoveTrafficMonitorDataReturnsNotFound)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    auto err = mDB.RemoveTrafficMonitorData("unknown");
    EXPECT_TRUE(err.Is(aos::ErrorEnum::eNotFound)) << aos::tests::utils::ErrorToStr(err);
}

/***********************************************************************************************************************
 * Tests - init
 **********************************************************************************************************************/

TEST_F(DatabaseTest, InitCreatesWorkDirAndIsIdempotent)
{
    const auto workDir = mWorkingDir / "nested" / "dir";

    ASSERT_FALSE(std::filesystem::exists(workDir));

    auto err = mDB.Init(workDir.string(), mMigrationConfig);
    ASSERT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    EXPECT_TRUE(std::filesystem::exists(workDir / "servicemanager.db"));

    err = mDB.Init(workDir.string(), mMigrationConfig);
    EXPECT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);
}

TEST_F(DatabaseTest, InitFailsIfWorkDirCanNotBeCreated)
{
    const auto file = mWorkingDir / "file";

    std::ofstream(file) << "not a directory";

    // The parent of the work dir is a regular file, so the work dir can't be created.
    auto err = mDB.Init((file / "workdir").string(), mMigrationConfig);
    EXPECT_TRUE(err.Is(aos::ErrorEnum::eFailed)) << aos::tests::utils::ErrorToStr(err);

    EXPECT_FALSE(std::filesystem::exists(file / "workdir"));
}

/***********************************************************************************************************************
 * Tests - SQL errors
 **********************************************************************************************************************/

TEST_F(DatabaseTest, MethodsReturnErrorOnMissingTables)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    const auto dbPath = (mWorkingDir / "servicemanager.db").string();

    for (const auto& table : {"imagemanager_blobs", "instances", "network", "trafficmonitor", "instancenetwork",
             "config", "runtimeInstances"}) {
        ExecSQL(dbPath, std::string("DROP TABLE ") + table + ";");
    }

    const auto ident           = CreateInstanceIdent("service-1", "subject-1", 1);
    const auto runtimeInstance = CreateRuntimeInstance("rootfs-runtime", "1.0.0");
    const auto networkInfo     = CreateFullInstanceNetworkInfo();

    auto [used, usedErr] = mDB.IsLayerUsed("sha256:diff");
    EXPECT_TRUE(usedErr.Is(aos::ErrorEnum::eFailed)) << aos::tests::utils::ErrorToStr(usedErr);
    EXPECT_FALSE(used);

    auto instances = std::make_unique<aos::StaticArray<aos::InstanceInfo, 1>>();

    EXPECT_TRUE(mDB.GetAllInstancesInfos(*instances).Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.UpdateInstanceInfo(CreateInstanceInfo("service-1", "subject-1", 1)).Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.RemoveInstanceInfo(ident).Is(aos::ErrorEnum::eFailed));

    aos::StaticArray<aos::sm::networkmanager::NetworkInfo, 1> networks;

    EXPECT_TRUE(mDB.RemoveNetworkInfo("network-1").Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.GetNetworksInfo(networks).Is(aos::ErrorEnum::eFailed));

    aos::Time time;
    uint64_t  value = 0;

    EXPECT_TRUE(mDB.SetTrafficMonitorData("chain", aos::Time::Now(), 1).Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.GetTrafficMonitorData("chain", time, value).Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.RemoveTrafficMonitorData("chain").Is(aos::ErrorEnum::eFailed));

    aos::StaticArray<aos::sm::networkmanager::InstanceNetworkInfo, 1> instanceNetworks;

    EXPECT_TRUE(mDB.AddInstanceNetworkInfo(networkInfo).Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.UpdateInstanceNetworkInfo(networkInfo).Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.RemoveInstanceNetworkInfo(networkInfo.mInstanceID).Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.GetInstanceNetworksInfo(instanceNetworks).Is(aos::ErrorEnum::eFailed));

    aos::StaticString<32> cursor;

    EXPECT_TRUE(mDB.SetJournalCursor("cursor").Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.GetJournalCursor(cursor).Is(aos::ErrorEnum::eFailed));

    aos::StaticArray<aos::sm::launcher::runtimes::RuntimeInstanceData, 1> runtimeInstances;

    EXPECT_TRUE(mDB.AddRuntimeInstance(runtimeInstance).Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.UpdateRuntimeInstance(runtimeInstance).Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.RemoveRuntimeInstance(runtimeInstance.mRuntimeID, runtimeInstance).Is(aos::ErrorEnum::eFailed));
    EXPECT_TRUE(mDB.GetRuntimeInstances(runtimeInstance.mRuntimeID, runtimeInstances).Is(aos::ErrorEnum::eFailed));
}

TEST_F(DatabaseTest, GetAllInstancesInfosFailsOnInvalidStoredType)
{
    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    ASSERT_TRUE(mDB.UpdateInstanceInfo(CreateInstanceInfo("service-1", "subject-1", 1)).IsNone());

    ExecSQL((mWorkingDir / "servicemanager.db").string(), "UPDATE instances SET type = 'invalid';");

    auto result = std::make_unique<aos::StaticArray<aos::InstanceInfo, 1>>();

    EXPECT_FALSE(mDB.GetAllInstancesInfos(*result).IsNone());
}

/***********************************************************************************************************************
 * Tests - migration
 **********************************************************************************************************************/

TEST_F(DatabaseTest, MigratesPreinstalledColumnsToPersistent)
{
    const auto dbPath  = (mWorkingDir / "servicemanager.db").string();
    const auto tables  = {"instances", "runtimeInstances", "imagemanager_items"};
    auto       item    = CreateDeployableItem("service-1", "1.0.0");
    auto       info    = CreateInstanceInfo("service-1", "subject-1", 1);
    auto       runtime = CreateRuntimeInstance("rootfs-runtime", "1.0.0");

    item.mPersistent    = true;
    info.mPersistent    = true;
    runtime.mPersistent = true;

    {
        aos::sm::database::Database db;

        ASSERT_TRUE(db.Init(mWorkingDir.string(), mMigrationConfig).IsNone());
        ASSERT_TRUE(db.AddDeployableItem(item).IsNone());
        ASSERT_TRUE(db.UpdateInstanceInfo(info).IsNone());
        ASSERT_TRUE(db.AddRuntimeInstance(runtime).IsNone());
    }

    // Downgrade to version 8 with the persistent flags stored in the preinstalled columns.
    {
        Poco::Data::Session session("SQLite", dbPath);

        session << ReadFile(std::filesystem::path(mMigrationConfig.mMigrationPath) / "9_update.down.sql"),
            Poco::Data::Keywords::now;
    }

    EXPECT_EQ(GetSchemaVersion(dbPath), 8);

    for (const auto table : tables) {
        EXPECT_TRUE(HasColumn(dbPath, table, "preinstalled")) << table;
        EXPECT_FALSE(HasColumn(dbPath, table, "persistent")) << table;
    }

    ASSERT_TRUE(mDB.Init(mWorkingDir.string(), mMigrationConfig).IsNone());

    EXPECT_EQ(GetSchemaVersion(dbPath), 9);

    for (const auto table : tables) {
        EXPECT_FALSE(HasColumn(dbPath, table, "preinstalled")) << table;
        EXPECT_TRUE(HasColumn(dbPath, table, "persistent")) << table;
    }

    aos::common::imagemanager::DeployableItemInfo storedItem;

    ASSERT_TRUE(mDB.GetDeployableItem("service-1", "1.0.0", storedItem).IsNone());
    EXPECT_TRUE(storedItem.mPersistent);

    aos::StaticArray<aos::InstanceInfo, 1> infos;

    ASSERT_TRUE(mDB.GetAllInstancesInfos(infos).IsNone());
    ASSERT_EQ(infos.Size(), 1);
    EXPECT_TRUE(infos[0].mPersistent);

    aos::StaticArray<aos::sm::launcher::runtimes::RuntimeInstanceData, 1> runtimes;

    ASSERT_TRUE(mDB.GetRuntimeInstances("rootfs-runtime", runtimes).IsNone());
    ASSERT_EQ(runtimes.Size(), 1);
    EXPECT_TRUE(runtimes[0].mPersistent);
}
