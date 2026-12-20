#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "public_http_api.hpp"
#include "result_index_internal.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            void ApplyModelOverride(const Config& cfg, nlohmann::json& body)
            {
                if (body.is_object() && !cfg.llm.model.empty()) body["model"] = cfg.llm.model;
            }
        }

        std::string CreateVllmBatchChat(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            ApplyModelOverride(cfg, body);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("messages")
                || !body.at("messages").is_array() || body.at("messages").empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM batch chat requires a non-empty model and conversations array" });
            }
            for (const nlohmann::json& conversation : body.at("messages"))
            {
                if (!conversation.is_array() || conversation.empty()
                    || std::any_of(conversation.begin(), conversation.end(), [](const nlohmann::json& message)
                    {
                        return !message.is_object() || !message.contains("role") || !message.at("role").is_string()
                            || !message.contains("content") || (!message.at("content").is_string() && !message.at("content").is_array());
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM batch chat conversations must be non-empty arrays of role/content messages" });
                }
            }
            if ((body.contains("stream") && (!body.at("stream").is_boolean() || body.at("stream").get<bool>()))
                || (body.contains("use_beam_search") && (!body.at("use_beam_search").is_boolean() || body.at("use_beam_search").get<bool>()))
                || body.contains("tools") || (body.contains("n") && (!body.at("n").is_number_integer() || body.at("n") != 1)))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM batch chat does not support streaming, tools, or beam search and requires n=1" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/chat/completions/batch", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("choices") || !response_json.at("choices").is_array()
                || response_json.at("choices").size() != body.at("messages").size())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM batch chat response must contain one choice for each conversation" });
            }
            if (!internal::HasValidResultIndexes(response_json.at("choices"), body.at("messages"))
                || std::any_of(response_json.at("choices").begin(), response_json.at("choices").end(), [](const auto& choice)
                {
                    return !choice.contains("message") || !choice.at("message").is_object()
                        || !choice.at("message").contains("role") || choice.at("message").at("role") != "assistant";
                }))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM batch chat choices must have unique conversation indices and assistant messages" });
            return response.body;
        }

        std::string CreateVllmRerank(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string target{ cfg.llm.api_path.empty() ? "/v1/rerank" : cfg.llm.api_path };
            if (target != "/rerank" && target != "/v1/rerank" && target != "/v2/rerank")
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM rerank API path must be /rerank, /v1/rerank, or /v2/rerank" });
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            ApplyModelOverride(cfg, body);
            const auto is_rerank_input = [](const nlohmann::json& value)
            {
                return value.is_string() || value.is_object() || value.is_array();
            };
            if (!body.is_object() || !body.contains("query") || !is_rerank_input(body.at("query"))
                || !body.contains("documents") || !is_rerank_input(body.at("documents"))
                || (body.contains("model") && !body.at("model").is_string())
                || (body.contains("top_n") && (!body.at("top_n").is_number_integer() || body.at("top_n") < 0))
                || (body.contains("return_documents") && !body.at("return_documents").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM rerank requires query and documents; model must be a string, top_n a non-negative integer, and return_documents a boolean" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("results")
                || !internal::HasValidResultIndexes(response_json.at("results"), body.at("documents"))
                || std::any_of(response_json.at("results").begin(), response_json.at("results").end(), [](const nlohmann::json& result)
                    {
                        return !result.is_object() || !result.contains("index") || !result.at("index").is_number_integer()
                            || result.at("index") < 0 || !result.contains("relevance_score")
                            || !result.at("relevance_score").is_number()
                            || (result.contains("document") && !result.at("document").is_null()
                                && !result.at("document").is_string() && !result.at("document").is_object()
                                && !result.at("document").is_array());
                    }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM rerank response must contain results with non-negative integer indices and numeric relevance scores" });
            }
            return response.body;
        }

        std::string CreateVllmPooling(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            ApplyModelOverride(cfg, body);
            if (!body.is_object() || !body.contains("input") || body.at("input").is_null()
                || (!body.at("input").is_string() && !body.at("input").is_array() && !body.at("input").is_object())
                || (body.at("input").is_array() && body.at("input").empty())
                || (body.contains("model") && !body.at("model").is_string())
                || (body.contains("task") && !body.at("task").is_string()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM pooling requires input; model and task, when specified, must be strings" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/pooling", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("data") || !response_json.at("data").is_array()
                || std::any_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& item)
                    {
                        return !item.is_object() || !item.contains("index") || !item.at("index").is_number_integer()
                            || item.at("index") < 0 || !item.contains("data");
                    }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM pooling response must contain data records with non-negative integer indices and data values" });
            }
            return response.body;
        }

        std::string CreateVllmClassify(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            ApplyModelOverride(cfg, body);
            if (!body.is_object() || !body.contains("input") || body.at("input").is_null()
                || (!body.at("input").is_string() && !body.at("input").is_array())
                || (body.at("input").is_array() && body.at("input").empty())
                || (body.contains("model") && !body.at("model").is_string())
                || (body.contains("user") && !body.at("user").is_string())
                || (body.contains("truncate_prompt_tokens")
                    && (!body.at("truncate_prompt_tokens").is_number_integer() || body.at("truncate_prompt_tokens") < -1)))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM classify requires string or array input; model/user must be strings and truncate_prompt_tokens must be an integer >= -1" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/classify", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            const auto& input{ body.at("input") };
            const std::size_t input_count{ input.is_array() && !input.empty() && !input.at(0).is_number_integer()
                ? input.size() : 1U };
            if (!response_json.is_object() || !response_json.contains("data") || !response_json.at("data").is_array()
                || response_json.at("data").size() != input_count
                || !internal::HasValidResultIndexes(response_json.at("data"), input_count)
                || std::any_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& item)
                    {
                        return !item.is_object() || !item.contains("index") || !item.at("index").is_number_integer()
                            || item.at("index") < 0 || !item.contains("label")
                            || (!item.at("label").is_string() && !item.at("label").is_null())
                            || !item.contains("probs") || !item.at("probs").is_array()
                            || !item.contains("num_classes") || !item.at("num_classes").is_number_integer()
                            || item.at("num_classes") <= 0 || item.at("probs").size() != item.at("num_classes").get<std::size_t>()
                            || !std::all_of(item.at("probs").begin(), item.at("probs").end(), [](const nlohmann::json& probability)
                                { return probability.is_number(); });
                    }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM classify response must contain label, probability vector, class count, and non-negative integer index" });
            }
            return response.body;
        }

        std::string CreateVllmScore(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            ApplyModelOverride(cfg, body);
            const auto is_score_input = [](const nlohmann::json& value)
            {
                return value.is_string() || value.is_object() || value.is_array();
            };
            if (!body.is_object() || !body.contains("queries") || !is_score_input(body.at("queries"))
                || (body.at("queries").is_array() && body.at("queries").empty())
                || !body.contains("documents") || !is_score_input(body.at("documents"))
                || (body.at("documents").is_array() && body.at("documents").empty())
                || (body.contains("model") && !body.at("model").is_string())
                || (body.contains("user") && !body.at("user").is_string())
                || (body.contains("truncate_prompt_tokens")
                    && (!body.at("truncate_prompt_tokens").is_number_integer() || body.at("truncate_prompt_tokens") < -1)))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM score requires queries and documents; model/user must be strings and truncate_prompt_tokens must be an integer >= -1" });
            }
            const std::string target{ cfg.llm.api_path == "/v1/score" ? "/v1/score" : "/score" };
            const std::size_t query_count{ body.at("queries").is_array() ? body.at("queries").size() : 1U };
            const std::size_t document_count{ body.at("documents").is_array() ? body.at("documents").size() : 1U };
            const std::size_t score_count{ body.at("queries").is_array() && body.at("documents").is_array()
                ? (std::min)(query_count, document_count) : (std::max)(query_count, document_count) };

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("data") || !response_json.at("data").is_array()
                || response_json.at("data").size() != score_count
                || !internal::HasValidResultIndexes(response_json.at("data"), score_count)
                || std::any_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& item)
                    {
                        return !item.is_object() || !item.contains("index") || !item.at("index").is_number_integer()
                            || item.at("index") < 0 || !item.contains("object") || item.at("object") != "score"
                            || !item.contains("score") || !item.at("score").is_number();
                    }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM score response must contain data records with non-negative integer indices and numeric scores" });
            }
            return response.body;
        }

        std::string CreateVllmGenerativeScore(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            ApplyModelOverride(cfg, body);
            if (!body.is_object() || !body.contains("query") || !body.at("query").is_string()
                || !body.contains("items") || !body.at("items").is_array() || body.at("items").empty()
                || std::any_of(body.at("items").begin(), body.at("items").end(), [](const nlohmann::json& item)
                    { return !item.is_string(); })
                || !body.contains("label_token_ids") || !body.at("label_token_ids").is_array()
                || body.at("label_token_ids").empty()
                || std::any_of(body.at("label_token_ids").begin(), body.at("label_token_ids").end(), [](const nlohmann::json& item)
                    { return !item.is_number_integer() || item < 0; })
                || (body.contains("model") && !body.at("model").is_string())
                || (body.contains("item_first") && !body.at("item_first").is_boolean())
                || (body.contains("apply_softmax") && !body.at("apply_softmax").is_boolean())
                || (body.contains("cache_salt") && !body.at("cache_salt").is_string()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM generative scoring requires query, non-empty string items, and non-empty non-negative label_token_ids" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/generative_scoring", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("data") || !response_json.at("data").is_array()
                || response_json.at("data").size() != body.at("items").size()
                || !internal::HasValidResultIndexes(response_json.at("data"), body.at("items"))
                || std::any_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& item)
                    {
                        return !item.is_object() || !item.contains("index") || !item.at("index").is_number_integer()
                            || item.at("index") < 0 || !item.contains("object") || item.at("object") != "score"
                            || !item.contains("score") || !item.at("score").is_number();
                    }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM generative scoring response must contain score records with non-negative indices and numeric scores" });
            }
            return response.body;
        }

        std::string CreateVllmTokenGeneration(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            const bool valid_token_ids{ body.is_object() && body.contains("token_ids") && body.at("token_ids").is_array()
                && !body.at("token_ids").empty()
                && std::all_of(body.at("token_ids").begin(), body.at("token_ids").end(), [](const nlohmann::json& id)
                    { return id.is_number_integer() && id >= 0; }) };
            const bool valid_sampling_params{ body.is_object() && body.contains("sampling_params")
                && body.at("sampling_params").is_object() };
            const bool valid_output_mode{ !body.is_object() || !body.contains("output_mode")
                || body.at("output_mode") == "tokens" || body.at("output_mode") == "text" || body.at("output_mode") == "derender" };
            if (!valid_token_ids || !valid_sampling_params || !valid_output_mode
                || (body.contains("stream") && (!body.at("stream").is_boolean() || body.at("stream").get<bool>())))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM token generation requires non-negative token_ids, a sampling_params object, a supported output_mode, and stream=false" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/inference/v1/generate", body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            const std::string output_mode{ body.value("output_mode", std::string{ "tokens" }) };
            if (!response_json.is_object() || !response_json.contains("choices") || !response_json.at("choices").is_array()
                || response_json.at("choices").empty()
                || std::any_of(response_json.at("choices").begin(), response_json.at("choices").end(), [&output_mode](const nlohmann::json& choice)
                    {
                        if (!choice.is_object() || !choice.contains("token_ids") || !choice.at("token_ids").is_array()
                            || std::any_of(choice.at("token_ids").begin(), choice.at("token_ids").end(), [](const nlohmann::json& id)
                                { return !id.is_number_integer() || id < 0; })
                            || (choice.contains("finish_reason") && !choice.at("finish_reason").is_null()
                                && !choice.at("finish_reason").is_string()))
                        {
                            return true;
                        }
                        if (output_mode == "text")
                        {
                            return !choice.contains("text") || !choice.at("text").is_string();
                        }
                        if (output_mode == "derender")
                        {
                            if (!choice.contains("message") || !choice.at("message").is_object()) return true;
                            const nlohmann::json& message{ choice.at("message") };
                            return !message.contains("role") || !message.at("role").is_string()
                                || message.at("role") != "assistant"
                                || (message.contains("content") && !message.at("content").is_string()
                                    && !message.at("content").is_null())
                                || (message.contains("reasoning") && !message.at("reasoning").is_string())
                                || (message.contains("tool_calls") && !message.at("tool_calls").is_array());
                        }
                        return false;
                    })
                || (response_json.contains("output_mode")
                    && response_json.at("output_mode") != output_mode))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM token generation response must contain choices with non-negative token_ids and a compatible output_mode" });
            }
            return response.body;
        }

        std::string CreateVllmTokenGeneration(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            const bool valid_token_ids{ body.is_object() && body.contains("token_ids") && body.at("token_ids").is_array()
                && !body.at("token_ids").empty()
                && std::all_of(body.at("token_ids").begin(), body.at("token_ids").end(), [](const nlohmann::json& id)
                    { return id.is_number_integer() && id >= 0; }) };
            const bool valid_sampling_params{ body.is_object() && body.contains("sampling_params")
                && body.at("sampling_params").is_object() };
            const bool valid_output_mode{ !body.is_object() || !body.contains("output_mode")
                || body.at("output_mode") == "tokens" || body.at("output_mode") == "text" || body.at("output_mode") == "derender" };
            if (!valid_token_ids || !valid_sampling_params || !valid_output_mode
                || (body.contains("stream") && !body.at("stream").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM token generation requires non-negative token_ids, a sampling_params object, a supported output_mode, and a boolean stream when specified" });
            }
            if (!body.value("stream", false)) return CreateVllmTokenGeneration(cfg, executor);
            if (!stream_executor || !handler) throw std::invalid_argument{ "vLLM token generation stream executor and handler are required" };

            const std::string output_mode{ body.value("output_mode", std::string{ "tokens" }) };
            std::string event_buffer;
            std::size_t scanned{};
            std::size_t next_normalize{};
            bool saw_data{};
            bool saw_done{};
            const auto consume_event = [&output_mode, &saw_data, &saw_done](std::string_view event_block)
            {
                std::string data;
                std::size_t line_start{};
                while (line_start <= event_block.size())
                {
                    const std::size_t line_end{ event_block.find('\n', line_start) };
                    const std::string_view line{ event_block.data() + line_start,
                        (line_end == std::string_view::npos ? event_block.size() : line_end) - line_start };
                    if (line.starts_with("data:"))
                    {
                        if (!data.empty()) data.push_back('\n');
                        std::string_view data_line{ line.substr(5) };
                        if (!data_line.empty() && data_line.front() == ' ') data_line.remove_prefix(1);
                        data.append(data_line);
                    }
                    if (line_end == std::string_view::npos) break;
                    line_start = line_end + 1;
                }
                if (data.empty()) return;
                if (saw_done)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM token generation stream contains data after [DONE]" });
                }
                if (data == "[DONE]")
                {
                    if (!saw_data)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM token generation stream ended before any response chunk" });
                    }
                    saw_done = true;
                    return;
                }
                const nlohmann::json payload = internal::ParseStreamJson(data);
                const bool valid_payload{ payload.is_object() && payload.contains("choices")
                    && payload.at("choices").is_array()
                    && (!payload.at("choices").empty() || payload.contains("usage"))
                    && (!payload.contains("output_mode") || payload.at("output_mode") == output_mode)
                    && (!payload.contains("usage") || (payload.at("usage").is_object()
                        && (!payload.at("usage").contains("completion_tokens")
                            || (payload.at("usage").at("completion_tokens").is_number_integer()
                                && payload.at("usage").at("completion_tokens") >= 0))
                        && (!payload.at("usage").contains("prompt_tokens")
                            || (payload.at("usage").at("prompt_tokens").is_number_integer()
                                && payload.at("usage").at("prompt_tokens") >= 0)))) };
                if (!valid_payload)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM token generation stream chunk must contain choices and a compatible output_mode" });
                }
                for (const nlohmann::json& choice : payload.at("choices"))
                {
                    const bool valid_choice{ choice.is_object() && choice.contains("index")
                        && choice.at("index").is_number_integer() && choice.at("index") >= 0
                        && choice.contains("token_ids") && choice.at("token_ids").is_array()
                        && std::all_of(choice.at("token_ids").begin(), choice.at("token_ids").end(),
                            [](const nlohmann::json& id) { return id.is_number_integer() && id >= 0; })
                        && (!choice.contains("finish_reason") || choice.at("finish_reason").is_null()
                            || choice.at("finish_reason").is_string()) };
                    if (!valid_choice || (output_mode == "text"
                        && (!choice.contains("text") || !choice.at("text").is_string()))
                        || (output_mode == "derender" && (!choice.contains("delta") || !choice.at("delta").is_object())))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM token generation stream chunk contains an invalid choice" });
                    }
                    if (output_mode == "derender")
                    {
                        const nlohmann::json& delta{ choice.at("delta") };
                        if ((delta.contains("role") && !delta.at("role").is_string())
                            || (delta.contains("content") && !delta.at("content").is_string())
                            || (delta.contains("reasoning") && !delta.at("reasoning").is_string())
                            || (delta.contains("tool_calls") && !delta.at("tool_calls").is_array()))
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "vLLM token generation derender delta contains invalid assistant fields" });
                        }
                    }
                }
                saw_data = true;
            };
            const public_api::HttpStreamHandler validating_handler{ [&event_buffer, &scanned, &next_normalize,
                &consume_event, &handler](std::string_view chunk)
            {
                internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t previous_size)
                {
                    internal::NormalizeAppendedStreamLineEndingsOnce(event_buffer, previous_size, next_normalize, scanned);
                    const std::size_t normalized_size{ event_buffer.size() };
                    internal::ConsumeStreamFrames(event_buffer, scanned, [&](std::string_view frame)
                    {
                        consume_event(frame);
                    });
                    internal::AdjustStreamSearchAfterConsumption(next_normalize, normalized_size, event_buffer.size());
                    return true;
                });
                return handler(chunk);
            } };

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/inference/v1/generate", body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpStreamResponseData response{ stream_executor(request, validating_handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
            if (response.stopped_by_handler) return {};
            std::string content_type{ response.content_type.substr(0, response.content_type.find(';')) };
            std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (content_type != "text/event-stream" || !event_buffer.empty() || !saw_data || !saw_done)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM token generation stream requires text/event-stream, response chunks, and [DONE]" });
            }
            return {};
        }

    }
}
