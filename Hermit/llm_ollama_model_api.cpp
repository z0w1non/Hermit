#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "backend_operation_contract.hpp"
#include "model_action_json_internal.hpp"
#include "json_object_keys_internal.hpp"
#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "thinking_descriptor_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            bool IsNonNegativeInteger(const nlohmann::json& value)
            {
                return value.is_number_unsigned() || (value.is_number_integer() && value.get<std::int64_t>() >= 0);
            }
            std::string OllamaBlobPath(const Config& cfg)
            {
                const std::string& digest{ cfg.ollama.blob_digest };
                if (digest.size() != 71 || digest.substr(0, 7) != "sha256:")
                    throw std::invalid_argument{ "Ollama blob digest must use sha256:<64 hex>" };
                if (!std::all_of(digest.begin() + 7, digest.end(), [](char character)
                    { return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f'); }))
                    throw std::invalid_argument{ "Ollama blob digest must use sha256:<64 hex>" };
                return "/api/blobs/" + digest;
            }

            using internal::IsOllamaThinkingDescriptor;

            bool IsOllamaModelRecommendations(const nlohmann::json& response_json)
            {
                if (!response_json.is_object() || !response_json.contains("recommendations")
                    || !response_json.at("recommendations").is_array())
                {
                    return false;
                }
                const auto valid_recommendation{ [](const nlohmann::json& recommendation)
                {
                    return recommendation.is_object() && recommendation.contains("model")
                        && recommendation.at("model").is_string()
                        && !recommendation.at("model").get_ref<const std::string&>().empty()
                        && recommendation.contains("description") && recommendation.at("description").is_string()
                        && (!recommendation.contains("context_length") || IsNonNegativeInteger(recommendation.at("context_length")))
                        && (!recommendation.contains("max_output_tokens") || IsNonNegativeInteger(recommendation.at("max_output_tokens")))
                        && (!recommendation.contains("vram_bytes") || IsNonNegativeInteger(recommendation.at("vram_bytes")))
                        && (!recommendation.contains("required_plan") || recommendation.at("required_plan").is_string())
                        && (!recommendation.contains("thinking") || IsOllamaThinkingDescriptor(recommendation.at("thinking")));
                } };
                if (!std::all_of(response_json.at("recommendations").begin(), response_json.at("recommendations").end(), valid_recommendation))
                {
                    return false;
                }
                if (!response_json.contains("mappings")) return true;
                const nlohmann::json& mappings{ response_json.at("mappings") };
                return mappings.is_object() && std::all_of(mappings.begin(), mappings.end(), [](const nlohmann::json& mapping)
                {
                    return mapping.is_object() && mapping.contains("model") && mapping.at("model").is_string()
                        && !mapping.at("model").get_ref<const std::string&>().empty()
                        && (!mapping.contains("required_plan") || mapping.at("required_plan").is_string());
                });
            }

            void EnsureOllamaModelActionSucceeded(const public_api::HttpResponseData& response, std::string_view action)
            {
                public_api::EnsureSuccess(response);
                if ((action == "delete" || action == "copy") && response.body.empty()
                    && (response.status_code == 200 || response.status_code == 204)) return;
                if (response.body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama model action response must contain status records" });
                }

                std::vector<nlohmann::json> records;
                try
                {
                    const nlohmann::json response_json = hermit::internal::ParseJsonWithUniqueKeys(response.body);
                    records.push_back(response_json);
                }
                catch (const std::invalid_argument&)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama model action response requires unique JSON keys and at most 128 nesting levels" });
                }
                catch (const nlohmann::json::exception&)
                {
                    std::size_t line_start{};
                    while (line_start < response.body.size())
                    {
                        const std::size_t line_end{ response.body.find('\n', line_start) };
                        const std::size_t line_size{ (line_end == std::string::npos ? response.body.size() : line_end) - line_start };
                        std::string_view line{ response.body.data() + line_start, line_size };
                        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
                        if (!line.empty())
                        {
                            try
                            {
                                records.push_back(hermit::internal::ParseJsonWithUniqueKeys(line));
                            }
                            catch (const std::invalid_argument&)
                            {
                                hermit::ThrowException(CommandLineException{} << error_info::Description{
                                    "Ollama model action response requires unique JSON keys and at most 128 nesting levels" });
                            }
                            catch (const nlohmann::json::exception&)
                            {
                                hermit::ThrowException(CommandLineException{} << error_info::Description{
                                    "Ollama model action response must contain JSON status records" });
                            }
                        }
                        if (line_end == std::string::npos) break;
                        line_start = line_end + 1;
                    }
                }

                const bool streaming_action{ action == "create" || action == "pull" || action == "push" };
                const bool valid_records{ !records.empty() && (streaming_action || records.size() == 1)
                    && std::all_of(records.begin(), records.end(), [](const nlohmann::json& record)
                    {
                        return record.is_object() && record.contains("status") && record.at("status").is_string()
                            && !record.at("status").get_ref<const std::string&>().empty()
                            && (!record.contains("digest") || record.at("digest").is_string())
                            && (!record.contains("total") || IsNonNegativeInteger(record.at("total")))
                            && (!record.contains("completed") || IsNonNegativeInteger(record.at("completed")));
                    })
                    && records.back().at("status") == "success"
                    && std::none_of(records.begin(), records.end() - 1, [](const nlohmann::json& record)
                        { return record.at("status") == "success"; }) };
                if (!valid_records)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama model action response must contain valid progress records ending in status=success" });
                }
            }        }
        std::string GetOllamaVersion(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty() && cfg.llm.backend_name != "koboldcpp")
                options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/version", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("version") || !response_json.at("version").is_string()
                || response_json.at("version").get_ref<const std::string&>().empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama /api/version response must contain a non-empty version string" });
            }
            return response.body;
        }

        std::string CheckOllamaBlob(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
                { return std::string{}; } };
            public_api::HttpRequestData request{ internal::BuildApiRequestData(
                cfg, reader, "HEAD", OllamaBlobPath(cfg), {}, false) };
            request.accepted_status_codes = { 404 };
            request.options.authorization.reset();
            const public_api::HttpResponseData response{ executor(request) };
            if (response.status_code == 404) return R"({"exists":false})";
            public_api::EnsureSuccess(response);
            if (response.status_code != 200)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama blob existence check must return HTTP 200 or 404" });
            return R"({"exists":true})";
        }

        std::string CreateOllamaBlob(const Config& cfg, const public_api::HttpExecutor& executor,
            const filesystem::FileReader& reader)
        {
            public_api::HttpRequestData request{ internal::BuildApiRequestData(
                cfg, reader, "POST", OllamaBlobPath(cfg), "application/octet-stream", false) };
            request.options.authorization.reset();
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (response.status_code == 200) return "exists";
            if (response.status_code != 201)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama blob creation must return HTTP 200 or 201" });
            return "created";
        }

        std::string GetOllamaCloudStatus(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/status", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            const bool valid_source{ response_json.is_object() && response_json.contains("cloud")
                && response_json.at("cloud").is_object() && response_json.at("cloud").contains("disabled")
                && response_json.at("cloud").at("disabled").is_boolean() && response_json.at("cloud").contains("source")
                && response_json.at("cloud").at("source").is_string()
                && (response_json.at("cloud").at("source") == "none" || response_json.at("cloud").at("source") == "env"
                    || response_json.at("cloud").at("source") == "config" || response_json.at("cloud").at("source") == "both") };
            if (!valid_source)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama /api/status response must contain cloud.disabled and a valid cloud.source" });
            }
            return response.body;
        }

        std::string ListOllamaModelRecommendations(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/experimental/model-recommendations", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!IsOllamaModelRecommendations(response_json))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama model recommendations response must contain valid recommendations and optional mappings" });
            }
            return response.body;
        }

        public_api::HttpRequestData internal::BuildOllamaModelActionRequest(const Config& cfg)
        {
            const nlohmann::json body = internal::ParseModelActionJson(cfg.llm.model_action_options);
            if (!body.is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--model-action-json must be a JSON object" });
            }

            auto require_string = [&body](std::string_view key)
            {
                if (!body.contains(key) || !body.at(key).is_string() || body.at(key).get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        std::string{ "model-action-options requires a non-empty string field: " } + std::string{ key } });
                }
            };

            public_api::HttpRequestData request;
            const auto* contract{ internal::FindModelActionContract("ollama", cfg.llm.model_action) };
            if (!contract)
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "unsupported Ollama model action" });
            const std::string target{ contract->target };
            if (cfg.llm.model_action == "create")
            {
                require_string("model");
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump());
            }
            else if (cfg.llm.model_action == "copy")
            {
                require_string("source");
                require_string("destination");
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump());
            }
            else if (cfg.llm.model_action == "delete")
            {
                require_string("model");
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump());
                request.method = public_api::HttpMethod::kDelete;
            }
            else if (cfg.llm.model_action == "pull" || cfg.llm.model_action == "push")
            {
                require_string("model");
                const std::string transfer_target{ cfg.ollama.model_action_target.empty()
                    ? target
                    : cfg.ollama.model_action_target };
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port, transfer_target, body.dump());
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "unsupported Ollama model action" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            request.options = std::move(options);
            internal::AddApiHeaders(cfg, request);
            return request;
        }

        std::string ManageOllamaModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const auto request{ internal::BuildOllamaModelActionRequest(cfg) };
            const public_api::HttpResponseData response{ executor(request) };
            EnsureOllamaModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }

    } // namespace llm
} // namespace hermit
