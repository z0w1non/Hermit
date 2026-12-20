#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "image_archive_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{

    std::vector<public_api::HttpResponseData> CreateVllmOmniImageGeneration(const Config& cfg,
        const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni image generation HTTP executor is required" };
        nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
        if (!body.is_object() || !body.contains("prompt") || !body.at("prompt").is_string()
            || body.at("prompt").get_ref<const std::string&>().empty()
            || (body.contains("model") && (!body.at("model").is_string() || body.at("model").get_ref<const std::string&>().empty()))
            || (body.contains("n") && (!body.at("n").is_number_integer() || body.at("n") < 1 || body.at("n") > 10))
            || (body.contains("size") && !body.at("size").is_string())
            || (body.contains("response_format") && !body.at("response_format").is_string())
            || (body.contains("output_format") && !body.at("output_format").is_string())
            || (body.contains("output_compression") && (!body.at("output_compression").is_number_integer()
                || body.at("output_compression") < 0 || body.at("output_compression") > 100))
            || (body.contains("user") && !body.at("user").is_string() && !body.at("user").is_null())
            || (body.contains("negative_prompt") && !body.at("negative_prompt").is_string())
            || (body.contains("num_inference_steps") && !body.at("num_inference_steps").is_number_integer())
            || (body.contains("guidance_scale") && !body.at("guidance_scale").is_number())
            || (body.contains("true_cfg_scale") && !body.at("true_cfg_scale").is_number())
            || (body.contains("seed") && !body.at("seed").is_number_integer()))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image generation requires a non-empty prompt and valid documented field types; n must be 1 through 10" });
        }
        if (!cfg.llm.model.empty()) body["model"] = cfg.llm.model;
        const std::string response_format{ body.value("response_format", std::string{ "b64_json" }) };
        if (response_format != "b64_json" && response_format != "file")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image response_format must be b64_json or file" });
        std::string output_format{ body.value("output_format", std::string{ "png" }) };
        if (output_format == "jpg") output_format = "jpeg";
        if (output_format != "png" && output_format != "jpeg" && output_format != "webp")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image output_format must be png, jpeg, jpg, or webp" });
        const std::string expected_content_type{ output_format == "jpeg" ? "image/jpeg" : "image/" + output_format };
        for (const std::string_view field : { "guidance_scale", "true_cfg_scale" })
        {
            if (body.contains(field) && !std::isfinite(body.at(field).get<double>()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image guidance parameters must be finite" });
        }

        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/v1/images/generations", body.dump(), std::move(options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);

        const std::size_t expected_count{ body.value("n", 1U) };
        const auto HasExpectedImageSignature = [&output_format](std::string_view bytes)
        {
            if (output_format == "png") return bytes.starts_with(std::string_view{ "\x89PNG\r\n\x1a\n", 8 });
            if (output_format == "jpeg") return bytes.size() >= 3U
                && static_cast<unsigned char>(bytes[0]) == 0xffU
                && static_cast<unsigned char>(bytes[1]) == 0xd8U
                && static_cast<unsigned char>(bytes[2]) == 0xffU;
            return bytes.size() >= 12U && bytes.substr(0, 4) == "RIFF" && bytes.substr(8, 4) == "WEBP";
        };
        if (response_format == "file")
        {
            std::string content_type{ response.content_type };
            std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (const std::size_t separator{ content_type.find(';') }; separator != std::string::npos)
                content_type.resize(separator);
            while (!content_type.empty() && content_type.back() == ' ') content_type.pop_back();
            const bool valid_image{ content_type == expected_content_type && HasExpectedImageSignature(response.body) };
            constexpr std::string_view kZipSignature{ "PK\x03\x04", 4 };
            const bool valid_zip{ content_type == "application/zip" && std::string_view{ response.body }.starts_with(kZipSignature)
                && internal::HasImageArchiveCount(response.body, expected_count, output_format) };
            if (!response.is_binary || response.body.empty() || (expected_count == 1U ? !valid_image : !valid_zip))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image file response must match output_format or be a ZIP archive matching requested n" });
            response.content_type = valid_image ? expected_content_type : "application/zip";
            std::vector<public_api::HttpResponseData> images;
            images.push_back(std::move(response));
            return images;
        }

        if (response.is_binary || !internal::IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image JSON response must use a JSON content type" });
        const nlohmann::json response_json = internal::ParseResponseJson(response.body);
        if (!response_json.is_object() || !response_json.contains("created")
            || !response_json.at("created").is_number_integer() || !response_json.contains("data")
            || !response_json.at("data").is_array() || response_json.at("data").size() != expected_count)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image JSON response requires created and exactly n data entries" });
        }
        std::vector<public_api::HttpResponseData> images;
        images.reserve(expected_count);
        for (const nlohmann::json& image : response_json.at("data"))
        {
            if (!image.is_object() || !image.contains("b64_json") || !image.at("b64_json").is_string()
                || image.at("b64_json").get_ref<const std::string&>().empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image JSON response entries require non-empty b64_json" });
            }
            std::string image_data;
            try
            {
                image_data = string_utils::Base64Decode(image.at("b64_json").get_ref<const std::string&>());
            }
            catch (const std::invalid_argument&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image JSON response b64_json must be valid base64" });
            }
            if (!HasExpectedImageSignature(image_data))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image JSON response data must match output_format" });
            images.push_back({ response.status_code, std::move(image_data), expected_content_type, true });
        }
        return images;
    }


}
