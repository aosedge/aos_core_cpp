/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024s EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <fstream>

#include <Poco/JSON/Object.h>
#include <gtest/gtest.h>

#include <iam/config/config.hpp>

using namespace testing;

namespace aos::iam::config {

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

class ConfigTest : public Test {
public:
    ConfigTest()
    {
        std::ofstream file(mFileName);
        file << R"({
            "NodeInfo": {
                "CPUInfoPath": "/proc/cpuinfo",
                "MemInfoPath": "/proc/meminfo",
                "NodeType": "NodeType",
                "NodeName": "NodeName",
                "Architecture": "NodeArchitecture",
                "ArchitectureVariant": "NodeArchitectureVariant",
                "OS": "NodeOS",
                "OSVersion": "1.0",
                "MaxDMIPS": 1000,
                "Attrs": {
                    "name1": "value1",
                    "name2": "value2"
                },
                "Partitions": [
                    {
                        "Name": "name1",
                        "Types": ["type1"],
                        "Path": "path1"
                    },
                    {
                        "Name": "name2",
                        "Types": ["type1", "type2"],
                        "Path": "path2"
                    },
                    {
                        "Name": "name3",
                        "Path": "path3"
                    }
                ],
                "cpuInfo": {
                    "modelName": "TestModel",
                    "architecture": "TestArch",
                    "variant": "TestVariant"
                }
            },
            "IAMPublicServerURL": "localhost:8090",
            "IAMProtectedServerURL": "localhost:8089",
            "CACert": "/etc/ssl/certs/rootCA.crt",
            "CertStorage": "/var/aos/crypt/iam/",
            "WorkingDir": "/var/aos/iamanager",
            "Migration": {
                "MigrationPath" : "/usr/share/aos/iam/migration",
                "MergedMigrationPath" : "/var/aos/workdirs/iam/migration"
            },
            "FinishProvisioningCmdArgs": [
                "/var/aos/finish.sh"
            ],
            "DiskEncryptionCmdArgs": [
                "/bin/sh",
                "/var/aos/encrypt.sh"
            ],
            "EnablePermissionsHandler": true,
            "CertModules":[{
                "ID": "id1",
                "Plugin": "test1",
                "Algorithm": "rsa",
                "MaxItems": 1,
                "ExtendedKeyUsage": ["clientAuth"],
                "AlternativeNames": ["host1"],
                "SkipValidation": true,
                "Params": {
                    "Param1" :"value1",
                    "Param2" : 2
                }
            }, {
                "ID": "id2",
                "Plugin": "test2",
                "Algorithm": "ecc",
                "MaxItems": 2,
                "ExtendedKeyUsage": ["serverAuth"],
                "AlternativeNames": ["host2"],
                "SkipValidation": false,
                "Params": {
                    "Param1" :"value1",
                    "Param2" : 2
                }
            }, {
                "ID": "id3",
                "Plugin": "test3",
                "Algorithm": "rsa",
                "MaxItems": 3,
                "ExtendedKeyUsage": ["clientAuth", "serverAuth"],
                "AlternativeNames": ["host3"],
                "Disabled": true,
                "CertType": "selfSigned",
                "Params": {
                    "Param1" :"value1",
                    "Param2" : 2
                }
            }],
            "Identifier": {
                "Plugin": "testIdentifier",
                "Params": {
                    "Param1": "Value1",
                    "Param2": "Value2"
                }
            },
            "HWID": {
                "Plugin": "testHWIDProvider",
                "Params": {
                    "HWIDPath": "test-hw-id-path"
                }
            }
        })";
    }

    ~ConfigTest()
    {
        std::remove(mFileName.c_str());
        std::remove(mPinFileName.c_str());
    }

protected:
    void WriteConfig(const std::string& content)
    {
        std::ofstream file(mFileName, std::ios::trunc);
        file << content;
    }

    // Writes a config containing the mandatory sections plus the given extra top level JSON members.
    void WriteMinimalConfig(const std::string& extra = "")
    {
        WriteConfig(R"({
            "WorkingDir": "/var/aos/iamanager",
            "Migration": {
                "MigrationPath": "/usr/share/aos/iam/migration",
                "MergedMigrationPath": "/var/aos/workdirs/iam/migration"
            })"
            + (extra.empty() ? std::string() : "," + extra) + "}");
    }

    std::string mFileName    = "config_test.json";
    std::string mPinFileName = "config_test_pin";
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(ConfigTest, ParseConfig)
{
    auto [config, error] = ParseConfig(mFileName);
    ASSERT_EQ(error, ErrorEnum::eNone);

    EXPECT_EQ(config.mNodeInfo.mNodeType, "NodeType");
    EXPECT_EQ(config.mNodeInfo.mNodeName, "NodeName");
    EXPECT_EQ(config.mNodeInfo.mArchitecture, "NodeArchitecture");
    EXPECT_EQ(config.mNodeInfo.mArchitectureVariant, "NodeArchitectureVariant");
    EXPECT_EQ(config.mNodeInfo.mOS, "NodeOS");
    EXPECT_EQ(config.mNodeInfo.mOSVersion, "1.0");
    EXPECT_EQ(config.mNodeInfo.mMaxDMIPS, 1000);
    EXPECT_EQ(config.mNodeInfo.mAttrs.size(), 2);

    // Check partition info
    ASSERT_EQ(config.mNodeInfo.mPartitions.size(), 3);

    EXPECT_EQ(config.mNodeInfo.mPartitions[0].mName, "name1");
    EXPECT_EQ(config.mNodeInfo.mPartitions[0].mPath, "path1");
    ASSERT_EQ(config.mNodeInfo.mPartitions[0].mTypes.size(), 1);
    EXPECT_EQ(config.mNodeInfo.mPartitions[0].mTypes[0], "type1");

    EXPECT_EQ(config.mNodeInfo.mPartitions[1].mName, "name2");
    EXPECT_EQ(config.mNodeInfo.mPartitions[1].mPath, "path2");
    ASSERT_EQ(config.mNodeInfo.mPartitions[1].mTypes.size(), 2);
    EXPECT_EQ(config.mNodeInfo.mPartitions[1].mTypes[0], "type1");
    EXPECT_EQ(config.mNodeInfo.mPartitions[1].mTypes[1], "type2");

    EXPECT_EQ(config.mNodeInfo.mPartitions[2].mName, "name3");
    EXPECT_EQ(config.mNodeInfo.mPartitions[2].mPath, "path3");
    ASSERT_TRUE(config.mNodeInfo.mPartitions[2].mTypes.empty());

    EXPECT_EQ(config.mIAMServer.mIAMPublicServerURL, "localhost:8090");
    EXPECT_EQ(config.mIAMServer.mIAMProtectedServerURL, "localhost:8089");
    EXPECT_EQ(config.mIAMServer.mCertStorage, "/var/aos/crypt/iam/");
    EXPECT_EQ(config.mIAMServer.mFinishProvisioningCmdArgs, std::vector<std::string> {"/var/aos/finish.sh"});
    EXPECT_EQ(config.mIAMServer.mDiskEncryptionCmdArgs, std::vector<std::string>({"/bin/sh", "/var/aos/encrypt.sh"}));

    EXPECT_EQ(config.mIAMClient.mCertStorage, "/var/aos/crypt/iam/");
    EXPECT_EQ(config.mIAMClient.mFinishProvisioningCmdArgs, std::vector<std::string> {"/var/aos/finish.sh"});
    EXPECT_EQ(config.mIAMClient.mDiskEncryptionCmdArgs, std::vector<std::string>({"/bin/sh", "/var/aos/encrypt.sh"}));

    EXPECT_EQ(config.mDatabase.mWorkingDir, "/var/aos/iamanager");
    EXPECT_EQ(config.mDatabase.mMigrationPath, "/usr/share/aos/iam/migration");
    EXPECT_EQ(config.mDatabase.mMergedMigrationPath, "/var/aos/workdirs/iam/migration");
    EXPECT_EQ(config.mEnablePermissionsHandler, true);

    EXPECT_EQ(config.mCertModules.size(), 3);

    EXPECT_EQ(config.mCertModules[0].mID, "id1");
    EXPECT_EQ(config.mCertModules[0].mPlugin, "test1");
    EXPECT_EQ(config.mCertModules[0].mAlgorithm, "rsa");
    EXPECT_EQ(config.mCertModules[0].mMaxItems, 1);
    EXPECT_EQ(config.mCertModules[0].mExtendedKeyUsage, std::vector<std::string> {"clientAuth"});
    EXPECT_EQ(config.mCertModules[0].mAlternativeNames, std::vector<std::string> {"host1"});
    EXPECT_EQ(config.mCertModules[0].mSkipValidation, true);
    EXPECT_EQ(config.mCertModules[0].mCertType, "certKeyPair");
    auto params = config.mCertModules[0].mParams.extract<Poco::JSON::Object::Ptr>();
    EXPECT_EQ(params->get("Param1").convert<std::string>(), "value1");
    EXPECT_EQ(params->get("Param2").convert<std::string>(), "2");

    EXPECT_EQ(config.mCertModules[1].mID, "id2");
    EXPECT_EQ(config.mCertModules[1].mPlugin, "test2");
    EXPECT_EQ(config.mCertModules[1].mAlgorithm, "ecc");
    EXPECT_EQ(config.mCertModules[1].mMaxItems, 2);
    EXPECT_EQ(config.mCertModules[1].mExtendedKeyUsage, std::vector<std::string> {"serverAuth"});
    EXPECT_EQ(config.mCertModules[1].mAlternativeNames, std::vector<std::string> {"host2"});
    EXPECT_EQ(config.mCertModules[1].mSkipValidation, false);
    EXPECT_EQ(config.mCertModules[1].mCertType, "certKeyPair");
    params = config.mCertModules[1].mParams.extract<Poco::JSON::Object::Ptr>();
    EXPECT_EQ(params->get("Param1").convert<std::string>(), "value1");
    EXPECT_EQ(params->get("Param2").convert<std::string>(), "2");

    EXPECT_EQ(config.mCertModules[2].mID, "id3");
    EXPECT_EQ(config.mCertModules[2].mPlugin, "test3");
    EXPECT_EQ(config.mCertModules[2].mAlgorithm, "rsa");
    EXPECT_EQ(config.mCertModules[2].mMaxItems, 3);
    EXPECT_EQ(config.mCertModules[2].mExtendedKeyUsage, std::vector<std::string>({"clientAuth", "serverAuth"}));
    EXPECT_EQ(config.mCertModules[2].mAlternativeNames, std::vector<std::string> {"host3"});
    EXPECT_EQ(config.mCertModules[2].mDisabled, true);
    EXPECT_EQ(config.mCertModules[2].mCertType, "selfSigned");
    params = config.mCertModules[2].mParams.extract<Poco::JSON::Object::Ptr>();
    EXPECT_EQ(params->get("Param1").convert<std::string>(), "value1");
    EXPECT_EQ(params->get("Param2").convert<std::string>(), "2");

    EXPECT_EQ(config.mIdentifier.mPlugin, "testIdentifier");

    params = config.mIdentifier.mParams.extract<Poco::JSON::Object::Ptr>();

    EXPECT_EQ(params->get("Param1").convert<std::string>(), "Value1");
    EXPECT_EQ(params->get("Param2").convert<std::string>(), "Value2");

    EXPECT_EQ(config.mHWID.mPlugin, "testHWIDProvider");

    params = config.mHWID.mParams.extract<Poco::JSON::Object::Ptr>();

    EXPECT_EQ(params->get("HWIDPath").convert<std::string>(), "test-hw-id-path");
}

TEST_F(ConfigTest, ParseConfigWithoutEnablePermissionsHandler)
{
    std::ofstream file(mFileName);
    file << R"({
        "NodeInfo": {},
        "WorkingDir": "/var/aos/iamanager",
        "Migration": {
            "MigrationPath": "/usr/share/aos/iam/migration",
            "MergedMigrationPath": "/var/aos/workdirs/iam/migration"
        }
    })";
    file.close();

    auto [config, err] = ParseConfig(mFileName);

    ASSERT_EQ(err, ErrorEnum::eNone);
    EXPECT_TRUE(config.mEnablePermissionsHandler);
    EXPECT_EQ(config.mHWID.mPlugin, "filehwinfoprovider");
    EXPECT_TRUE(config.mHWID.mParams.isEmpty());
}

TEST_F(ConfigTest, ParseConfigWithPermissionsHandlerDisabled)
{
    std::ofstream file(mFileName);
    file << R"({
        "NodeInfo": {},
        "EnablePermissionsHandler": false,
        "WorkingDir": "/var/aos/iamanager",
        "Migration": {
            "MigrationPath": "/usr/share/aos/iam/migration",
            "MergedMigrationPath": "/var/aos/workdirs/iam/migration"
        }
    })";
    file.close();

    auto [config, err] = ParseConfig(mFileName);

    ASSERT_EQ(err, ErrorEnum::eNone);
    EXPECT_FALSE(config.mEnablePermissionsHandler);
}

TEST_F(ConfigTest, ParsePKCS11ModuleParams)
{
    Poco::JSON::Object::Ptr params = new Poco::JSON::Object();
    params->set("library", "/usr/lib/pkcs11.so");
    params->set("slotIndex", 2);
    params->set("tokenLabel", "token");
    params->set("userPINPath", "/var/aos/pin");
    params->set("modulePathInURL", true);
    params->set("uid", 42);
    params->set("gid", 43);

    auto [pkcs11Params, error] = ParsePKCS11ModuleParams(params);
    ASSERT_EQ(error, ErrorEnum::eNone);

    EXPECT_EQ(pkcs11Params.mUserPINPath, "/var/aos/pin");
    EXPECT_EQ(pkcs11Params.mModulePathInURL, true);
    EXPECT_EQ(pkcs11Params.mLibrary, "/usr/lib/pkcs11.so");
    EXPECT_EQ(pkcs11Params.mSlotIndex.value(), 2);
    EXPECT_EQ(pkcs11Params.mTokenLabel, "token");
    EXPECT_EQ(pkcs11Params.mSlotID, std::nullopt);
    EXPECT_EQ(pkcs11Params.mUID, 42);
    EXPECT_EQ(pkcs11Params.mGID, 43);
}

TEST_F(ConfigTest, ParseVISIdentifierModuleParams)
{
    Poco::JSON::Object::Ptr params = new Poco::JSON::Object();
    params->set("visServer", "localhost:8089");
    params->set("caCertFile", "/etc/ssl/certs/rootCA.crt");
    params->set("webSocketTimeout", "100s");

    auto [visParams, error] = ParseVISIdentifierModuleParams(params);
    ASSERT_EQ(error, ErrorEnum::eNone);

    EXPECT_EQ(visParams.mVISServer, "localhost:8089");
    EXPECT_EQ(visParams.mCaCertFile, "/etc/ssl/certs/rootCA.crt");
    EXPECT_EQ(visParams.mWebSocketTimeout, 100 * Time::cSeconds);
}

TEST_F(ConfigTest, ParseFileIdentifierModuleParams)
{
    Poco::JSON::Object::Ptr params = new Poco::JSON::Object();
    params->set("unitModelPath", "test-unit-model-path");
    params->set("subjectsPath", "test-subjects-path");

    auto fileIdentifierParams = std::make_unique<iam::identhandler::FileIdentifierConfig>();

    auto err = ParseFileIdentifierModuleParams(params, *fileIdentifierParams);
    ASSERT_EQ(err, ErrorEnum::eNone);

    EXPECT_EQ(fileIdentifierParams->mUnitModelPath, "test-unit-model-path");
    EXPECT_EQ(fileIdentifierParams->mSubjectsPath, "test-subjects-path");
}

TEST_F(ConfigTest, ParseFileHWInfoProviderParams)
{
    Poco::JSON::Object::Ptr params = new Poco::JSON::Object();
    params->set("hwIDPath", "test-hw-id-path");

    auto hwInfoProviderConfig = std::make_unique<iam::currentnode::FileHWInfoProviderConfig>();

    auto err = ParseFileHWInfoProviderParams(params, *hwInfoProviderConfig);
    ASSERT_EQ(err, ErrorEnum::eNone);

    EXPECT_EQ(hwInfoProviderConfig->mHWIDPath, "test-hw-id-path");
}

TEST_F(ConfigTest, ParseFileHWInfoProviderParamsDefault)
{
    auto hwInfoProviderConfig = std::make_unique<iam::currentnode::FileHWInfoProviderConfig>();

    auto err = ParseFileHWInfoProviderParams({}, *hwInfoProviderConfig);
    ASSERT_EQ(err, ErrorEnum::eNone);

    EXPECT_EQ(hwInfoProviderConfig->mHWIDPath, "/etc/machine-id");
}

TEST_F(ConfigTest, ParseConfigFileNotFound)
{
    auto [config, err] = ParseConfig("config_test_not_existing.json");

    EXPECT_EQ(err, ErrorEnum::eNotFound);
}

TEST_F(ConfigTest, ParseConfigInvalidJSONFails)
{
    WriteConfig("{ this is not a json");

    auto [config, err] = ParseConfig(mFileName);

    EXPECT_EQ(err, ErrorEnum::eInvalidArgument);
}

TEST_F(ConfigTest, ParseConfigInvalidCertModuleValueFails)
{
    WriteMinimalConfig(R"("NodeInfo": {}, "CertModules": [{"ID": "id1", "MaxItems": "not-a-number"}])");

    auto [config, err] = ParseConfig(mFileName);

    EXPECT_EQ(err, ErrorEnum::eInvalidArgument);
}

TEST_F(ConfigTest, ParseConfigInvalidPartitionFails)
{
    WriteMinimalConfig(R"("NodeInfo": {"Partitions": [{"Name": "name1", "Path": "path1", "Types": "not-an-array"}]})");

    auto [config, err] = ParseConfig(mFileName);

    EXPECT_EQ(err, ErrorEnum::eInvalidArgument);
}

TEST_F(ConfigTest, ParseConfigInvalidNodeReconnectIntervalFails)
{
    WriteMinimalConfig(R"("NodeInfo": {}, "NodeReconnectInterval": "invalid")");

    auto [config, err] = ParseConfig(mFileName);

    EXPECT_EQ(err, ErrorEnum::eInvalidArgument);
}

TEST_F(ConfigTest, ParseConfigNodeReconnectInterval)
{
    WriteMinimalConfig(R"("NodeInfo": {}, "NodeReconnectInterval": "5s")");

    auto [config, err] = ParseConfig(mFileName);

    ASSERT_EQ(err, ErrorEnum::eNone);
    EXPECT_EQ(config.mIAMClient.mNodeReconnectInterval, 5 * Time::cSeconds);
}

TEST_F(ConfigTest, ParseConfigReadsUserPINFromModuleParams)
{
    {
        std::ofstream pinFile(mPinFileName, std::ios::trunc);
        pinFile << "1234";
    }

    WriteMinimalConfig(R"("NodeInfo": {}, "CertModules": [
        {"ID": "id1", "Params": {"UserPinPath": "config_test_pin"}},
        {"ID": "id2", "Params": {"UserPinPath": "config_test_no_such_pin"}}
    ])");

    auto [config, err] = ParseConfig(mFileName);

    ASSERT_EQ(err, ErrorEnum::eNone);
    ASSERT_EQ(config.mDatabase.mPathToPin.size(), 1);
    EXPECT_EQ(config.mDatabase.mPathToPin.at("config_test_pin"), "1234");
}

TEST_F(ConfigTest, ParsePKCS11ModuleParamsInvalidParamsFails)
{
    auto [pkcs11Params, error] = ParsePKCS11ModuleParams(Poco::Dynamic::Var(std::string("not-an-object")));

    EXPECT_EQ(error, ErrorEnum::eInvalidArgument);
}

TEST_F(ConfigTest, ParseVISIdentifierModuleParamsInvalidParamsFails)
{
    auto [visParams, error] = ParseVISIdentifierModuleParams(Poco::Dynamic::Var(std::string("not-an-object")));

    EXPECT_EQ(error, ErrorEnum::eInvalidArgument);
}

TEST_F(ConfigTest, ParseVISIdentifierModuleParamsInvalidTimeoutFails)
{
    Poco::JSON::Object::Ptr params = new Poco::JSON::Object();
    params->set("visServer", "localhost:8089");
    params->set("webSocketTimeout", "invalid");

    auto [visParams, error] = ParseVISIdentifierModuleParams(params);

    EXPECT_EQ(error, ErrorEnum::eInvalidArgument);
}

TEST_F(ConfigTest, ParseVISIdentifierModuleParamsDefaultTimeout)
{
    Poco::JSON::Object::Ptr params = new Poco::JSON::Object();
    params->set("visServer", "localhost:8089");

    auto [visParams, error] = ParseVISIdentifierModuleParams(params);

    ASSERT_EQ(error, ErrorEnum::eNone);
    EXPECT_EQ(visParams.mWebSocketTimeout, 120 * Time::cSeconds);
}

TEST_F(ConfigTest, ParseFileIdentifierModuleParamsInvalidParamsFails)
{
    auto config = std::make_unique<iam::identhandler::FileIdentifierConfig>();

    auto err = ParseFileIdentifierModuleParams(Poco::Dynamic::Var(std::string("not-an-object")), *config);

    EXPECT_FALSE(err.IsNone());
}

TEST_F(ConfigTest, ParseFileHWInfoProviderParamsInvalidParamsFails)
{
    auto config = std::make_unique<iam::currentnode::FileHWInfoProviderConfig>();

    auto err = ParseFileHWInfoProviderParams(Poco::Dynamic::Var(std::string("not-an-object")), *config);

    EXPECT_FALSE(err.IsNone());
}

} // namespace aos::iam::config
