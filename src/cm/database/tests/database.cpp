/*
 * Copyright (C) 2025 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fstream>

#include <gmock/gmock.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <cm/database/database.hpp>
#include <common/utils/exception.hpp>

using namespace testing;

namespace aos::cm::database {

namespace {

/***********************************************************************************************************************
 * Utils
 **********************************************************************************************************************/

template <typename T>
std::vector<T> ToVector(const Array<T>& src)
{
    return std::vector<T>(src.begin(), src.end());
}

std::string CreateIndexDigest(const char* itemID, const char* version)
{
    return std::string("sha256:index-") + itemID + "-" + version;
}

InstanceIdent CreateInstanceIdent(const char* itemID, const char* subjectID, uint64_t instance,
    UpdateItemType itemType = UpdateItemTypeEnum::eService, const char* version = "1.0.0")
{
    InstanceIdent ident;

    ident.mItemID    = itemID;
    ident.mSubjectID = subjectID;
    ident.mInstance  = instance;
    ident.mType      = itemType;
    ident.mVersion   = version;

    return ident;
}

storagestate::InstanceInfo CreateStorageStateInstanceInfo(
    const char* itemID, const char* subjectID, uint64_t instance, size_t storageQuota, size_t stateQuota)
{
    storagestate::InstanceInfo info;
    std::vector<uint8_t>       checksum = {0xde, 0xad, 0xbe, 0xef};

    info.mInstanceIdent = CreateInstanceIdent(itemID, subjectID, instance);
    info.mStorageQuota  = storageQuota;
    info.mStateQuota    = stateQuota;
    info.mStateChecksum = Array<uint8_t>(checksum.data(), checksum.size());

    return info;
}

networkmanager::Network CreateNetwork(const char* networkID, const char* subnet, uint64_t vlanID)
{
    networkmanager::Network network;

    network.mNetworkID = networkID;
    network.mSubnet    = subnet;
    network.mVlanID    = vlanID;

    return network;
}

networkmanager::Host CreateHost(const char* nodeID, const char* ip)
{
    networkmanager::Host host;

    host.mNodeID = nodeID;
    host.mIP     = ip;

    return host;
}

networkmanager::Instance CreateInstance(const char* itemID, const char* subjectID, uint64_t instance,
    const char* networkID, const char* nodeID, const char* ip, UpdateItemType itemType = UpdateItemTypeEnum::eService)
{
    networkmanager::Instance inst;

    inst.mInstanceIdent = CreateInstanceIdent(itemID, subjectID, instance, itemType);
    inst.mNetworkID     = networkID;
    inst.mNodeID        = nodeID;
    inst.mIP            = ip;

    // Add sample exposed ports
    networkmanager::ExposedPort port1;
    port1.mProtocol = "tcp";
    port1.mPort     = "8080";
    AOS_ERROR_CHECK_AND_THROW(inst.mExposedPorts.PushBack(port1), "can't add exposed port");

    networkmanager::ExposedPort port2;
    port2.mProtocol = "udp";
    port2.mPort     = "9090";
    AOS_ERROR_CHECK_AND_THROW(inst.mExposedPorts.PushBack(port2), "can't add exposed port");

    networkmanager::ExposedPort port3;
    port3.mProtocol = "udp";
    port3.mPort     = "7400";
    AOS_ERROR_CHECK_AND_THROW(inst.mExposedPorts.PushBack(port3), "can't add exposed port");

    AOS_ERROR_CHECK_AND_THROW(inst.mHosts.EmplaceBack("hostname-service"), "can't add hostname");
    AOS_ERROR_CHECK_AND_THROW(inst.mHosts.EmplaceBack("0.subject.service"), "can't add hostname");

    // Add sample DNS servers
    AOS_ERROR_CHECK_AND_THROW(inst.mDNSServers.EmplaceBack("8.8.8.8"), "can't add DNS server");
    AOS_ERROR_CHECK_AND_THROW(inst.mDNSServers.EmplaceBack("1.1.1.1"), "can't add DNS server");

    return inst;
}

networkmanager::PendingConnection CreatePendingConnection(const char* requesterItemID, const char* requesterSubjectID,
    uint64_t requesterInstance, const char* nodeID, const char* networkID, const char* requesterIP,
    const char* requesterSubnet, const char* targetItemID, const char* port, const char* protocol)
{
    networkmanager::PendingConnection conn;

    conn.mRequesterIdent  = CreateInstanceIdent(requesterItemID, requesterSubjectID, requesterInstance);
    conn.mNodeID          = nodeID;
    conn.mNetworkID       = networkID;
    conn.mRequesterIP     = requesterIP;
    conn.mRequesterSubnet = requesterSubnet;
    conn.mTarget          = targetItemID;
    conn.mPort            = port;
    conn.mProtocol        = protocol;

    return conn;
}

launcher::InstanceInfo CreateLauncherInstanceInfo(const char* itemID, const char* subjectID, uint64_t instance,
    const char* manifestDigest, const char* nodeID, UpdateItemType itemType = UpdateItemTypeEnum::eService,
    launcher::InstanceStateEnum state = launcher::InstanceStateEnum::eCached, bool isUnitSubject = false,
    const char* version = "1.0.0", const char* ownerID = "owner1", SubjectTypeEnum subjectType = SubjectTypeEnum::eUser,
    size_t priority = 0, std::vector<const char*> labels = {}, bool disableRebalancing = false)
{
    launcher::InstanceInfo info;

    info.mInstanceIdent  = CreateInstanceIdent(itemID, subjectID, instance, itemType, version);
    info.mManifestDigest = manifestDigest;
    info.mNodeID         = nodeID;
    info.mPrevNodeID     = "prevNode";
    info.mRuntimeID      = "runc";
    info.mUID            = 1000;
    info.mGID            = 2000;
    info.mTimestamp      = Time::Now();
    info.mState          = state;
    info.mIsUnitSubject  = isUnitSubject;
    info.mIndexDigest    = CreateIndexDigest(itemID, version).c_str();
    info.mOwnerID        = ownerID;
    info.mSubjectType    = subjectType;
    info.mLabels.Clear();
    for (const char* label : labels) {
        AOS_ERROR_CHECK_AND_THROW(info.mLabels.EmplaceBack(label), "can't add label");
    }
    info.mPriority           = priority;
    info.mDisableRebalancing = disableRebalancing;

    return info;
}

common::imagemanager::DeployableItemInfo CreateDeployableItem(const char* itemID, const char* version,
    ItemState state = ItemStateEnum::eInstalled, UpdateItemType type = UpdateItemTypeEnum::eService,
    const char* rootDigest = "sha256:root", bool persistent = false, const Error& error = ErrorEnum::eNone)
{
    common::imagemanager::DeployableItemInfo item;

    item.mItemID     = itemID;
    item.mType       = type;
    item.mVersion    = version;
    item.mPersistent = persistent;
    item.mState      = state;
    item.mError      = error;
    item.mRootDigest = rootDigest;
    item.mTimestamp  = Time::Now();

    return item;
}

common::imagemanager::ItemBlobInfo CreateItemBlob(
    const char* digest, bool isLayer = false, const char* diffID = "", uint64_t size = 1024)
{
    common::imagemanager::ItemBlobInfo blob;

    blob.mMediaType
        = isLayer ? "application/vnd.oci.image.layer.v1.tar+gzip" : "application/vnd.oci.image.manifest.v1+json";
    blob.mDigest  = digest;
    blob.mSize    = size;
    blob.mIsLayer = isLayer;
    blob.mDiffID  = diffID;

    return blob;
}

size_t CountTables(const std::string& dbPath, const std::string& tableName)
{
    Poco::Data::Session session("SQLite", dbPath);
    size_t              count = 0;

    session << "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name = ?;",
        Poco::Data::Keywords::bind(tableName), Poco::Data::Keywords::into(count), Poco::Data::Keywords::now;

    return count;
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

EnvVarInfo CreateEnvVarInfo(const char* name, const char* value, const Optional<Time>& ttl = {})
{
    EnvVarInfo var;

    AOS_ERROR_CHECK_AND_THROW(var.mName.Assign(name), "can't assign name");
    AOS_ERROR_CHECK_AND_THROW(var.mValue.Assign(value), "can't assign value");

    if (ttl.HasValue()) {
        var.mTTL.SetValue(ttl.GetValue());
    }

    return var;
}

EnvVarsInstanceInfo CreateEnvVarsInstanceInfo(const char* itemID = nullptr, const char* subjectID = nullptr,
    std::optional<uint64_t> instance = std::nullopt, const std::vector<std::pair<const char*, const char*>>& vars = {},
    const std::vector<std::tuple<const char*, const char*, Time>>& varsWithTTL = {})
{
    EnvVarsInstanceInfo item;

    if (itemID != nullptr) {
        item.mItemID.SetValue(itemID);
    }

    if (subjectID != nullptr) {
        item.mSubjectID.SetValue(subjectID);
    }

    if (instance) {
        item.mInstance.SetValue(*instance);
    }

    for (const auto& [name, value] : vars) {
        auto var = CreateEnvVarInfo(name, value);
        AOS_ERROR_CHECK_AND_THROW(item.mVariables.PushBack(var), "can't add var");
    }

    for (const auto& [name, value, ttl] : varsWithTTL) {
        auto var = CreateEnvVarInfo(name, value, Optional<Time>(ttl));
        AOS_ERROR_CHECK_AND_THROW(item.mVariables.PushBack(var), "can't add var");
    }

    return item;
}

launcher::RunInstanceRequest CreateRunInstanceRequest(const char* itemID, UpdateItemType itemType, const char* version,
    const char* ownerID, const char* subjectID, SubjectTypeEnum subjectType, bool isUnitSubject, size_t priority,
    size_t numInstances, std::vector<const char*> labels = {})
{
    launcher::RunInstanceRequest request;

    AOS_ERROR_CHECK_AND_THROW(request.mItemID.Assign(itemID), "can't assign itemID");
    request.mUpdateItemType = itemType;
    AOS_ERROR_CHECK_AND_THROW(request.mVersion.Assign(version), "can't assign version");
    AOS_ERROR_CHECK_AND_THROW(
        request.mIndexDigest.Assign(CreateIndexDigest(itemID, version).c_str()), "can't assign index digest");
    AOS_ERROR_CHECK_AND_THROW(request.mOwnerID.Assign(ownerID), "can't assign ownerID");
    AOS_ERROR_CHECK_AND_THROW(request.mSubjectInfo.mSubjectID.Assign(subjectID), "can't assign subjectID");
    request.mSubjectInfo.mSubjectType   = subjectType;
    request.mSubjectInfo.mIsUnitSubject = isUnitSubject;
    request.mPriority                   = priority;
    request.mNumInstances               = numInstances;
    request.mLabels.Clear();

    for (const char* label : labels) {
        AOS_ERROR_CHECK_AND_THROW(request.mLabels.EmplaceBack(), "can't add label")
        AOS_ERROR_CHECK_AND_THROW(request.mLabels.Back().Assign(label), "can't assign label");
    }
    return request;
}

std::string GetMigrationSourceDir()
{
    std::filesystem::path curFilePath(__FILE__);
    std::filesystem::path migrationSourceDir = curFilePath.parent_path() / "../" / "migration/";

    return std::filesystem::canonical(migrationSourceDir).string();
}

class TestDatabase : public Database {
public:
    void SetVersion(int version) { mVersion = version; }

private:
    int GetVersion() const override { return mVersion; }

    int mVersion = 4;
};

} // namespace

/***********************************************************************************************************************
 * Suite
 **********************************************************************************************************************/

class CMDatabaseTest : public Test {
protected:
    static void SetUpTestSuite() { tests::utils::InitLog(); }

    void SetUp() override
    {
        // Clean up on start.
        TearDown();

        namespace fs = std::filesystem;

        auto migrationSrc = GetMigrationSourceDir();
        auto migrationDst = fs::current_path() / cMigrationPath;
        auto workingDir   = fs::current_path() / cWorkingDir;

        mDatabaseConfig.mWorkingDir          = workingDir;
        mDatabaseConfig.mMigrationPath       = cMigrationPath;
        mDatabaseConfig.mMergedMigrationPath = cMergedMigrationPath;

        fs::create_directories(cMigrationPath);

        fs::copy(migrationSrc, migrationDst, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    }

    void TearDown() override { std::filesystem::remove_all(cWorkingDir); }

    std::string ReadMigrationScript(const std::string& name) const
    {
        std::ifstream file(std::filesystem::path(mDatabaseConfig.mMigrationPath) / name);

        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

    // Executes SQL through a second session opened on the same database file.
    void ExecSQL(const std::string& sql) const
    {
        Poco::Data::Session session("SQLite", (std::filesystem::path(mDatabaseConfig.mWorkingDir) / "cm.db").string());

        session << sql, Poco::Data::Keywords::now;
    }

    void DropTable(const std::string& name) const { ExecSQL("DROP TABLE " + name + ";"); }

protected:
    static constexpr auto cWorkingDir          = "cm_database_test";
    static constexpr auto cMigrationPath       = "cm_database_test/migration";
    static constexpr auto cMergedMigrationPath = "cm_database_test/merged-migration";

    Config       mDatabaseConfig;
    TestDatabase mDB;
};

/***********************************************************************************************************************
 * storagestate::StorageItf tests
 **********************************************************************************************************************/

TEST_F(CMDatabaseTest, StateStorageAddStorageStateInfo)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto info1 = CreateStorageStateInstanceInfo("service1", "subject1", 0, 1024 * 1024, 512 * 1024);
    auto info2 = CreateStorageStateInstanceInfo("service1", "subject2", 0, 2048 * 1024, 1024 * 1024);

    ASSERT_TRUE(mDB.AddStorageStateInfo(info1).IsNone());
    ASSERT_TRUE(mDB.AddStorageStateInfo(info2).IsNone());

    auto infoDuplicate = CreateStorageStateInstanceInfo("service1", "subject1", 0, 9999, 9999);
    ASSERT_FALSE(mDB.AddStorageStateInfo(infoDuplicate).IsNone());

    storagestate::InstanceInfo resultInfo;

    ASSERT_TRUE(mDB.GetStorageStateInfo(info1.mInstanceIdent, resultInfo).IsNone());
    EXPECT_EQ(resultInfo, info1);

    ASSERT_TRUE(mDB.GetStorageStateInfo(info2.mInstanceIdent, resultInfo).IsNone());
    EXPECT_EQ(resultInfo, info2);
}

TEST_F(CMDatabaseTest, StateStorageRemoveStorageStateInfo)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto info1 = CreateStorageStateInstanceInfo("service1", "subject1", 0, 1024 * 1024, 512 * 1024);
    auto info2 = CreateStorageStateInstanceInfo("service1", "subject2", 0, 2048 * 1024, 1024 * 1024);
    auto info3 = CreateStorageStateInstanceInfo("service2", "subject1", 1, 512 * 1024, 256 * 1024);

    ASSERT_TRUE(mDB.AddStorageStateInfo(info1).IsNone());
    ASSERT_TRUE(mDB.AddStorageStateInfo(info2).IsNone());
    ASSERT_TRUE(mDB.AddStorageStateInfo(info3).IsNone());

    // Remove info2
    ASSERT_TRUE(mDB.RemoveStorageStateInfo(info2.mInstanceIdent).IsNone());

    storagestate::InstanceInfo resultInfo;
    ASSERT_FALSE(mDB.GetStorageStateInfo(info2.mInstanceIdent, resultInfo).IsNone());

    // Remove second time should fail
    ASSERT_FALSE(mDB.RemoveStorageStateInfo(info2.mInstanceIdent).IsNone());

    // Verify info1 and info3 still exist
    ASSERT_TRUE(mDB.GetStorageStateInfo(info1.mInstanceIdent, resultInfo).IsNone());
    EXPECT_EQ(resultInfo, info1);

    ASSERT_TRUE(mDB.GetStorageStateInfo(info3.mInstanceIdent, resultInfo).IsNone());
    EXPECT_EQ(resultInfo, info3);
}

TEST_F(CMDatabaseTest, StateStorageGetAllStorageStateInfo)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    // Test with empty database
    StaticArray<storagestate::InstanceInfo, 10> allInfos;
    ASSERT_TRUE(mDB.GetAllStorageStateInfo(allInfos).IsNone());
    EXPECT_EQ(allInfos.Size(), 0);

    // Add multiple infos
    auto info1 = CreateStorageStateInstanceInfo("service1", "subject1", 0, 1024 * 1024, 512 * 1024);
    auto info2 = CreateStorageStateInstanceInfo("service1", "subject2", 0, 2048 * 1024, 1024 * 1024);
    auto info3 = CreateStorageStateInstanceInfo("service2", "subject1", 1, 512 * 1024, 256 * 1024);

    ASSERT_TRUE(mDB.AddStorageStateInfo(info1).IsNone());
    ASSERT_TRUE(mDB.AddStorageStateInfo(info2).IsNone());
    ASSERT_TRUE(mDB.AddStorageStateInfo(info3).IsNone());

    ASSERT_TRUE(mDB.GetAllStorageStateInfo(allInfos).IsNone());
    EXPECT_THAT(ToVector(allInfos), UnorderedElementsAre(info1, info2, info3));
}

TEST_F(CMDatabaseTest, StateStorageUpdateStorageStateInfo)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto info = CreateStorageStateInstanceInfo("service1", "subject1", 0, 1024 * 1024, 512 * 1024);

    ASSERT_TRUE(mDB.AddStorageStateInfo(info).IsNone());

    // Update the info with new values
    std::vector<uint8_t> checksum = {0xde, 0xad, 0xbe, 0xef};

    info.mStorageQuota  = 2048 * 1024;
    info.mStateQuota    = 1024 * 1024;
    info.mStateChecksum = Array<uint8_t>(checksum.data(), checksum.size());

    ASSERT_TRUE(mDB.UpdateStorageStateInfo(info).IsNone());

    // Verify the info was updated
    storagestate::InstanceInfo resultInfo;
    ASSERT_TRUE(mDB.GetStorageStateInfo(info.mInstanceIdent, resultInfo).IsNone());
    EXPECT_EQ(resultInfo, info);

    auto nonExistentInfo = CreateStorageStateInstanceInfo("nonexistent", "subject", 99, 1024, 512);
    ASSERT_FALSE(mDB.UpdateStorageStateInfo(nonExistentInfo).IsNone());
}

/***********************************************************************************************************************
 * networkmanager::StorageItf tests
 **********************************************************************************************************************/

TEST_F(CMDatabaseTest, NetworkManagerAddNetwork)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto network1 = CreateNetwork("network1", "172.17.0.0/16", 1000);
    auto network2 = CreateNetwork("network2", "172.18.0.0/16", 2000);
    auto network3 = CreateNetwork("network3", "10.0.0.0/8", 3000);

    // Add networks
    ASSERT_TRUE(mDB.AddNetwork(network1).IsNone());
    ASSERT_TRUE(mDB.AddNetwork(network2).IsNone());
    ASSERT_TRUE(mDB.AddNetwork(network3).IsNone());

    // Add duplicate network
    auto duplicateNetwork = CreateNetwork("network1", "192.168.0.0/16", 4000);
    ASSERT_FALSE(mDB.AddNetwork(duplicateNetwork).IsNone());

    // Verify networks
    StaticArray<networkmanager::Network, 3> networks;
    ASSERT_TRUE(mDB.GetNetworks(networks).IsNone());

    EXPECT_THAT(ToVector(networks), UnorderedElementsAre(network1, network2, network3));
}

TEST_F(CMDatabaseTest, NetworkManagerAddHost)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    // Create a network
    auto network = CreateNetwork("network1", "172.17.0.0/16", 1000);
    ASSERT_TRUE(mDB.AddNetwork(network).IsNone());

    auto host1 = CreateHost("node1", "172.17.0.2");
    auto host2 = CreateHost("node2", "172.17.0.3");
    auto host3 = CreateHost("node3", "172.17.0.4");

    // Add hosts
    ASSERT_TRUE(mDB.AddHost("network1", host1).IsNone());
    ASSERT_TRUE(mDB.AddHost("network1", host2).IsNone());
    ASSERT_TRUE(mDB.AddHost("network1", host3).IsNone());

    // Add duplicate host
    auto duplicateHost = CreateHost("node1", "172.17.0.5");
    ASSERT_FALSE(mDB.AddHost("network1", duplicateHost).IsNone());

    // Add host to non-existent network
    ASSERT_FALSE(mDB.AddHost("nonexistent", host1).IsNone());

    // Verify hosts
    StaticArray<networkmanager::Host, 3> hosts;

    ASSERT_TRUE(mDB.GetHosts("network1", hosts).IsNone());
    EXPECT_THAT(ToVector(hosts), UnorderedElementsAre(host1, host2, host3));
}

TEST_F(CMDatabaseTest, NetworkManagerAddInstance)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    // Create network and host
    auto network = CreateNetwork("network1", "172.17.0.0/16", 1000);
    ASSERT_TRUE(mDB.AddNetwork(network).IsNone());

    auto host = CreateHost("node1", "172.17.0.2");
    ASSERT_TRUE(mDB.AddHost("network1", host).IsNone());

    auto instance1 = CreateInstance("service1", "subject1", 0, "network1", "node1", "172.17.0.10");
    auto instance2 = CreateInstance("service1", "subject1", 1, "network1", "node1", "172.17.0.11");
    auto instance3
        = CreateInstance("service2", "subject2", 0, "network1", "node1", "172.17.0.12", UpdateItemTypeEnum::eComponent);

    // Add instances
    ASSERT_TRUE(mDB.AddInstance(instance1).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance2).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance3).IsNone());

    // Add duplicate instance
    auto duplicateInstance = CreateInstance("service1", "subject1", 0, "network1", "node1", "172.17.0.99");
    ASSERT_FALSE(mDB.AddInstance(duplicateInstance).IsNone());

    // Add instance to non-existent network
    auto instanceBadNetwork = CreateInstance("service3", "subject3", 0, "nonexistent", "node1", "172.17.0.20");
    ASSERT_FALSE(mDB.AddInstance(instanceBadNetwork).IsNone());

    // Add instance to non-existent host
    auto instanceBadHost = CreateInstance("service4", "subject4", 0, "network1", "nonexistent", "172.17.0.21");
    ASSERT_FALSE(mDB.AddInstance(instanceBadHost).IsNone());

    // Verify instances
    StaticArray<networkmanager::Instance, 3> instances;
    ASSERT_TRUE(mDB.GetInstances("network1", "node1", instances).IsNone());

    EXPECT_THAT(ToVector(instances), UnorderedElementsAre(instance1, instance2, instance3));
}

TEST_F(CMDatabaseTest, NetworkManagerRemoveNetwork)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto network1 = CreateNetwork("network1", "172.17.0.0/16", 1000);
    auto network2 = CreateNetwork("network2", "172.18.0.0/16", 2000);
    auto network3 = CreateNetwork("network3", "10.0.0.0/8", 3000);

    // Add networks
    ASSERT_TRUE(mDB.AddNetwork(network1).IsNone());
    ASSERT_TRUE(mDB.AddNetwork(network2).IsNone());
    ASSERT_TRUE(mDB.AddNetwork(network3).IsNone());

    // Remove network
    ASSERT_TRUE(mDB.RemoveNetwork("network2").IsNone());

    // Remove non-existent network
    ASSERT_FALSE(mDB.RemoveNetwork("nonexistent").IsNone());

    // Verify remaining networks
    StaticArray<networkmanager::Network, 2> networks;
    ASSERT_TRUE(mDB.GetNetworks(networks).IsNone());

    EXPECT_THAT(ToVector(networks), UnorderedElementsAre(network1, network3));
}

TEST_F(CMDatabaseTest, NetworkManagerRemoveHost)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    // Create network
    auto network = CreateNetwork("network1", "172.17.0.0/16", 1000);
    ASSERT_TRUE(mDB.AddNetwork(network).IsNone());

    auto host1 = CreateHost("node1", "172.17.0.2");
    auto host2 = CreateHost("node2", "172.17.0.3");
    auto host3 = CreateHost("node3", "172.17.0.4");

    // Add hosts
    ASSERT_TRUE(mDB.AddHost("network1", host1).IsNone());
    ASSERT_TRUE(mDB.AddHost("network1", host2).IsNone());
    ASSERT_TRUE(mDB.AddHost("network1", host3).IsNone());

    // Remove host
    ASSERT_TRUE(mDB.RemoveHost("network1", "node2").IsNone());

    // Remove non-existent host
    ASSERT_FALSE(mDB.RemoveHost("network1", "nonexistent").IsNone());

    // Remove host from non-existent network
    ASSERT_FALSE(mDB.RemoveHost("nonexistent", "node1").IsNone());

    // Verify remaining hosts
    StaticArray<networkmanager::Host, 2> hosts;
    ASSERT_TRUE(mDB.GetHosts("network1", hosts).IsNone());

    EXPECT_THAT(ToVector(hosts), UnorderedElementsAre(host1, host3));
}

TEST_F(CMDatabaseTest, NetworkManagerRemoveInstance)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    // Create network and host
    auto network = CreateNetwork("network1", "172.17.0.0/16", 1000);
    ASSERT_TRUE(mDB.AddNetwork(network).IsNone());

    auto host = CreateHost("node1", "172.17.0.2");
    ASSERT_TRUE(mDB.AddHost("network1", host).IsNone());

    auto instance1 = CreateInstance("service1", "subject1", 0, "network1", "node1", "172.17.0.10");
    auto instance2 = CreateInstance("service1", "subject1", 1, "network1", "node1", "172.17.0.11");
    auto instance3 = CreateInstance("service2", "subject2", 0, "network1", "node1", "172.17.0.12");

    // Add instances
    ASSERT_TRUE(mDB.AddInstance(instance1).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance2).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance3).IsNone());

    // Remove instance
    auto instanceIdent2 = CreateInstanceIdent("service1", "subject1", 1);
    ASSERT_TRUE(mDB.RemoveNetworkInstance(instanceIdent2).IsNone());

    // Remove non-existent instance
    auto nonExistentIdent = CreateInstanceIdent("nonexistent", "subject", 99);
    ASSERT_FALSE(mDB.RemoveNetworkInstance(nonExistentIdent).IsNone());

    // Verify remaining instances
    StaticArray<networkmanager::Instance, 2> instances;
    ASSERT_TRUE(mDB.GetInstances("network1", "node1", instances).IsNone());

    EXPECT_THAT(ToVector(instances), UnorderedElementsAre(instance1, instance3));
}

/***********************************************************************************************************************
 * launcher::StorageItf tests
 **********************************************************************************************************************/

TEST_F(CMDatabaseTest, LauncherAddInstance)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto instance1
        = CreateLauncherInstanceInfo("service1", "subject1", 0, "image1", "node1", UpdateItemTypeEnum::eService,
            launcher::InstanceStateEnum::eActive, false, "1.0.0", "owner1", SubjectTypeEnum::eUser, 50, {"label1"});
    auto instance2
        = CreateLauncherInstanceInfo("service1", "subject1", 1, "image1", "node1", UpdateItemTypeEnum::eService,
            launcher::InstanceStateEnum::eCached, true, "1.0.0", "owner1", SubjectTypeEnum::eUser, 75);
    auto instance3 = CreateLauncherInstanceInfo("service2", "subject2", 0, "image2", "node2",
        UpdateItemTypeEnum::eComponent, launcher::InstanceStateEnum::eDisabled, false, "2.0.0", "owner1",
        SubjectTypeEnum::eUser, 100, {"label2", "label3"});

    // Add instances
    ASSERT_TRUE(mDB.AddInstance(instance1).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance2).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance3).IsNone());

    // Add duplicate instance (same primary key including version)
    auto duplicateInstance = CreateLauncherInstanceInfo("service1", "subject1", 0, "image99", "node99",
        UpdateItemTypeEnum::eService, launcher::InstanceStateEnum::eCached, false, "1.0.0");
    ASSERT_FALSE(mDB.AddInstance(duplicateInstance).IsNone());

    // Add instance with same InstanceIdent but different version (should succeed)
    auto instance1v2 = CreateLauncherInstanceInfo("service1", "subject1", 0, "image1", "node1",
        UpdateItemTypeEnum::eService, launcher::InstanceStateEnum::eActive, false, "2.0.0");
    ASSERT_TRUE(mDB.AddInstance(instance1v2).IsNone());

    // Verify instances
    auto instances = std::make_unique<StaticArray<launcher::InstanceInfo, 4>>();
    ASSERT_TRUE(mDB.LoadActiveInstances(*instances).IsNone());
    EXPECT_THAT(ToVector(*instances), UnorderedElementsAre(instance1, instance2, instance3, instance1v2));

    for (const auto& instance : *instances) {
        EXPECT_EQ(instance.mIndexDigest,
            CreateIndexDigest(instance.mInstanceIdent.mItemID.CStr(), instance.mInstanceIdent.mVersion.CStr()).c_str());
    }
}

TEST_F(CMDatabaseTest, LauncherUpdateInstance)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto instance1   = CreateLauncherInstanceInfo("service1", "subject1", 0, "image1", "node1",
          UpdateItemTypeEnum::eService, launcher::InstanceStateEnum::eCached, false, "1.0.0");
    auto instance1v1 = CreateLauncherInstanceInfo("service1", "subject1", 0, "image1", "node1",
        UpdateItemTypeEnum::eService, launcher::InstanceStateEnum::eCached, false, "1.0.1");
    auto instance2   = CreateLauncherInstanceInfo("service2", "subject2", 0, "image2", "node2",
          UpdateItemTypeEnum::eService, launcher::InstanceStateEnum::eActive, true, "1.0.0");

    // Add instances
    ASSERT_TRUE(mDB.AddInstance(instance1).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance1v1).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance2).IsNone());

    // Update instance
    instance1.mManifestDigest = "image1-updated";
    instance1.mNodeID         = "node1-updated";
    instance1.mPrevNodeID     = "node1";
    instance1.mRuntimeID      = "crun";
    instance1.mUID            = 2000;
    instance1.mState          = launcher::InstanceStateEnum::eActive;
    instance1.mIsUnitSubject  = true;
    instance1.mLabels.Clear();
    AOS_ERROR_CHECK_AND_THROW(instance1.mLabels.EmplaceBack("label1"), "can't add label");
    AOS_ERROR_CHECK_AND_THROW(instance1.mLabels.EmplaceBack("label2"), "can't add label");
    instance1.mPriority    = 100;
    instance1.mIndexDigest = "sha256:index-updated";

    ASSERT_TRUE(mDB.UpdateInstance(instance1).IsNone());

    // Update non-existent instance
    auto nonExistentInstance = CreateLauncherInstanceInfo("nonexistent", "subject", 99, "image99", "node99",
        UpdateItemTypeEnum::eService, launcher::InstanceStateEnum::eCached, false, "1.0.0");
    ASSERT_FALSE(mDB.UpdateInstance(nonExistentInstance).IsNone());

    // Verify UpdateInstance updates only instance1 (1.0.0), leaves instance1v1 (same ident, 1.0.1) untouched, and
    // leaves instance2 unchanged.
    auto instances = std::make_unique<StaticArray<launcher::InstanceInfo, 4>>();
    ASSERT_TRUE(mDB.LoadActiveInstances(*instances).IsNone());
    EXPECT_THAT(ToVector(*instances), UnorderedElementsAre(instance1, instance1v1, instance2));

    for (const auto& instance : *instances) {
        if (instance.mInstanceIdent == instance1.mInstanceIdent) {
            EXPECT_EQ(instance.mIndexDigest, "sha256:index-updated");
        } else if (instance.mInstanceIdent == instance1v1.mInstanceIdent) {
            EXPECT_EQ(instance.mIndexDigest, CreateIndexDigest("service1", "1.0.1").c_str());
        } else {
            EXPECT_EQ(instance.mIndexDigest, CreateIndexDigest("service2", "1.0.0").c_str());
        }
    }
}

TEST_F(CMDatabaseTest, LauncherGetActiveInstances)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    // Get instances when database is empty
    auto emptyInstances = std::make_unique<StaticArray<launcher::InstanceInfo, 3>>();
    ASSERT_TRUE(mDB.LoadActiveInstances(*emptyInstances).IsNone());
    EXPECT_EQ(emptyInstances->Size(), 0);

    auto instance1   = CreateLauncherInstanceInfo("service1", "subject1", 0, "image1", "node1",
          UpdateItemTypeEnum::eService, launcher::InstanceStateEnum::eActive, false, "1.0.0", "owner1",
          SubjectTypeEnum::eUser, 80, {"label4"}, true);
    auto instance1v1 = CreateLauncherInstanceInfo("service1", "subject1", 0, "image1", "node1",
        UpdateItemTypeEnum::eService, launcher::InstanceStateEnum::eActive, false, "1.0.1", "owner1",
        SubjectTypeEnum::eUser, 80, {"label4"}, true);
    auto instance2   = CreateLauncherInstanceInfo("service2", "subject2", 0, "image2", "node2",
          UpdateItemTypeEnum::eService, launcher::InstanceStateEnum::eDisabled, true, "2.0.0", "owner2",
          SubjectTypeEnum::eUser, 200, {"label5", "label6", "label7"}, false);

    // Add instances
    ASSERT_TRUE(mDB.AddInstance(instance1).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance1v1).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance2).IsNone());

    // Get all instances
    auto instances = std::make_unique<StaticArray<launcher::InstanceInfo, 3>>();
    ASSERT_TRUE(mDB.LoadActiveInstances(*instances).IsNone());
    EXPECT_THAT(ToVector(*instances), UnorderedElementsAre(instance1, instance1v1, instance2));
}

TEST_F(CMDatabaseTest, LauncherRemoveInstance)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto instance1
        = CreateLauncherInstanceInfo("service1", "subject1", 0, "image1", "node1", UpdateItemTypeEnum::eService,
            launcher::InstanceStateEnum::eCached, true, "1.0.0", "owner1", SubjectTypeEnum::eUser, 30, {"label8"});
    auto instance1v1
        = CreateLauncherInstanceInfo("service1", "subject1", 0, "image1", "node1", UpdateItemTypeEnum::eService,
            launcher::InstanceStateEnum::eCached, true, "1.0.1", "owner1", SubjectTypeEnum::eUser, 30, {"label8"});
    auto instance2 = CreateLauncherInstanceInfo("service2", "subject2", 0, "image2", "node2",
        UpdateItemTypeEnum::eService, launcher::InstanceStateEnum::eActive, false, "2.0.0", "owner2",
        SubjectTypeEnum::eUser, 175, {"label9", "label10"});

    // Add instances
    ASSERT_TRUE(mDB.AddInstance(instance1).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance1v1).IsNone());
    ASSERT_TRUE(mDB.AddInstance(instance2).IsNone());

    // Remove instance
    ASSERT_TRUE(mDB.RemoveInstance(instance1.mInstanceIdent).IsNone());

    // Remove non-existent instance
    auto nonExistentIdent = CreateInstanceIdent("nonexistent", "subject", 99);
    ASSERT_FALSE(mDB.RemoveInstance(nonExistentIdent).IsNone());

    // Verify remaining instances
    auto instances = std::make_unique<StaticArray<launcher::InstanceInfo, 4>>();
    ASSERT_TRUE(mDB.LoadActiveInstances(*instances).IsNone());
    EXPECT_THAT(ToVector(*instances), UnorderedElementsAre(instance1v1, instance2));
}

TEST_F(CMDatabaseTest, LauncherSaveOverrideEnvVarsReplacesExisting)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto item1 = CreateEnvVarsInstanceInfo("service1", nullptr, std::nullopt, {{"VAR1", "value1"}});
    auto item2 = CreateEnvVarsInstanceInfo("service2", nullptr, std::nullopt, {{"VAR2", "value2"}});

    OverrideEnvVarsRequest request1;
    OverrideEnvVarsRequest request2;
    OverrideEnvVarsRequest retrieved;

    // Save first override env vars
    AOS_ERROR_CHECK_AND_THROW(request1.mItems.PushBack(item1), "can't add item");
    ASSERT_TRUE(mDB.SaveOverrideEnvVars(request1).IsNone());

    // Save second override env vars
    AOS_ERROR_CHECK_AND_THROW(request2.mItems.PushBack(item2), "can't add item");
    ASSERT_TRUE(mDB.SaveOverrideEnvVars(request2).IsNone());

    // Verify only second override env vars are saved
    ASSERT_TRUE(mDB.LoadOverrideEnvVars(retrieved).IsNone());
    EXPECT_EQ(request2, retrieved);
}

TEST_F(CMDatabaseTest, LauncherSaveOverrideEnvVarsEmpty)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    OverrideEnvVarsRequest empty;
    OverrideEnvVarsRequest retrieved;

    // Save empty request
    ASSERT_TRUE(mDB.SaveOverrideEnvVars(empty).IsNone());

    // Verify it's empty
    ASSERT_TRUE(mDB.LoadOverrideEnvVars(retrieved).IsNone());
    EXPECT_EQ(retrieved.mItems.Size(), 0);
}

TEST_F(CMDatabaseTest, LauncherSaveOverrideEnvVars)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    uint64_t instance0 = 0;
    uint64_t instance1 = 1;
    uint64_t instance2 = 2;
    auto     ttl       = Time::Now().Add(Time::cHours * 2);

    // Create multiple items with different configurations
    auto item1 = CreateEnvVarsInstanceInfo(
        "service1", "subject1", instance0, {{"VAR1", "value1"}, {"VAR2", "value2"}}, {{"VAR3", "value3", ttl}});
    auto item2 = CreateEnvVarsInstanceInfo("service2", "subject2", instance1, {{"VAR4", "value4"}});
    auto item3
        = CreateEnvVarsInstanceInfo("service3", nullptr, instance2, {{"VAR5", "value5"}}, {{"VAR6", "value6", ttl}});
    auto item4 = CreateEnvVarsInstanceInfo(nullptr, "subject4", std::nullopt, {{"VAR7", "value7"}});

    OverrideEnvVarsRequest request;
    OverrideEnvVarsRequest retrieved;

    AOS_ERROR_CHECK_AND_THROW(request.mItems.PushBack(item1), "can't add item");
    AOS_ERROR_CHECK_AND_THROW(request.mItems.PushBack(item2), "can't add item");
    AOS_ERROR_CHECK_AND_THROW(request.mItems.PushBack(item3), "can't add item");
    AOS_ERROR_CHECK_AND_THROW(request.mItems.PushBack(item4), "can't add item");

    // Save env vars
    ASSERT_TRUE(mDB.SaveOverrideEnvVars(request).IsNone());

    // Verify all items are saved correctly
    ASSERT_TRUE(mDB.LoadOverrideEnvVars(retrieved).IsNone());
    EXPECT_EQ(request, retrieved);
}

TEST_F(CMDatabaseTest, LauncherSaveRunRequestsEmpty)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    StaticArray<launcher::RunInstanceRequest, 4> emptyRequests;
    ASSERT_TRUE(mDB.SaveRunRequests(emptyRequests).IsNone());

    auto loaded = std::make_unique<StaticArray<launcher::RunInstanceRequest, 4>>();
    ASSERT_TRUE(mDB.LoadRunRequests(*loaded).IsNone());
    EXPECT_TRUE(loaded->IsEmpty());
}

TEST_F(CMDatabaseTest, LauncherSaveRunRequests)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto request1 = CreateRunInstanceRequest("service1", UpdateItemTypeEnum::eService, "1.0.0", "owner1", "subject1",
        SubjectTypeEnum::eUser, true, 10, 2, {"label1", "label2"});
    auto request2 = CreateRunInstanceRequest("service2", UpdateItemTypeEnum::eComponent, "2.0.0", "owner2", "subject2",
        SubjectTypeEnum::eGroup, false, 20, 1, {"label3"});

    auto requestsToSave = std::make_unique<StaticArray<launcher::RunInstanceRequest, 4>>();

    AOS_ERROR_CHECK_AND_THROW(requestsToSave->PushBack(request1), "can't add request");
    AOS_ERROR_CHECK_AND_THROW(requestsToSave->PushBack(request2), "can't add request");

    ASSERT_TRUE(mDB.SaveRunRequests(*requestsToSave).IsNone());

    auto loaded = std::make_unique<StaticArray<launcher::RunInstanceRequest, 4>>();

    ASSERT_TRUE(mDB.LoadRunRequests(*loaded).IsNone());
    EXPECT_THAT(ToVector(*loaded), UnorderedElementsAre(request1, request2));

    ASSERT_EQ(loaded->Size(), 2U);
    EXPECT_EQ((*loaded)[0].mIndexDigest, CreateIndexDigest("service1", "1.0.0").c_str());
    EXPECT_EQ((*loaded)[1].mIndexDigest, CreateIndexDigest("service2", "2.0.0").c_str());
}

/***********************************************************************************************************************
 * updatemanager::StorageItf tests
 **********************************************************************************************************************/

TEST_F(CMDatabaseTest, StoreGetUpdateState)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    ASSERT_TRUE(mDB.StoreUpdateState(updatemanager::UpdateStateEnum::eDownloading).IsNone());
    ASSERT_TRUE(mDB.StoreUpdateState(updatemanager::UpdateStateEnum::ePending).IsNone());
    ASSERT_TRUE(mDB.StoreUpdateState(updatemanager::UpdateStateEnum::eInstalling).IsNone());

    auto [state, err] = mDB.GetUpdateState();
    ASSERT_TRUE(err.IsNone());

    EXPECT_EQ(state, updatemanager::UpdateStateEnum::eInstalling);
}

TEST_F(CMDatabaseTest, StoreGetDesiredStatus)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto setDesiredStatus = std::make_unique<DesiredStatus>();

    // Nodes
    setDesiredStatus->mNodes.EmplaceBack();
    setDesiredStatus->mNodes.Back().mNodeID = "node1";
    setDesiredStatus->mNodes.Back().mState  = DesiredNodeStateEnum::eProvisioned;
    setDesiredStatus->mNodes.EmplaceBack();
    setDesiredStatus->mNodes.Back().mNodeID = "node2";
    setDesiredStatus->mNodes.Back().mState  = DesiredNodeStateEnum::ePaused;
    // UnitConfig
    setDesiredStatus->mUnitConfig.EmplaceValue();
    auto& unitConfig          = *setDesiredStatus->mUnitConfig;
    unitConfig.mFormatVersion = "1.0.0";
    unitConfig.mVersion       = "2.0.0";
    unitConfig.mNodes.EmplaceBack();
    auto& nodeConfig1     = unitConfig.mNodes.Back();
    nodeConfig1.mNodeID   = "node1";
    nodeConfig1.mNodeType = "main";
    nodeConfig1.mPriority = 5;
    unitConfig.mNodes.EmplaceBack();
    auto& nodeConfig2     = unitConfig.mNodes.Back();
    nodeConfig2.mNodeID   = "node2";
    nodeConfig2.mNodeType = "secondary";
    nodeConfig2.mPriority = 10;
    // Items
    setDesiredStatus->mUpdateItems.EmplaceBack();
    auto& updateItem1        = setDesiredStatus->mUpdateItems.Back();
    updateItem1.mItemID      = "item1";
    updateItem1.mType        = UpdateItemTypeEnum::eService;
    updateItem1.mVersion     = "1.0.0";
    updateItem1.mOwnerID     = "owner1";
    updateItem1.mIndexDigest = "sha256:abcdef";
    setDesiredStatus->mUpdateItems.EmplaceBack();
    auto& updateItem2        = setDesiredStatus->mUpdateItems.Back();
    updateItem2.mItemID      = "item2";
    updateItem2.mType        = UpdateItemTypeEnum::eComponent;
    updateItem2.mVersion     = "2.0.0";
    updateItem2.mOwnerID     = "owner2";
    updateItem2.mIndexDigest = "sha256:123456";
    // Instances
    setDesiredStatus->mInstances.EmplaceBack();
    auto& instance1         = setDesiredStatus->mInstances.Back();
    instance1.mItemID       = "item1";
    instance1.mSubjectID    = "subject1";
    instance1.mPriority     = 1;
    instance1.mNumInstances = 2;
    instance1.mLabels.PushBack("main");
    setDesiredStatus->mInstances.EmplaceBack();
    auto& instance2      = setDesiredStatus->mInstances.Back();
    instance2.mItemID    = "item2";
    instance2.mSubjectID = "subject2";
    instance2.mPriority  = 5;
    // Subjects
    setDesiredStatus->mSubjects.EmplaceBack();
    auto& subject1          = setDesiredStatus->mSubjects.Back();
    subject1.mSubjectID     = "subject1";
    subject1.mSubjectType   = SubjectTypeEnum::eUser;
    subject1.mIsUnitSubject = true;
    setDesiredStatus->mSubjects.EmplaceBack();
    auto& subject2          = setDesiredStatus->mSubjects.Back();
    subject2.mSubjectID     = "subject2";
    subject2.mSubjectType   = SubjectTypeEnum::eGroup;
    subject2.mIsUnitSubject = false;
    // Certificates
    setDesiredStatus->mCertificates.EmplaceBack();
    auto& certificate1        = setDesiredStatus->mCertificates.Back();
    certificate1.mCertificate = String("der certificate example").AsByteArray();
    certificate1.mFingerprint = "fingerprint1";
    setDesiredStatus->mCertificates.EmplaceBack();
    auto& certificate2        = setDesiredStatus->mCertificates.Back();
    certificate2.mCertificate = String("another der certificate").AsByteArray();
    certificate2.mFingerprint = "fingerprint2";
    // Certificate chains
    setDesiredStatus->mCertificateChains.EmplaceBack();
    auto& certificateChain1 = setDesiredStatus->mCertificateChains.Back();
    certificateChain1.mName = "chain1";
    certificateChain1.mFingerprints.PushBack("fingerprint1");
    certificateChain1.mFingerprints.PushBack("fingerprint2");
    setDesiredStatus->mCertificateChains.EmplaceBack();
    auto& certificateChain2 = setDesiredStatus->mCertificateChains.Back();
    certificateChain2.mName = "chain2";
    certificateChain2.mFingerprints.PushBack("fingerprint3");

    auto getDesiredStatus = std::make_unique<DesiredStatus>();

    ASSERT_TRUE(mDB.StoreDesiredStatus(*setDesiredStatus).IsNone());

    auto err = mDB.GetDesiredStatus(*getDesiredStatus);
    ASSERT_TRUE(err.IsNone()) << tests::utils::ErrorToStr(err);

    EXPECT_EQ(*getDesiredStatus, *setDesiredStatus);
}

/***********************************************************************************************************************
 * PendingConnection tests
 **********************************************************************************************************************/

TEST_F(CMDatabaseTest, PendingConnectionAddAndGet)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto conn1 = CreatePendingConnection(
        "serviceA", "subject1", 0, "node1", "network1", "172.17.0.10", "172.17.0.0/16", "serviceB", "8080", "tcp");
    auto conn2 = CreatePendingConnection(
        "serviceC", "subject1", 0, "node2", "network2", "172.18.0.10", "172.18.0.0/16", "serviceB", "443", "tcp");
    auto conn3 = CreatePendingConnection(
        "serviceA", "subject1", 0, "node1", "network1", "172.17.0.10", "172.17.0.0/16", "serviceD", "7400:7650", "udp");

    ASSERT_TRUE(mDB.AddPendingConnection(conn1).IsNone());
    ASSERT_TRUE(mDB.AddPendingConnection(conn2).IsNone());
    ASSERT_TRUE(mDB.AddPendingConnection(conn3).IsNone());

    // Get by target "serviceB" — should return conn1 and conn2
    StaticArray<networkmanager::PendingConnection, 3> connections;
    ASSERT_TRUE(mDB.GetPendingConnectionsByTarget("serviceB", connections).IsNone());

    EXPECT_THAT(ToVector(connections), UnorderedElementsAre(conn1, conn2));

    // Get by target "serviceD" — should return conn3
    connections.Clear();
    ASSERT_TRUE(mDB.GetPendingConnectionsByTarget("serviceD", connections).IsNone());

    ASSERT_EQ(connections.Size(), 1);
    EXPECT_EQ(connections[0], conn3);

    // Get by non-existent target — should return empty
    connections.Clear();
    ASSERT_TRUE(mDB.GetPendingConnectionsByTarget("nonexistent", connections).IsNone());

    EXPECT_TRUE(connections.IsEmpty());
}

TEST_F(CMDatabaseTest, PendingConnectionGetAll)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto conn1 = CreatePendingConnection(
        "serviceA", "subject1", 0, "node1", "network1", "172.17.0.10", "172.17.0.0/16", "serviceB", "8080", "tcp");
    auto conn2 = CreatePendingConnection(
        "serviceC", "subject1", 0, "node2", "network2", "172.18.0.10", "172.18.0.0/16", "serviceB", "443", "tcp");

    ASSERT_TRUE(mDB.AddPendingConnection(conn1).IsNone());
    ASSERT_TRUE(mDB.AddPendingConnection(conn2).IsNone());

    StaticArray<networkmanager::PendingConnection, 3> connections;
    ASSERT_TRUE(mDB.GetAllPendingConnections(connections).IsNone());

    EXPECT_THAT(ToVector(connections), UnorderedElementsAre(conn1, conn2));
}

TEST_F(CMDatabaseTest, PendingConnectionRemove)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto conn1 = CreatePendingConnection(
        "serviceA", "subject1", 0, "node1", "network1", "172.17.0.10", "172.17.0.0/16", "serviceB", "8080", "tcp");
    auto conn2 = CreatePendingConnection(
        "serviceA", "subject1", 0, "node1", "network1", "172.17.0.10", "172.17.0.0/16", "serviceD", "9090", "udp");
    auto conn3 = CreatePendingConnection(
        "serviceC", "subject1", 0, "node2", "network2", "172.18.0.10", "172.18.0.0/16", "serviceB", "443", "tcp");

    ASSERT_TRUE(mDB.AddPendingConnection(conn1).IsNone());
    ASSERT_TRUE(mDB.AddPendingConnection(conn2).IsNone());
    ASSERT_TRUE(mDB.AddPendingConnection(conn3).IsNone());

    // Remove all pending for serviceA — should remove conn1 and conn2
    auto identA = CreateInstanceIdent("serviceA", "subject1", 0);
    ASSERT_TRUE(mDB.RemovePendingConnections(identA).IsNone());

    // Only conn3 should remain
    StaticArray<networkmanager::PendingConnection, 3> connections;
    ASSERT_TRUE(mDB.GetAllPendingConnections(connections).IsNone());

    ASSERT_EQ(connections.Size(), 1);
    EXPECT_EQ(connections[0], conn3);
}

TEST_F(CMDatabaseTest, NetworkManagerUpdatesHostnamesAndPersistsLongPendingTarget)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());
    ASSERT_TRUE(mDB.AddNetwork(CreateNetwork("network1", "172.17.0.0/16", 1000)).IsNone());
    ASSERT_TRUE(mDB.AddHost("network1", CreateHost("node1", "172.17.0.1")).IsNone());

    auto instance = CreateInstance("service1", "subject1", 0, "network1", "node1", "172.17.0.10");

    ASSERT_TRUE(mDB.AddInstance(instance).IsNone());
    instance.mHosts.Clear();

    const std::string hostname(cHostNameLen, 'h');

    ASSERT_TRUE(instance.mHosts.EmplaceBack(hostname.c_str()).IsNone());
    ASSERT_TRUE(mDB.UpdateInstanceHosts(instance.mInstanceIdent, instance.mHosts).IsNone());

    auto pending = CreatePendingConnection("requester", "subject1", 0, "node1", "network1", "172.17.0.11",
        "172.17.0.0/16", hostname.c_str(), "8080:8081", "tcp");

    ASSERT_TRUE(mDB.AddPendingConnection(pending).IsNone());

    Database reopened;

    ASSERT_TRUE(reopened.Init(mDatabaseConfig).IsNone());

    StaticArray<networkmanager::Instance, 1> instances;

    ASSERT_TRUE(reopened.GetInstances("network1", "node1", instances).IsNone());

    ASSERT_EQ(instances.Size(), 1U);
    EXPECT_EQ(instances[0], instance);

    StaticArray<networkmanager::PendingConnection, 1> connections;

    ASSERT_TRUE(reopened.GetPendingConnectionsByTarget(hostname.c_str(), connections).IsNone());

    ASSERT_EQ(connections.Size(), 1U);
    EXPECT_EQ(connections[0], pending);

    ASSERT_TRUE(reopened.RemovePendingConnection(pending).IsNone());
    ASSERT_TRUE(reopened.GetAllPendingConnections(connections).IsNone());

    EXPECT_TRUE(connections.IsEmpty());
}

TEST_F(CMDatabaseTest, MigratesLegacyNetworkInstanceWithoutLosingItemIDOrPending)
{
    mDB.SetVersion(0);
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());
    ASSERT_TRUE(mDB.AddNetwork(CreateNetwork("network1", "172.17.0.0/16", 1000)).IsNone());
    ASSERT_TRUE(mDB.AddHost("network1", CreateHost("node1", "172.17.0.1")).IsNone());

    auto pending = CreatePendingConnection(
        "requester", "subject1", 0, "node1", "network1", "172.17.0.11", "172.17.0.0/16", "service1", "8080", "tcp");

    // Legacy instances have no version: it is taken from the launcher instance with the same ident on migration.
    pending.mRequesterIdent.mVersion = "";

    {
        Poco::Data::Session legacy("SQLite", (std::filesystem::path(mDatabaseConfig.mWorkingDir) / "cm.db").string());
        legacy << "INSERT INTO networkmanager_instances (itemID, subjectID, instance, type, preinstalled, "
                  "networkID, nodeID, ip, exposedPorts, dnsServers) VALUES "
                  "('service1', 'subject1', 0, 'service', 0, 'network1', 'node1', '172.17.0.10', "
                  "'[{\"port\":\"8080\",\"protocol\":\"tcp\"}]', '[\"8.8.8.8\"]');",
            Poco::Data::Keywords::now;
        legacy << "INSERT INTO pending_connections (requesterItemID, requesterSubjectID, requesterInstance, "
                  "requesterType, requesterPreinstalled, nodeID, networkID, requesterIP, requesterSubnet, "
                  "targetItemID, port, protocol) VALUES ('requester', 'subject1', 0, 'service', 0, 'node1', "
                  "'network1', '172.17.0.11', '172.17.0.0/16', 'service1', '8080', 'tcp');",
            Poco::Data::Keywords::now;
    }

    Database upgraded;

    ASSERT_TRUE(upgraded.Init(mDatabaseConfig).IsNone());

    StaticArray<networkmanager::Instance, 1> instances;

    ASSERT_TRUE(upgraded.GetInstances("network1", "node1", instances).IsNone());

    ASSERT_EQ(instances.Size(), 1U);
    EXPECT_EQ(instances[0].mInstanceIdent.mItemID, "service1");
    EXPECT_EQ(instances[0].mIP, "172.17.0.10");
    EXPECT_TRUE(instances[0].mHosts.IsEmpty());
    ASSERT_EQ(instances[0].mExposedPorts.Size(), 1U);
    EXPECT_EQ(instances[0].mExposedPorts[0].mPort, "8080");

    StaticArray<networkmanager::PendingConnection, 1> connections;

    ASSERT_TRUE(upgraded.GetAllPendingConnections(connections).IsNone());

    ASSERT_EQ(connections.Size(), 1U);
    EXPECT_EQ(connections[0], pending);
}

TEST_F(CMDatabaseTest, MigratesSchemaVersion2UpAndDown)
{
    const auto dbPath = (std::filesystem::path(mDatabaseConfig.mWorkingDir) / "cm.db").string();

    mDB.SetVersion(2);

    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    // Image manager items of schema version 2 have the preinstalled column which the current code doesn't use.
    {
        Poco::Data::Session session("SQLite", dbPath);

        session << "INSERT INTO imagemanager_items (itemID, type, version, preinstalled, state, errorAosCode, "
                   "errorSysCode, errorMessage, rootDigest, timestamp) VALUES "
                   "('service1', 'service', '1.0.0', 0, 'installed', 0, 0, '', 'sha256:root', 0);",
            Poco::Data::Keywords::now;
    }

    EXPECT_EQ(GetSchemaVersion(dbPath), 2);
    EXPECT_EQ(CountTables(dbPath, "imagemanager"), 0U);
    EXPECT_EQ(CountTables(dbPath, "imagemanager_items"), 1U);
    EXPECT_EQ(CountTables(dbPath, "imagemanager_blobs"), 1U);
    EXPECT_TRUE(HasColumn(dbPath, "launcher_instances", "indexDigest"));
    EXPECT_TRUE(HasColumn(dbPath, "launcher_run_requests", "indexDigest"));

    {
        TestDatabase downgraded;

        downgraded.SetVersion(1);

        ASSERT_TRUE(downgraded.Init(mDatabaseConfig).IsNone());
    }

    EXPECT_EQ(GetSchemaVersion(dbPath), 1);

    EXPECT_EQ(CountTables(dbPath, "imagemanager"), 1U);
    EXPECT_EQ(CountTables(dbPath, "imagemanager_items"), 0U);
    EXPECT_EQ(CountTables(dbPath, "imagemanager_blobs"), 0U);
    EXPECT_FALSE(HasColumn(dbPath, "launcher_instances", "indexDigest"));
    EXPECT_FALSE(HasColumn(dbPath, "launcher_run_requests", "indexDigest"));

    {
        Poco::Data::Session legacy("SQLite", dbPath);

        legacy << "INSERT INTO imagemanager (itemID, type, version, indexDigest, state, timestamp) VALUES "
                  "('service1', 'service', '1.0.0', 'sha256:index', 'installed', 0);",
            Poco::Data::Keywords::now;
    }

    TestDatabase upgraded;

    upgraded.SetVersion(2);

    ASSERT_TRUE(upgraded.Init(mDatabaseConfig).IsNone());

    EXPECT_EQ(GetSchemaVersion(dbPath), 2);
    EXPECT_EQ(CountTables(dbPath, "imagemanager"), 0U);
    EXPECT_EQ(CountTables(dbPath, "imagemanager_items"), 1U);
    EXPECT_EQ(CountTables(dbPath, "imagemanager_blobs"), 1U);
    EXPECT_TRUE(HasColumn(dbPath, "launcher_instances", "indexDigest"));
    EXPECT_TRUE(HasColumn(dbPath, "launcher_run_requests", "indexDigest"));

    auto count = upgraded.GetDeployableItemsCount();

    ASSERT_TRUE(count.mError.IsNone());
    EXPECT_EQ(count.mValue, 0U);

    {
        Poco::Data::Session session("SQLite", dbPath);

        session << "INSERT INTO imagemanager_items (itemID, type, version, preinstalled, state, errorAosCode, "
                   "errorSysCode, errorMessage, rootDigest, timestamp) VALUES "
                   "('service1', 'service', '1.0.0', 0, 'installed', 0, 0, '', 'sha256:root', 0);",
            Poco::Data::Keywords::now;
    }

    ASSERT_TRUE(upgraded.AddItemBlob("service1", "1.0.0", CreateItemBlob("sha256:manifest")).IsNone());
}

TEST_F(CMDatabaseTest, LegacyImageManagerTableIsNotRecreated)
{
    const auto dbPath = (std::filesystem::path(mDatabaseConfig.mWorkingDir) / "cm.db").string();

    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    EXPECT_EQ(CountTables(dbPath, "imagemanager"), 0U);

    Database restarted;

    ASSERT_TRUE(restarted.Init(mDatabaseConfig).IsNone());

    EXPECT_EQ(GetSchemaVersion(dbPath), 4);
    EXPECT_EQ(CountTables(dbPath, "imagemanager"), 0U);
    EXPECT_EQ(CountTables(dbPath, "imagemanager_items"), 1U);
}

TEST_F(CMDatabaseTest, MigrationScriptsRecordSchemaVersion)
{
    const auto dbPath = (std::filesystem::path(mDatabaseConfig.mWorkingDir) / "cm.db").string();

    {
        TestDatabase legacy;

        legacy.SetVersion(1);

        ASSERT_TRUE(legacy.Init(mDatabaseConfig).IsNone());
    }

    EXPECT_EQ(GetSchemaVersion(dbPath), 1);

    Poco::Data::Session session("SQLite", dbPath);

    session << ReadMigrationScript("2_update.up.sql"), Poco::Data::Keywords::now;

    EXPECT_EQ(GetSchemaVersion(dbPath), 2);
    EXPECT_TRUE(HasColumn(dbPath, "launcher_instances", "indexDigest"));

    session << ReadMigrationScript("2_update.down.sql"), Poco::Data::Keywords::now;

    EXPECT_EQ(GetSchemaVersion(dbPath), 1);
    EXPECT_FALSE(HasColumn(dbPath, "launcher_instances", "indexDigest"));

    Database upgraded;

    ASSERT_TRUE(upgraded.Init(mDatabaseConfig).IsNone());

    EXPECT_EQ(GetSchemaVersion(dbPath), 4);
}

TEST_F(CMDatabaseTest, MigratesSchemaVersion3UpAndDown)
{
    const auto dbPath = (std::filesystem::path(mDatabaseConfig.mWorkingDir) / "cm.db").string();

    mDB.SetVersion(2);

    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());
    ASSERT_TRUE(mDB.AddNetwork(CreateNetwork("network1", "172.17.0.0/16", 1000)).IsNone());
    ASSERT_TRUE(mDB.AddHost("network1", CreateHost("node1", "172.17.0.1")).IsNone());

    EXPECT_TRUE(HasColumn(dbPath, "launcher_instances", "preinstalled"));

    {
        Poco::Data::Session legacy("SQLite", dbPath);

        legacy << "INSERT INTO launcher_instances (itemID, subjectID, instance, type, preinstalled, manifestDigest, "
                  "nodeID, prevNodeID, runtimeID, uid, gid, timestamp, state, isUnitSubject, version, ownerID, "
                  "subjectType, labels, priority, disableRebalancing, indexDigest) VALUES "
                  "('service1', 'subject1', 0, 'service', 0, 'manifest1', 'node1', '', 'runc', 5000, 5000, 1, "
                  "'active', 0, '1.0.0', 'owner1', 'group', '[]', 0, 0, 'index1'), "
                  "('service1', 'subject1', 0, 'service', 0, 'manifest2', 'node1', '', 'runc', 5000, 5000, 2, "
                  "'active', 0, '2.0.0', 'owner1', 'group', '[]', 0, 0, 'index2');",
            Poco::Data::Keywords::now;
        legacy << "INSERT INTO storagestate (itemID, subjectID, instance, type, preinstalled, storageQuota, "
                  "stateQuota, stateChecksum) VALUES ('service1', 'subject1', 0, 'service', 0, 1024, 512, NULL), "
                  "('service2', 'subject1', 0, 'service', 0, 2048, 1024, NULL);",
            Poco::Data::Keywords::now;
        legacy << "INSERT INTO networkmanager_instances (itemID, subjectID, instance, type, preinstalled, "
                  "networkID, nodeID, ip, exposedPorts, dnsServers) VALUES ('service1', 'subject1', 0, 'service', "
                  "0, 'network1', 'node1', '172.17.0.10', '[]', '[]');",
            Poco::Data::Keywords::now;
    }

    TestDatabase upgraded;

    upgraded.SetVersion(3);

    ASSERT_TRUE(upgraded.Init(mDatabaseConfig).IsNone());

    EXPECT_EQ(GetSchemaVersion(dbPath), 3);
    EXPECT_FALSE(HasColumn(dbPath, "launcher_instances", "preinstalled"));
    EXPECT_FALSE(HasColumn(dbPath, "storagestate", "preinstalled"));
    EXPECT_FALSE(HasColumn(dbPath, "networkmanager_instances", "preinstalled"));
    EXPECT_FALSE(HasColumn(dbPath, "pending_connections", "requesterPreinstalled"));

    // Both versions of the same instance are kept.
    StaticArray<launcher::InstanceInfo, 2> instances;

    ASSERT_TRUE(upgraded.LoadActiveInstances(instances).IsNone());
    ASSERT_EQ(instances.Size(), 2U);

    // Existing storage state and network instance get the version of the latest launcher instance.
    storagestate::InstanceInfo storageInfo;

    ASSERT_TRUE(
        upgraded
            .GetStorageStateInfo(
                CreateInstanceIdent("service1", "subject1", 0, UpdateItemTypeEnum::eService, "2.0.0"), storageInfo)
            .IsNone());
    EXPECT_EQ(storageInfo.mStorageQuota, 1024U);

    // Storage state without launcher instance gets empty version.
    ASSERT_TRUE(upgraded
                    .GetStorageStateInfo(
                        CreateInstanceIdent("service2", "subject1", 0, UpdateItemTypeEnum::eService, ""), storageInfo)
                    .IsNone());

    StaticArray<networkmanager::Instance, 1> networkInstances;

    ASSERT_TRUE(upgraded.GetInstances("network1", "node1", networkInstances).IsNone());
    ASSERT_EQ(networkInstances.Size(), 1U);
    EXPECT_EQ(networkInstances[0].mInstanceIdent.mVersion, "2.0.0");

    {
        TestDatabase downgraded;

        downgraded.SetVersion(2);

        ASSERT_TRUE(downgraded.Init(mDatabaseConfig).IsNone());
    }

    EXPECT_EQ(GetSchemaVersion(dbPath), 2);
    EXPECT_TRUE(HasColumn(dbPath, "launcher_instances", "preinstalled"));
    EXPECT_TRUE(HasColumn(dbPath, "storagestate", "preinstalled"));
    EXPECT_TRUE(HasColumn(dbPath, "networkmanager_instances", "preinstalled"));
    EXPECT_TRUE(HasColumn(dbPath, "pending_connections", "requesterPreinstalled"));
    EXPECT_FALSE(HasColumn(dbPath, "storagestate", "version"));
    EXPECT_FALSE(HasColumn(dbPath, "pending_connections", "requesterVersion"));
}

TEST_F(CMDatabaseTest, MigratesSchemaVersion4UpAndDown)
{
    const auto dbPath = (std::filesystem::path(mDatabaseConfig.mWorkingDir) / "cm.db").string();

    mDB.SetVersion(3);

    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    EXPECT_TRUE(HasColumn(dbPath, "imagemanager_items", "preinstalled"));
    EXPECT_FALSE(HasColumn(dbPath, "imagemanager_items", "persistent"));

    {
        Poco::Data::Session legacy("SQLite", dbPath);

        legacy << "INSERT INTO imagemanager_items (itemID, type, version, preinstalled, state, errorAosCode, "
                  "errorSysCode, errorMessage, rootDigest, timestamp) VALUES "
                  "('service1', 'service', '1.0.0', 1, 'installed', 0, 0, '', 'sha256:root', 0);",
            Poco::Data::Keywords::now;
    }

    Database upgraded;

    ASSERT_TRUE(upgraded.Init(mDatabaseConfig).IsNone());

    EXPECT_EQ(GetSchemaVersion(dbPath), 4);
    EXPECT_FALSE(HasColumn(dbPath, "imagemanager_items", "preinstalled"));
    EXPECT_TRUE(HasColumn(dbPath, "imagemanager_items", "persistent"));

    common::imagemanager::DeployableItemInfo item;

    ASSERT_TRUE(upgraded.GetDeployableItem("service1", "1.0.0", item).IsNone());
    EXPECT_TRUE(item.mPersistent);

    ASSERT_TRUE(upgraded
                    .AddDeployableItem(CreateDeployableItem("service2", "1.0.0", ItemStateEnum::eInstalled,
                        UpdateItemTypeEnum::eService, "sha256:root", true))
                    .IsNone());

    {
        TestDatabase downgraded;

        downgraded.SetVersion(3);

        ASSERT_TRUE(downgraded.Init(mDatabaseConfig).IsNone());
    }

    EXPECT_EQ(GetSchemaVersion(dbPath), 3);
    EXPECT_TRUE(HasColumn(dbPath, "imagemanager_items", "preinstalled"));
    EXPECT_FALSE(HasColumn(dbPath, "imagemanager_items", "persistent"));

    Poco::Data::Session session("SQLite", dbPath);
    size_t              count = 0;

    session << "SELECT COUNT(*) FROM imagemanager_items WHERE preinstalled = 1;", Poco::Data::Keywords::into(count),
        Poco::Data::Keywords::now;

    EXPECT_EQ(count, 2U);
}

/***********************************************************************************************************************
 * Error path tests
 **********************************************************************************************************************/

TEST_F(CMDatabaseTest, InitTwiceIsNoop)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());
}

TEST_F(CMDatabaseTest, InitFailsIfWorkingDirIsFile)
{
    std::filesystem::create_directories(cWorkingDir);

    std::ofstream(std::string(cWorkingDir) + "/file") << "data";

    mDatabaseConfig.mWorkingDir = std::string(cWorkingDir) + "/file/sub";

    EXPECT_FALSE(mDB.Init(mDatabaseConfig).IsNone());
}

TEST_F(CMDatabaseTest, StorageStateFailsIfTableMissing)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto info = CreateStorageStateInstanceInfo("service1", "subject1", 0, 1024, 512);

    DropTable("storagestate");

    storagestate::InstanceInfo                 result;
    StaticArray<storagestate::InstanceInfo, 2> all;

    EXPECT_FALSE(mDB.AddStorageStateInfo(info).IsNone());
    EXPECT_FALSE(mDB.RemoveStorageStateInfo(info.mInstanceIdent).IsNone());
    EXPECT_FALSE(mDB.GetAllStorageStateInfo(all).IsNone());
    EXPECT_FALSE(mDB.GetStorageStateInfo(info.mInstanceIdent, result).IsNone());
    EXPECT_FALSE(mDB.UpdateStorageStateInfo(info).IsNone());
}

TEST_F(CMDatabaseTest, StorageStateNotFound)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto                       info = CreateStorageStateInstanceInfo("service1", "subject1", 0, 1024, 512);
    storagestate::InstanceInfo result;

    EXPECT_TRUE(mDB.RemoveStorageStateInfo(info.mInstanceIdent).Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mDB.GetStorageStateInfo(info.mInstanceIdent, result).Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mDB.UpdateStorageStateInfo(info).Is(ErrorEnum::eNotFound));
}

TEST_F(CMDatabaseTest, NetworkManagerFailsIfTablesMissing)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto network  = CreateNetwork("network1", "172.17.0.0/16", 1000);
    auto host     = CreateHost("node1", "172.17.0.2");
    auto instance = CreateInstance("service1", "subject1", 0, "network1", "node1", "172.17.0.3");
    auto pending  = CreatePendingConnection(
        "service1", "subject1", 0, "node1", "network1", "172.17.0.3", "172.17.0.0/24", "target", "80", "tcp");

    DropTable("networkmanager_instances");
    DropTable("hosts");
    DropTable("networks");
    DropTable("pending_connections");

    StaticArray<networkmanager::Network, 2>           networks;
    StaticArray<networkmanager::Host, 2>              hosts;
    StaticArray<networkmanager::Instance, 2>          instances;
    StaticArray<networkmanager::PendingConnection, 2> connections;

    EXPECT_FALSE(mDB.AddNetwork(network).IsNone());
    EXPECT_FALSE(mDB.AddHost("network1", host).IsNone());
    EXPECT_FALSE(mDB.AddInstance(instance).IsNone());
    EXPECT_FALSE(mDB.UpdateInstanceHosts(instance.mInstanceIdent, instance.mHosts).IsNone());
    EXPECT_FALSE(mDB.GetNetworks(networks).IsNone());
    EXPECT_FALSE(mDB.GetHosts("network1", hosts).IsNone());
    EXPECT_FALSE(mDB.GetInstances("network1", "node1", instances).IsNone());
    EXPECT_FALSE(mDB.RemoveNetwork("network1").IsNone());
    EXPECT_FALSE(mDB.RemoveHost("network1", "node1").IsNone());
    EXPECT_FALSE(mDB.RemoveNetworkInstance(instance.mInstanceIdent).IsNone());
    EXPECT_FALSE(mDB.AddPendingConnection(pending).IsNone());
    EXPECT_FALSE(mDB.GetPendingConnectionsByTarget("target", connections).IsNone());
    EXPECT_FALSE(mDB.GetAllPendingConnections(connections).IsNone());
    EXPECT_FALSE(mDB.RemovePendingConnection(pending).IsNone());
    EXPECT_FALSE(mDB.RemovePendingConnections(pending.mRequesterIdent).IsNone());
}

TEST_F(CMDatabaseTest, NetworkManagerRemoveNotFound)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    EXPECT_TRUE(mDB.RemoveNetwork("unknown").Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mDB.RemoveHost("unknown", "node").Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mDB.RemoveNetworkInstance(CreateInstanceIdent("service1", "subject1", 0)).Is(ErrorEnum::eNotFound));
}

TEST_F(CMDatabaseTest, NetworkManagerCorruptedInstanceRowFails)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    ASSERT_TRUE(mDB.AddNetwork(CreateNetwork("network1", "172.17.0.0/16", 1000)).IsNone());
    ASSERT_TRUE(mDB.AddHost("network1", CreateHost("node1", "172.17.0.2")).IsNone());
    ASSERT_TRUE(mDB.AddInstance(CreateInstance("service1", "subject1", 0, "network1", "node1", "172.17.0.3")).IsNone());

    StaticArray<networkmanager::Instance, 2> instances;

    for (const auto* column : {"exposedPorts", "dnsServers", "hostnames"}) {
        ASSERT_TRUE(mDB.GetInstances("network1", "node1", instances).IsNone());

        ExecSQL(std::string("UPDATE networkmanager_instances SET ") + column + " = 'not a json';");

        EXPECT_FALSE(mDB.GetInstances("network1", "node1", instances).IsNone()) << column;

        ExecSQL(std::string("UPDATE networkmanager_instances SET ") + column + " = '[]';");
    }

    EXPECT_TRUE(mDB.GetInstances("network1", "node1", instances).IsNone());
}

TEST_F(CMDatabaseTest, NetworkManagerGetFailsIfResultDoesNotFit)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    ASSERT_TRUE(mDB.AddNetwork(CreateNetwork("network1", "172.17.0.0/16", 1000)).IsNone());
    ASSERT_TRUE(mDB.AddNetwork(CreateNetwork("network2", "172.18.0.0/16", 2000)).IsNone());
    ASSERT_TRUE(mDB.AddHost("network1", CreateHost("node1", "172.17.0.2")).IsNone());
    ASSERT_TRUE(mDB.AddHost("network1", CreateHost("node2", "172.17.0.3")).IsNone());
    ASSERT_TRUE(mDB.AddInstance(CreateInstance("service1", "subject1", 0, "network1", "node1", "172.17.0.4")).IsNone());
    ASSERT_TRUE(mDB.AddInstance(CreateInstance("service1", "subject1", 1, "network1", "node1", "172.17.0.5")).IsNone());

    auto pending1 = CreatePendingConnection(
        "service1", "subject1", 0, "node1", "network1", "172.17.0.4", "172.17.0.0/24", "target", "80", "tcp");
    auto pending2 = CreatePendingConnection(
        "service1", "subject1", 1, "node1", "network1", "172.17.0.5", "172.17.0.0/24", "target", "80", "tcp");

    ASSERT_TRUE(mDB.AddPendingConnection(pending1).IsNone());
    ASSERT_TRUE(mDB.AddPendingConnection(pending2).IsNone());

    StaticArray<networkmanager::Network, 1>           networks;
    StaticArray<networkmanager::Host, 1>              hosts;
    StaticArray<networkmanager::Instance, 1>          instances;
    StaticArray<networkmanager::PendingConnection, 1> connections;

    EXPECT_FALSE(mDB.GetNetworks(networks).IsNone());
    EXPECT_FALSE(mDB.GetHosts("network1", hosts).IsNone());
    EXPECT_FALSE(mDB.GetInstances("network1", "node1", instances).IsNone());
    EXPECT_FALSE(mDB.GetPendingConnectionsByTarget("target", connections).IsNone());
    EXPECT_FALSE(mDB.GetAllPendingConnections(connections).IsNone());
}

TEST_F(CMDatabaseTest, LauncherFailsIfTablesMissing)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto info = CreateLauncherInstanceInfo("service1", "subject1", 0, "sha256:manifest", "node1");

    DropTable("launcher_instances");
    DropTable("launcher_override_envvars");
    DropTable("launcher_run_requests");

    StaticArray<launcher::InstanceInfo, 2>       instances;
    OverrideEnvVarsRequest                       envVars;
    StaticArray<launcher::RunInstanceRequest, 1> requests;

    EXPECT_FALSE(mDB.AddInstance(info).IsNone());
    EXPECT_FALSE(mDB.UpdateInstance(info).IsNone());
    EXPECT_FALSE(mDB.LoadActiveInstances(instances).IsNone());
    EXPECT_FALSE(mDB.RemoveInstance(info.mInstanceIdent).IsNone());
    EXPECT_FALSE(mDB.SaveOverrideEnvVars(envVars).IsNone());
    EXPECT_FALSE(mDB.LoadOverrideEnvVars(envVars).IsNone());
    EXPECT_FALSE(mDB.LoadRunRequests(requests).IsNone());
    EXPECT_FALSE(mDB.SaveRunRequests(requests).IsNone());
}

TEST_F(CMDatabaseTest, LauncherNotFound)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    auto info = CreateLauncherInstanceInfo("service1", "subject1", 0, "sha256:manifest", "node1");

    EXPECT_TRUE(mDB.UpdateInstance(info).Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mDB.RemoveInstance(info.mInstanceIdent).Is(ErrorEnum::eNotFound));
}

TEST_F(CMDatabaseTest, LauncherLoadFailsIfResultDoesNotFit)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    ASSERT_TRUE(mDB.AddInstance(CreateLauncherInstanceInfo("service1", "subject1", 0, "sha256:m1", "node1")).IsNone());
    ASSERT_TRUE(mDB.AddInstance(CreateLauncherInstanceInfo("service1", "subject1", 1, "sha256:m2", "node1")).IsNone());

    StaticArray<launcher::InstanceInfo, 1> instances;

    EXPECT_FALSE(mDB.LoadActiveInstances(instances).IsNone());

    OverrideEnvVarsRequest request;

    AOS_ERROR_CHECK_AND_THROW(request.mItems.PushBack(CreateEnvVarsInstanceInfo("service1", "subject1", 0)), "item");
    AOS_ERROR_CHECK_AND_THROW(request.mItems.PushBack(CreateEnvVarsInstanceInfo("service2", "subject1", 0)), "item");

    ASSERT_TRUE(mDB.SaveOverrideEnvVars(request).IsNone());

    // Both items fit into OverrideEnvVarsRequest, so corrupt the stored JSON to exercise the parse failure instead.
    ExecSQL("UPDATE launcher_override_envvars SET variables = 'not a json';");

    OverrideEnvVarsRequest loaded;

    EXPECT_FALSE(mDB.LoadOverrideEnvVars(loaded).IsNone());

    ExecSQL("UPDATE launcher_override_envvars SET variables = '{}';");

    EXPECT_FALSE(mDB.LoadOverrideEnvVars(loaded).IsNone());

    ExecSQL("UPDATE launcher_override_envvars SET variables = '[{\"name\":\"a\"}]';");

    EXPECT_FALSE(mDB.LoadOverrideEnvVars(loaded).IsNone());

    auto requests = std::make_unique<StaticArray<launcher::RunInstanceRequest, 2>>();

    AOS_ERROR_CHECK_AND_THROW(requests->PushBack(CreateRunInstanceRequest("service1", UpdateItemTypeEnum::eService,
                                  "1.0.0", "owner1", "subject1", SubjectTypeEnum::eUser, true, 10, 2, {"l1"})),
        "request");
    AOS_ERROR_CHECK_AND_THROW(requests->PushBack(CreateRunInstanceRequest("service2", UpdateItemTypeEnum::eService,
                                  "1.0.0", "owner1", "subject1", SubjectTypeEnum::eUser, true, 10, 2, {"l1"})),
        "request");

    ASSERT_TRUE(mDB.SaveRunRequests(*requests).IsNone());

    StaticArray<launcher::RunInstanceRequest, 1> small;

    EXPECT_FALSE(mDB.LoadRunRequests(small).IsNone());

    ExecSQL("UPDATE launcher_run_requests SET labels = 'not a json';");

    EXPECT_FALSE(mDB.LoadRunRequests(*requests).IsNone());

    ExecSQL("UPDATE launcher_instances SET labels = 'not a json';");

    StaticArray<launcher::InstanceInfo, 4> allInstances;

    EXPECT_FALSE(mDB.LoadActiveInstances(allInstances).IsNone());
}

TEST_F(CMDatabaseTest, UpdateManagerFailsIfTableMissing)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    DropTable("updatemanager");

    DesiredStatus desiredStatus;

    EXPECT_FALSE(mDB.StoreDesiredStatus(desiredStatus).IsNone());
    EXPECT_FALSE(mDB.StoreUpdateState(updatemanager::UpdateStateEnum::eDownloading).IsNone());
    EXPECT_FALSE(mDB.GetDesiredStatus(desiredStatus).IsNone());
    EXPECT_FALSE(mDB.GetUpdateState().mError.IsNone());
}

TEST_F(CMDatabaseTest, UpdateManagerNotFoundIfNoRows)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    ExecSQL("DELETE FROM updatemanager;");

    DesiredStatus desiredStatus;

    EXPECT_TRUE(mDB.StoreDesiredStatus(desiredStatus).Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mDB.StoreUpdateState(updatemanager::UpdateStateEnum::eDownloading).Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mDB.GetDesiredStatus(desiredStatus).Is(ErrorEnum::eNotFound));
    EXPECT_TRUE(mDB.GetUpdateState().mError.Is(ErrorEnum::eNotFound));
}

TEST_F(CMDatabaseTest, UpdateManagerCorruptedRowFails)
{
    ASSERT_TRUE(mDB.Init(mDatabaseConfig).IsNone());

    ExecSQL("UPDATE updatemanager SET desiredStatus = 'not a json', updateState = 'unknown state';");

    DesiredStatus desiredStatus;

    EXPECT_FALSE(mDB.GetDesiredStatus(desiredStatus).IsNone());

    auto [state, err] = mDB.GetUpdateState();

    EXPECT_FALSE(err.IsNone());
    EXPECT_EQ(state, updatemanager::UpdateStateEnum::eNone);
}

} // namespace aos::cm::database
