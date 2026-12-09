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
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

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
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            ApplyModelOverride(cfg, body);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("messages")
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
                || body.contains("tools") || (body.contains("n") && (!body.at("n").is_number_integer() || body.at("n") != 1)))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM batch chat does not support streaming/tools and requires n=1" });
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("choices") || !response_json.at("choices").is_array()
                || response_json.at("choices").size() != body.at("messages").size())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM batch chat response must contain one choice for each conversation" });
            }
            return response.body;
        }

        std::string CreateVllmRerank(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string target{ cfg.llm.api_path.empty() ? "/v1/rerank" : cfg.llm.api_path };
            if (target != "/rerank" && target != "/v1/rerank" && target != "/v2/rerank")
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM rerank API path must be /rerank, /v1/rerank, or /v2/rerank" });
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("results") || !response_json.at("results").is_array()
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

        std::string CreateLlamaCppRerank(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string target{ cfg.llm.api_path.empty() ? "/reranking" : cfg.llm.api_path };
            if (target != "/reranking" && target != "/rerank" && target != "/v1/rerank" && target != "/v1/reranking")
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp rerank API path must be /reranking, /rerank, /v1/rerank, or /v1/reranking" });
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            ApplyModelOverride(cfg, body);
            const auto is_rerank_input = [](const nlohmann::json& value)
            {
                return value.is_string() || value.is_object();
            };
            const bool has_documents{ body.is_object() && body.contains("documents") };
            const bool has_texts{ body.is_object() && body.contains("texts") };
            const bool valid_items{ has_documents != has_texts
                && body.at(has_documents ? "documents" : "texts").is_array()
                && !body.at(has_documents ? "documents" : "texts").empty()
                && std::all_of(body.at(has_documents ? "documents" : "texts").begin(),
                    body.at(has_documents ? "documents" : "texts").end(), is_rerank_input) };
            if (!body.is_object() || !body.contains("query") || !is_rerank_input(body.at("query"))
                || !valid_items || (body.contains("model") && !body.at("model").is_string())
                || (body.contains("top_n") && (!body.at("top_n").is_number_integer() || body.at("top_n") < 0))
                || (body.contains("return_text") && !body.at("return_text").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp rerank requires query and exactly one non-empty documents or texts array; model must be a string, top_n a non-negative integer, and return_text a boolean" });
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            const bool jina_response{ response_json.is_object() && response_json.contains("results") };
            const nlohmann::json* results{ jina_response ? &response_json.at("results")
                : response_json.is_array() ? &response_json : nullptr };
            if (!results || !results->is_array()
                || std::any_of(results->begin(), results->end(), [jina_response](const nlohmann::json& result)
                    {
                        const std::string_view score_key{ jina_response ? "relevance_score" : "score" };
                        return !result.is_object() || !result.contains("index") || !result.at("index").is_number_integer()
                            || result.at("index") < 0 || !result.contains(score_key) || !result.at(score_key).is_number()
                            || result.at(score_key).get<double>() < 0.0 || result.at(score_key).get<double>() > 1.0
                            || (result.contains("text") && !result.at("text").is_string())
                            || (result.contains("document") && !result.at("document").is_null()
                                && !result.at("document").is_string() && !result.at("document").is_object()
                                && !result.at("document").is_array());
                    }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp rerank response must be a Jina object or TEI array with non-negative indices and scores from 0 to 1" });
            }
            return response.body;
        }

        std::string CreateVllmPooling(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("data") || !response_json.at("data").is_array()
                || std::any_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& item)
                    {
                        return !item.is_object() || !item.contains("index") || !item.at("index").is_number_integer()
                            || item.at("index") < 0 || !item.contains("label") || !item.at("label").is_string()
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
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("data") || !response_json.at("data").is_array()
                || response_json.at("data").size() != score_count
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
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("data") || !response_json.at("data").is_array()
                || response_json.at("data").size() != body.at("items").size()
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
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
                const nlohmann::json payload = nlohmann::json::parse(data);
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
            const public_api::HttpStreamHandler validating_handler{ [&event_buffer, &consume_event, &handler](std::string_view chunk)
            {
                event_buffer.append(chunk);
                std::size_t carriage_return{};
                while ((carriage_return = event_buffer.find("\r\n", carriage_return)) != std::string::npos)
                {
                    event_buffer.replace(carriage_return, 2, "\n");
                    ++carriage_return;
                }
                std::size_t event_end{};
                while ((event_end = event_buffer.find("\n\n")) != std::string::npos)
                {
                    consume_event(std::string_view{ event_buffer }.substr(0, event_end));
                    event_buffer.erase(0, event_end + 2);
                }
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
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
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

        std::string StreamVllmCohereChat(const Config& cfg, const public_api::HttpStreamExecutor& stream_executor,
            const public_api::HttpStreamHandler& handler)
        {
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (body.is_object() && !cfg.llm.model.empty()) body["model"] = cfg.llm.model;
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("messages")
                || !body.at("messages").is_array() || body.at("messages").empty()
                || !body.contains("stream") || !body.at("stream").is_boolean() || !body.at("stream").get<bool>()
                || (body.contains("max_tokens") && (!body.at("max_tokens").is_number_integer() || body.at("max_tokens") < 0))
                || (body.contains("temperature") && !body.at("temperature").is_number())
                || (body.contains("stop_sequences") && (!body.at("stop_sequences").is_array()
                    || std::any_of(body.at("stop_sequences").begin(), body.at("stop_sequences").end(),
                        [](const nlohmann::json& item) { return !item.is_string(); }))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere chat streaming requires a model, non-empty messages, and stream:true" });
            }
            for (const nlohmann::json& message : body.at("messages"))
            {
                if (!message.is_object() || !message.contains("role") || !message.at("role").is_string())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Cohere chat messages must be objects with string roles" });
                const std::string role{ message.at("role").get<std::string>() };
                std::string lower_role{ role };
                std::transform(lower_role.begin(), lower_role.end(), lower_role.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (role != "user" && role != "assistant" && role != "system" && role != "tool" && lower_role != "developer")
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Cohere chat message roles must be user, assistant, system, tool, or developer" });
            }

            bool saw_start{};
            bool saw_end{};
            std::string event_buffer;
            const auto consume_event = [&saw_start, &saw_end](std::string_view event)
            {
                std::string data;
                std::size_t start{};
                while (start <= event.size())
                {
                    const std::size_t end{ event.find('\n', start) };
                    std::string_view line{ event.substr(start, (end == std::string_view::npos ? event.size() : end) - start) };
                    if (line.ends_with('\r')) line.remove_suffix(1);
                    if (line.starts_with("data:"))
                    {
                        line.remove_prefix(5);
                        if (line.starts_with(' ')) line.remove_prefix(1);
                        if (!data.empty()) data.push_back('\n');
                        data.append(line);
                    }
                    if (end == std::string_view::npos) break;
                    start = end + 1;
                }
                if (data.empty()) return;
                const nlohmann::json value = nlohmann::json::parse(data);
                static const std::vector<std::string_view> event_types{
                    "message-start", "content-start", "content-delta", "content-end", "tool-plan-delta",
                    "tool-call-start", "tool-call-delta", "tool-call-end", "citation-start", "citation-end", "debug", "message-end" };
                if (!value.is_object() || !value.contains("type") || !value.at("type").is_string()
                    || std::find(event_types.begin(), event_types.end(), value.at("type").get_ref<const std::string&>()) == event_types.end())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Cohere chat stream contains an unsupported event type or malformed event" });
                const std::string type{ value.at("type").get<std::string>() };
                if (type == "message-start")
                {
                    if (saw_start || saw_end || !value.contains("id") || !value.at("id").is_string()
                        || value.at("id").get<std::string>().empty())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Cohere chat stream requires one initial message-start event with a non-empty id" });
                    saw_start = true;
                }
                else if (!saw_start || saw_end)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Cohere chat stream events must follow message-start and precede message-end" });
                }
                if (type == "message-end") saw_end = true;
            };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/cohere/v2/chat", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpStreamHandler validating_handler{ [&event_buffer, &consume_event, &handler](std::string_view chunk)
            {
                event_buffer.append(chunk);
                while (true)
                {
                    const std::size_t lf_end{ event_buffer.find("\n\n") };
                    const std::size_t crlf_end{ event_buffer.find("\r\n\r\n") };
                    const bool crlf{ crlf_end != std::string::npos && (lf_end == std::string::npos || crlf_end < lf_end) };
                    const std::size_t end{ crlf ? crlf_end : lf_end };
                    if (end == std::string::npos) break;
                    consume_event(std::string_view{ event_buffer }.substr(0, end));
                    event_buffer.erase(0, end + (crlf ? 4 : 2));
                }
                return handler(chunk);
            } };
            const public_api::HttpStreamResponseData response{ stream_executor(request, validating_handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
            std::string content_type{ response.content_type.substr(0, response.content_type.find(';')) };
            std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (content_type != "text/event-stream" || !event_buffer.empty() || !saw_start || !saw_end)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere chat stream requires text/event-stream and a complete message-start/message-end event sequence" });
            return {};
        }

        std::string CreateVllmCohereChat(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (body.is_object() && !cfg.llm.model.empty()) body["model"] = cfg.llm.model;
            const auto has_invalid_message = [](const nlohmann::json& message)
            {
                if (!message.is_object() || !message.contains("role") || !message.at("role").is_string()) return true;
                const std::string role{ message.at("role").get<std::string>() };
                std::string lower_role{ role };
                std::transform(lower_role.begin(), lower_role.end(), lower_role.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                return role != "user" && role != "assistant" && role != "system" && role != "tool" && lower_role != "developer";
            };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("messages")
                || !body.at("messages").is_array() || body.at("messages").empty()
                || std::any_of(body.at("messages").begin(), body.at("messages").end(), has_invalid_message)
                || (body.contains("stream") && (!body.at("stream").is_boolean() || body.at("stream").get<bool>()))
                || (body.contains("max_tokens") && (!body.at("max_tokens").is_number_integer() || body.at("max_tokens") < 0))
                || (body.contains("temperature") && !body.at("temperature").is_number())
                || (body.contains("stop_sequences") && (!body.at("stop_sequences").is_array()
                    || std::any_of(body.at("stop_sequences").begin(), body.at("stop_sequences").end(),
                        [](const nlohmann::json& item) { return !item.is_string(); }))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere chat requires a model and non-empty messages with valid roles; stream must be false for typed JSON output, and max_tokens, temperature, and stop_sequences must match Cohere Chat v2 types" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/cohere/v2/chat", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || response_json.at("id").get<std::string>().empty() || !response_json.contains("finish_reason")
                || !response_json.at("finish_reason").is_string() || !response_json.contains("message")
                || !response_json.at("message").is_object()
                || (response_json.contains("usage") && !response_json.at("usage").is_object()
                    && !response_json.at("usage").is_null())
                || (response_json.contains("logprobs") && !response_json.at("logprobs").is_array()
                    && !response_json.at("logprobs").is_null()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere chat response must contain a non-empty id, finish_reason, message object, and valid optional usage/logprobs fields" });
            }
            return response.body;
        }

        std::string CreateVllmCohereEmbed(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
            if (body.is_object() && !cfg.llm.model.empty()) body["model"] = cfg.llm.model;
            const auto has_non_empty_array = [](const nlohmann::json& value)
            {
                return value.is_array() && !value.empty();
            };
            const bool has_texts{ body.is_object() && body.contains("texts") };
            const bool has_images{ body.is_object() && body.contains("images") };
            const bool has_inputs{ body.is_object() && body.contains("inputs") };
            const int input_field_count{ static_cast<int>(has_texts) + static_cast<int>(has_images) + static_cast<int>(has_inputs) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || input_field_count != 1
                || (has_texts && (!has_non_empty_array(body.at("texts"))
                    || std::any_of(body.at("texts").begin(), body.at("texts").end(), [](const nlohmann::json& item) { return !item.is_string(); })))
                || (has_images && (!has_non_empty_array(body.at("images"))
                    || std::any_of(body.at("images").begin(), body.at("images").end(), [](const nlohmann::json& item) { return !item.is_string(); })))
                || (has_inputs && (!has_non_empty_array(body.at("inputs"))
                    || std::any_of(body.at("inputs").begin(), body.at("inputs").end(), [](const nlohmann::json& item) { return !item.is_object(); })))
                || (body.contains("input_type") && !body.at("input_type").is_string())
                || (body.contains("output_dimension")
                    && (!body.at("output_dimension").is_number_integer() || body.at("output_dimension") <= 0))
                || (body.contains("truncate") && (!body.at("truncate").is_string()
                    || (body.at("truncate") != "END" && body.at("truncate") != "START" && body.at("truncate") != "NONE")))
                || (body.contains("embedding_types") && (!has_non_empty_array(body.at("embedding_types"))
                    || std::any_of(body.at("embedding_types").begin(), body.at("embedding_types").end(), [](const nlohmann::json& item)
                        { return !item.is_string() || (item != "float" && item != "binary" && item != "ubinary" && item != "base64"); }))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere embed requires model and exactly one non-empty texts/images/inputs array; optional fields must match Cohere Embed v2 types" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v2/embed", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            const std::size_t input_count{ body.at(has_texts ? "texts" : has_images ? "images" : "inputs").size() };
            const nlohmann::json requested_types = body.value("embedding_types", nlohmann::json::array({ "float" }));
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || !response_json.contains("embeddings") || !response_json.at("embeddings").is_object()
                || !response_json.contains("meta") || !response_json.at("meta").is_object()
                || std::any_of(requested_types.begin(), requested_types.end(), [&response_json, input_count](const nlohmann::json& type)
                    {
                        if (!response_json.at("embeddings").contains(type.get<std::string>())) return true;
                        const nlohmann::json& vectors{ response_json.at("embeddings").at(type.get<std::string>()) };
                        if (!vectors.is_array() || vectors.size() != input_count) return true;
                        const bool is_base64{ type == "base64" };
                        const bool requires_integer_values{ type == "binary" || type == "ubinary" };
                        return std::any_of(vectors.begin(), vectors.end(), [is_base64, requires_integer_values](const nlohmann::json& vector)
                            {
                                if (is_base64) return !vector.is_string();
                                return !vector.is_array() || std::any_of(vector.begin(), vector.end(), [requires_integer_values](const nlohmann::json& value)
                                    {
                                        return !value.is_number() || (requires_integer_values && !value.is_number_integer());
                                    });
                            });
                    })
                || (has_texts && (!response_json.contains("texts") || !response_json.at("texts").is_array()
                    || response_json.at("texts").size() != input_count
                    || response_json.at("texts") != body.at("texts"))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere embed response must contain an id, per-input embedding vectors, and metadata" });
            }
            return response.body;
        }
        std::string ConvertKcJsonToGrammar(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.kc.json_to_grammar_options);
            if (!body.is_object() || !body.contains("schema") || !body.at("schema").is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--koboldcpp-json-to-grammar must be an object containing a schema object" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/extra/json_to_grammar", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("grammar") || !response_json.at("grammar").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp JSON-to-grammar response must contain string grammar" });
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
