#ifndef HERMIT_TOKEN_USAGE_INTERNAL_HPP
#define HERMIT_TOKEN_USAGE_INTERNAL_HPP

#include <cstdint>
#include <optional>

#include <nlohmann/json.hpp>

namespace hermit::llm::internal
{
    bool IsNonnegativeInt64(const nlohmann::json& value);

    struct TokenUsage
    {
        std::optional<std::uint64_t> input, output, total, cached_input, reasoning;
    };

    // Counts absent from the response remain unknown. Provider-specific durations are excluded.
    TokenUsage ParseOpenAiTokenUsage(const nlohmann::json& usage);
    TokenUsage ParseOpenAiResponsesTokenUsage(const nlohmann::json& usage);
    TokenUsage ParseOllamaTokenUsage(const nlohmann::json& response);
}

#endif
