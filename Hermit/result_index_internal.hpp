#ifndef HERMIT_RESULT_INDEX_INTERNAL_HPP
#define HERMIT_RESULT_INDEX_INTERNAL_HPP

#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <nlohmann/json.hpp>

namespace hermit::llm::internal
{
    inline bool HasValidResultIndexes(const nlohmann::json& results, std::size_t input_count)
    {
        if (!results.is_array()) return false;
        std::unordered_set<std::uint64_t> seen;
        for (const auto& result : results)
        {
            if (!result.is_object() || !result.contains("index")) return false;
            const auto& index{ result.at("index") };
            if (!index.is_number_integer() || (!index.is_number_unsigned() && index.get<std::int64_t>() < 0)) return false;
            const auto value{ index.get<std::uint64_t>() };
            if (value >= input_count || !seen.insert(value).second) return false;
        }
        return true;
    }

    inline bool HasValidResultIndexes(const nlohmann::json& results, const nlohmann::json& inputs)
    {
        return HasValidResultIndexes(results, inputs.is_array() ? inputs.size() : 1U);
    }
}

#endif
