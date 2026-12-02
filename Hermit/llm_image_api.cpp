#include <chrono>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "llm.hpp"
#include "public_http_adapter.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    public_api::HttpResponseData CreateKcImageGeneration(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image generation HTTP executor is required" };
        const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
        if (!body.is_object() || !body.contains("prompt") || !body.at("prompt").is_string()
            || body.at("prompt").get_ref<const std::string&>().empty()
            || (body.contains("model") && !body.at("model").is_string())
            || (body.contains("size") && !body.at("size").is_string())
            || (body.contains("response_format") && body.at("response_format") != "b64_json")
            || (body.contains("n") && !body.at("n").is_number_integer()))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image generation requires a non-empty prompt; response_format must be b64_json" });
        }

        const std::string_view api_path{ cfg.llm.api_path == "/images/generations"
            ? "/images/generations" : "/v1/images/generations" };
        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.llm.host, cfg.llm.port, api_path, body.dump(), std::move(options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);

        const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
        if (!response_json.is_object() || !response_json.contains("created") || !response_json.at("created").is_number_integer()
            || !response_json.contains("data") || !response_json.at("data").is_array()
            || response_json.at("data").size() != 1U || !response_json.at("data").front().is_object()
            || !response_json.at("data").front().contains("b64_json")
            || !response_json.at("data").front().at("b64_json").is_string())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image generation response must contain created and one base64 image" });
        }

        std::string image_data;
        try
        {
            image_data = string_utils::Base64Decode(response_json.at("data").front().at("b64_json").get<std::string>());
        }
        catch (const std::exception&)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image generation response must contain valid base64 PNG data" });
        }
        constexpr std::string_view kPngSignature{ "\x89PNG\r\n\x1a\n", 8 };
        if (!std::string_view{ image_data }.starts_with(kPngSignature))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image generation response must contain PNG data" });
        }
        return { response.status_code, std::move(image_data), "image/png", true };
    }
}
