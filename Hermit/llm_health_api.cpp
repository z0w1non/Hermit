#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "errors.hpp"
#include "http.hpp"
#include "llm_api.hpp"
#include "llm_server_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        std::string CheckVllmHealth(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string_view default_target{ cfg.llm.model_action == "check" ? "/health"
                : cfg.llm.model_action == "ready" ? "/health_generate" : std::string_view{} };
            if (default_target.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM health action must be check or ready" });
            }
            if (cfg.vllm.health_timeout_s && cfg.llm.model_action != "ready")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM health timeout can only be used with the readiness action" });
            }
            boost::urls::url target{ default_target };
            if (cfg.vllm.health_timeout_s)
            {
                if (!std::isfinite(*cfg.vllm.health_timeout_s) || *cfg.vllm.health_timeout_s <= 0.0)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM health timeout must be a finite number greater than zero" });
                }
                UrlParamsSetter{ target }("timeout_s", *cfg.vllm.health_timeout_s);
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::ApplyServerApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            if (cfg.llm.model_action == "ready" && response.status_code == 503)
            {
                std::string description{ "vLLM generation readiness probe returned HTTP 503" };
                try
                {
                    const nlohmann::json body = nlohmann::json::parse(response.body);
                    if (body.is_object())
                    {
                        if (body.contains("reason") && body.at("reason").is_string())
                            description += " (" + body.at("reason").get<std::string>() + ")";
                        if (body.contains("message") && body.at("message").is_string())
                            description += ": " + body.at("message").get<std::string>();
                        else if (body.contains("error") && body.at("error").is_string())
                            description += ": " + body.at("error").get<std::string>();
                    }
                }
                catch (const nlohmann::json::exception&)
                {
                    // Keep the HTTP failure even when a frontend returns a non-JSON body.
                }
                hermit::ThrowException(HttpStatusException{}
                    << error_info::http::response::Status{ response.status_code }
                    << error_info::http::response::Reason{ std::to_string(response.status_code) }
                    << error_info::Description{ std::move(description) });
            }
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string CheckLlamaCppHealth(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.api_path == "/v1/health" ? "/v1/health" : "/health",
                {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::ApplyServerApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("status") || response_json.at("status") != "ok")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp health response must contain status=ok" });
            }
            return response.body;
        }

        std::string CheckOllamaHealth(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const bool use_head{ cfg.llm.api_method == "HEAD" };
            if (!cfg.llm.api_method.empty() && cfg.llm.api_method != "GET" && !use_head)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama health check HTTP method must be GET or HEAD" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/", {}, std::move(options)) };
            request.method = use_head ? public_api::HttpMethod::kHead : public_api::HttpMethod::kGet;
            internal::ApplyServerApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (use_head)
            {
                if (!response.body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama HEAD health response must have an empty body" });
                }
                return {};
            }
            if (response.body != "Ollama is running")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama health response must be 'Ollama is running'" });
            }
            return response.body;
        }

        std::string CheckKcHealth(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/ping", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::ApplyServerApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }
    }
}
