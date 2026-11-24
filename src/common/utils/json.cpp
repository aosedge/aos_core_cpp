/*
 * Copyright (C) 2024 Renesas Electronics Corporation.
 * Copyright (C) 2024 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

#include <Poco/JSON/JSONException.h>
#include <Poco/JSON/Parser.h>

#include <core/common/tools/fs.hpp>

#include "exception.hpp"
#include "json.hpp"

namespace aos::common::utils {

std::string ToStdString(const String& str)
{
    return str.CStr();
}

CaseInsensitiveObjectWrapper::CaseInsensitiveObjectWrapper(const Poco::JSON::Object::Ptr& object)
    : mObject(object)
{
    for (const auto& [key, value] : *object) {
        if (!value.isEmpty()) {
            (void)mKeyMap.try_emplace(ToLowercase(key), key);
        }
    }
}

CaseInsensitiveObjectWrapper::CaseInsensitiveObjectWrapper(const Poco::Dynamic::Var& var)
    : CaseInsensitiveObjectWrapper(var.extract<Poco::JSON::Object::Ptr>())
{
}

bool CaseInsensitiveObjectWrapper::Has(const std::string& key) const
{
    std::string lowerKey = ToLowercase(key);

    return mKeyMap.count(lowerKey) > 0;
}

Poco::Dynamic::Var CaseInsensitiveObjectWrapper::Get(const std::string& key) const
{
    std::string lowerKey = ToLowercase(key);
    auto        it       = mKeyMap.find(lowerKey);

    if (it == mKeyMap.end()) {
        throw Poco::NotFoundException("Key not found");
    }

    return mObject->get(it->second);
}

Poco::JSON::Array::Ptr CaseInsensitiveObjectWrapper::GetArray(const std::string& key) const
{
    return Get(key).extract<Poco::JSON::Array::Ptr>();
}

Poco::JSON::Object::NameList CaseInsensitiveObjectWrapper::GetNames() const
{
    Poco::JSON::Object::NameList nameList;

    mObject->getNames(nameList);

    return nameList;
}

CaseInsensitiveObjectWrapper::operator Poco::JSON::Object::Ptr() const
{
    return mObject;
}

CaseInsensitiveObjectWrapper CaseInsensitiveObjectWrapper::GetObject(const std::string& key) const
{
    Poco::Dynamic::Var value = Get(key);

    return CaseInsensitiveObjectWrapper(value.extract<Poco::JSON::Object::Ptr>());
}

std::string CaseInsensitiveObjectWrapper::ToLowercase(const std::string& str) const
{
    std::string lowerStr = str;

    (void)std::transform(lowerStr.begin(), lowerStr.end(), lowerStr.begin(), ::tolower);

    return lowerStr;
}

aos::RetWithError<Poco::Dynamic::Var> ParseJson(const std::string& json) noexcept
{
    try {
        auto parser = Poco::JSON::Parser();

        return parser.parse(json);
    } catch (const std::exception& e) {
        return {{}, AOS_ERROR_WRAP(ToAosError(e, ErrorEnum::eInvalidArgument))};
    } catch (...) {
        return {{}, aos::ErrorEnum::eFailed};
    }
}

aos::RetWithError<Poco::Dynamic::Var> ParseJson(std::istream& in) noexcept
{
    try {
        auto parser = Poco::JSON::Parser();

        return parser.parse(in);
    } catch (const std::exception& e) {
        return {{}, AOS_ERROR_WRAP(ToAosError(e, ErrorEnum::eInvalidArgument))};
    } catch (...) {
        return {{}, aos::ErrorEnum::eFailed};
    }
}

Error WriteJsonToFile(const Poco::JSON::Object::Ptr& json, const std::string& path)
{
    std::ofstream file(path);
    if (!file.is_open()) {
        return Error(ErrorEnum::eFailed, "Failed to open file");
    }

    try {
        Poco::JSON::Stringifier::stringify(json, file);
    } catch (const std::exception& e) {
        return AOS_ERROR_WRAP(ToAosError(e, ErrorEnum::eInvalidArgument));
    }

    return ErrorEnum::eNone;
}

aos::RetWithError<Poco::Dynamic::Var> ReadJsonFromFile(const std::string& path)
{
    std::error_code ec;

    const auto size = std::filesystem::file_size(path, ec);

    // The size error is not returned: if the file can't be accessed, ReadFile fails with the proper error.
    std::string content(ec ? 0 : size, '\0');
    auto buffer = Array<uint8_t>(reinterpret_cast<const uint8_t*>(content.data()), content.size()); // NOSONAR cpp:S3630

    if (auto err = fs::ReadFile(path.c_str(), buffer); !err.IsNone()) {
        return {{}, AOS_ERROR_WRAP(err)};
    }

    content.resize(buffer.Size());

    return ParseJson(content);
}

Poco::Dynamic::Var FindByPath(const Poco::Dynamic::Var& object, const std::vector<std::string>& keys)
{
    if (keys.empty()) {
        return object;
    }

    Poco::Dynamic::Var result = object;

    for (const auto& key : keys) {

        if (result.type() == typeid(Poco::JSON::Object)) {
            result = result.extract<Poco::JSON::Object>().get(key);
        } else if (result.type() == typeid(Poco::JSON::Object::Ptr)) {
            result = result.extract<Poco::JSON::Object::Ptr>()->get(key);
        } else {
            result.clear();

            break;
        }
    }

    return result;
}

std::string Stringify(const Poco::Dynamic::Var& json)
{
    std::ostringstream oss;

    Poco::JSON::Stringifier::stringify(json, oss);

    return oss.str();
}

} // namespace aos::common::utils
