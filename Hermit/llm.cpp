#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <utility>

#include <boost/algorithm/string.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/nowide/iostream.hpp>
#include "nlohmann/json.hpp"

#include "builtin.hpp"
#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_tcp_api.hpp"
#include "llm_http_api_internal.hpp"
#include "log.hpp"
#include "public_http_adapter.hpp"
#include "runtime.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"

namespace hermit
{
    namespace llm
    {
        static nlohmann::json AddOllamaOpenAiOptions(const Config& cfg, nlohmann::json request, bool is_chat_completion)
        {
            if (cfg.llm.backend_name != "ollama" || !cfg.tg.openai_compatible || cfg.llm.api_options.empty()) return request;

            const std::string_view target{ is_chat_completion ? cfg.llm.chat_completions_target : cfg.llm.completions_target };
            const std::string_view expected_target{ is_chat_completion ? "/v1/chat/completions" : "/v1/completions" };
            if (target != expected_target)
                throw std::invalid_argument{ "--request-json generation fields require the matching Ollama OpenAI-compatible target" };

            const nlohmann::json options = nlohmann::json::parse(cfg.llm.api_options);
            if (!options.is_object())
                throw std::invalid_argument{ "--request-json must be a JSON object of additional Ollama OpenAI-compatible generation fields" };

            for (const auto& [name, value] : options.items())
            {
                if (is_chat_completion)
                {
                    if (name == "response_format")
                    {
                        if (!value.is_object()) throw std::invalid_argument{ "Ollama response_format must be a JSON object" };
                    }
                    else if (name == "reasoning_effort")
                    {
                        if (!value.is_string()) throw std::invalid_argument{ "Ollama reasoning_effort must be a string" };
                    }
                    else if (name == "reasoning")
                    {
                        if (!value.is_object() || (value.contains("effort") && !value.at("effort").is_string()))
                            throw std::invalid_argument{ "Ollama reasoning must be an object with an optional string effort" };
                    }
                    else
                    {
                        throw std::invalid_argument{ "--request-json contains an unsupported Ollama chat-completion field: " + name };
                    }
                }
                else if (name == "suffix")
                {
                    if (!value.is_string()) throw std::invalid_argument{ "Ollama completion suffix must be a string" };
                }
                else if (name == "best_of" || name == "n")
                {
                    if (!value.is_number_integer() || value < 1 || (name == "n" && value != 1))
                        throw std::invalid_argument{ "Ollama best_of must be positive and typed generation supports only n:1" };
                }
                else if (name == "echo")
                {
                    if (!value.is_boolean()) throw std::invalid_argument{ "Ollama completion echo must be a boolean" };
                }
                else if (name == "logit_bias")
                {
                    if (!value.is_object() || !std::all_of(value.begin(), value.end(), [](const nlohmann::json& item)
                        { return item.is_number(); }))
                        throw std::invalid_argument{ "Ollama completion logit_bias must be an object of numeric values" };
                }
                else if (name == "user")
                {
                    if (!value.is_string()) throw std::invalid_argument{ "Ollama completion user must be a string" };
                }
                else
                {
                    throw std::invalid_argument{ "--request-json contains an unsupported Ollama completion field: " + name };
                }
                request[name] = value;
            }
            return request;
        }

        void ReadParagraphsFile(Config& cfg)
        {
            if (!cfg.llm.paragraphs_file.empty())
            {
                cfg.phases.clear();
                const std::string content{ filesystem::ReadTextFileToString(cfg.llm.paragraphs_file, cfg) };
                std::vector<Item> paragraphs{ ParseItemList(content) };
                SetParagraphsToPhases(paragraphs, cfg.phases);
            }
        }

        void InitChatMode(Config& cfg)
        {
            if (cfg.phases.empty())
            {
                cfg.phases = { "{{user}}", "{{char}}" };
            }
            if (cfg.llm.generation_prefix.empty())
            {
                cfg.llm.generation_prefix = "\\n{{phase}}: ";
            }
        }

        std::vector<Item> ParseItemList(std::string_view str)
        {
            std::vector<Item> result;

            const std::regex item_regex{ R"(^(?:[-*+]|[0-9a-zA-Z]+[.\)]) (.+))", std::regex_constants::ECMAScript };
            const std::regex sub_item_regex{ R"(^(?:[ \t]+)(?:[-*+]|[0-9a-zA-Z]+[.\)]) (.+))", std::regex_constants::ECMAScript };

            std::istringstream iss{ std::string{ str } };
            std::string line;
            bool is_prev_line_item{};
            while (std::getline(iss, line))
            {
                if (line.empty())
                {
                    continue;
                }
                if (std::smatch match; std::regex_match(line, match, item_regex))
                {
                    const std::string trimmed{ boost::trim_copy(match[1].str()) };
                    if (!trimmed.empty())
                    {
                        result.push_back({ trimmed });
                        is_prev_line_item = true;
                    }
                }
                else if (std::smatch match; is_prev_line_item && std::regex_match(line, match, sub_item_regex))
                {
                    const std::string trimmed{ boost::trim_copy(match[1].str()) };
                    if (!trimmed.empty())
                    {
                        result.back().descriptions.push_back(trimmed);
                    }
                }
                else
                {
                    is_prev_line_item = false;
                }
            }

            return result;
        }

        void WriteItemList(const Config& cfg, std::string_view task)
        {
            const std::vector<Item> items{ ParseItemList(task) };

            for (const Item& item : items)
            {
                std::string descriptions;
                for (const std::string& description : item.descriptions)
                {
                    descriptions += description;
                }
                filesystem::WriteFile(cfg, descriptions, item.head, std::ios::binary);
            }
        }

        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens)
        {
            if (cfg.llm.backend_name == "text-generation-webui" && cfg.tg.common.stream)
            {
                Tcp transport;
                const public_api::HttpStreamExecutor executor{ public_api::MakeHttpStreamExecutor(
                    [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request,
                        const Tcp::StreamHandler& handler)
                    {
                        transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                        return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).StreamRequest(request, handler);
                    }) };
                return SendCompletionsRequest(cfg, prompt, params, max_tokens, executor);
            }
            Tcp transport;
            return SendCompletionsRequest(cfg, prompt, params, max_tokens,
                [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                });
        }

        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens, const Tcp::RequestExecutor& executor)
        {
            if (cfg.llm.backend_name == "text-generation-webui" && cfg.tg.common.stream)
                throw std::invalid_argument{ "Text Generation Web UI streaming requires an HTTP stream executor" };
            const std::string_view host{ cfg.backend_connection.host };
            const std::string_view port{ cfg.backend_connection.port };
            const std::string_view target{ cfg.llm.completions_target };

            const std::string request_body{ AddOllamaOpenAiOptions(cfg,
                params.GetRequestForCompletions(prompt, max_tokens), false).dump() };
            HERMIT_LOG(info) << "Send JSON\n```\n" << request_body << "\n```";

            Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, request_body) };
            if (!cfg.backend_connection.api_key.empty())
            {
                request.set(boost::beast::http::field::authorization, ("Bearer ") + cfg.backend_connection.api_key);
            }
            public_api::AddHttpHeaders(cfg.http_headers, request);
            request.prepare_payload();

            const Tcp::Response response{ executor(host, port, request) };
            Tcp::EnsureSuccess(response);
            HERMIT_LOG(trace) << "Receive JSON\n```\n" << response.body() << "\n```";

            return params.ParseResponseForCompletions(response.body());
        }

        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.backend_name == "text-generation-webui" && cfg.tg.common.stream)
                throw std::invalid_argument{ "Text Generation Web UI streaming requires an HTTP stream executor" };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            const std::string body{ AddOllamaOpenAiOptions(cfg,
                params.GetRequestForCompletions(prompt, max_tokens), false).dump() };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.completions_target, body, std::move(options)) };
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return params.ParseResponseForCompletions(response.body);
        }

        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params,
            int max_tokens, const public_api::HttpStreamExecutor& executor)
        {
            if (cfg.llm.backend_name != "text-generation-webui" || !cfg.tg.common.stream)
                throw std::invalid_argument{ "HTTP stream executor is only valid for streamed Text Generation Web UI completions" };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            const std::string body{ AddOllamaOpenAiOptions(cfg,
                params.GetRequestForCompletions(prompt, max_tokens), false).dump() };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.completions_target, body, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            return internal::StreamOpenAiCompletionRequest(request, executor);
        }

        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages)
        {
            Tcp transport;
            return SendChatCompletionsRequest(cfg, params, messages,
                [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                });
        }

        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages, const Tcp::RequestExecutor& executor)
        {
            const std::string_view host{ cfg.backend_connection.host };
            const std::string_view port{ cfg.backend_connection.port };
            const std::string_view target{ cfg.llm.chat_completions_target };

            const nlohmann::json request_body_json = AddOllamaOpenAiOptions(cfg,
                params.GetRequestForChatCompletions(messages), true) ;
            const std::string request_body{ request_body_json.dump() };

            constexpr std::size_t kBase64LogThreshold{ 64 };
            if (string_utils::HasBase64(request_body_json, kBase64LogThreshold))
            {
                HERMIT_LOG(info) << "Send JSON";
            }
            else
            {
                HERMIT_LOG(info) << "Send JSON\n```\n" << request_body << "\n```";
            }

            Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, request_body) };
            if (!cfg.backend_connection.api_key.empty())
            {
                request.set(boost::beast::http::field::authorization, ("Bearer ") + cfg.backend_connection.api_key);
            }
            public_api::AddHttpHeaders(cfg.http_headers, request);
            request.prepare_payload();

            const Tcp::Response response{ executor(host, port, request) };
            Tcp::EnsureSuccess(response);
            HERMIT_LOG(trace) << "Receive JSON\n```\n" << response.body() << "\n```";

            return params.ParseResponseForChatCompletions(response.body());
        }

        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            const std::string body{ AddOllamaOpenAiOptions(cfg,
                params.GetRequestForChatCompletions(messages), true).dump() };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.chat_completions_target, body, std::move(options)) };
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return params.ParseResponseForChatCompletions(response.body);
        }

        static std::string CompletionsImpl(const Config& cfg, std::string_view prompt, const Context& ctx,
            const Tcp::RequestExecutor* tcp_executor, const public_api::HttpExecutor* http_executor)
        {
            std::string expanded_prompt{ ExpandMacro(prompt, cfg, ctx) };
            const std::string expanded_prefix{ ExpandMacro(cfg.llm.generation_prefix, cfg, ctx) };
            const std::size_t initial_prompt_size{ expanded_prompt.size() };
            expanded_prompt += expanded_prefix;

            const auto count_tokens = [&cfg, tcp_executor, http_executor](std::string_view value)
            {
                return http_executor ? SendTokenCountRequest(cfg, value, *http_executor)
                    : tcp_executor ? SendTokenCountRequest(cfg, value, *tcp_executor)
                    : hermit::SendTokenCountRequest(cfg, value);
            };
            const int initial_tokens{ count_tokens(expanded_prompt) };

            HERMIT_LOG(info) << "Prompt created.\n```\n" << expanded_prompt << "\n```";

            std::string current_prompt{ expanded_prompt };
            int current_tokens{ initial_tokens };
            for (int completion_iterations{}; completion_iterations < cfg.llm.max_completion_iterations; ++completion_iterations)
            {
                HERMIT_LOG(trace) << "completion_iterations: " << completion_iterations;

                if (current_tokens - initial_tokens >= cfg.llm.min_completion_tokens)
                {
                    break;
                }

                const int truncation_length{ cfg.llm.backend->GetTruncationLength() };
                const int remaining_tokens{ truncation_length > 0
                    ? truncation_length - current_tokens : cfg.llm.backend->GetMaxTokens() };
                if (remaining_tokens <= 0)
                {
                    HERMIT_LOG(warning) << "Context window full. Cannot generate more tokens";
                    break;
                }

                const int tokens_to_generate{ std::min(cfg.llm.backend->GetMaxTokens(), remaining_tokens) };
                if (tokens_to_generate <= 0)
                {
                    HERMIT_LOG(warning) << "No tokens left to generate. Aborting";
                    break;
                }

                const int max_tokens{ tokens_to_generate };
                const std::string response{ http_executor
                    ? SendCompletionsRequest(cfg, current_prompt, *cfg.llm.backend, max_tokens, *http_executor)
                    : tcp_executor ? SendCompletionsRequest(cfg, current_prompt, *cfg.llm.backend, max_tokens, *tcp_executor)
                    : SendCompletionsRequest(cfg, current_prompt, *cfg.llm.backend, max_tokens) };

                if (response.empty())
                {
                    break;
                }

                current_prompt += response;
                current_tokens = count_tokens(current_prompt);
            }

            std::string generated;
            generated.reserve(initial_prompt_size + cfg.llm.generation_suffix.size());
            generated += current_prompt.substr(initial_prompt_size);
            generated += cfg.llm.generation_suffix;

            return generated;
        }

        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx)
        {
            return CompletionsImpl(cfg, prompt, ctx, nullptr, nullptr);
        }

        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx,
            const Tcp::RequestExecutor& executor)
        {
            return CompletionsImpl(cfg, prompt, ctx, &executor, nullptr);
        }

        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx,
            const public_api::HttpExecutor& executor)
        {
            return CompletionsImpl(cfg, prompt, ctx, nullptr, &executor);
        }

        std::string ChatCompletions(const Config& cfg, const Context& ctx, const nlohmann::json& messages)
        {
            return SendChatCompletionsRequest(cfg, *cfg.llm.backend, messages);
        }

        static void CompletionsAndWriteFileImpl(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter* writer, const Tcp::RequestExecutor* tcp_executor,
            const public_api::HttpExecutor* http_executor)
        {
            const auto count_tokens = [&cfg, tcp_executor, http_executor](std::string_view value)
            {
                return http_executor ? SendTokenCountRequest(cfg, value, *http_executor)
                    : tcp_executor ? SendTokenCountRequest(cfg, value, *tcp_executor)
                    : hermit::SendTokenCountRequest(cfg, value);
            };
            const std::string truncated_prompt{ http_executor || tcp_executor
                ? string_utils::TruncatePromptByConfig(prompt, cfg, count_tokens)
                : string_utils::TruncatePromptByConfig(prompt, cfg) };

            std::string response{ http_executor ? Completions(cfg, truncated_prompt, ctx, *http_executor)
                : tcp_executor ? Completions(cfg, truncated_prompt, ctx, *tcp_executor)
                : Completions(cfg, truncated_prompt, ctx) };
            response = RemoveReasoning(response, cfg.llm.reasoning_prefix, cfg.llm.reasoning_suffix);

            if (writer)
            {
                filesystem::WriteFile(cfg, response, cfg.llm.output_file, std::ios_base::app, *writer);
            }
            else
            {
                filesystem::WriteFile(cfg, response, cfg.llm.output_file, std::ios_base::app);
            }

            if (!cfg.verbose)
            {
                boost::nowide::cout << response << std::flush;
            }

            if (writer)
            {
                WriteCodeBlock(cfg, response, *writer);
            }
            else
            {
                WriteCodeBlock(cfg, response);
            }
        }

        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx)
        {
            CompletionsAndWriteFileImpl(cfg, prompt, ctx, nullptr, nullptr, nullptr);
        }

        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer)
        {
            CompletionsAndWriteFileImpl(cfg, prompt, ctx, &writer, nullptr, nullptr);
        }

        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor)
        {
            CompletionsAndWriteFileImpl(cfg, prompt, ctx, &writer, &executor, nullptr);
        }

        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor)
        {
            CompletionsAndWriteFileImpl(cfg, prompt, ctx, &writer, nullptr, &executor);
        }

        std::string GenerateUuidV4()
        {
            std::ostringstream oss;
            oss << std::hex << std::setfill('0');
            oss << std::setw(8) << Random<std::uint32_t>() << '-'
                << std::setw(4) << (Random<std::uint32_t>() & UINT32_C(0xFFFF)) << '-'
                << '4' << std::setw(3) << (Random<std::uint32_t>() & UINT32_C(0xFFF)) << '-'
                << std::setw(4) << ((Random<std::uint32_t>() & UINT32_C(0x3FFF)) | UINT32_C(0x8000)) << '-'
                << std::setw(12) << Random<std::uint64_t>()
                ;
            return oss.str();
        }

        std::string GenerateChatFilename()
        {
            const boost::posix_time::ptime local_time{ boost::posix_time::second_clock::local_time() };
            const boost::posix_time::time_facet* facet{ new boost::posix_time::time_facet("%Y%m%d_%H%M%S") };
            std::ostringstream oss;
            oss.imbue(std::locale(oss.getloc(), facet));
            oss << "chat_" << local_time << "_" << GenerateUuidV4() << ".json";
            return oss.str();
        }

        static void ChatCompletionsAndWriteFileImpl(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter* writer, const public_api::HttpExecutor* http_executor,
            const Tcp::RequestExecutor* tcp_executor, const filesystem::FileReader* reader)
        {
            std::string chat_file_content;
            try
            {
                chat_file_content = filesystem::ReadTextFileToString(cfg.llm.chat_file, cfg);
            }
            catch (const FileOpenException&)
            {
                ;
            }

            nlohmann::json messages;
            if (chat_file_content.empty())
            {
                messages = nlohmann::json::array();
            }
            else
            {
                messages = nlohmann::json::parse(chat_file_content);
            }

            const std::string expanded_prompt{ ExpandMacro(prompt, cfg, ctx) };
            HERMIT_LOG(info) << "Prompt created.\n```\n" << expanded_prompt << "\n```";

            const filesystem::FileReader file_reader{ reader ? *reader : filesystem::FileReader{
                [](const std::filesystem::path& path, std::ios_base::openmode mode)
                {
                    return filesystem::ReadFileToString(path, mode);
                } } };

            nlohmann::json content = nlohmann::json::array();
            content.push_back
            (
                {
                    { "type", "text" },
                    { "text", expanded_prompt }
                }
            );

            if (!cfg.llm.image_file.empty())
            {
                const ImageInfo image_info{ ImageInfo::FromFile(cfg.llm.image_file, cfg, file_reader) };
                const std::string image_url{ filesystem::Base64ImageToUrl(image_info.base64_image, image_info.mime_type) };
                content.push_back
                (
                    {
                        { "type", "image_url" },
                        { "image_url", { { "url", image_url } } }
                    }
                );
            }

            if (!cfg.llm.audio_file.empty())
            {
                const std::string audio_data{ string_utils::Base64Encode(
                    filesystem::ReadBinaryFileToString(cfg.llm.audio_file, cfg, file_reader)) };
                if (cfg.llm.backend_name == "vllm")
                {
                    std::string audio_format{ std::filesystem::path{ cfg.llm.audio_file }.extension().string() };
                    if (audio_format.starts_with('.')) audio_format.erase(0, 1);
                    std::transform(audio_format.begin(), audio_format.end(), audio_format.begin(), [](unsigned char character)
                    {
                        return static_cast<char>(std::tolower(character));
                    });
                    if (audio_format.empty())
                    {
                        throw std::invalid_argument{ "vLLM multimodal audio input requires a filename extension so its format can be sent" };
                    }
                    content.push_back({ { "type", "input_audio" },
                        { "input_audio", { { "data", audio_data }, { "format", audio_format } } } });
                }
                else
                {
                    content.push_back({ { "type", "input_audio" }, { "input_audio", { { "data", audio_data } } } });
                }
            }

            if (!cfg.llm.video_file.empty())
            {
                const std::string video_data{ string_utils::Base64Encode(
                    filesystem::ReadBinaryFileToString(cfg.llm.video_file, cfg, file_reader)) };
                if (cfg.llm.backend_name == "vllm")
                {
                    std::string extension{ std::filesystem::path{ cfg.llm.video_file }.extension().string() };
                    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
                    {
                        return static_cast<char>(std::tolower(character));
                    });
                    static const std::map<std::string, std::string> video_mime_types{
                        { ".avi", "video/x-msvideo" }, { ".m4v", "video/x-m4v" }, { ".mkv", "video/x-matroska" },
                        { ".mov", "video/quicktime" }, { ".mp4", "video/mp4" }, { ".webm", "video/webm" }
                    };
                    const auto mime_type{ video_mime_types.find(extension) };
                    if (mime_type == video_mime_types.end())
                    {
                        throw std::invalid_argument{ "vLLM multimodal video input requires a supported video filename extension" };
                    }
                    const std::string video_url{ "data:" + mime_type->second + ";base64," + video_data };
                    content.push_back({ { "type", "video_url" }, { "video_url", { { "url", video_url } } } });
                }
                else
                {
                    content.push_back({ { "type", "input_video" }, { "input_video", { { "data", video_data } } } });
                }
            }

            messages.push_back
            (
                {
                    { "role", "user" },
                    { "content", std::move(content) }
                }
            );

            const std::string chat_filename{ cfg.llm.chat_file.empty() ? GenerateChatFilename() : cfg.llm.chat_file };

            std::string response{ http_executor
                ? SendChatCompletionsRequest(cfg, *cfg.llm.backend, messages, *http_executor)
                : tcp_executor ? SendChatCompletionsRequest(cfg, *cfg.llm.backend, messages, *tcp_executor)
                : ChatCompletions(cfg, ctx, messages) };
            response = RemoveReasoning(response, cfg.llm.reasoning_prefix, cfg.llm.reasoning_suffix);
            messages.push_back
            (
                {
                    { "role", "assistant" },
                    { "content", response }
                }
            );

            if (writer)
            {
                filesystem::WriteFile(cfg, messages.dump(), chat_filename, {}, *writer);
                filesystem::WriteFile(cfg, response, cfg.llm.output_file, std::ios_base::app, *writer);
            }
            else
            {
                filesystem::WriteFile(cfg, messages.dump(), chat_filename);
                filesystem::WriteFile(cfg, response, cfg.llm.output_file, std::ios_base::app);
            }

            if (!cfg.verbose)
            {
                boost::nowide::cout << response << std::flush;
            }

            if (writer)
            {
                WriteCodeBlock(cfg, response, *writer);
            }
            else
            {
                WriteCodeBlock(cfg, response);
            }
        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx)
        {
            ChatCompletionsAndWriteFileImpl(cfg, prompt, ctx, nullptr, nullptr, nullptr, nullptr);
        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer)
        {
            ChatCompletionsAndWriteFileImpl(cfg, prompt, ctx, &writer, nullptr, nullptr, nullptr);
        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
        {
            ChatCompletionsAndWriteFileImpl(cfg, prompt, ctx, &writer, &executor, nullptr, &reader);
        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader)
        {
            ChatCompletionsAndWriteFileImpl(cfg, prompt, ctx, &writer, nullptr, &executor, &reader);
        }

        static void WriteCodeBlockImpl(const Config& cfg, std::string_view markdown,
            const filesystem::FileWriter* writer)
        {
            if (cfg.llm.code_block_extract)
            {
                const CodeBlocks blocks{ ExtractCodeBlockFromMarkdown(markdown) };
                for (const auto& [name, code] : blocks)
                {
                    if (name == "stdout")
                    {
                        boost::nowide::cout << code << std::flush;
                    }
                    else
                    {
                        if (writer)
                        {
                            filesystem::WriteFile(cfg, code, filesystem::ComplementCodeblockExtension(name), {}, *writer);
                        }
                        else
                        {
                            filesystem::WriteFile(cfg, code, filesystem::ComplementCodeblockExtension(name), {});
                        }
                    }
                }
            }
        }

        void WriteCodeBlock(const Config& cfg, std::string_view markdown)
        {
            WriteCodeBlockImpl(cfg, markdown, nullptr);
        }

        void WriteCodeBlock(const Config& cfg, std::string_view markdown, const filesystem::FileWriter& writer)
        {
            WriteCodeBlockImpl(cfg, markdown, &writer);
        }

        CodeBlocks ExtractCodeBlockFromMarkdown(std::string_view markdown_content)
        {
            CodeBlocks result;
            const std::regex code_block_regex{ R"(```(\S+)\s*\n([\s\S]*?)```)" };

            for (std::cregex_iterator iter{ markdown_content.data(), markdown_content.data() + markdown_content.size(), code_block_regex }; iter != std::cregex_iterator{}; ++iter)
            {
                const std::cmatch match{ *iter };
                const std::string name{ SanitizeAsFilename(match[1].str()) };
                const std::string code{ match[2].str() };
                result[name] = code;
            }

            return result;
        }

        std::string RemoveReasoning(std::string_view response, std::string_view prefix, std::string_view suffix)
        {
            std::string result{ response };

            if (prefix.empty() || suffix.empty())
            {
                return result;
            }

            std::string::size_type first{};
            while ((first = result.find(prefix, first)) != std::string::npos)
            {
                const std::string::size_type last{ result.find(suffix, first + prefix.size()) };
                if (last != std::string::npos)
                {
                    const std::string::size_type remove_length{ (last + suffix.size()) - first };
                    HERMIT_LOG(info) << "Reasoning removed.\n```\n" << result.substr(first, remove_length) << "\n```\n";
                    result.erase(first, remove_length);
                }
                else
                {
                    break;
                }
            }

            if (result != response)
            {
                HERMIT_LOG(info) << "Reasoning removed.\n```\n" << result << "\n```\n";
            }

            return result;
        }
    } // namespace llm
} // namespace hermit
