/*
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cerrno>

#include <gmock/gmock.h>

#include <core/common/tests/utils/log.hpp>
#include <core/common/tests/utils/utils.hpp>

#include <common/pbconvert/common.hpp>

using namespace testing;

/***********************************************************************************************************************
 * Static
 **********************************************************************************************************************/

namespace {

void CompareTimestamps(const aos::Time& lhs, const google::protobuf::Timestamp& rhs)
{
    EXPECT_EQ(lhs.UnixTime().tv_sec, rhs.seconds());
    EXPECT_EQ(lhs.UnixTime().tv_nsec, rhs.nanos());
}

} // namespace

class PBConvertCommon : public Test {
public:
    void SetUp() override { aos::tests::utils::InitLog(); }
};

/***********************************************************************************************************************
 * Tests
 **********************************************************************************************************************/

TEST_F(PBConvertCommon, ConvertAosErrorToProto)
{
    struct TestParams {
        aos::Error  mError;
        std::string mExpectedMessage;
    };

    const TestParams params[] = {
        {{aos::ErrorEnum::eFailed, "failed error"}, "failed error"},
        {{aos::ErrorEnum::eRuntime, "runtime error"}, "runtime error"},
        // The error without a message is sent with its string value.
        {{aos::ErrorEnum::eNotFound}, "not found"},
        {aos::Error(aos::ErrorEnum::eIntegrity, EIO), "integrity error"},
        {{aos::ErrorEnum::eNone}, ""},
    };

    size_t iteration = 0;

    for (const auto& param : params) {
        LOG_INF() << "Test iteration: " << iteration++;

        auto result = aos::common::pbconvert::ConvertAosErrorToProto(param.mError);

        EXPECT_EQ(result.aos_code(), static_cast<int32_t>(param.mError.Value()));
        EXPECT_EQ(result.exit_code(), param.mError.Code());
        EXPECT_EQ(result.message(), param.mExpectedMessage);
    }
}

TEST_F(PBConvertCommon, ConvertAosErrorToGrpcStatus)
{
    aos::Error params[] = {
        {aos::ErrorEnum::eFailed, "failed error"},
        {aos::ErrorEnum::eRuntime, "runtime error"},
        {aos::ErrorEnum::eNone},
    };

    size_t iteration = 0;

    for (const auto& err : params) {
        LOG_INF() << "Test iteration: " << iteration++;

        auto status = aos::common::pbconvert::ConvertAosErrorToGrpcStatus(err);

        if (err.IsNone()) {
            EXPECT_EQ(status.error_code(), grpc::StatusCode::OK);
            EXPECT_TRUE(status.error_message().empty());
        } else {
            EXPECT_EQ(status.error_code(), grpc::StatusCode::INTERNAL);
            EXPECT_STREQ(status.error_message().c_str(), err.Message());
        }
    }
}

TEST_F(PBConvertCommon, ConvertInstanceIdentToProto)
{
    aos::InstanceIdent          param {"item-id", "1.0.0", "subject-id", 1, aos::UpdateItemTypeEnum::eComponent};
    ::common::v2::InstanceIdent result = aos::common::pbconvert::ConvertToProto(param);

    EXPECT_EQ(result.item_id(), param.mItemID.CStr());
    EXPECT_EQ(result.subject_id(), param.mSubjectID.CStr());
    EXPECT_EQ(result.instance(), param.mInstance);
    EXPECT_EQ(result.version(), param.mVersion.CStr());
    EXPECT_EQ(result.type(), ::common::v2::ItemType::COMPONENT);
}

TEST_F(PBConvertCommon, ConvertInstanceIdentToAos)
{
    ::common::v2::InstanceIdent param;

    param.set_item_id("item-id");
    param.set_subject_id("subject-id");
    param.set_instance(1);
    param.set_version("1.0.0");
    param.set_type(::common::v2::ItemType::COMPONENT);

    auto result = aos::common::pbconvert::ConvertToAos(param);

    EXPECT_EQ(result.mItemID, aos::String(param.item_id().c_str()));
    EXPECT_EQ(result.mSubjectID, aos::String(param.subject_id().c_str()));
    EXPECT_EQ(result.mInstance, param.instance());
    EXPECT_EQ(result.mVersion, aos::String(param.version().c_str()));
    EXPECT_EQ(result.mType, aos::UpdateItemTypeEnum::eComponent);
}

TEST_F(PBConvertCommon, ConvertTimestampToAos)
{
    aos::Optional<aos::Time> expected {aos::Time::Now()};

    google::protobuf::Timestamp param;
    param.set_seconds(expected.GetValue().UnixTime().tv_sec);
    param.set_nanos(expected.GetValue().UnixTime().tv_nsec);

    auto result = aos::common::pbconvert::ConvertToAos(param);
    EXPECT_EQ(result, expected);

    param.Clear();
    expected.Reset();

    result = aos::common::pbconvert::ConvertToAos(param);
    EXPECT_EQ(result, expected);
}

TEST_F(PBConvertCommon, ConvertTimestampToPB)
{
    const auto time = aos::Time::Now();

    auto result = aos::common::pbconvert::TimestampToPB(time);

    CompareTimestamps(time, result);
}

TEST_F(PBConvertCommon, ConvertOSInfoToProto)
{
    aos::OSInfo src;
    src.mOS = "linux";
    src.mVersion.SetValue("5.15.0");
    src.mFeatures.PushBack("feature1");
    src.mFeatures.PushBack("feature2");
    src.mFeatures.PushBack("feature3");

    ::common::v2::OSInfo dst;
    aos::common::pbconvert::ConvertToProto(src, dst);

    EXPECT_STREQ(dst.os().c_str(), "linux");
    EXPECT_STREQ(dst.version().c_str(), "5.15.0");
    ASSERT_EQ(dst.features_size(), 3);
    EXPECT_STREQ(dst.features(0).c_str(), "feature1");
    EXPECT_STREQ(dst.features(1).c_str(), "feature2");
    EXPECT_STREQ(dst.features(2).c_str(), "feature3");
}

TEST_F(PBConvertCommon, ConvertOSInfoToProtoWithoutOptionalFields)
{
    aos::OSInfo src;
    src.mOS = "windows";

    ::common::v2::OSInfo dst;
    aos::common::pbconvert::ConvertToProto(src, dst);

    EXPECT_STREQ(dst.os().c_str(), "windows");
    EXPECT_TRUE(dst.version().empty());
    EXPECT_EQ(dst.features_size(), 0);
}

TEST_F(PBConvertCommon, ConvertOSInfoToAos)
{
    ::common::v2::OSInfo src;

    src.set_os("linux");
    src.set_version("5.15.0");
    src.add_features("feature1");
    src.add_features("feature2");
    src.add_features("feature3");

    aos::OSInfo dst;

    auto err = aos::common::pbconvert::ConvertToAos(src, dst);
    EXPECT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    EXPECT_EQ(dst.mOS, "linux");
    EXPECT_EQ(*dst.mVersion, "5.15.0");
    EXPECT_EQ(dst.mFeatures[0], "feature1");
    EXPECT_EQ(dst.mFeatures[1], "feature2");
    EXPECT_EQ(dst.mFeatures[2], "feature3");
}

TEST_F(PBConvertCommon, ConvertArchInfoToProto)
{
    aos::ArchInfo src;

    src.mArchitecture = "arm64";
    src.mVariant.SetValue("v7");

    ::common::v2::ArchInfo dst;

    aos::common::pbconvert::ConvertToProto(src, dst);

    EXPECT_EQ(dst.architecture(), "arm64");
    EXPECT_EQ(dst.variant(), "v7");
}

TEST_F(PBConvertCommon, ConvertArchInfoToAos)
{
    ::common::v2::ArchInfo src;

    src.set_architecture("arm64");
    src.set_variant("v7");

    aos::ArchInfo dst;

    auto err = aos::common::pbconvert::ConvertToAos(src, dst);
    EXPECT_TRUE(err.IsNone()) << aos::tests::utils::ErrorToStr(err);

    EXPECT_EQ(dst.mArchitecture, "arm64");
    EXPECT_EQ(*dst.mVariant, "v7");
}

TEST_F(PBConvertCommon, ConvertNodeInfoToAos)
{
    // Create protobuf NodeInfo
    iamanager::v7::NodeInfo src;
    src.set_node_id("test-node-id");
    src.set_node_type("test-node-type");
    src.set_title("test-title");
    src.set_max_dmips(1000);
    src.set_total_ram(2048);
    src.set_physical_ram(4096);
    src.set_state("provisioned");

    // Set OSInfo
    auto* osInfo = src.mutable_os_info();
    osInfo->set_os("linux");
    osInfo->set_version("5.10.0");
    osInfo->add_features("feature1");
    osInfo->add_features("feature2");

    // Add CPUs
    auto* cpu1 = src.add_cpus();
    cpu1->set_model_name("Intel Core i7");
    cpu1->set_num_cores(4);
    cpu1->set_num_threads(8);
    cpu1->mutable_arch_info()->set_architecture("x86_64");
    cpu1->mutable_arch_info()->set_variant("v1");
    cpu1->set_max_dmips(500);

    auto* cpu2 = src.add_cpus();
    cpu2->set_model_name("ARM Cortex-A72");
    cpu2->set_num_cores(4);
    cpu2->set_num_threads(4);
    cpu2->mutable_arch_info()->set_architecture("arm64");

    // Add partitions
    auto* partition1 = src.add_partitions();
    partition1->set_name("partition1");
    partition1->set_path("/dev/sda1");
    partition1->set_total_size(1024);
    partition1->add_types("ext4");
    partition1->add_types("data");

    auto* partition2 = src.add_partitions();
    partition2->set_name("partition2");
    partition2->set_path("/dev/sda2");
    partition2->set_total_size(2048);
    partition2->add_types("ext4");

    // Add attributes
    auto* attr1 = src.add_attrs();
    attr1->set_name("attr1");
    attr1->set_value("value1");

    auto* attr2 = src.add_attrs();
    attr2->set_name("attr2");
    attr2->set_value("value2");

    // Add error
    auto* error = src.mutable_error();
    error->set_aos_code(1);
    error->set_exit_code(2);
    error->set_message("test error message");

    // Convert to AOS
    aos::NodeInfo dst;
    auto          err = aos::common::pbconvert::ConvertToAos(src, dst);

    ASSERT_TRUE(err.IsNone()) << err.Message();

    // Verify basic fields
    EXPECT_EQ(dst.mNodeID, aos::String("test-node-id"));
    EXPECT_EQ(dst.mNodeType, aos::String("test-node-type"));
    EXPECT_EQ(dst.mTitle, aos::String("test-title"));
    EXPECT_EQ(dst.mMaxDMIPS, 1000);
    EXPECT_EQ(dst.mTotalRAM, 2048);
    EXPECT_TRUE(dst.mPhysicalRAM.HasValue());
    EXPECT_EQ(*dst.mPhysicalRAM, 4096);
    EXPECT_EQ(dst.mState, aos::NodeStateEnum::eProvisioned);

    // Verify OSInfo
    EXPECT_EQ(dst.mOSInfo.mOS, aos::String("linux"));
    EXPECT_TRUE(dst.mOSInfo.mVersion.HasValue());
    EXPECT_EQ(*dst.mOSInfo.mVersion, aos::String("5.10.0"));
    ASSERT_EQ(dst.mOSInfo.mFeatures.Size(), 2);
    EXPECT_EQ(dst.mOSInfo.mFeatures[0], aos::String("feature1"));
    EXPECT_EQ(dst.mOSInfo.mFeatures[1], aos::String("feature2"));

    // Verify CPUs
    ASSERT_EQ(dst.mCPUs.Size(), 2);
    EXPECT_EQ(dst.mCPUs[0].mModelName, aos::String("Intel Core i7"));
    EXPECT_EQ(dst.mCPUs[0].mNumCores, 4);
    EXPECT_EQ(dst.mCPUs[0].mNumThreads, 8);
    EXPECT_EQ(dst.mCPUs[0].mArchInfo.mArchitecture, aos::String("x86_64"));
    EXPECT_TRUE(dst.mCPUs[0].mArchInfo.mVariant.HasValue());
    EXPECT_EQ(*dst.mCPUs[0].mArchInfo.mVariant, aos::String("v1"));
    EXPECT_TRUE(dst.mCPUs[0].mMaxDMIPS.HasValue());
    EXPECT_EQ(*dst.mCPUs[0].mMaxDMIPS, 500);

    EXPECT_EQ(dst.mCPUs[1].mModelName, aos::String("ARM Cortex-A72"));
    EXPECT_EQ(dst.mCPUs[1].mNumCores, 4);
    EXPECT_EQ(dst.mCPUs[1].mNumThreads, 4);
    EXPECT_EQ(dst.mCPUs[1].mArchInfo.mArchitecture, aos::String("arm64"));
    EXPECT_FALSE(dst.mCPUs[1].mArchInfo.mVariant.HasValue());
    EXPECT_FALSE(dst.mCPUs[1].mMaxDMIPS.HasValue());

    // Verify partitions
    ASSERT_EQ(dst.mPartitions.Size(), 2);
    EXPECT_EQ(dst.mPartitions[0].mName, aos::String("partition1"));
    EXPECT_EQ(dst.mPartitions[0].mPath, aos::String("/dev/sda1"));
    EXPECT_EQ(dst.mPartitions[0].mTotalSize, 1024);
    ASSERT_EQ(dst.mPartitions[0].mTypes.Size(), 2);
    EXPECT_EQ(dst.mPartitions[0].mTypes[0], aos::String("ext4"));
    EXPECT_EQ(dst.mPartitions[0].mTypes[1], aos::String("data"));

    EXPECT_EQ(dst.mPartitions[1].mName, aos::String("partition2"));
    EXPECT_EQ(dst.mPartitions[1].mPath, aos::String("/dev/sda2"));
    EXPECT_EQ(dst.mPartitions[1].mTotalSize, 2048);
    ASSERT_EQ(dst.mPartitions[1].mTypes.Size(), 1);
    EXPECT_EQ(dst.mPartitions[1].mTypes[0], aos::String("ext4"));

    // Verify attributes
    ASSERT_EQ(dst.mAttrs.Size(), 2);
    EXPECT_EQ(dst.mAttrs[0].mName, aos::String("attr1"));
    EXPECT_EQ(dst.mAttrs[0].mValue, aos::String("value1"));
    EXPECT_EQ(dst.mAttrs[1].mName, aos::String("attr2"));
    EXPECT_EQ(dst.mAttrs[1].mValue, aos::String("value2"));

    // Verify error
    EXPECT_FALSE(dst.mError.IsNone());
    EXPECT_EQ(dst.mError.Code(), 2);
    EXPECT_EQ(aos::String(dst.mError.Message()), aos::String("test error message"));
}

TEST_F(PBConvertCommon, ConvertNodeInfoToAosWithoutOptionalFields)
{
    // Create protobuf NodeInfo with minimal fields
    iamanager::v7::NodeInfo src;
    src.set_node_id("minimal-node");
    src.set_node_type("minimal-type");
    src.set_title("minimal-title");
    src.set_max_dmips(100);
    src.set_total_ram(512);
    src.set_state("paused");

    // Set minimal OSInfo
    auto* osInfo = src.mutable_os_info();
    osInfo->set_os("linux");

    // Convert to AOS
    aos::NodeInfo dst;
    auto          err = aos::common::pbconvert::ConvertToAos(src, dst);

    ASSERT_TRUE(err.IsNone()) << err.Message();

    // Verify basic fields
    EXPECT_EQ(dst.mNodeID, aos::String("minimal-node"));
    EXPECT_EQ(dst.mNodeType, aos::String("minimal-type"));
    EXPECT_EQ(dst.mTitle, aos::String("minimal-title"));
    EXPECT_EQ(dst.mMaxDMIPS, 100);
    EXPECT_EQ(dst.mTotalRAM, 512);
    EXPECT_FALSE(dst.mPhysicalRAM.HasValue());
    EXPECT_EQ(dst.mState, aos::NodeStateEnum::ePaused);

    // Verify OSInfo
    EXPECT_EQ(dst.mOSInfo.mOS, aos::String("linux"));
    EXPECT_FALSE(dst.mOSInfo.mVersion.HasValue());
    EXPECT_EQ(dst.mOSInfo.mFeatures.Size(), 0);

    // Verify empty arrays
    EXPECT_EQ(dst.mCPUs.Size(), 0);
    EXPECT_EQ(dst.mPartitions.Size(), 0);
    EXPECT_EQ(dst.mAttrs.Size(), 0);

    // Verify no error
    EXPECT_TRUE(dst.mError.IsNone());
}

TEST_F(PBConvertCommon, ConvertAosErrorToProtoWithoutMessageUsesStringValue)
{
    auto result = aos::common::pbconvert::ConvertAosErrorToProto(aos::Error(aos::ErrorEnum::eNotFound));

    EXPECT_EQ(result.aos_code(), static_cast<int32_t>(aos::ErrorEnum::eNotFound));
    EXPECT_FALSE(result.message().empty());
}

TEST_F(PBConvertCommon, ConvertInstanceIdentWithPermissionsToProto)
{
    aos::InstanceIdent ident;

    ident.mItemID    = "item";
    ident.mSubjectID = "subject";
    ident.mInstance  = 4;

    aos::FunctionServicePermissions service1;
    service1.mName = "service1";
    service1.mPermissions.PushBack(aos::FunctionPermissions {"func1", "rw"});
    service1.mPermissions.PushBack(aos::FunctionPermissions {"func2", "r"});

    aos::FunctionServicePermissions service2;
    service2.mName = "service2";

    aos::StaticArray<aos::FunctionServicePermissions, 2> permissions;

    permissions.PushBack(service1);
    permissions.PushBack(service2);

    auto result = aos::common::pbconvert::ConvertToProto(ident, permissions);

    EXPECT_EQ(result.instance().item_id(), "item");
    EXPECT_EQ(result.instance().instance(), 4);
    ASSERT_EQ(result.permissions_size(), 2);
    EXPECT_EQ(result.permissions().at("service1").permissions().at("func1"), "rw");
    EXPECT_EQ(result.permissions().at("service1").permissions().at("func2"), "r");
    EXPECT_EQ(result.permissions().at("service2").permissions_size(), 0);
}

TEST_F(PBConvertCommon, ConvertInstanceFilterToAos)
{
    ::common::v2::InstanceFilter src;

    src.set_item_id("item");
    src.set_version("1.0.0");
    src.set_subject_id("subject");
    src.set_instance(5);

    aos::InstanceFilter dst;

    aos::common::pbconvert::ConvertToAos(src, dst);

    ASSERT_TRUE(dst.mItemID.HasValue());
    EXPECT_EQ(*dst.mItemID, "item");
    ASSERT_TRUE(dst.mVersion.HasValue());
    EXPECT_EQ(*dst.mVersion, "1.0.0");
    ASSERT_TRUE(dst.mSubjectID.HasValue());
    EXPECT_EQ(*dst.mSubjectID, "subject");
    ASSERT_TRUE(dst.mInstance.HasValue());
    EXPECT_EQ(*dst.mInstance, 5);

    ::common::v2::InstanceFilter empty;

    empty.set_instance(-1);

    aos::InstanceFilter emptyDst;

    aos::common::pbconvert::ConvertToAos(empty, emptyDst);

    EXPECT_FALSE(emptyDst.mItemID.HasValue());
    EXPECT_FALSE(emptyDst.mVersion.HasValue());
    EXPECT_FALSE(emptyDst.mSubjectID.HasValue());
    EXPECT_FALSE(emptyDst.mInstance.HasValue());
}

TEST_F(PBConvertCommon, ConvertOSInfoAndArchInfoToAosErrors)
{
    const std::string cTooLong(100000, 'x');

    ::common::v2::OSInfo osInfo;
    aos::OSInfo          aosOSInfo;

    osInfo.set_os(cTooLong);
    EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(osInfo, aosOSInfo).IsNone());

    osInfo.set_os("linux");
    for (int i = 0; i < 1000; ++i) {
        osInfo.add_features("f");
    }
    EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(osInfo, aosOSInfo).IsNone());

    ::common::v2::ArchInfo archInfo;
    aos::ArchInfo          aosArchInfo;

    archInfo.set_architecture(cTooLong);
    EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(archInfo, aosArchInfo).IsNone());
}

TEST_F(PBConvertCommon, ConvertCPUPartitionAttributeToAosErrors)
{
    const std::string cTooLong(100000, 'x');

    // CPU: arch error and overflow.
    {
        google::protobuf::RepeatedPtrField<iamanager::v7::CPUInfo> src;
        aos::CPUInfoArray                                          dst;

        src.Add()->mutable_arch_info()->set_architecture(cTooLong);
        EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(src, dst).IsNone());

        src.Clear();
        for (int i = 0; i < 1000; ++i) {
            src.Add()->mutable_arch_info()->set_architecture("x86");
        }
        EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(src, dst).IsNone());
    }

    // Partitions: types overflow and array overflow.
    {
        google::protobuf::RepeatedPtrField<iamanager::v7::PartitionInfo> src;
        aos::PartitionInfoArray                                          dst;

        auto* partition = src.Add();

        for (int i = 0; i < 1000; ++i) {
            partition->add_types("t");
        }
        EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(src, dst).IsNone());

        src.Clear();
        for (int i = 0; i < 1000; ++i) {
            src.Add()->set_name("p");
        }
        EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(src, dst).IsNone());
    }

    // Attributes overflow.
    {
        google::protobuf::RepeatedPtrField<iamanager::v7::NodeAttribute> src;
        aos::NodeAttributeArray                                          dst;

        for (int i = 0; i < 1000; ++i) {
            src.Add()->set_name("a");
        }
        EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(src, dst).IsNone());
    }
}

TEST_F(PBConvertCommon, ConvertNodeInfoToAosErrors)
{
    const std::string cTooLong(100000, 'x');

    auto aosInfo = std::make_unique<aos::NodeInfo>();

    iamanager::v7::NodeInfo info;

    info.mutable_os_info()->set_os("linux");
    info.set_state("provisioned");

    // OS features overflow.
    {
        auto copy = info;

        for (int i = 0; i < 1000; ++i) {
            copy.mutable_os_info()->add_features("f");
        }
        EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(copy, *aosInfo).IsNone());
    }

    // CPUs overflow.
    {
        auto copy = info;

        for (int i = 0; i < 1000; ++i) {
            copy.add_cpus();
        }
        EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(copy, *aosInfo).IsNone());
    }

    // Partitions overflow.
    {
        auto copy = info;

        for (int i = 0; i < 1000; ++i) {
            copy.add_partitions();
        }
        EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(copy, *aosInfo).IsNone());
    }

    // Attributes overflow.
    {
        auto copy = info;

        for (int i = 0; i < 1000; ++i) {
            copy.add_attrs();
        }
        EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(copy, *aosInfo).IsNone());
    }

    // Invalid state.
    {
        auto copy = info;

        copy.set_state("invalid-state");
        EXPECT_FALSE(aos::common::pbconvert::ConvertToAos(copy, *aosInfo).IsNone());
    }
}
