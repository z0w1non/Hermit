#include <algorithm>
#include <array>
#include <chrono>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include <nlohmann/json.hpp>

#include "backend_operation_contract.hpp"
#include "model_action_json_internal.hpp"
#include "config.hpp"
#include "generation_json_internal.hpp"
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
            constexpr std::array<std::string_view, 5> kSidecarKinds{ "mmproj", "mtp", "dflash", "eagle3", "dspark" };

            bool IsSupportedSidecar(const nlohmann::json& value)
            {
                return value.is_string() && std::find(kSidecarKinds.begin(), kSidecarKinds.end(),
                    value.get_ref<const std::string&>()) != kSidecarKinds.end();
            }

            public_api::HttpRequestData MakeModelActionRequest(const Config& cfg, std::string_view target,
                std::string body, public_api::HttpMethod method, std::string_view content_type)
            {
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
                auto request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                    target, std::move(body), std::move(options)) };
                request.method = method;
                request.content_type = content_type;
                internal::AddApiHeaders(cfg, request);
                return request;
            }

            void EnsureLlamaCppModelActionSucceeded(const public_api::HttpResponseData& response, std::string_view action)
            {
                public_api::EnsureSuccess(response);
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                if (!response_json.is_object() || !response_json.contains("success") || !response_json.at("success").is_boolean()
                    || !response_json.at("success").get<bool>())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp router model " + std::string{ action } + " response must contain success=true" });
                }
            }
        }
        public_api::HttpRequestData internal::BuildLlamaCppModelActionRequest(const Config& cfg)
        {
            if (cfg.llm.model_action == "download")
            {
                if (!cfg.llm.model.empty() || cfg.llm.model_action_options.empty())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp model download requires JSON model action options and does not accept --model" });
                const nlohmann::json body = internal::ParseModelActionJson(cfg.llm.model_action_options);
                if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                    || body.at("model").get_ref<const std::string&>().empty()
                    || (body.contains("sidecars") && (!body.at("sidecars").is_array()
                        || !std::all_of(body.at("sidecars").begin(), body.at("sidecars").end(), IsSupportedSidecar))))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp model download options must contain a model string and optional supported sidecars array" });
                const auto* contract{ internal::FindModelActionContract("llama-cpp", cfg.llm.model_action) };
                return MakeModelActionRequest(cfg, contract->target, body.dump(), public_api::HttpMethod::kPost, "application/json");
            }
            if (cfg.llm.model_action == "delete")
            {
                if (cfg.llm.model.empty())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{ "llama.cpp model delete requires --model" });
                const auto* contract{ internal::FindModelActionContract("llama-cpp", cfg.llm.model_action) };
                boost::urls::url target{ contract->target };
                target.params().set("model", cfg.llm.model);
                if (!cfg.llm.model_action_options.empty())
                {
                    const nlohmann::json options_json = internal::ParseModelActionJson(cfg.llm.model_action_options);
                    if (!options_json.is_object() || options_json.size() != 1 || !options_json.contains("sidecar")
                        || !options_json.at("sidecar").is_string())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "llama.cpp model delete options may contain only a sidecar string" });
                    const auto& sidecar{ options_json.at("sidecar").get_ref<const std::string&>() };
                    if (!IsSupportedSidecar(options_json.at("sidecar")))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "llama.cpp model delete sidecar must be mmproj, mtp, dflash, eagle3, or dspark" });
                    target.params().set("sidecar", sidecar);
                }
                return MakeModelActionRequest(cfg, target.encoded_target(), {}, public_api::HttpMethod::kDelete, {});
            }
            if ((cfg.llm.model_action != "load" && cfg.llm.model_action != "unload") || cfg.llm.model.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp router model action must be load or unload and requires --model" });
            }
            const auto* contract{ internal::FindModelActionContract("llama-cpp", cfg.llm.model_action) };
            const nlohmann::json body{ { "model", cfg.llm.model } };
            return MakeModelActionRequest(cfg, contract->target, body.dump(), public_api::HttpMethod::kPost, "application/json");
        }

        std::string ManageLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model_action != "load" && cfg.llm.model_action != "unload")
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "llama.cpp router model action must be load or unload and requires --model" });
            const auto request{ internal::BuildLlamaCppModelActionRequest(cfg) };
            const public_api::HttpResponseData response{ executor(request) };
            EnsureLlamaCppModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }

        std::string DownloadLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model_action != "download")
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp model download requires JSON model action options and does not accept --model" });
            const auto request{ internal::BuildLlamaCppModelActionRequest(cfg) };
            const public_api::HttpResponseData response{ executor(request) };
            EnsureLlamaCppModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }

        std::string DeleteLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model_action != "delete")
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "llama.cpp model delete requires --model" });
            const auto request{ internal::BuildLlamaCppModelActionRequest(cfg) };
            const public_api::HttpResponseData response{ executor(request) };
            EnsureLlamaCppModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }
    } // namespace llm
} // namespace hermit
