#ifndef HERMIT_LLM_JSON_API_HPP
#define HERMIT_LLM_JSON_API_HPP

#include "nlohmann/json.hpp"

#include "llm_api.hpp"

namespace hermit::llm
{
    std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params,
        const nlohmann::json& messages);
    std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params,
        const nlohmann::json& messages, const public_api::HttpExecutor& executor);
    std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params,
        const nlohmann::json& messages, const public_api::HttpStreamExecutor& executor);
    std::string ChatCompletions(const Config& cfg, const Context& ctx, const nlohmann::json& messages);
}

#endif
