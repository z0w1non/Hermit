#include <chrono>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <regex>
#include <sstream>
#include <utility>

#include <boost/algorithm/string.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/nowide/iostream.hpp>
#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "builtin.hpp"
#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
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

        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio native chat requires a non-empty model and string or array input" });
            }
            if (body.contains("stream") && !body.at("stream").is_boolean())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio native chat stream must be a boolean" });
            }
            if (body.value("stream", false))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio native chat streaming requires the streaming executor" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/api/v1/chat", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("model_instance_id")
                || !response_json.at("model_instance_id").is_string() || !response_json.contains("output")
                || !response_json.at("output").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio native chat API returned an invalid response object" });
            }
            return response.body;
        }

        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (body.is_object() && body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
            {
                if (!body.contains("model") || !body.at("model").is_string() || body.at("model").get<std::string>().empty()
                    || !body.contains("input") || (!body.at("input").is_string() && !body.at("input").is_array()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat streaming requires model and string or array input" });
                }
                if (!stream_executor || !handler) throw std::invalid_argument{ "LM Studio native chat stream executor and handler are required" };
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                    cfg.llm.host, cfg.llm.port, "/api/v1/chat", body.dump(), std::move(options)) };
                request.content_type = "application/json";
                const public_api::HttpStreamResponseData response{ stream_executor(request, handler) };
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
                if (response.content_type.find("text/event-stream") == std::string::npos)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native chat streaming API did not return text/event-stream" });
                }
                return {};
            }
            return CreateLmstudioChat(cfg, executor);
        }

        std::string CreateLmstudioResponse(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses request requires a non-empty model and string or array input" });
            }
            if (body.contains("stream") && !body.at("stream").is_boolean())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses stream must be a boolean" });
            }
            if (body.value("stream", false))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses streaming is not supported by this command" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/responses", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || !response_json.contains("output") || !response_json.at("output").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses API returned an invalid response object" });
            }
            return response.body;
        }

        public_api::HttpStreamResponseData CreateLmstudioResponseStream(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array())
                || !body.contains("stream") || !body.at("stream").is_boolean() || !body.at("stream").get<bool>())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses streaming requires model, string or array input, and stream:true" });
            }
            if (!executor || !handler) throw std::invalid_argument{ "LM Studio Responses stream executor and handler are required" };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/responses", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpStreamResponseData response{ executor(request, handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
            if (response.content_type.find("text/event-stream") == std::string::npos)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Responses streaming API did not return text/event-stream" });
            }
            return response;
        }

        std::string CreateLmstudioResponse(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (body.is_object() && body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
            {
                CreateLmstudioResponseStream(cfg, stream_executor, handler);
                return {};
            }
            return CreateLmstudioResponse(cfg, executor);
        }

        std::string CreateLmstudioDecision(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array())
                || !body.contains("questions") || !body.at("questions").is_array()
                || body.at("questions").empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Decisions request requires a non-empty model, string or array input, and non-empty questions array" });
            }
            const nlohmann::json& questions{ body.at("questions") };
            if (std::any_of(questions.begin(), questions.end(), [](const nlohmann::json& question)
                { return !question.is_object() || !question.contains("type") || !question.at("type").is_string()
                    || !question.contains("instructions") || (!question.at("instructions").is_string() && !question.at("instructions").is_array()); }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Decisions questions require type and string or array instructions" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/decisions", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Decisions API returned an invalid response object" });
            }
            return response.body;
        }

        std::string CreateLmstudioMessages(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            const bool requires_model{ cfg.llm.backend_name != "tg" };
            if (!body.is_object() || (requires_model && (!body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty())) || !body.contains("max_tokens")
                || !body.at("max_tokens").is_number_integer() || body.at("max_tokens").get<std::int64_t>() <= 0
                || !body.contains("messages") || !body.at("messages").is_array() || body.at("messages").empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Anthropic Messages requires positive max_tokens and a non-empty messages array; model is required by this backend" });
            }
            for (const nlohmann::json& message : body.at("messages"))
            {
                if (!message.is_object() || !message.contains("role") || !message.at("role").is_string()
                    || (message.at("role") != "user" && message.at("role") != "assistant")
                    || !message.contains("content") || (!message.at("content").is_string() && !message.at("content").is_array()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages entries require user/assistant role and string or array content" });
                }
            }
            if (body.contains("stream") && !body.at("stream").is_boolean())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages stream must be a boolean" });
            }
            if (body.value("stream", false))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Anthropic Messages streaming requires the streaming executor" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/messages", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            if (!cfg.llm.api_key.empty()) request.headers.emplace("x-api-key", cfg.llm.api_key);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("type") || response_json.at("type") != "message"
                || !response_json.contains("role") || response_json.at("role") != "assistant"
                || !response_json.contains("content") || !response_json.at("content").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Anthropic Messages API returned an invalid response object" });
            }
            return response.body;
        }

        std::string CreateLmstudioMessages(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (body.is_object() && body.contains("stream") && body.at("stream").is_boolean() && body.at("stream").get<bool>())
            {
                if ((cfg.llm.backend_name != "tg" && (!body.contains("model") || !body.at("model").is_string()
                    || body.at("model").get<std::string>().empty()))
                    || !body.contains("max_tokens") || !body.at("max_tokens").is_number_integer()
                    || body.at("max_tokens").get<std::int64_t>() <= 0 || !body.contains("messages")
                    || !body.at("messages").is_array() || body.at("messages").empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Anthropic Messages streaming requires positive max_tokens and messages; model is required by this backend" });
                }
                for (const nlohmann::json& message : body.at("messages"))
                {
                    if (!message.is_object() || !message.contains("role") || !message.at("role").is_string()
                        || (message.at("role") != "user" && message.at("role") != "assistant")
                        || !message.contains("content") || (!message.at("content").is_string() && !message.at("content").is_array()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Anthropic Messages entries require user/assistant role and string or array content" });
                    }
                }
                if (!stream_executor || !handler) throw std::invalid_argument{ "Anthropic Messages stream executor and handler are required" };
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                    cfg.llm.host, cfg.llm.port, "/v1/messages", body.dump(), std::move(options)) };
                request.content_type = "application/json";
                if (!cfg.llm.api_key.empty()) request.headers.emplace("x-api-key", cfg.llm.api_key);
                const public_api::HttpStreamResponseData response{ stream_executor(request, handler) };
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
                if (response.content_type.find("text/event-stream") == std::string::npos)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio Anthropic Messages streaming API did not return text/event-stream" });
                }
                return {};
            }
            return CreateLmstudioMessages(cfg, executor);
        }

        std::string CreateLmstudioSystemOne(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get<std::string>().empty() || !body.contains("state")
                || (!body.at("state").is_string() && !body.at("state").is_object() && !body.at("state").is_array())
                || !body.contains("questions") || !body.at("questions").is_object() || body.at("questions").empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio System One requires model, state, and a non-empty questions object" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (question_id.empty() || !question.is_object() || !question.contains("type")
                    || !question.at("type").is_string()
                    || (question.at("type") != "noul" && question.at("type") != "choice" && question.at("type") != "score")
                    || !question.contains("instructions") || !question.at("instructions").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio System One questions require IDs, supported type, and string instructions" });
                }
                if ((question.at("type") == "choice" && (!question.contains("criteria")
                        || !question.at("criteria").is_object() || question.at("criteria").empty()))
                    || (question.at("type") == "score" && (!question.contains("criteria")
                        || !question.at("criteria").is_array() || question.at("criteria").empty())))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio System One choice/score questions require non-empty criteria" });
                }
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/systemone", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio System One API returned an invalid response object" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (!response_json.at("answers").contains(question_id))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio System One response is missing an answer for question: " + question_id });
                }
            }
            return response.body;
        }

        std::string CreateVllmBatchChat(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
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
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/chat/completions/batch", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("choices") || !response_json.at("choices").is_array()
                || response_json.at("choices").size() != body.at("messages").size())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM batch chat response must contain one choice for each conversation" });
            }
            return response.body;
        }

        std::string CreateTgModerations(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("input"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI moderation requires a non-empty input" });
            }
            const nlohmann::json& input{ body.at("input") };
            const bool valid_input{ input.is_string() ? !input.get_ref<const std::string&>().empty()
                : input.is_array() && !input.empty() && std::all_of(input.begin(), input.end(), [](const nlohmann::json& value)
                {
                    return value.is_string();
                }) };
            if (!valid_input)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI moderation input must be a non-empty string or a non-empty array of strings" });
            }
            const std::size_t expected_result_count{ input.is_array() ? input.size() : 1U };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/moderations", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            const bool has_results_array{ response_json.is_object() && response_json.contains("results")
                && response_json.at("results").is_array() };
            const nlohmann::json* results{ has_results_array ? &response_json.at("results") : nullptr };
            const bool valid_results{ results != nullptr && std::none_of(results->begin(), results->end(), [](const nlohmann::json& result)
                {
                    return !result.is_object() || !result.contains("flagged") || !result.at("flagged").is_boolean()
                        || !result.contains("categories") || !result.at("categories").is_object()
                        || !result.contains("category_scores") || !result.at("category_scores").is_object()
                        || !std::all_of(result.at("categories").begin(), result.at("categories").end(),
                            [](const nlohmann::json& value) { return value.is_boolean(); })
                        || !std::all_of(result.at("category_scores").begin(), result.at("category_scores").end(),
                            [](const nlohmann::json& value) { return value.is_number(); });
                }) };
            const bool disabled_moderation_stub{ expected_result_count > 1U && results != nullptr && results->size() == 1U
                && !results->front().at("flagged").get<bool>()
                && std::all_of(results->front().at("categories").begin(), results->front().at("categories").end(),
                    [](const nlohmann::json& value) { return !value.get<bool>(); })
                && std::all_of(results->front().at("category_scores").begin(), results->front().at("category_scores").end(),
                    [](const nlohmann::json& value) { return value.get<double>() == 0.0; }) };
            if (!valid_results || (results->size() != expected_result_count && !disabled_moderation_stub))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI moderation response must contain results with flagged, categories, and category_scores" });
            }
            return response.body;
        }

        std::string CreateTgImageGeneration(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("prompt") || !body.at("prompt").is_string()
                || body.at("prompt").get_ref<const std::string&>().empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI image generation requires a non-empty prompt" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/images/generations", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("created") || !response_json.at("created").is_number_integer()
                || !response_json.contains("data") || !response_json.at("data").is_array()
                || std::any_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& image)
                {
                    return !image.is_object()
                        || !((image.contains("b64_json") && image.at("b64_json").is_string())
                            || (image.contains("url") && image.at("url").is_string()));
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI image generation response must contain created and image data" });
            }
            return response.body;
        }

        std::string CheckTgHealth(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/internal/health", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("status") || !response_json.at("status").is_string()
                || response_json.at("status") != "ok")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI health response must contain status 'ok'" });
            }
            return response.body;
        }

        std::string GetTgModelInfo(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/internal/model/info", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("model_name") || !response_json.at("model_name").is_string()
                || !response_json.contains("lora_names") || !response_json.at("lora_names").is_array()
                || !std::all_of(response_json.at("lora_names").begin(), response_json.at("lora_names").end(), [](const nlohmann::json& name)
                {
                    return name.is_string();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI model info response must contain string model_name and string lora_names" });
            }
            return response.body;
        }

        std::string ManageTgModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body{ nlohmann::json::object() };
            std::string_view target;
            if (cfg.llm.model_action == "load")
            {
                body = nlohmann::json::parse(cfg.llm.model_action_options);
                if (!body.is_object() || !body.contains("model_name") || !body.at("model_name").is_string()
                    || body.at("model_name").get_ref<const std::string&>().empty()
                    || (body.contains("args") && !body.at("args").is_null() && !body.at("args").is_object())
                    || (body.contains("instruction_template") && !body.at("instruction_template").is_null()
                        && !body.at("instruction_template").is_string())
                    || (body.contains("instruction_template_str") && !body.at("instruction_template_str").is_null()
                        && !body.at("instruction_template_str").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI model load requires model_name and valid optional args/template fields" });
                }
                target = "/v1/internal/model/load";
            }
            else if (cfg.llm.model_action == "unload")
            {
                target = "/v1/internal/model/unload";
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI model action must be load or unload" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string& auth_key{ cfg.llm.admin_api_key.empty() ? cfg.llm.api_key : cfg.llm.admin_api_key };
            if (!auth_key.empty()) options.authorization = "Bearer " + auth_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, target, cfg.llm.model_action == "load" ? body.dump() : std::string{}, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            if (cfg.llm.model_action == "load") request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_string() || response_json.get_ref<const std::string&>() != "OK")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI model action response must be JSON string 'OK'" });
            }
            return response.body;
        }

        std::string StopTgGeneration(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/internal/stop-generation", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_string() || response_json.get_ref<const std::string&>() != "OK")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI stop response must be JSON string 'OK'" });
            }
            return response.body;
        }

        std::string GetTgLogits(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("prompt") || !body.at("prompt").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI logits requires a string prompt" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/internal/logits", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("logits") || !response_json.at("logits").is_object()
                || std::any_of(response_json.at("logits").begin(), response_json.at("logits").end(), [](const auto& entry)
                {
                    return !entry.is_number();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI logits response must contain numeric logits" });
            }
            return response.body;
        }

        std::string CreateTgChatPrompt(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("messages") || !body.at("messages").is_array()
                || body.at("messages").empty()
                || std::any_of(body.at("messages").begin(), body.at("messages").end(), [](const auto& message)
                {
                    return !message.is_object();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI chat prompt requires a non-empty array of message objects" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/internal/chat-prompt", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("prompt") || !response_json.at("prompt").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI chat prompt response must contain a string prompt" });
            }
            return response.body;
        }

        std::string ListTgLoras(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string& auth_key{ cfg.llm.admin_api_key.empty() ? cfg.llm.api_key : cfg.llm.admin_api_key };
            if (!auth_key.empty()) options.authorization = "Bearer " + auth_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/internal/lora/list", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("lora_names") || !response_json.at("lora_names").is_array()
                || !std::all_of(response_json.at("lora_names").begin(), response_json.at("lora_names").end(), [](const auto& name)
                {
                    return name.is_string();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI LoRA list must contain string lora_names" });
            }
            return response.body;
        }

        std::string ManageTgLoras(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body{ nlohmann::json::object() };
            std::string_view target;
            if (cfg.llm.model_action == "load")
            {
                body = nlohmann::json::parse(cfg.llm.model_action_options);
                if (!body.is_object() || !body.contains("lora_names") || !body.at("lora_names").is_array()
                    || !std::all_of(body.at("lora_names").begin(), body.at("lora_names").end(), [](const auto& name)
                    {
                        return name.is_string();
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI LoRA load requires an array of string lora_names" });
                }
                target = "/v1/internal/lora/load";
            }
            else if (cfg.llm.model_action == "unload")
            {
                target = "/v1/internal/lora/unload";
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI LoRA action must be load or unload" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string& auth_key{ cfg.llm.admin_api_key.empty() ? cfg.llm.api_key : cfg.llm.admin_api_key };
            if (!auth_key.empty()) options.authorization = "Bearer " + auth_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, target, cfg.llm.model_action == "load" ? body.dump() : std::string{}, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            if (cfg.llm.model_action == "load") request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_string() || response_json.get_ref<const std::string&>() != "OK")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI LoRA action response must be JSON string 'OK'" });
            }
            return response.body;
        }

        std::string EncodeTgTokens(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ { "text", cfg.llm.prompt } };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/internal/encode", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("tokens") || !response_json.at("tokens").is_array()
                || !std::all_of(response_json.at("tokens").begin(), response_json.at("tokens").end(), [](const nlohmann::json& token)
                {
                    return token.is_number_integer();
                }) || !response_json.contains("length") || !response_json.at("length").is_number_integer()
                || response_json.at("length").get<std::size_t>() != response_json.at("tokens").size())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI encode response must contain integer tokens and matching length" });
            }
            return response.body;
        }

        std::string DecodeTgTokens(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ { "tokens", cfg.llm.token_ids } };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/v1/internal/decode", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("text") || !response_json.at("text").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Text Generation Web UI decode response must contain string text" });
            }
            return response.body;
        }

        public_api::HttpResponseData MakeApiRequest(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            return MakeApiRequest(cfg, executor, [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            });
        }

        static bool IsTgAudioTranscriptionTarget(const Config& cfg)
        {
            if (cfg.llm.backend_name != "tg") return false;
            const std::string& path{ cfg.llm.api_path };
            return path.substr(0, path.find('?')) == "/v1/audio/transcriptions";
        }

        static bool IsVllmAudioTarget(const Config& cfg)
        {
            if (cfg.llm.backend_name != "vllm") return false;
            const std::string& path{ cfg.llm.api_path };
            const std::size_t query_position{ path.find('?') };
            const std::string_view path_only{ path.data(), query_position == std::string::npos ? path.size() : query_position };
            return path_only == "/v1/audio/transcriptions" || path_only == "/v1/audio/translations";
        }

        static bool IsTgBillingUsageTarget(const Config& cfg)
        {
            if (cfg.llm.backend_name != "tg") return false;
            const std::string& path{ cfg.llm.api_path };
            return path.substr(0, path.find('?')) == "/v1/billing/usage";
        }

        static public_api::HttpRequestData BuildApiRequestData(const Config& cfg, const filesystem::FileReader& reader)
        {
            using public_api::HttpMethod;
            HttpMethod method;
            const std::string& method_name{ cfg.llm.api_method };
            if (method_name == "GET") method = HttpMethod::kGet;
            else if (method_name == "POST") method = HttpMethod::kPost;
            else if (method_name == "PUT") method = HttpMethod::kPut;
            else if (method_name == "PATCH") method = HttpMethod::kPatch;
            else if (method_name == "DELETE") method = HttpMethod::kDelete;
            else if (method_name == "HEAD") method = HttpMethod::kHead;
            else if (method_name == "OPTIONS") method = HttpMethod::kOptions;
            else throw std::invalid_argument{ "backend-api method must be GET, POST, PUT, PATCH, DELETE, HEAD, or OPTIONS" };

            const std::string& path{ cfg.llm.api_path };
            const std::string_view path_only{ path.substr(0, path.find('?')) };
            const std::string decoded_path{ boost::urls::pct_string_view{ path_only }.decode() };
            const bool has_dot_segment{ [&decoded_path]
            {
                std::size_t segment_start{};
                while (segment_start <= decoded_path.size())
                {
                    const std::size_t segment_end{ decoded_path.find('/', segment_start) };
                    const std::string_view segment{ decoded_path.data() + segment_start,
                        (segment_end == std::string::npos ? decoded_path.size() : segment_end) - segment_start };
                    if (segment == "." || segment == "..") return true;
                    if (segment_end == std::string::npos) break;
                    segment_start = segment_end + 1;
                }
                return false;
            }() };
            if (path.empty() || path.front() != '/' || path.starts_with("//") || path.find('#') != std::string::npos
                || path.find('\\') != std::string::npos || decoded_path.starts_with("//") || decoded_path.find('\\') != std::string::npos
                || has_dot_segment
                || std::any_of(path.begin(), path.end(), [](unsigned char character) { return character <= 0x20 || character == 0x7f; }))
            {
                throw std::invalid_argument{ "backend-api path must be a local absolute path without traversal, fragment, or whitespace" };
            }
            if (!cfg.llm.api_options.empty() && !cfg.llm.api_body_file.empty())
            {
                throw std::invalid_argument{ "backend-api accepts either --llm.api-options or --llm.api-body-file, not both" };
            }
            std::string body;
            if (!cfg.llm.api_body_file.empty())
            {
                const std::filesystem::path body_path{ filesystem::StringToPathByConfig(cfg.llm.api_body_file, cfg) };
                body = filesystem::ReadFileToString(body_path, std::ios::binary, reader);
            }
            else if (!cfg.llm.api_options.empty())
            {
                const nlohmann::json json_body{ nlohmann::json::parse(cfg.llm.api_options) };
                if (!json_body.is_object() && !json_body.is_array())
                {
                    throw std::invalid_argument{ "backend-api JSON body must be an object or array" };
                }
                body = json_body.dump();
            }
            public_api::HttpTransportOptions transport_options;
            transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) transport_options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, path, std::move(body), std::move(transport_options)) };
            request.method = method;
            if (std::any_of(cfg.llm.api_content_type.begin(), cfg.llm.api_content_type.end(), [](unsigned char character)
                { return character < 0x20 || character == 0x7f; }))
            {
                throw std::invalid_argument{ "backend-api Content-Type contains a control character" };
            }
            request.content_type = cfg.llm.api_content_type;
            if (IsTgAudioTranscriptionTarget(cfg))
            {
                std::string content_type{ request.content_type };
                std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (method != HttpMethod::kPost || cfg.llm.api_body_file.empty() || request.body.empty()
                    || !content_type.starts_with("multipart/form-data"))
                {
                    throw std::invalid_argument{ "Text Generation Web UI audio transcription requires POST, --llm-api-body-file, and multipart/form-data" };
                }
            }
            if (IsVllmAudioTarget(cfg))
            {
                std::string content_type{ request.content_type };
                std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                const std::size_t boundary_position{ content_type.find("boundary=") };
                const std::size_t boundary_value_start{ boundary_position == std::string::npos
                    ? content_type.size() : boundary_position + std::string_view{ "boundary=" }.size() };
                const std::size_t boundary_value_end{ content_type.find(';', boundary_value_start) };
                const bool has_boundary{ boundary_position != std::string::npos
                    && boundary_value_start < (boundary_value_end == std::string::npos ? content_type.size() : boundary_value_end) };
                if (method != HttpMethod::kPost || cfg.llm.api_body_file.empty() || request.body.empty()
                    || !content_type.starts_with("multipart/form-data;") || !has_boundary)
                {
                    throw std::invalid_argument{ "vLLM audio transcription and translation require POST, --llm-api-body-file, and multipart/form-data" };
                }
            }
            if (!cfg.llm.api_headers.empty())
            {
                const nlohmann::json headers{ nlohmann::json::parse(cfg.llm.api_headers) };
                if (!headers.is_object()) throw std::invalid_argument{ "backend-api headers must be a JSON object" };
                const std::string token_characters{ "!#$%&'*+-.^_`|~" };
                for (const auto& [name, value] : headers.items())
                {
                    const bool valid_name{ !name.empty() && std::all_of(name.begin(), name.end(), [&](unsigned char character)
                    {
                        return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                            || (character >= '0' && character <= '9') || token_characters.find(static_cast<char>(character)) != std::string::npos;
                    }) };
                    std::string normalized_name{ name };
                    std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
                    {
                        return static_cast<char>(std::tolower(character));
                    });
                    if (!valid_name || !value.is_string() || normalized_name == "host" || normalized_name == "content-length"
                        || normalized_name == "transfer-encoding" || normalized_name == "connection" || normalized_name == "content-type")
                    {
                        throw std::invalid_argument{ "backend-api contains a reserved or non-string header" };
                    }
                    const std::string header_value{ value.get<std::string>() };
                    if (std::any_of(header_value.begin(), header_value.end(), [](unsigned char character)
                            { return (character < 0x20 && character != '\t') || character == 0x7f; }))
                    {
                        throw std::invalid_argument{ "backend-api header contains an invalid control character" };
                    }
                    request.headers.emplace(name, header_value);
                }
            }
            return request;
        }

        void PerformApiWebsocketHandshake(const Config& cfg, const public_api::WebsocketHandshakeExecutor& executor)
        {
            if (!executor) throw std::invalid_argument{ "backend-api handshake executor is required" };
            if (cfg.llm.api_method != "GET") throw std::invalid_argument{ "backend-api handshake only supports GET" };
            if (!cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
            {
                throw std::invalid_argument{ "backend-api handshake does not accept a request body or Content-Type" };
            }

            const filesystem::FileReader unused_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
            {
                return std::string{};
            } };
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, unused_reader) };
            constexpr std::string_view reserved_headers[]{
                "host", "connection", "content-length", "transfer-encoding", "content-type", "upgrade",
                "sec-websocket-key", "sec-websocket-version", "sec-websocket-accept", "sec-websocket-protocol",
                "sec-websocket-extensions"
            };
            for (const auto& header : request.headers)
            {
                std::string normalized_name{ header.first };
                std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (std::find(std::begin(reserved_headers), std::end(reserved_headers), normalized_name) != std::end(reserved_headers))
                {
                    throw std::invalid_argument{ "backend-api handshake contains a reserved WebSocket header" };
                }
            }
            executor(request);
        }

        public_api::HttpResponseData MakeApiRequest(const Config& cfg, const public_api::HttpExecutor& executor,
            const filesystem::FileReader& reader)
        {
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (IsTgAudioTranscriptionTarget(cfg))
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("text") || !response_json.at("text").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI audio transcription response must contain string text" });
                }
            }
            if (IsTgBillingUsageTarget(cfg))
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("total_usage")
                    || !response_json.at("total_usage").is_number())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI billing usage response must contain numeric total_usage" });
                }
            }
            return response;
        }

        public_api::HttpStreamResponseData StreamApiRequest(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            if (!executor || !handler) throw std::invalid_argument{ "backend-api stream executor and handler are required" };
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader) };
            const public_api::HttpStreamResponseData response{ executor(request, handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
            return response;
        }

        std::string CreateEmbeddings(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model.empty() && cfg.llm.backend_name != "tg")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "embeddings create requires --llm.model" });
            }

            const bool lmstudio_rest_v0{ cfg.llm.backend_name == "lmstudio" && cfg.llm.embedding_target == "/api/v0/embeddings" };
            nlohmann::json input = cfg.llm.prompt;
            if (!cfg.llm.embedding_inputs.empty())
            {
                if (lmstudio_rest_v0)
                {
                    if (cfg.llm.embedding_inputs.size() != 1)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio REST v0 embeddings accepts one input text; use --llm-prompt or one --llm-embedding-input" });
                    }
                    input = cfg.llm.embedding_inputs.front();
                }
                else
                {
                    input = nlohmann::json::array();
                    for (const std::string& text : cfg.llm.embedding_inputs) input.push_back(text);
                }
            }

            nlohmann::json body{ { "input", std::move(input) } };
            if (!cfg.llm.model.empty()) body["model"] = cfg.llm.model;
            if (cfg.llm.backend_name != "ollama" && !lmstudio_rest_v0)
            {
                body["encoding_format"] = "float";
            }
            if (!cfg.llm.embedding_options.empty())
            {
                const nlohmann::json extra_options{ nlohmann::json::parse(cfg.llm.embedding_options) };
                if (!extra_options.is_object() || extra_options.contains("input") || extra_options.contains("model")
                    || (lmstudio_rest_v0 && extra_options.contains("encoding_format")))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        lmstudio_rest_v0
                            ? "--llm-embedding-options for LM Studio REST v0 must be a JSON object without input, model, or encoding_format"
                            : "--llm-embedding-options must be a JSON object without reserved input/model fields" });
                }
                body.update(extra_options);
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;

            const public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, cfg.llm.embedding_target, body.dump(), std::move(options)) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (lmstudio_rest_v0)
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("object") || response_json.at("object") != "list"
                    || !response_json.contains("data") || !response_json.at("data").is_array()
                    || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& item)
                    {
                        return item.is_object() && item.contains("object") && item.at("object") == "embedding"
                            && item.contains("embedding") && item.at("embedding").is_array()
                            && std::all_of(item.at("embedding").begin(), item.at("embedding").end(), [](const nlohmann::json& value)
                            {
                                return value.is_number();
                            })
                            && item.contains("index") && item.at("index").is_number_integer();
                    })
                    || !response_json.contains("model") || !response_json.at("model").is_string()
                    || !response_json.contains("usage") || !response_json.at("usage").is_object()
                    || !response_json.at("usage").contains("prompt_tokens") || !response_json.at("usage").at("prompt_tokens").is_number()
                    || !response_json.at("usage").contains("total_tokens") || !response_json.at("usage").at("total_tokens").is_number())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio REST v0 embeddings response must contain embedding records, model, and usage" });
                }
            }
            return response.body;
        }

        std::string Tokenize(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const bool is_kc{ cfg.llm.backend_name == "kc" };
            nlohmann::json body{ { is_kc ? "prompt" : "content", cfg.llm.prompt } };
            if (!cfg.llm.tokenize_options.empty())
            {
                const nlohmann::json extra_options{ nlohmann::json::parse(cfg.llm.tokenize_options) };
                if (!extra_options.is_object() || extra_options.contains(is_kc ? "prompt" : "content"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        is_kc ? "--llm-tokenize-options must be a JSON object without the reserved prompt field"
                            : "--llm-tokenize-options must be a JSON object without the reserved content field" });
                }
                body.update(extra_options);
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            const std::string target{ is_kc && cfg.llm.tokenize_target.empty() ? "/api/extra/Tokenize" : cfg.llm.tokenize_target };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (is_kc)
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("value") || !response_json.at("value").is_number()
                    || !response_json.contains("tokens") || !response_json.at("tokens").is_array()
                    || !std::all_of(response_json.at("tokens").begin(), response_json.at("tokens").end(),
                        [](const nlohmann::json& token) { return token.is_number_integer(); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Tokenize response must contain numeric value and integer tokens" });
                }
            }
            return response.body;
        }

        std::string Detokenize(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const bool is_kc{ cfg.llm.backend_name == "kc" };
            const nlohmann::json body{ { is_kc ? "ids" : "tokens", cfg.llm.token_ids } };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            const std::string target{ is_kc && cfg.llm.detokenize_target.empty() ? "/api/extra/Detokenize" : cfg.llm.detokenize_target };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (is_kc)
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("result") || !response_json.at("result").is_string()
                    || !response_json.contains("success") || !response_json.at("success").is_boolean())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Detokenize response must contain string result and boolean success" });
                }
            }
            return response.body;
        }

        std::string ConvertKcJsonToGrammar(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.json_to_grammar_options) };
            if (!body.is_object() || !body.contains("schema") || !body.at("schema").is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--llm-json-to-grammar-options must be an object containing a schema object" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/api/extra/json_to_grammar", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("grammar") || !response_json.at("grammar").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp JSON-to-grammar response must contain string grammar" });
            }
            return response.body;
        }

        public_api::HttpStreamResponseData StreamKcGeneration(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("prompt") || !body.at("prompt").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--llm-api-options must be a KoboldCpp generation object containing a string prompt" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/api/extra/generate/stream", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            if (!executor || !handler) throw std::invalid_argument{ "KoboldCpp stream executor and handler are required" };
            const public_api::HttpStreamResponseData response{ executor(request, handler) };
            if (response.status_code < 200 || response.status_code >= 300)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp generation stream returned HTTP status " + std::to_string(response.status_code) });
            }
            return response;
        }

        std::string ManageKcGeneration(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string& action{ cfg.llm.kc_generation_action };
            const bool has_body{ !cfg.llm.api_options.empty() };
            nlohmann::json body{ nlohmann::json::object() };
            if (has_body)
            {
                body = nlohmann::json::parse(cfg.llm.api_options);
                if (!body.is_object() || (body.contains("genkey") && (!body.at("genkey").is_string() || body.at("genkey").get<std::string>().empty())))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--llm-api-options must be an object with an optional non-empty string genkey" });
                }
            }
            if ((action == "check" || action == "logprobs") && has_body && !body.contains("genkey"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "generation check POST requires genkey" });
            }
            if (action != "check" && action != "abort" && action != "logprobs")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Unsupported KoboldCpp generation action" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.llm.host, cfg.llm.port,
                action == "check" ? "/api/extra/generate/check" : action == "abort" ? "/api/extra/abort" : "/api/extra/last_logprobs",
                has_body ? body.dump() : std::string{}, std::move(options)) };
            request.method = (action == "check" || action == "logprobs") && !has_body
                ? public_api::HttpMethod::kGet : public_api::HttpMethod::kPost;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (action == "abort")
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                const auto is_boolean_string = [](const nlohmann::json& value)
                {
                    return value.is_string() && (value == "true" || value == "false");
                };
                if (!response_json.is_object() || !response_json.contains("success") || !is_boolean_string(response_json.at("success"))
                    || !response_json.contains("done") || !is_boolean_string(response_json.at("done")))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp abort response must contain string success and done fields set to true or false" });
                }
            }
            return response.body;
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
            const std::string_view host{ cfg.llm.host };
            const std::string_view port{ cfg.llm.port };
            const std::string_view target{ cfg.llm.completions_target };

            const std::string request_body{ params.GetRequestForCompletions(prompt, max_tokens).dump() };
            HERMIT_LOG(info) << "Send JSON\n```\n" << request_body << "\n```";

            Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, request_body) };
            if (!cfg.llm.api_key.empty())
            {
                request.set(boost::beast::http::field::authorization, ("Bearer ") + cfg.llm.api_key);
            }
            request.prepare_payload();

            const Tcp::Response response{ executor(host, port, request) };
            Tcp::EnsureSuccess(response);
            HERMIT_LOG(trace) << "Receive JSON\n```\n" << response.body() << "\n```";

            return params.ParseResponseForCompletions(response.body());
        }

        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            const std::string body{ params.GetRequestForCompletions(prompt, max_tokens).dump() };
            const public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, cfg.llm.completions_target, body, std::move(options)) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return params.ParseResponseForCompletions(response.body);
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
            const std::string_view host{ cfg.llm.host };
            const std::string_view port{ cfg.llm.port };
            const std::string_view target{ cfg.llm.chat_completions_target };

            const nlohmann::json request_body_json{ params.GetRequestForChatCompletions(messages) };
            const std::string request_body{ request_body_json.dump() };

            constexpr std::size_t threshold{ 64 };
            if (string_utils::HasBase64(request_body_json, threshold))
            {
                HERMIT_LOG(info) << "Send JSON";
            }
            else
            {
                HERMIT_LOG(info) << "Send JSON\n```\n" << request_body << "\n```";
            }

            Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, request_body) };
            if (!cfg.llm.api_key.empty())
            {
                request.set(boost::beast::http::field::authorization, ("Bearer ") + cfg.llm.api_key);
            }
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
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            const std::string body{ params.GetRequestForChatCompletions(messages).dump() };
            const public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, cfg.llm.chat_completions_target, body, std::move(options)) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return params.ParseResponseForChatCompletions(response.body);
        }

        static std::string completions_impl(const Config& cfg, std::string_view prompt, const Context& ctx,
            const Tcp::RequestExecutor* tcp_executor, const public_api::HttpExecutor* HttpExecutor)
        {
            std::string expanded_prompt{ ExpandMacro(prompt, cfg, ctx) };
            const std::string expanded_prefix{ ExpandMacro(cfg.llm.generation_prefix, cfg, ctx) };
            const std::size_t initial_prompt_size{ expanded_prompt.size() };
            expanded_prompt += expanded_prefix;

            const auto count_tokens = [&cfg, tcp_executor, HttpExecutor](std::string_view value)
            {
                return HttpExecutor ? SendTokenCountRequest(cfg, value, *HttpExecutor)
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

                const int remaining_tokens{ cfg.llm.backend->GetTruncationLength() - current_tokens };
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
                const std::string response{ HttpExecutor
                    ? SendCompletionsRequest(cfg, current_prompt, *cfg.llm.backend, max_tokens, *HttpExecutor)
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
            return completions_impl(cfg, prompt, ctx, nullptr, nullptr);
        }

        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx,
            const Tcp::RequestExecutor& executor)
        {
            return completions_impl(cfg, prompt, ctx, &executor, nullptr);
        }

        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx,
            const public_api::HttpExecutor& executor)
        {
            return completions_impl(cfg, prompt, ctx, nullptr, &executor);
        }

        std::string ChatCompletions(const Config& cfg, const Context& ctx, const nlohmann::json& messages)
        {
            return SendChatCompletionsRequest(cfg, *cfg.llm.backend, messages);
        }

        static void completions_and_write_file_impl(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter* writer, const Tcp::RequestExecutor* tcp_executor,
            const public_api::HttpExecutor* HttpExecutor)
        {
            const auto count_tokens = [&cfg, tcp_executor, HttpExecutor](std::string_view value)
            {
                return HttpExecutor ? SendTokenCountRequest(cfg, value, *HttpExecutor)
                    : tcp_executor ? SendTokenCountRequest(cfg, value, *tcp_executor)
                    : hermit::SendTokenCountRequest(cfg, value);
            };
            const std::string truncated_prompt{ HttpExecutor || tcp_executor
                ? string_utils::TruncatePromptByConfig(prompt, cfg, count_tokens)
                : string_utils::TruncatePromptByConfig(prompt, cfg) };

            std::string response{ HttpExecutor ? Completions(cfg, truncated_prompt, ctx, *HttpExecutor)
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
            completions_and_write_file_impl(cfg, prompt, ctx, nullptr, nullptr, nullptr);
        }

        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer)
        {
            completions_and_write_file_impl(cfg, prompt, ctx, &writer, nullptr, nullptr);
        }

        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor)
        {
            completions_and_write_file_impl(cfg, prompt, ctx, &writer, &executor, nullptr);
        }

        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor)
        {
            completions_and_write_file_impl(cfg, prompt, ctx, &writer, nullptr, &executor);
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

        static void chat_completions_and_write_file_impl(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter* writer, const public_api::HttpExecutor* HttpExecutor,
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

            nlohmann::json content{ nlohmann::json::array() };
            content.push_back
            (
                {
                    { "type", "text" },
                    { "text", expanded_prompt }
                }
            );

            if (!cfg.llm.image_file.empty())
            {
                const ImageInfo image_info{ reader
                    ? ImageInfo::FromFile(cfg.llm.image_file, cfg, *reader)
                    : ImageInfo::FromFile(cfg.llm.image_file, cfg) };
                const std::string image_url{ filesystem::Base64ImageToUrl(image_info.base64_image, image_info.mime_type) };
                content.push_back
                (
                    {
                        { "type", "image_url" },
                        { "image_url", { { "url", image_url } } }
                    }
                );
            }

            messages.push_back
            (
                {
                    { "role", "user" },
                    { "content", std::move(content) }
                }
            );

            const std::string chat_filename{ cfg.llm.chat_file.empty() ? GenerateChatFilename() : cfg.llm.chat_file };

            const std::string response{ HttpExecutor
                ? SendChatCompletionsRequest(cfg, *cfg.llm.backend, messages, *HttpExecutor)
                : tcp_executor ? SendChatCompletionsRequest(cfg, *cfg.llm.backend, messages, *tcp_executor)
                : ChatCompletions(cfg, ctx, messages) };
            messages.push_back
            (
                {
                    { "role", "assistant" },
                    { "content", response }
                }
            );

            if (writer)
            {
                filesystem::WriteFile(cfg, messages.dump(), chat_filename, 0, *writer);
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
            chat_completions_and_write_file_impl(cfg, prompt, ctx, nullptr, nullptr, nullptr, nullptr);
        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer)
        {
            chat_completions_and_write_file_impl(cfg, prompt, ctx, &writer, nullptr, nullptr, nullptr);
        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
        {
            chat_completions_and_write_file_impl(cfg, prompt, ctx, &writer, &executor, nullptr, &reader);
        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader)
        {
            chat_completions_and_write_file_impl(cfg, prompt, ctx, &writer, nullptr, &executor, &reader);
        }

        static void write_code_block_impl(const Config& cfg, std::string_view markdown,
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
                            filesystem::WriteFile(cfg, code, filesystem::ComplementCodeblockExtension(name), 0, *writer);
                        }
                        else
                        {
                            filesystem::WriteFile(cfg, code, filesystem::ComplementCodeblockExtension(name), 0);
                        }
                    }
                }
            }
        }

        void WriteCodeBlock(const Config& cfg, std::string_view markdown)
        {
            write_code_block_impl(cfg, markdown, nullptr);
        }

        void WriteCodeBlock(const Config& cfg, std::string_view markdown, const filesystem::FileWriter& writer)
        {
            write_code_block_impl(cfg, markdown, &writer);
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

} // namespace Hermit

