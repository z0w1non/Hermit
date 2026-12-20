#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "generation_json_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "path_segment_internal.hpp"

namespace hermit
{
    namespace llm
    {
        std::string ListOpenaiModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty() && cfg.llm.backend_name != "koboldcpp")
                options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/models", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            const bool requires_complete_model_records{ cfg.llm.backend_name == "text-generation-webui" || cfg.llm.backend_name == "ollama" };
            if (!response_json.is_object() || response_json.value("object", std::string{}) != "list"
                || !response_json.contains("data") || !response_json.at("data").is_array()
                || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                {
                    return model.is_object() && model.contains("id") && model.at("id").is_string() && !model.at("id").get_ref<const std::string&>().empty()
                        && (!model.contains("object") || model.at("object").is_string());
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible model list response must contain a list object with string model IDs" });
            }
            if (requires_complete_model_records && !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                {
                    return model.contains("object") && model.at("object").is_string()
                        && model.contains("created") && model.at("created").is_number_integer()
                        && model.contains("owned_by") && model.at("owned_by").is_string();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible model entries must contain object, integer created, and string owned_by fields" });
            }
            return response.body;
        }

        std::string GetOpenaiModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (!hermit::internal::IsSafeIdentifierSegment(cfg.llm.model))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible model lookup requires a non-empty, non-dot model ID without control characters" });
            }
            boost::urls::url target{};
            target.set_path("/");
            target.segments().push_back("v1");
            target.segments().push_back("models");
            target.segments().push_back(cfg.llm.model);
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_path(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json model = internal::ParseResponseJson(response.body);
            if (!model.is_object() || model.value("id", std::string{}) != cfg.llm.model
                || model.value("object", std::string{}) != "model" || !model.contains("created")
                || !model.at("created").is_number_integer() || !model.contains("owned_by")
                || !model.at("owned_by").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible model detail must contain matching id, object=model, integer created, and string owned_by" });
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
