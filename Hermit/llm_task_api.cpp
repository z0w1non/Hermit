#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "json_object_keys_internal.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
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

        std::string CreateLlamaCppRerank(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string target{ cfg.llm.api_path.empty() ? "/reranking" : cfg.llm.api_path };
            if (target != "/reranking" && target != "/rerank" && target != "/v1/rerank" && target != "/v1/reranking")
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp rerank API path must be /reranking, /rerank, /v1/rerank, or /v1/reranking" });
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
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
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            const bool jina_response{ response_json.is_object() && response_json.contains("results") };
            const nlohmann::json* results{ jina_response ? &response_json.at("results")
                : response_json.is_array() ? &response_json : nullptr };
            if (!results || !internal::HasValidResultIndexes(*results, body.at(has_documents ? "documents" : "texts"))
                || std::any_of(results->begin(), results->end(), [jina_response](const nlohmann::json& result)
                    {
                        const std::string_view score_key{ jina_response ? "relevance_score" : "score" };
                        return !result.is_object() || !result.contains("index") || !result.at("index").is_number_integer()
                            || result.at("index") < 0 || !result.contains(score_key) || !result.at(score_key).is_number()
                            || !std::isfinite(result.at(score_key).get<double>())
                            || (result.contains("text") && !result.at("text").is_string())
                            || (result.contains("document") && !result.at("document").is_null()
                                && !result.at("document").is_string() && !result.at("document").is_object()
                                && !result.at("document").is_array());
                    }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp rerank response must be a Jina object or TEI array with non-negative indices and finite scores" });
            }
            return response.body;
        }

        std::string ConvertKcJsonToGrammar(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = hermit::internal::ParseJsonWithUniqueKeys(cfg.kc.json_to_grammar_options);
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
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            const bool legacy_grammar = response_json.is_object() && response_json.contains("grammar")
                && response_json.at("grammar").is_string();
            const bool result_grammar = response_json.is_object() && response_json.contains("result")
                && response_json.at("result").is_string() && response_json.contains("success")
                && response_json.at("success").is_boolean() && response_json.at("success").get<bool>();
            if (!legacy_grammar && !result_grammar)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp JSON-to-grammar response must contain a grammar or successful string result" });
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
