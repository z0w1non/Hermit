#include <algorithm>
#include <chrono>
#include <map>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "llm.hpp"
#include "public_http_adapter.hpp"

namespace hermit
{
    namespace llm
    {
        std::string ListModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string& auth_key{ cfg.llm.backend_name == "tg" && !cfg.llm.admin_api_key.empty()
                ? cfg.llm.admin_api_key : cfg.llm.api_key };
            if (!auth_key.empty()) options.authorization = "Bearer " + auth_key;

            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, cfg.llm.models_target, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (cfg.llm.backend_name == "tg")
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("model_names") || !response_json.at("model_names").is_array()
                    || !std::all_of(response_json.at("model_names").begin(), response_json.at("model_names").end(), [](const nlohmann::json& name)
                    {
                        return name.is_string();
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI model list response must contain string model_names" });
                }
            }
            else if (cfg.llm.backend_name == "lmstudio" && cfg.llm.models_target == "/api/v0/models")
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("object")
                    || response_json.at("object") != "list" || !response_json.contains("data")
                    || !response_json.at("data").is_array()
                    || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                    {
                        return model.is_object() && model.contains("id") && model.at("id").is_string()
                            && model.contains("type") && model.at("type").is_string()
                            && model.contains("publisher") && model.at("publisher").is_string()
                            && model.contains("arch") && model.at("arch").is_string()
                            && model.contains("compatibility_type") && model.at("compatibility_type").is_string()
                            && model.contains("quantization") && model.at("quantization").is_string()
                            && model.contains("state") && model.at("state").is_string()
                            && model.contains("max_context_length") && model.at("max_context_length").is_number();
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio REST v0 model list response must contain a list of model records with the documented fields" });
                }
            }
            return response.body;
        }

        std::string ListOpenaiModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/models", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            const bool is_textgen{ cfg.llm.backend_name == "tg" };
            if (!response_json.is_object() || response_json.value("object", std::string{}) != "list"
                || !response_json.contains("data") || !response_json.at("data").is_array()
                || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                {
                    return model.is_object() && model.contains("id") && model.at("id").is_string() && !model.at("id").get<std::string>().empty()
                        && (!model.contains("object") || model.at("object").is_string());
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible model list response must contain a list object with string model IDs" });
            }
            if (is_textgen && !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                {
                    return model.contains("object") && model.at("object").is_string()
                        && model.contains("created") && model.at("created").is_number()
                        && model.contains("owned_by") && model.at("owned_by").is_string();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI OpenAI model entries must contain object, created, and owned_by fields" });
            }
            return response.body;
        }

        std::string GetKcInfo(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            static const std::map<std::string, std::string> targets{
                { "info", "/api/extra/version" }, { "model", "/api/v1/model" },
                { "max-length", "/api/v1/config/max_length" }, { "max-context-length", "/api/v1/config/max_context_length" },
                { "soft-prompt", "/api/v1/config/soft_prompt" }, { "soft-prompts-list", "/api/v1/config/soft_prompts_list" },
                { "version", "/api/v1/info/version" }, { "true-max-context-length", "/api/extra/true_max_context_length" },
                { "performance", "/api/extra/perf" }, { "preloadstory", "/api/extra/preloadstory" }
            };
            const auto target{ targets.find(cfg.llm.model_action) };
            if (target == targets.end())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Unsupported KoboldCpp info action" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, target->second, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string ListRunningModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, cfg.llm.running_models_target, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string GetOllamaVersion(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/api/version", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string ShowModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "models show requires --llm.model" });
            }
            if (cfg.llm.backend_name == "lmstudio")
            {
                if (!cfg.llm.model_info_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio models show does not accept --llm-model-info-options" });
                }
                if (cfg.llm.model == "." || cfg.llm.model == "..")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio model ID must not be a dot path segment" });
                }
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("api");
                url.segments().push_back("v0");
                url.segments().push_back("models");
                url.segments().push_back(cfg.llm.model);
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                    cfg.llm.host, cfg.llm.port, url.encoded_path(), {}, std::move(options)) };
                request.method = public_api::HttpMethod::kGet;
                const public_api::HttpResponseData response{ executor(request) };
                public_api::EnsureSuccess(response);
                const nlohmann::json model{ nlohmann::json::parse(response.body) };
                if (!model.is_object() || !model.contains("id") || !model.at("id").is_string()
                    || !model.contains("type") || !model.at("type").is_string()
                    || !model.contains("publisher") || !model.at("publisher").is_string()
                    || !model.contains("arch") || !model.at("arch").is_string()
                    || !model.contains("compatibility_type") || !model.at("compatibility_type").is_string()
                    || !model.contains("quantization") || !model.at("quantization").is_string()
                    || !model.contains("state") || !model.at("state").is_string()
                    || !model.contains("max_context_length") || !model.at("max_context_length").is_number())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio REST v0 model response must contain the documented model fields" });
                }
                return response.body;
            }
            nlohmann::json body{ { "model", cfg.llm.model } };
            if (!cfg.llm.model_info_options.empty())
            {
                const nlohmann::json extra_options{ nlohmann::json::parse(cfg.llm.model_info_options) };
                if (!extra_options.is_object() || extra_options.contains("model"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--llm.model-info-options must be a JSON object without the reserved model field" });
                }
                body.update(extra_options);
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            const public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, cfg.llm.model_info_target, body.dump(), std::move(options)) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string ManageOllamaModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.model_action_options) };
            if (!body.is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--llm.model-action-options must be a JSON object" });
            }

            auto require_string = [&body](std::string_view key)
            {
                if (!body.contains(key) || !body.at(key).is_string() || body.at(key).get<std::string>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        std::string{ "model-action-options requires a non-empty string field: " } + std::string{ key } });
                }
            };

            public_api::HttpRequestData request;
            if (cfg.llm.model_action == "create")
            {
                require_string("model");
                request = public_api::MakeHttpRequestData(cfg.llm.host, cfg.llm.port, "/api/create", body.dump());
            }
            else if (cfg.llm.model_action == "copy")
            {
                require_string("source");
                require_string("destination");
                request = public_api::MakeHttpRequestData(cfg.llm.host, cfg.llm.port, "/api/copy", body.dump());
            }
            else if (cfg.llm.model_action == "delete")
            {
                require_string("model");
                request = public_api::MakeHttpRequestData(cfg.llm.host, cfg.llm.port, "/api/delete", body.dump());
                request.method = public_api::HttpMethod::kDelete;
            }
            else if (cfg.llm.model_action == "pull" || cfg.llm.model_action == "push")
            {
                require_string("model");
                const std::string target{ cfg.llm.model_action_target.empty()
                    ? cfg.llm.model_action == "pull" ? "/api/pull" : "/api/push"
                    : cfg.llm.model_action_target };
                request = public_api::MakeHttpRequestData(cfg.llm.host, cfg.llm.port, target, body.dump());
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "unsupported Ollama model action: " + cfg.llm.model_action });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            request.options = std::move(options);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string ManageLmstudioModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body{ nlohmann::json::parse(cfg.llm.model_action_options) };
            if (!body.is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--llm.model-action-options must be a JSON object" });
            }

            public_api::HttpRequestData request;
            if (cfg.llm.model_action == "load" || cfg.llm.model_action == "download")
            {
                if (!body.contains("model") || !body.at("model").is_string() || body.at("model").get<std::string>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio model load/download options require a non-empty model field" });
                }
                request = public_api::MakeHttpRequestData(cfg.llm.host, cfg.llm.port,
                    cfg.llm.model_action == "load" ? "/api/v1/models/load" : "/api/v1/models/download", body.dump());
            }
            else if (cfg.llm.model_action == "unload")
            {
                if (!body.contains("instance_id") || !body.at("instance_id").is_string()
                    || body.at("instance_id").get<std::string>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio model unload options require a non-empty instance_id field" });
                }
                request = public_api::MakeHttpRequestData(cfg.llm.host, cfg.llm.port,
                    "/api/v1/models/unload", body.dump());
            }
            else if (cfg.llm.model_action == "download-status")
            {
                if (!body.contains("job_id") || !body.at("job_id").is_string()
                    || body.at("job_id").get<std::string>().empty() || body.size() != 1)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio download-status options require only a non-empty job_id field" });
                }
                const std::string job_id{ body.at("job_id").get<std::string>() };
                if (job_id == "." || job_id == "..")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio download-status job_id must not be a dot path segment" });
                }
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("api");
                url.segments().push_back("v1");
                url.segments().push_back("models");
                url.segments().push_back("download");
                url.segments().push_back("status");
                url.segments().push_back(job_id);
                request = public_api::MakeHttpRequestData(cfg.llm.host, cfg.llm.port, url.encoded_path(), {});
                request.method = public_api::HttpMethod::kGet;
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "unsupported LM Studio model action: " + cfg.llm.model_action });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            request.options = std::move(options);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }
    } // namespace llm
} // namespace hermit
