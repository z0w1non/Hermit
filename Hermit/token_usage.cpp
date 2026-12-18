#include "token_usage_internal.hpp"

#include <limits>
#include <stdexcept>

namespace hermit::llm::internal
{
    bool IsNonnegativeInt64(const nlohmann::json& value)
    {
        if (!value.is_number_integer()) return false;
        if (value.is_number_unsigned())
            return value.get<std::uint64_t>() <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        return value.get<std::int64_t>() >= 0;
    }

    namespace
    {
        std::optional<std::uint64_t> Count(const nlohmann::json& object, const char* key)
        {
            if (!object.is_object()) throw std::invalid_argument{ "Invalid token usage object" };
            if (!object.contains(key) || object.at(key).is_null()) return std::nullopt;
            const auto& value = object.at(key);
            if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<std::int64_t>() < 0))
                throw std::invalid_argument{ "Invalid token count" };
            return value.get<std::uint64_t>();
        }

        std::optional<std::uint64_t> DetailCount(const nlohmann::json& object, const char* details, const char* key)
        {
            if (!object.contains(details) || object.at(details).is_null()) return std::nullopt;
            return Count(object.at(details), key);
        }
    }

    TokenUsage ParseOpenAiTokenUsage(const nlohmann::json& usage)
    {
        TokenUsage result{ Count(usage, "prompt_tokens"), Count(usage, "completion_tokens"),
            Count(usage, "total_tokens"), DetailCount(usage, "prompt_tokens_details", "cached_tokens"),
            DetailCount(usage, "completion_tokens_details", "reasoning_tokens") };
        if (result.input && result.output && result.total
            && (*result.input > std::numeric_limits<std::uint64_t>::max() - *result.output
                || *result.total != *result.input + *result.output))
            throw std::invalid_argument{ "Inconsistent token counts" };
        return result;
    }

    TokenUsage ParseOllamaTokenUsage(const nlohmann::json& response)
    {
        if (!response.is_object()) throw std::invalid_argument{ "Invalid token usage object" };
        for (const char* field : { "prompt_eval_count", "eval_count", "prompt_eval_cached_count" })
            if (response.contains(field) && !response.at(field).is_null() && !IsNonnegativeInt64(response.at(field)))
                throw std::invalid_argument{ "Invalid Ollama token count" };
        return TokenUsage{ Count(response, "prompt_eval_count"), Count(response, "eval_count"), std::nullopt,
            Count(response, "prompt_eval_cached_count"), std::nullopt };
    }

    TokenUsage ParseOpenAiResponsesTokenUsage(const nlohmann::json& usage)
    {
        TokenUsage result{ Count(usage, "input_tokens"), Count(usage, "output_tokens"),
            Count(usage, "total_tokens"), DetailCount(usage, "input_tokens_details", "cached_tokens"),
            DetailCount(usage, "output_tokens_details", "reasoning_tokens") };
        if (result.input && result.output && result.total
            && (*result.input > std::numeric_limits<std::uint64_t>::max() - *result.output
                || *result.total != *result.input + *result.output))
            throw std::invalid_argument{ "Inconsistent token counts" };
        return result;
    }
}
