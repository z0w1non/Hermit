#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <string>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "generation_json_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit::llm
{
    std::string GetKcImageOptions(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image options HTTP executor is required" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/sdapi/v1/options", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = internal::ParseResponseJson(response.body);
        if (!response_json.is_object())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image options response must be a JSON object" });
        }
        return response_json.dump();
    }

    std::string ListKcImageUpscalers(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image upscaler list HTTP executor is required" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/sdapi/v1/upscalers", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = internal::ParseResponseJson(response.body);
        if (!response_json.is_array())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image upscaler response must be an array" });
        }
        for (const nlohmann::json& upscaler : response_json)
        {
            if (!upscaler.is_object() || !upscaler.contains("name") || !upscaler.at("name").is_string()
                || upscaler.at("name").get_ref<const std::string&>().empty()
                || (upscaler.contains("model_name") && !upscaler.at("model_name").is_null() && !upscaler.at("model_name").is_string())
                || (upscaler.contains("model_path") && !upscaler.at("model_path").is_null() && !upscaler.at("model_path").is_string())
                || (upscaler.contains("model_url") && !upscaler.at("model_url").is_null() && !upscaler.at("model_url").is_string())
                || (upscaler.contains("scale") && !upscaler.at("scale").is_null() && !upscaler.at("scale").is_number()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp upscaler entries must contain a name and optional nullable model_name, model_path, model_url, and scale" });
            }
        }
        return response_json.dump();
    }

    std::string ListKcImageLatentUpscaleModes(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp latent upscale mode list HTTP executor is required" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/sdapi/v1/latent-upscale-modes", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = internal::ParseResponseJson(response.body);
        if (!response_json.is_array() || !response_json.empty())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp latent upscale modes response must be an empty JSON array" });
        }
        return response_json.dump();
    }

    std::string ListKcImageModels(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image model list HTTP executor is required" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/sdapi/v1/sd-models", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = internal::ParseResponseJson(response.body);
        if (!response_json.is_array())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image model response must be an array" });
        }
        for (const nlohmann::json& model : response_json)
        {
            if (!model.is_object() || !model.contains("title") || !model.at("title").is_string()
                || !model.contains("model_name") || !model.at("model_name").is_string()
                || !model.contains("filename") || !model.at("filename").is_string()
                || (model.contains("hash") && !model.at("hash").is_null() && !model.at("hash").is_string())
                || (model.contains("sha256") && !model.at("sha256").is_null() && !model.at("sha256").is_string())
                || (model.contains("config") && !model.at("config").is_null() && !model.at("config").is_string()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image model entries require title/model_name/filename strings and optional nullable hash/sha256/config strings" });
            }
        }
        return response_json.dump();
    }

    std::string ListKcImageLoras(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image LoRA list HTTP executor is required" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/sdapi/v1/loras", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = internal::ParseResponseJson(response.body);
        if (!response_json.is_array())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image LoRA response must be an array" });
        }
        for (const nlohmann::json& lora : response_json)
        {
            if (!lora.is_object() || !lora.contains("name") || !lora.at("name").is_string()
                || lora.at("name").get_ref<const std::string&>().empty()
                || !lora.contains("alias") || !lora.at("alias").is_string()
                || !lora.contains("path") || !lora.at("path").is_string()
                || (lora.contains("metadata") && !lora.at("metadata").is_null() && !lora.at("metadata").is_object()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image LoRA entries require a non-empty name, alias and path strings, and optional nullable metadata object" });
            }
        }
        return response_json.dump();
    }

    std::string ListKcImageSamplers(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image sampler list HTTP executor is required" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/sdapi/v1/samplers", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = internal::ParseResponseJson(response.body);
        if (!response_json.is_array())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image sampler response must be an array" });
        }
        for (const nlohmann::json& sampler : response_json)
        {
            if (!sampler.is_object() || !sampler.contains("name") || !sampler.at("name").is_string()
                || sampler.at("name").get_ref<const std::string&>().empty()
                || !sampler.contains("aliases") || !sampler.at("aliases").is_array()
                    || !std::all_of(sampler.at("aliases").begin(), sampler.at("aliases").end(), [](const nlohmann::json& alias)
                        { return alias.is_string(); })
                || !sampler.contains("options") || !sampler.at("options").is_object()
                || !std::all_of(sampler.at("options").begin(), sampler.at("options").end(), [](const nlohmann::json& option)
                    { return option.is_string(); }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp sampler entries require a non-empty name, string aliases array, and string-valued options object" });
            }
        }
        return response_json.dump();
    }

    std::string ListKcImageSchedulers(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image scheduler list HTTP executor is required" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/sdapi/v1/schedulers", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = internal::ParseResponseJson(response.body);
        if (!response_json.is_array())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image scheduler response must be an array" });
        }
        for (const nlohmann::json& scheduler : response_json)
        {
            if (!scheduler.is_object() || !scheduler.contains("name") || !scheduler.at("name").is_string()
                || scheduler.at("name").get_ref<const std::string&>().empty()
                || !scheduler.contains("label") || !scheduler.at("label").is_string()
                || (scheduler.contains("aliases") && !scheduler.at("aliases").is_null()
                    && (!scheduler.at("aliases").is_array()
                        || !std::all_of(scheduler.at("aliases").begin(), scheduler.at("aliases").end(), [](const nlohmann::json& alias)
                            { return alias.is_string(); })))
                || (scheduler.contains("default_rho") && !scheduler.at("default_rho").is_null()
                    && !scheduler.at("default_rho").is_number())
                || (scheduler.contains("need_inner_model") && !scheduler.at("need_inner_model").is_null()
                    && !scheduler.at("need_inner_model").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp scheduler entries require name/label strings and typed optional aliases/default_rho/need_inner_model" });
            }
        }
        return response_json.dump();
    }

}
