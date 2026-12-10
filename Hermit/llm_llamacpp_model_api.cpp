#include <algorithm>
#include <chrono>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url.hpp>
#include <nlohmann/json.hpp>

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
            void EnsureLlamaCppModelActionSucceeded(const public_api::HttpResponseData& response, std::string_view action)
            {
                public_api::EnsureSuccess(response);
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("success") || !response_json.at("success").is_boolean()
                    || !response_json.at("success").get<bool>())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp router model " + std::string{ action } + " response must contain success=true" });
                }
            }
        }
        std::string ManageLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if ((cfg.llm.model_action != "load" && cfg.llm.model_action != "unload") || cfg.llm.model.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp router model action must be load or unload and requires --model" });
            }
            const std::string target{ cfg.llm.model_action == "load" ? "/models/load" : "/models/unload" };
            const nlohmann::json body{ { "model", cfg.llm.model } };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            EnsureLlamaCppModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }

        std::string DownloadLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model_action != "download" || !cfg.llm.model.empty() || cfg.llm.model_action_options.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp model download requires JSON model action options and does not accept --model" });
            }
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.model_action_options);
            const std::vector<std::string_view> sidecar_kinds{ "mmproj", "mtp", "dflash", "eagle3", "dspark" };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty()
                || (body.contains("sidecars") && (!body.at("sidecars").is_array()
                    || !std::all_of(body.at("sidecars").begin(), body.at("sidecars").end(), [&](const nlohmann::json& sidecar)
                    {
                        return sidecar.is_string() && std::find(sidecar_kinds.begin(), sidecar_kinds.end(), sidecar.get_ref<const std::string&>())
                            != sidecar_kinds.end();
                    }))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp model download options must contain a model string and optional supported sidecars array" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/models", body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            EnsureLlamaCppModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }

        std::string DeleteLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model_action != "delete" || cfg.llm.model.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp model delete requires --model" });
            }
            boost::urls::url target{ "/models" };
            target.params().set("model", cfg.llm.model);
            if (!cfg.llm.model_action_options.empty())
            {
                const nlohmann::json options_json = nlohmann::json::parse(cfg.llm.model_action_options);
                if (!options_json.is_object() || options_json.size() != 1 || !options_json.contains("sidecar")
                    || !options_json.at("sidecar").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp model delete options may contain only a sidecar string" });
                }
                const std::string& sidecar{ options_json.at("sidecar").get_ref<const std::string&>() };
                const std::vector<std::string_view> sidecar_kinds{ "mmproj", "mtp", "dflash", "eagle3", "dspark" };
                if (std::find(sidecar_kinds.begin(), sidecar_kinds.end(), sidecar) == sidecar_kinds.end())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp model delete sidecar must be mmproj, mtp, dflash, eagle3, or dspark" });
                }
                target.params().set("sidecar", sidecar);
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kDelete;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            EnsureLlamaCppModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }

    } // namespace llm
} // namespace hermit
