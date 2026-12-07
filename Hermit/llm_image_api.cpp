#include <algorithm>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url/url.hpp>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_adapter.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    using internal::IsJsonResponseContentType;

    namespace
    {
        public_api::HttpResponseData DecodeKcImageResponse(const public_api::HttpResponseData& response)
        {
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("created") || !response_json.at("created").is_number_integer()
                || !response_json.contains("data") || !response_json.at("data").is_array()
                || response_json.at("data").size() != 1U || !response_json.at("data").front().is_object()
                || !response_json.at("data").front().contains("b64_json")
                || !response_json.at("data").front().at("b64_json").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image response must contain created and one base64 image" });
            }

            std::string image_data;
            try
            {
                image_data = string_utils::Base64Decode(response_json.at("data").front().at("b64_json").get<std::string>());
            }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image response must contain valid base64 PNG data" });
            }
            constexpr std::string_view kPngSignature{ "\x89PNG\r\n\x1a\n", 8 };
            if (!std::string_view{ image_data }.starts_with(kPngSignature))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image response must contain PNG data" });
            }
            return { response.status_code, std::move(image_data), "image/png", true };
        }

        public_api::HttpResponseData DecodeKcA1111ImageResponse(const public_api::HttpResponseData& response)
        {
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("images") || !response_json.at("images").is_array()
                || response_json.at("images").size() != 1U || !response_json.at("images").front().is_string()
                || !response_json.contains("parameters") || !response_json.at("parameters").is_object()
                || !response_json.contains("info") || !response_json.at("info").is_string()
                || !response_json.contains("animated") || !response_json.at("animated").is_boolean()
                || !response_json.contains("extra_data") || !response_json.at("extra_data").is_string()
                || !response_json.contains("final_frame") || !response_json.at("final_frame").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp A1111 image response must contain one image and the documented metadata fields" });
            }
            if (response_json.at("animated").get<bool>() || !response_json.at("extra_data").get_ref<const std::string&>().empty()
                || !response_json.at("final_frame").get_ref<const std::string&>().empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp A1111 animated outputs require backend-api request to preserve the full response" });
            }

            std::string image_data;
            try
            {
                image_data = string_utils::Base64Decode(response_json.at("images").front().get<std::string>());
            }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp A1111 image response must contain valid base64 PNG data" });
            }
            constexpr std::string_view kPngSignature{ "\x89PNG\r\n\x1a\n", 8 };
            if (!std::string_view{ image_data }.starts_with(kPngSignature))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp A1111 image response must contain PNG data" });
            }
            return { response.status_code, std::move(image_data), "image/png", true };
        }

        public_api::HttpResponseData DecodeKcUpscaleResponse(const public_api::HttpResponseData& response)
        {
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("image") || !response_json.at("image").is_string()
                || response_json.at("image").get_ref<const std::string&>().empty()
                || !response_json.contains("html_info") || !response_json.at("html_info").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image upscale response must contain base64 image and string html_info" });
            }
            std::string image_data;
            try
            {
                image_data = string_utils::Base64Decode(response_json.at("image").get<std::string>());
            }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image upscale response must contain valid base64 image data" });
            }

            std::string content_type;
            const std::string_view bytes{ image_data };
            if (bytes.starts_with(std::string_view{ "\x89PNG\r\n\x1a\n", 8 })) content_type = "image/png";
            else if (bytes.size() >= 3U && static_cast<unsigned char>(bytes[0]) == 0xffU
                && static_cast<unsigned char>(bytes[1]) == 0xd8U && static_cast<unsigned char>(bytes[2]) == 0xffU)
                content_type = "image/jpeg";
            else if (bytes.size() >= 12U && bytes.substr(0, 4) == "RIFF" && bytes.substr(8, 4) == "WEBP")
                content_type = "image/webp";
            else
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image upscale response must be PNG, JPEG, or WebP data" });
            return { response.status_code, std::move(image_data), std::move(content_type), true };
        }

        bool IsValidKcUpscaleOptions(const nlohmann::json& options)
        {
            if (!options.is_object() || options.contains("image")) return false;
            for (const auto& [name, value] : options.items())
            {
                if (name == "resize_mode")
                {
                    if (!value.is_number_integer() || (value != 0 && value != 1)) return false;
                }
                else if (name == "show_extras_results")
                {
                    if (!value.is_boolean() || !value.get<bool>()) return false;
                }
                else if (name == "gfpgan_visibility" || name == "codeformer_visibility" || name == "codeformer_weight"
                    || name == "extras_upscaler_2_visibility")
                {
                    if (!value.is_number() || value < 0 || value > 1) return false;
                }
                else if (name == "upscaling_resize")
                {
                    if (!value.is_number() || value <= 0) return false;
                }
                else if (name == "upscaling_resize_w" || name == "upscaling_resize_h")
                {
                    if (!value.is_number_integer() || value <= 0) return false;
                }
                else if (name == "upscaling_crop" || name == "upscale_first")
                {
                    if (!value.is_boolean()) return false;
                }
                else if (name == "upscaler_1" || name == "upscaler_2")
                {
                    if (!value.is_string()) return false;
                }
                else return false;
            }
            return true;
        }

        std::string ImageFilename(const std::filesystem::path& path)
        {
            std::string extension{ path.extension().string() };
            for (char& character : extension)
            {
                const unsigned char value{ static_cast<unsigned char>(character) };
                if (!(std::isalnum(value) || character == '.')) character = '_';
            }
            if (extension.size() > 16U) extension = ".bin";
            return "image" + extension;
        }

        std::string ImageContentType(const std::filesystem::path& path)
        {
            std::string extension{ path.extension().string() };
            for (char& character : extension)
                character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
            if (extension == ".png") return "image/png";
            if (extension == ".jpg" || extension == ".jpeg") return "image/jpeg";
            if (extension == ".webp") return "image/webp";
            if (extension == ".gif") return "image/gif";
            if (extension == ".bmp") return "image/bmp";
            if (extension == ".avif") return "image/avif";
            return "application/octet-stream";
        }

        bool IsSafeMultipartFieldName(std::string_view name)
        {
            return !name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char character)
            {
                return std::isalnum(character) || character == '_' || character == '-' || character == '.'
                    || character == '[' || character == ']';
            });
        }

        void AppendKcImageField(std::string& body, std::string_view boundary,
            std::string_view name, std::string_view value)
        {
            if (!IsSafeMultipartFieldName(name))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image edit field names must contain only letters, digits, underscore, dot, or brackets" });
            body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"")
                .append(name).append("\"\r\n\r\n").append(value).append("\r\n");
        }

        void AppendKcImageFile(std::string& body, std::string_view boundary, std::string_view field_name,
            const std::filesystem::path& path, std::string_view file_data)
        {
            body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"")
                .append(field_name).append("\"; filename=\"").append(ImageFilename(path))
                .append("\"\r\nContent-Type: ").append(ImageContentType(path)).append("\r\n\r\n")
                .append(file_data).append("\r\n");
        }

        std::string KcImagePrompt(const nlohmann::json& body, std::string_view operation)
        {
            if (!body.is_object() || !body.contains("prompt") || !body.at("prompt").is_string()
                || body.at("prompt").get_ref<const std::string&>().empty()
                || (body.contains("model") && !body.at("model").is_string())
                || (body.contains("size") && !body.at("size").is_string())
                || (body.contains("response_format") && body.at("response_format") != "b64_json"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp " + std::string{ operation }
                        + " requires a non-empty prompt; response_format must be b64_json" });
            }
            return body.at("prompt").get<std::string>();
        }
    }

    public_api::HttpResponseData CreateKcImageGeneration(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image generation HTTP executor is required" };
        const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
        const bool a1111_route{ cfg.llm.api_path == "/sdapi/v1/txt2img" };
        if (a1111_route)
        {
            if (!body.is_object() || (body.contains("prompt") && !body.at("prompt").is_string()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp A1111 txt2img request must be a JSON object with an optional string prompt" });
            }
        }
        else
        {
            KcImagePrompt(body, "image generation");
        }
        if (!a1111_route && body.contains("n") && !body.at("n").is_number_integer())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image generation n must be an integer" });

        const std::string_view api_path{ a1111_route ? "/sdapi/v1/txt2img"
            : cfg.llm.api_path == "/images/generations" ? "/images/generations" : "/v1/images/generations" };
        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, api_path, body.dump(), std::move(options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        return a1111_route ? DecodeKcA1111ImageResponse(response) : DecodeKcImageResponse(response);
    }

    std::vector<public_api::HttpResponseData> CreateVllmOmniImageGeneration(const Config& cfg,
        const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni image generation HTTP executor is required" };
        nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
        const public_api::HttpResponseData response{ executor(request) };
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
            const bool valid_zip{ content_type == "application/zip" && std::string_view{ response.body }.starts_with(kZipSignature) };
            if (!response.is_binary || response.body.empty() || (expected_count == 1U ? !valid_image : !valid_zip))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image file response must match output_format or be a ZIP archive matching requested n" });
            if (valid_image) return { public_api::HttpResponseData{ response.status_code, response.body, expected_content_type, true } };
            return { public_api::HttpResponseData{ response.status_code, response.body, "application/zip", true } };
        }

        if (response.is_binary || !IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image JSON response must use a JSON content type" });
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
                image_data = string_utils::Base64Decode(image.at("b64_json").get<std::string>());
            }
            catch (const std::exception&)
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

    std::string SegmentVllmOmniImage(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni image segmentation HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "vLLM-Omni image segmentation file reader is required" };
        nlohmann::json options = cfg.llm.api_options.empty()
            ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options);
        if (!options.is_object()
            || (options.contains("prompt") && !options.at("prompt").is_string())
            || (options.contains("model") && !options.at("model").is_string())
            || (options.contains("boxes") && (!options.at("boxes").is_array() || options.at("boxes").empty()
                || options.at("boxes").size() > 64U))
            || (options.contains("box_labels") && !options.at("box_labels").is_array())
            || (options.contains("score_threshold") && !options.at("score_threshold").is_number())
            || (options.contains("mask_threshold") && !options.at("mask_threshold").is_number())
            || (options.contains("mask_format") && !options.at("mask_format").is_string()))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image segmentation options have invalid documented field types" });
        const std::string prompt{ options.value("prompt", std::string{}) };
        if (prompt.empty() && (!options.contains("boxes") || options.at("boxes").empty()))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image segmentation requires a non-empty prompt or boxes" });
        const std::string mask_format{ options.value("mask_format", std::string{ "png" }) };
        if (mask_format != "png" && mask_format != "rle")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image segmentation mask_format must be png or rle" });
        for (const std::string_view field : { "score_threshold", "mask_threshold" })
            if (options.contains(field) && (!std::isfinite(options.at(field).get<double>())
                || options.at(field) < 0 || options.at(field) > 1))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image segmentation thresholds must be finite values from 0 to 1" });
        if (options.contains("boxes"))
            for (const nlohmann::json& box : options.at("boxes"))
                if (!box.is_array() || box.size() != 4U
                    || !std::all_of(box.begin(), box.end(), [](const nlohmann::json& value)
                        { return value.is_number() && std::isfinite(value.get<double>()); }))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni image segmentation boxes must be finite [x0,y0,x1,y1] arrays" });
        if (options.contains("box_labels"))
        {
            if (!options.contains("boxes") || options.at("box_labels").size() != options.at("boxes").size())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image segmentation box_labels must match boxes" });
            for (const nlohmann::json& label : options.at("box_labels"))
                if (!label.is_number_integer() || (label != 0 && label != 1))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni image segmentation box_labels must contain only 0 or 1" });
        }
        if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image segmentation requires exactly one --input-image" });
        if (!cfg.llm.model.empty()) options["model"] = cfg.llm.model;
        const std::filesystem::path image_path{ filesystem::StringToPathByConfig(cfg.llm.image_file, cfg) };
        const std::string image_data{ filesystem::ReadFileToString(image_path, std::ios::binary, reader) };
        if (image_data.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image segmentation input file must not be empty" });
        const std::string boundary{ "HermitBoundary" + GenerateUuidV4() };
        std::string multipart_body;
        AppendKcImageFile(multipart_body, boundary, "image", image_path, image_data);
        for (const auto& [field_name, value] : options.items())
        {
            if (value.is_null()) continue;
            AppendKcImageField(multipart_body, boundary, field_name,
                value.is_string() ? value.get_ref<const std::string&>() : value.dump());
        }
        multipart_body.append("--").append(boundary).append("--\r\n");
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/images/segmentations", std::move(multipart_body), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "multipart/form-data; boundary=" + boundary;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (response.is_binary || !IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image segmentation response must use a JSON content type" });
        const nlohmann::json result = nlohmann::json::parse(response.body);
        if (!result.is_object() || !result.contains("created") || !result.at("created").is_number_integer()
            || !result.contains("width") || !result.at("width").is_number_integer() || result.at("width") <= 0
            || !result.contains("height") || !result.at("height").is_number_integer() || result.at("height") <= 0
            || !result.contains("mask_format") || !result.at("mask_format").is_string()
            || result.at("mask_format") != mask_format || !result.contains("data") || !result.at("data").is_array())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image segmentation response requires created, positive dimensions, matching mask_format, and data" });
        for (const nlohmann::json& instance : result.at("data"))
        {
            if (!instance.is_object() || !instance.contains("score") || !instance.at("score").is_number()
                || !std::isfinite(instance.at("score").get<double>()) || instance.at("score") < 0 || instance.at("score") > 1
                || !instance.contains("box") || !instance.at("box").is_array() || instance.at("box").size() != 4U
                || !instance.contains("mask"))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image segmentation instances require score, four-value box, and mask" });
            for (const nlohmann::json& coordinate : instance.at("box"))
                if (!coordinate.is_number() || !std::isfinite(coordinate.get<double>()))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni image segmentation box coordinates must be finite numbers" });
            const auto& box{ instance.at("box") };
            if (box.at(0).get<double>() < 0 || box.at(1).get<double>() < 0
                || box.at(2).get<double>() > result.at("width").get<double>()
                || box.at(3).get<double>() > result.at("height").get<double>()
                || box.at(0).get<double>() > box.at(2).get<double>()
                || box.at(1).get<double>() > box.at(3).get<double>())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni segmentation boxes must be ordered coordinates within the image dimensions" });
            if (mask_format == "png")
            {
                if (!instance.at("mask").is_string())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni PNG segmentation masks must be base64 strings" });
                std::string mask;
                try { mask = string_utils::Base64Decode(instance.at("mask").get<std::string>()); }
                catch (...) { hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni segmentation mask must be valid base64" }); }
                if (!std::string_view{ mask }.starts_with(std::string_view{ "\x89PNG\r\n\x1a\n", 8 }))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni PNG segmentation mask must have a PNG signature" });
            }
            else
            {
                const auto& mask{ instance.at("mask") };
                if (!mask.is_object() || !mask.contains("size") || !mask.at("size").is_array()
                    || mask.at("size").size() != 2U || !mask.contains("counts") || !mask.at("counts").is_array()
                    || mask.at("size").at(0) != result.at("height") || mask.at("size").at(1) != result.at("width"))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni RLE segmentation masks require image-matched size and counts arrays" });
                std::uint64_t pixel_count{};
                for (const nlohmann::json& count : mask.at("counts"))
                {
                    if (!count.is_number_integer() || count < 0
                        || count.get<std::uint64_t>() > std::numeric_limits<std::uint64_t>::max() - pixel_count)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni RLE mask counts must be non-negative integers without overflow" });
                    pixel_count += count.get<std::uint64_t>();
                }
                const std::uint64_t width{ result.at("width").get<std::uint64_t>() };
                const std::uint64_t height{ result.at("height").get<std::uint64_t>() };
                if (height > 0U && width > std::numeric_limits<std::uint64_t>::max() / height)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni image dimensions exceed the supported RLE pixel count" });
                if (pixel_count != width * height)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni RLE mask counts must cover every image pixel" });
            }
        }
        return result.dump();
    }

    std::vector<public_api::HttpResponseData> EditVllmOmniImage(const Config& cfg,
        const public_api::HttpExecutor& executor, const public_api::HttpStreamExecutor& stream_executor,
        const filesystem::FileReader& reader, const public_api::HttpStreamHandler& text_handler)
    {
        if (!executor || !stream_executor) throw std::invalid_argument{ "vLLM-Omni image edit HTTP executors are required" };
        if (!reader) throw std::invalid_argument{ "vLLM-Omni image edit file reader is required" };
        nlohmann::json options = cfg.llm.api_options.empty()
            ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options);
        const auto IsStringOrStringArray = [](const nlohmann::json& value)
        {
            return value.is_string() || (value.is_array()
                && std::all_of(value.begin(), value.end(), [](const nlohmann::json& item) { return item.is_string(); }));
        };
        if (!options.is_object() || !options.contains("prompt") || !options.at("prompt").is_string()
            || options.at("prompt").get_ref<const std::string&>().empty()
            || (options.contains("model") && (!options.at("model").is_string() || options.at("model").get_ref<const std::string&>().empty()))
            || (options.contains("n") && (!options.at("n").is_number_integer() || options.at("n") < 1 || options.at("n") > 10))
            || (options.contains("size") && !options.at("size").is_string())
            || (options.contains("output_format") && !options.at("output_format").is_string())
            || (options.contains("output_compression") && (!options.at("output_compression").is_number_integer()
                || options.at("output_compression") < 0 || options.at("output_compression") > 100))
            || (options.contains("stream") && !options.at("stream").is_boolean())
            || (options.contains("response_format") && options.at("response_format") != "b64_json")
            || (options.contains("url") && !IsStringOrStringArray(options.at("url")))
            || (options.contains("reference_image") && !IsStringOrStringArray(options.at("reference_image")))
            || (options.contains("mask_image") && !IsStringOrStringArray(options.at("mask_image")))
            || (options.contains("negative_prompt") && !options.at("negative_prompt").is_string())
            || (options.contains("num_inference_steps") && !options.at("num_inference_steps").is_number_integer())
            || (options.contains("guidance_scale") && !options.at("guidance_scale").is_number())
            || (options.contains("true_cfg_scale") && !options.at("true_cfg_scale").is_number())
            || (options.contains("seed") && !options.at("seed").is_number_integer()))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit requires a prompt and valid documented field types; n must be 1 through 10" });
        for (const std::string_view field : { "guidance_scale", "true_cfg_scale" })
            if (options.contains(field) && !std::isfinite(options.at(field).get<double>()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image edit guidance parameters must be finite" });

        std::vector<std::filesystem::path> image_paths;
        if (!cfg.llm.image_file.empty()) image_paths.emplace_back(filesystem::StringToPathByConfig(cfg.llm.image_file, cfg));
        for (const std::string& path : cfg.llm.image_files)
            image_paths.emplace_back(filesystem::StringToPathByConfig(path, cfg));
        if (image_paths.empty() && !options.contains("url"))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit requires image file input or a url field" });
        if (!image_paths.empty() && options.contains("url"))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit accepts image files or url inputs, not both" });
        if (!image_paths.empty() && (options.contains("image") || options.contains("image[]")))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit image fields must be supplied with --input-image or --input-images" });
        if (!cfg.llm.image_mask_file.empty() && options.contains("mask_image"))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit mask must be supplied either as --input-mask or mask_image" });
        if (!cfg.llm.image_mask_file.empty())
        {
            options.erase("mask_image");
        }
        if (!cfg.llm.model.empty()) options["model"] = cfg.llm.model;
        std::string output_format{ options.value("output_format", std::string{ "png" }) };
        if (output_format == "jpg") output_format = "jpeg";
        if (output_format != "png" && output_format != "jpeg" && output_format != "webp")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit output_format must be png, jpg, jpeg, or webp" });
        const std::string content_type{ output_format == "jpeg" ? "image/jpeg" : "image/" + output_format };
        const auto DecodeImage = [&](const nlohmann::json& image, int status_code)
        {
            if (!image.is_object() || !image.contains("b64_json") || !image.at("b64_json").is_string()
                || image.at("b64_json").get_ref<const std::string&>().empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image edit response entries require non-empty b64_json" });
            std::string bytes;
            try { bytes = string_utils::Base64Decode(image.at("b64_json").get<std::string>()); }
            catch (...) { hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit response b64_json must be valid base64" }); }
            const std::string_view view{ bytes };
            const bool valid{ output_format == "png" ? view.starts_with(std::string_view{ "\x89PNG\r\n\x1a\n", 8 })
                : output_format == "jpeg" ? view.size() >= 3U && static_cast<unsigned char>(view[0]) == 0xffU
                    && static_cast<unsigned char>(view[1]) == 0xd8U && static_cast<unsigned char>(view[2]) == 0xffU
                : view.size() >= 12U && view.substr(0, 4) == "RIFF" && view.substr(8, 4) == "WEBP" };
            if (!valid) hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit response bytes must match output_format" });
            return public_api::HttpResponseData{ status_code, std::move(bytes), content_type, true };
        };

        const std::string boundary{ "HermitBoundary" + GenerateUuidV4() };
        std::string multipart_body;
        for (const std::filesystem::path& path : image_paths)
        {
            const std::string bytes{ filesystem::ReadFileToString(path, std::ios::binary, reader) };
            if (bytes.empty()) hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit input files must not be empty" });
            AppendKcImageFile(multipart_body, boundary, "image", path, bytes);
        }
        if (!cfg.llm.image_mask_file.empty())
        {
            const std::filesystem::path path{ filesystem::StringToPathByConfig(cfg.llm.image_mask_file, cfg) };
            const std::string bytes{ filesystem::ReadFileToString(path, std::ios::binary, reader) };
            if (bytes.empty()) hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit mask file must not be empty" });
            AppendKcImageFile(multipart_body, boundary, "mask_image", path, bytes);
        }
        for (const auto& [name, value] : options.items())
        {
            if (value.is_null()) continue;
            AppendKcImageField(multipart_body, boundary, name,
                value.is_string() ? value.get_ref<const std::string&>() : value.dump());
        }
        multipart_body.append("--").append(boundary).append("--\r\n");
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/images/edits", std::move(multipart_body), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "multipart/form-data; boundary=" + boundary;
        internal::AddApiHeaders(cfg, request);

        const std::size_t expected_count{ options.value("n", 1U) };
        if (!options.value("stream", false))
        {
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (response.is_binary || !IsJsonResponseContentType(response.content_type))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image edit response must use a JSON content type" });
            const nlohmann::json result = nlohmann::json::parse(response.body);
            if (!result.is_object() || !result.contains("created") || !result.at("created").is_number_integer()
                || !result.contains("data") || !result.at("data").is_array() || result.at("data").size() != expected_count)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image edit response requires created and exactly n data entries" });
            std::vector<public_api::HttpResponseData> images;
            for (const nlohmann::json& image : result.at("data")) images.push_back(DecodeImage(image, response.status_code));
            return images;
        }

        std::vector<public_api::HttpResponseData> images;
        std::string pending;
        std::string event_data;
        bool done{};
        bool saw_image{};
        const auto ProcessEvent = [&]()
        {
            if (event_data.empty()) return;
            std::string data{ std::move(event_data) };
            event_data.clear();
            if (data == "[DONE]") { done = true; return; }
            const nlohmann::json event = nlohmann::json::parse(data);
            if (!event.is_object()) hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit SSE data must be an object" });
            if (event.value("object", std::string{}) == "error")
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image edit stream reported an engine error" });
            const std::string type{ event.value("type", std::string{}) };
            if (event.value("object", std::string{}) != "image.edit.chunk")
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni image edit SSE event has an unsupported object" });
            if (type == "ar_delta")
            {
                if (saw_image || !event.contains("delta") || !event.at("delta").is_string())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni image edit ar_delta events require string delta before the image" });
                const std::string& delta{ event.at("delta").get_ref<const std::string&>() };
                if (text_handler && !text_handler(delta))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni image edit text output was interrupted" });
            }
            else if (type == "image")
            {
                if (saw_image || !event.contains("data") || !event.at("data").is_array()
                    || event.at("data").size() != expected_count)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni image edit final SSE event must contain exactly n images" });
                for (const nlohmann::json& image : event.at("data")) images.push_back(DecodeImage(image, 200));
                saw_image = true;
            }
            else hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit SSE event type must be ar_delta or image" });
        };
        const public_api::HttpStreamHandler stream_handler{ [&](std::string_view chunk)
        {
            if (done && !chunk.empty()) return false;
            pending.append(chunk);
            std::size_t newline{};
            while ((newline = pending.find('\n')) != std::string::npos)
            {
                std::string line{ pending.substr(0, newline) };
                pending.erase(0, newline + 1U);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) ProcessEvent();
                else if (line.starts_with("data:"))
                {
                    std::string_view value{ line };
                    value.remove_prefix(5U);
                    if (value.starts_with(' ')) value.remove_prefix(1U);
                    if (!event_data.empty()) event_data.push_back('\n');
                    event_data.append(value);
                }
            }
            return !done;
        } };
        const public_api::HttpStreamResponseData response{ stream_executor(request, stream_handler) };
        if (response.status_code < 200 || response.status_code >= 300)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit streaming request failed with HTTP status " + std::to_string(response.status_code) });
        std::string normalized_type{ response.content_type };
        std::transform(normalized_type.begin(), normalized_type.end(), normalized_type.begin(),
            [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
        if (normalized_type.find("text/event-stream") == std::string::npos)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit streaming response must use text/event-stream" });
        if (!pending.empty())
        {
            if (pending.starts_with("data:"))
            {
                std::string_view value{ pending };
                value.remove_prefix(5U);
                if (value.starts_with(' ')) value.remove_prefix(1U);
                event_data.append(value);
            }
        }
        ProcessEvent();
        if (!done || !saw_image || images.size() != expected_count)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit SSE response ended without final image and [DONE]" });
        return images;
    }

    public_api::HttpResponseData EditKcImage(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image edit HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "KoboldCpp image edit file reader is required" };

        const nlohmann::json options = nlohmann::json::parse(cfg.llm.api_options);
        const bool a1111_route{ cfg.llm.api_path == "/sdapi/v1/img2img" };
        if (a1111_route)
        {
            if (!options.is_object() || !options.contains("prompt") || !options.at("prompt").is_string()
                || options.at("prompt").get_ref<const std::string&>().empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp A1111 img2img request requires a JSON object with a non-empty string prompt" });
            }
            if (options.contains("init_images") || options.contains("mask"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp A1111 img2img init_images and mask must be supplied through image file options" });
            }
        }
        else
        {
            KcImagePrompt(options, "image edit");
        }
        if (options.contains("image") || options.contains("image[]") || options.contains("mask"))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image edit image and mask fields must be supplied as files" });
        }

        std::vector<std::filesystem::path> image_paths;
        if (!cfg.llm.image_file.empty())
            image_paths.emplace_back(filesystem::StringToPathByConfig(cfg.llm.image_file, cfg));
        for (const std::string& image_file : cfg.llm.image_files)
            image_paths.emplace_back(filesystem::StringToPathByConfig(image_file, cfg));
        if (image_paths.empty())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image edit requires at least one image file" });
        }

        const std::filesystem::path mask_path{ cfg.llm.image_mask_file.empty()
            ? std::filesystem::path{} : filesystem::StringToPathByConfig(cfg.llm.image_mask_file, cfg) };
        if (a1111_route)
        {
            nlohmann::json body = options;
            body["init_images"] = nlohmann::json::array();
            for (const std::filesystem::path& image_path : image_paths)
            {
                const std::string image_data{ filesystem::ReadFileToString(image_path, std::ios::binary, reader) };
                if (image_data.empty())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp A1111 img2img input files must not be empty" });
                body["init_images"].push_back(string_utils::Base64Encode(image_data));
            }
            if (!mask_path.empty())
            {
                const std::string mask_data{ filesystem::ReadFileToString(mask_path, std::ios::binary, reader) };
                if (mask_data.empty())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp A1111 img2img mask file must not be empty" });
                body["mask"] = string_utils::Base64Encode(mask_data);
            }
            public_api::HttpTransportOptions transport_options;
            transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/sdapi/v1/img2img", body.dump(), std::move(transport_options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return DecodeKcA1111ImageResponse(response);
        }
        const std::string boundary{ "HermitBoundary" + GenerateUuidV4() };
        std::string multipart_body;
        for (std::size_t index{}; index < image_paths.size(); ++index)
        {
            const std::string image_data{ filesystem::ReadFileToString(image_paths[index], std::ios::binary, reader) };
            if (image_data.empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image edit input files must not be empty" });
            AppendKcImageFile(multipart_body, boundary, "image", image_paths[index], image_data);
        }
        if (!mask_path.empty())
        {
            const std::string mask_data{ filesystem::ReadFileToString(mask_path, std::ios::binary, reader) };
            if (mask_data.empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image edit mask file must not be empty" });
            AppendKcImageFile(multipart_body, boundary, "mask", mask_path, mask_data);
        }
        for (const auto& [field_name, value] : options.items())
        {
            if (value.is_null()) continue;
            AppendKcImageField(multipart_body, boundary, field_name,
                value.is_string() ? value.get_ref<const std::string&>() : value.dump());
        }
        multipart_body.append("--").append(boundary).append("--\r\n");

        const std::string_view api_path{ cfg.llm.api_path == "/images/edits" ? "/images/edits" : "/v1/images/edits" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, api_path, std::move(multipart_body), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "multipart/form-data; boundary=" + boundary;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        return DecodeKcImageResponse(response);
    }

    std::string InterrogateKcImage(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image interrogation HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "KoboldCpp image interrogation file reader is required" };
        if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image interrogation requires exactly one image file and does not accept additional images or a mask" });

        const nlohmann::json options = cfg.llm.api_options.empty() ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options);
        if (!options.is_object() || options.size() > 1U
            || (options.contains("model") && (!options.at("model").is_string()
                || (options.at("model") != "clip" && options.at("model") != "deepdanbooru"))))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image interrogation accepts only model=clip or model=deepdanbooru" });
        }
        const std::string model{ options.value("model", "clip") };
        const std::filesystem::path image_path{ filesystem::StringToPathByConfig(cfg.llm.image_file, cfg) };
        const std::string image_data{ filesystem::ReadFileToString(image_path, std::ios::binary, reader) };
        if (image_data.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image interrogation input file must not be empty" });

        const nlohmann::json body{ { "image", string_utils::Base64Encode(image_data) }, { "model", model } };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/sdapi/v1/interrogate", body.dump(), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
        if (!response_json.is_object() || !response_json.contains("caption")
            || (!response_json.at("caption").is_string() && !response_json.at("caption").is_null()))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image interrogation response must contain a string or null caption" });
        }
        return response_json.at("caption").is_null() ? std::string{} : response_json.at("caption").get<std::string>();
    }

    std::string GetKcImageProgress(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image progress HTTP executor is required" };
        const nlohmann::json options = cfg.llm.api_options.empty() ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options);
        bool has_unknown_option{};
        if (options.is_object())
        {
            for (auto option = options.begin(); option != options.end(); ++option)
            {
                if (option.key() != "genkey" && option.key() != "skip_current_image") has_unknown_option = true;
            }
        }
        if (!options.is_object() || options.size() > 2U
            || has_unknown_option
            || (options.contains("genkey") && (!options.at("genkey").is_string()
                || options.at("genkey").get_ref<const std::string&>().empty()))
            || (options.contains("skip_current_image") && !options.at("skip_current_image").is_boolean()))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image progress accepts only a non-empty string genkey and boolean skip_current_image" });
        }

        boost::urls::url target;
        target.set_path("/sdapi/v1/progress");
        if (options.contains("genkey")) target.params().append({ "genkey", options.at("genkey").get<std::string>() });
        if (options.contains("skip_current_image"))
            target.params().append({ "skip_current_image", options.at("skip_current_image").get<bool>() ? "true" : "false" });
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
        if (!response_json.is_object() || !response_json.contains("progress") || !response_json.at("progress").is_number()
            || response_json.at("progress") < 0 || response_json.at("progress") > 1
            || !response_json.contains("eta_relative") || !response_json.at("eta_relative").is_number()
            || response_json.at("eta_relative") < 0 || !response_json.contains("state") || !response_json.at("state").is_object()
            || (response_json.contains("current_image") && !response_json.at("current_image").is_null()
                && !response_json.at("current_image").is_string())
            || (response_json.contains("textinfo") && !response_json.at("textinfo").is_null()
                && !response_json.at("textinfo").is_string()))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image progress response must contain progress, eta_relative, and state with valid optional image/text fields" });
        }
        return response_json.dump();
    }

    std::string GetKcImageResult(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp cached image result HTTP executor is required" };
        const nlohmann::json options = nlohmann::json::parse(cfg.llm.api_options);
        if (!options.is_object() || options.size() != 1U || !options.contains("genkey")
            || !options.at("genkey").is_string() || options.at("genkey").get_ref<const std::string&>().empty())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp cached image result requires exactly one non-empty string genkey" });
        }

        boost::urls::url target;
        target.set_path("/sdapi/v1/get_last.json");
        target.params().append({ "genkey", options.at("genkey").get<std::string>() });
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
        if (!response_json.is_object())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp cached image result response must be a JSON object" });
        }
        return response_json.dump();
    }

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
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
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

    std::vector<public_api::HttpResponseData> UpscaleKcImagesBatch(const Config& cfg,
        const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image batch upscale HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "KoboldCpp image batch upscale file reader is required" };
        if (!cfg.llm.image_mask_file.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image batch upscale does not accept an image mask" });

        std::vector<std::string> image_paths;
        if (!cfg.llm.image_file.empty()) image_paths.push_back(cfg.llm.image_file);
        image_paths.insert(image_paths.end(), cfg.llm.image_files.begin(), cfg.llm.image_files.end());
        if (image_paths.size() < 2U)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image batch upscale requires at least two image files" });

        const nlohmann::json options = cfg.llm.api_options.empty() ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options);
        if (!IsValidKcUpscaleOptions(options))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image batch upscale options must use documented A1111 field names and types; show_extras_results must be true" });

        nlohmann::json image_list = nlohmann::json::array();
        for (const std::string& input_path : image_paths)
        {
            const std::filesystem::path image_path{ filesystem::StringToPathByConfig(input_path, cfg) };
            const std::string image_data{ filesystem::ReadFileToString(image_path, std::ios::binary, reader) };
            if (image_data.empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image batch upscale input files must not be empty" });
            const std::size_t separator{ input_path.find_last_of("/\\") };
            const std::string name{ separator == std::string::npos ? input_path : input_path.substr(separator + 1U) };
            image_list.push_back({ {"name", name}, {"data", string_utils::Base64Encode(image_data)} });
        }

        nlohmann::json body = options ;
        body["imageList"] = std::move(image_list);
        body["show_extras_results"] = true;
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
            "/sdapi/v1/extra-batch-images", body.dump(), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
        if (!response_json.is_object() || !response_json.contains("images") || !response_json.at("images").is_array()
            || response_json.at("images").size() != image_paths.size()
            || !response_json.contains("html_info") || !response_json.at("html_info").is_string())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image batch upscale response must contain one image per input and string html_info" });
        }

        std::vector<public_api::HttpResponseData> images;
        images.reserve(response_json.at("images").size());
        for (const nlohmann::json& image : response_json.at("images"))
        {
            if (!image.is_string() || image.get_ref<const std::string&>().empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image batch upscale response images must be non-empty base64 strings" });
            const public_api::HttpResponseData single_image_response{ response.status_code,
                nlohmann::json{{"image", image}, {"html_info", response_json.at("html_info")}}.dump(),
                response.content_type, false };
            images.push_back(DecodeKcUpscaleResponse(single_image_response));
        }
        return images;
    }
    public_api::HttpResponseData UpscaleKcImage(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image upscale HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "KoboldCpp image upscale file reader is required" };
        if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image upscale requires exactly one image file and does not accept additional images or a mask" });

        const nlohmann::json options = cfg.llm.api_options.empty() ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options);
        if (!IsValidKcUpscaleOptions(options))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image upscale options must use documented A1111 field names and types; show_extras_results must be true" });

        const std::filesystem::path image_path{ filesystem::StringToPathByConfig(cfg.llm.image_file, cfg) };
        const std::string image_data{ filesystem::ReadFileToString(image_path, std::ios::binary, reader) };
        if (image_data.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image upscale input file must not be empty" });
        nlohmann::json body = options ;
        body["image"] = string_utils::Base64Encode(image_data);
        body["show_extras_results"] = true;

        const std::string_view target{ cfg.llm.api_path == "/sdapi/v1/extra-single-image"
            ? "/sdapi/v1/extra-single-image" : "/sdapi/v1/upscale" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        return DecodeKcUpscaleResponse(response);
    }
}
