#ifndef HERMIT_THINKING_DESCRIPTOR_INTERNAL_HPP
#define HERMIT_THINKING_DESCRIPTOR_INTERNAL_HPP

#include <string>
#include <string_view>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace hermit::llm::internal
{
    inline bool IsOllamaThinkingDescriptor(const nlohmann::json& thinking)
    {
        if (!thinking.is_object() || !thinking.contains("values") || !thinking.at("values").is_array()
            || thinking.at("values").empty() || !thinking.contains("default")) return false;

        const nlohmann::json& default_value{ thinking.at("default") };
        if (!default_value.is_boolean() && !default_value.is_string()) return false;
        std::unordered_set<std::string_view> strings;
        bool seen_false{};
        bool seen_true{};
        bool found_default{};
        for (const nlohmann::json& value : thinking.at("values"))
        {
            if (value.is_boolean())
            {
                bool& seen{ value.get<bool>() ? seen_true : seen_false };
                if (seen) return false;
                seen = true;
            }
            else if (!value.is_string() || value.get_ref<const std::string&>().empty()
                || !strings.insert(value.get_ref<const std::string&>()).second) return false;
            if (value == default_value) found_default = true;
        }
        return found_default;
    }
}

#endif
