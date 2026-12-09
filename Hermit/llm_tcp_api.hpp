#ifndef HERMIT_LLM_TCP_API_HPP
#define HERMIT_LLM_TCP_API_HPP

#include "llm_json_api.hpp"
#include "tcp.hpp"

namespace hermit::llm
{
    std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params,
        int max_tokens, const Tcp::RequestExecutor& executor);
    std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params,
        const nlohmann::json& messages, const Tcp::RequestExecutor& executor);
    int SendTokenCountRequest(const Config& cfg, std::string_view prompt, const Tcp::RequestExecutor& executor);
    std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx,
        const Tcp::RequestExecutor& executor);
    void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
        const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor);
    void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
        const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader);
}

#endif
