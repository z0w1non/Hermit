#ifndef HERMIT_LLM_HPP
#define HERMIT_LLM_HPP

#include <string>
#include <string_view>
#include <vector>

#include "nlohmann/json.hpp"
#include "config.hpp"
#include "tcp.hpp"
#include "public_types.hpp"
#include "filesystem.hpp"

namespace hermit
{
    namespace llm
    {
        void ReadParagraphsFile(Config& cfg);
        std::string ListModels(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ListOpenaiModels(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string GetKcInfo(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ListRunningModels(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string GetOllamaVersion(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ShowModel(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ManageOllamaModel(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ManageLmstudioModel(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler);
        std::string CreateLmstudioResponse(const Config&, const public_api::HttpExecutor&);
        std::string CreateLmstudioResponse(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        public_api::HttpStreamResponseData CreateLmstudioResponseStream(const Config&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string CreateLmstudioDecision(const Config&, const public_api::HttpExecutor&);
        std::string CreateLmstudioMessages(const Config&, const public_api::HttpExecutor&);
        std::string CreateLmstudioMessages(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string CreateLmstudioSystemOne(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmBatchChat(const Config&, const public_api::HttpExecutor&);
        std::string CreateTgModerations(const Config&, const public_api::HttpExecutor&);
        std::string CreateTgImageGeneration(const Config&, const public_api::HttpExecutor&);
        std::string CheckTgHealth(const Config&, const public_api::HttpExecutor&);
        std::string GetTgModelInfo(const Config&, const public_api::HttpExecutor&);
        std::string ManageTgModel(const Config&, const public_api::HttpExecutor&);
        std::string StopTgGeneration(const Config&, const public_api::HttpExecutor&);
        std::string GetTgLogits(const Config&, const public_api::HttpExecutor&);
        std::string CreateTgChatPrompt(const Config&, const public_api::HttpExecutor&);
        std::string ListTgLoras(const Config&, const public_api::HttpExecutor&);
        std::string ManageTgLoras(const Config&, const public_api::HttpExecutor&);
        std::string EncodeTgTokens(const Config&, const public_api::HttpExecutor&);
        std::string DecodeTgTokens(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData MakeApiRequest(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData MakeApiRequest(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        void PerformApiWebsocketHandshake(const Config&, const public_api::WebsocketHandshakeExecutor&);
        public_api::HttpStreamResponseData StreamApiRequest(const Config&, const public_api::HttpStreamExecutor&,
            const public_api::HttpStreamHandler&);
        std::string CreateEmbeddings(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string Tokenize(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string Detokenize(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ConvertKcJsonToGrammar(const Config& cfg, const public_api::HttpExecutor& executor);
        public_api::HttpStreamResponseData StreamKcGeneration(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler);
        std::string ManageKcGeneration(const Config& cfg, const public_api::HttpExecutor& executor);
        void InitChatMode(Config& cfg);
        std::vector<Item> ParseItemList(std::string_view str);
        void WriteItemList(const Config& cfg, std::string_view task);
        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens);
        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens, const Tcp::RequestExecutor& executor);
        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens, const public_api::HttpExecutor& executor);
        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages);
        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages, const Tcp::RequestExecutor& executor);
        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages, const public_api::HttpExecutor& executor);
        int SendTokenCountRequest(const Config& cfg, std::string_view prompt, const Tcp::RequestExecutor& executor);
        int SendTokenCountRequest(const Config& cfg, std::string_view prompt, const public_api::HttpExecutor& executor);
        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx);
        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx, const Tcp::RequestExecutor& executor);
        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx, const public_api::HttpExecutor& executor);
        std::string ChatCompletions(const Config& cfg, const Context& ctx, const nlohmann::json& messages);
        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx);
        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx, const filesystem::FileWriter& writer);
        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor);
        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor);
        std::string GenerateUuidV4();
        std::string GenerateChatFilename();
        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx);
        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx, const filesystem::FileWriter& writer);
        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor, const filesystem::FileReader& reader);
        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader);
        void WriteCodeBlock(const Config& cfg, std::string_view markdown);
        void WriteCodeBlock(const Config& cfg, std::string_view markdown, const filesystem::FileWriter& writer);
        using CodeBlocks = StringUnorderedMap<std::string>;
        CodeBlocks ExtractCodeBlockFromMarkdown(std::string_view markdown_content);
        std::string RemoveReasoning(std::string_view response, std::string_view prefix, std::string_view suffix);
    } // namespace llm

}

#endif
