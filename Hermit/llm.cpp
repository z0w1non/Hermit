#include <algorithm>
#include <cctype>
#include <chrono>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/beast/http.hpp>
#include <boost/nowide/iostream.hpp>
#include "nlohmann/json.hpp"

#include "builtin.hpp"
#include "config.hpp"
#include "filesystem.hpp"
#include "generation_json_internal.hpp"
#include "json_object_keys_internal.hpp"
#include "llm_http_api_internal.hpp"
#include "llm_tcp_api.hpp"
#include "log.hpp"
#include "public_http_adapter.hpp"
#include "runtime.hpp"
#include "string_utils.hpp"
#include "stream_buffer_internal.hpp"
#include "tcp.hpp"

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

            const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options);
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

        static bool UsesNativeOllamaApi(const Config& cfg)
        {
            return cfg.llm.backend_name == "ollama" && !cfg.tg.openai_compatible;
        }

        static nlohmann::json StreamNativeOllamaResponse(const Config& cfg, std::string_view target,
            const nlohmann::json& body, bool is_chat, const public_api::HttpStreamExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);

            std::string pending;
            std::size_t scanned{};
            std::string generated;
            bool saw_record{};
            bool saw_done{};
            const public_api::HttpStreamHandler validator{ [&](std::string_view bytes)
            {
                return internal::FeedStreamLines(pending, bytes, [&]
                {
                    return internal::ConsumeStreamLines(pending, scanned, [&](std::string_view line)
                    {
                        line.remove_suffix(1);
                        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
                        if (line.empty() || saw_done)
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "Ollama generation stream contains an empty line or data after its terminal record" });
                        }
                        nlohmann::json record;
                        try { record = hermit::internal::ParseJsonWithUniqueKeys(line); }
                        catch (const std::invalid_argument&)
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "Ollama generation stream requires unique JSON keys and at most 128 nesting levels" });
                        }
                        if (!record.is_object() || !record.contains("model") || !record.at("model").is_string()
                            || record.at("model").get_ref<const std::string&>().empty() || !record.contains("created_at")
                            || !record.at("created_at").is_string() || !record.contains("done")
                            || !record.at("done").is_boolean())
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "Ollama generation stream returned an invalid record" });
                        }
                        if (is_chat)
                        {
                            if (!record.contains("message") || !record.at("message").is_object()
                                || record.at("message").value("role", std::string{}) != "assistant"
                                || (record.at("message").contains("content") && !record.at("message").at("content").is_string()))
                            {
                                hermit::ThrowException(CommandLineException{} << error_info::Description{
                                    "Ollama chat stream returned an invalid assistant message" });
                            }
                            if (record.at("message").contains("content"))
                                generated += record.at("message").at("content").get_ref<const std::string&>();
                        }
                        else
                        {
                            if (!record.contains("response") || !record.at("response").is_string())
                            {
                                hermit::ThrowException(CommandLineException{} << error_info::Description{
                                    "Ollama generate stream returned an invalid response fragment" });
                            }
                            generated += record.at("response").get_ref<const std::string&>();
                        }
                        saw_record = true;
                        saw_done = record.at("done").get<bool>();
                        return true;
                    });
                });
            } };

            const public_api::HttpStreamResponseData response{ executor(request, validator) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
            std::string content_type{ response.content_type.substr(0, response.content_type.find(';')) };
            std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (content_type != "application/x-ndjson" || !pending.empty() || !saw_record || !saw_done)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama generation stream requires application/x-ndjson and a complete terminal record" });
            }
            if (is_chat)
            {
                nlohmann::json result{ { "message", { { "role", "assistant" } } } };
                result["message"]["content"] = std::move(generated);
                return result;
            }
            nlohmann::json result = nlohmann::json::object();
            result["response"] = std::move(generated);
            return result;
        }

        static bool IsTextGenerationWebUiStream(const Config& cfg)
        {
            return cfg.llm.backend_name == "text-generation-webui" && cfg.tg.common.stream;
        }

        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens)
        {
            if (IsTextGenerationWebUiStream(cfg) || UsesNativeOllamaApi(cfg))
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
            if (IsTextGenerationWebUiStream(cfg))
                throw std::invalid_argument{ "Text Generation Web UI streaming requires an HTTP stream executor" };
            if (UsesNativeOllamaApi(cfg))
                throw std::invalid_argument{ "Ollama native generation defaults to NDJSON streaming and requires an HTTP stream executor" };
            const std::string_view host{ cfg.backend_connection.host };
            const std::string_view port{ cfg.backend_connection.port };
            const std::string_view target{ cfg.llm.completions_target };

            const std::string request_body{ AddOllamaOpenAiOptions(cfg,
                params.GetRequestForCompletions(prompt, max_tokens), false).dump() };
            HERMIT_LOG(debug) << "Sending HTTP request body (" << request_body.size() << " bytes)";

            Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, request_body) };
            if (!cfg.backend_connection.api_key.empty())
            {
                request.set(boost::beast::http::field::authorization, ("Bearer ") + cfg.backend_connection.api_key);
            }
            public_api::AddHttpHeaders(cfg.http_headers, request);
            request.prepare_payload();

            const Tcp::Response response{ executor(host, port, request) };
            Tcp::EnsureSuccess(response);
            HERMIT_LOG(trace) << "Received HTTP response body (" << response.body().size() << " bytes)";

            return params.ParseResponseForCompletions(response.body());
        }

        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens, const public_api::HttpExecutor& executor)
        {
            if (IsTextGenerationWebUiStream(cfg))
                throw std::invalid_argument{ "Text Generation Web UI streaming requires an HTTP stream executor" };
            if (UsesNativeOllamaApi(cfg))
                throw std::invalid_argument{ "Ollama native generation defaults to NDJSON streaming and requires an HTTP stream executor" };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            std::string body{ AddOllamaOpenAiOptions(cfg,
                params.GetRequestForCompletions(prompt, max_tokens), false).dump() };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.completions_target, std::move(body), std::move(options)) };
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return params.ParseResponseForCompletions(response.body);
        }

        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params,
            int max_tokens, const public_api::HttpStreamExecutor& executor)
        {
            if (UsesNativeOllamaApi(cfg))
            {
                const nlohmann::json body = AddOllamaOpenAiOptions(cfg,
                    params.GetRequestForCompletions(prompt, max_tokens), false);
                const nlohmann::json response = StreamNativeOllamaResponse(cfg, cfg.llm.completions_target,
                    body, false, executor);
                return params.ParseResponseForCompletions(response.dump());
            }
            if (!IsTextGenerationWebUiStream(cfg))
                throw std::invalid_argument{ "HTTP stream executor requires Text Generation Web UI streaming or native Ollama" };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            std::string body{ AddOllamaOpenAiOptions(cfg,
                params.GetRequestForCompletions(prompt, max_tokens), false).dump() };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.completions_target, std::move(body), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            return internal::StreamOpenAiCompletionRequest(request, executor);
        }

        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages)
        {
            if (UsesNativeOllamaApi(cfg))
            {
                Tcp transport;
                const public_api::HttpStreamExecutor executor{ public_api::MakeHttpStreamExecutor(
                    [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request,
                        const Tcp::StreamHandler& handler)
                    {
                        transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                        return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).StreamRequest(request, handler);
                    }) };
                return SendChatCompletionsRequest(cfg, params, messages, executor);
            }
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
            if (UsesNativeOllamaApi(cfg))
                throw std::invalid_argument{ "Ollama native chat defaults to NDJSON streaming and requires an HTTP stream executor" };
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
                HERMIT_LOG(debug) << "Sending HTTP request body (" << request_body.size() << " bytes)";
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
                HERMIT_LOG(trace) << "Received HTTP response body (" << response.body().size() << " bytes)";

            return params.ParseResponseForChatCompletions(response.body());
        }

        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages, const public_api::HttpExecutor& executor)
        {
            if (UsesNativeOllamaApi(cfg))
                throw std::invalid_argument{ "Ollama native chat defaults to NDJSON streaming and requires an HTTP stream executor" };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            std::string body{ AddOllamaOpenAiOptions(cfg,
                params.GetRequestForChatCompletions(messages), true).dump() };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.chat_completions_target, std::move(body), std::move(options)) };
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return params.ParseResponseForChatCompletions(response.body);
        }

        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params,
            const nlohmann::json& messages, const public_api::HttpStreamExecutor& executor)
        {
            if (!UsesNativeOllamaApi(cfg))
                throw std::invalid_argument{ "HTTP stream executor is only valid for native Ollama chat generation" };
            const nlohmann::json body = AddOllamaOpenAiOptions(cfg,
                params.GetRequestForChatCompletions(messages), true);
            const nlohmann::json response = StreamNativeOllamaResponse(cfg, cfg.llm.chat_completions_target,
                body, true, executor);
            return params.ParseResponseForChatCompletions(response.dump());
        }

        static std::string CompletionsImpl(const Config& cfg, std::string_view prompt, const Context& ctx,
            const Tcp::RequestExecutor* tcp_executor, const public_api::HttpExecutor* http_executor,
            std::size_t prepared_prefix_size = 0, bool prepared = false)
        {
            std::string expanded_prompt{ prepared ? std::string{ prompt } : ExpandMacro(prompt, cfg, ctx) };
            const std::string expanded_prefix{ prepared ? std::string{} : ExpandMacro(cfg.llm.generation_prefix, cfg, ctx) };
            const std::size_t initial_prompt_size{ expanded_prompt.size() - prepared_prefix_size };
            expanded_prompt += expanded_prefix;

            const auto count_tokens = [&cfg, tcp_executor, http_executor](std::string_view value)
            {
                return http_executor ? SendTokenCountRequest(cfg, value, *http_executor)
                    : tcp_executor ? SendTokenCountRequest(cfg, value, *tcp_executor)
                    : hermit::SendTokenCountRequest(cfg, value);
            };
            const int initial_tokens{ count_tokens(expanded_prompt) };

            HERMIT_LOG(debug) << "Prompt created (" << expanded_prompt.size() << " bytes)";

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
            std::string expanded_prompt{ ExpandMacro(prompt, cfg, ctx) };
            const std::size_t prompt_size{ expanded_prompt.size() };
            const std::string prefix{ ExpandMacro(cfg.llm.generation_prefix, cfg, ctx) };
            expanded_prompt += prefix;
            const std::string truncated_prompt{ http_executor || tcp_executor
                ? string_utils::TruncatePromptByConfig(expanded_prompt, cfg, count_tokens)
                : string_utils::TruncatePromptByConfig(expanded_prompt, cfg) };

            const std::size_t prefix_size{ truncated_prompt.size() > prompt_size ? truncated_prompt.size() - prompt_size : 0U };
            std::string response{ CompletionsImpl(cfg, truncated_prompt, ctx, tcp_executor, http_executor, prefix_size, true) };
            response = RemoveDelimitedSections(response, cfg.llm.strip_section_start, cfg.llm.strip_section_end);

            if (writer)
            {
                filesystem::WriteFile(cfg, response, cfg.llm.output_file, std::ios_base::app, *writer);
            }
            else
            {
                filesystem::WriteFile(cfg, response, cfg.llm.output_file, std::ios_base::app);
            }

            boost::nowide::cout << response << std::flush;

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

    } // namespace llm
} // namespace hermit
