#pragma once

#include <algorithm>
#include <string>

#include "nlohmann/json.hpp"

namespace hermit::llm::internal
{
    inline bool IsValidVllmCacheSalt(const nlohmann::json& value)
    {
        if (value.is_null()) return true;
        if (!value.is_string()) return false;
        const auto& salt{ value.get_ref<const std::string&>() };
        return !salt.empty() && salt.find_first_of("@/") == std::string::npos
            && std::none_of(salt.begin(), salt.end(), [](char c) { return c == '\0' || c == '\\'; })
            && std::count_if(salt.begin(), salt.end(), [](unsigned char byte) { return (byte & 0xc0U) != 0x80U; }) <= 128;
    }
}
