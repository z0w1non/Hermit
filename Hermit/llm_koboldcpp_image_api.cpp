#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url/url.hpp>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "llm_image_multipart_internal.hpp"
#include "public_http_api.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    using internal::AppendKcImageField;
    using internal::AppendKcImageFile;
    namespace
    {
        public_api::HttpResponseData DecodeKcImageResponse(const public_api::HttpResponseData& response)
        {
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                image_data = string_utils::Base64Decode(response_json.at("data").front().at("b64_json").get_ref<const std::string&>());
            }
            catch (const std::invalid_argument&)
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
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                image_data = string_utils::Base64Decode(response_json.at("images").front().get_ref<const std::string&>());
            }
            catch (const std::invalid_argument&)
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

        public_api::HttpResponseData DecodeKcUpscaleImage(int status_code, const std::string& encoded_image)
        {
            std::string image_data;
            try
            {
                image_data = string_utils::Base64Decode(encoded_image);
            }
            catch (const std::invalid_argument&)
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
            return { status_code, std::move(image_data), std::move(content_type), true };
        }

        public_api::HttpResponseData DecodeKcUpscaleResponse(const public_api::HttpResponseData& response)
        {
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("image") || !response_json.at("image").is_string()
                || response_json.at("image").get_ref<const std::string&>().empty()
                || !response_json.contains("html_info") || !response_json.at("html_info").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp image upscale response must contain base64 image and string html_info" });
            }
            return DecodeKcUpscaleImage(response.status_code, response_json.at("image").get_ref<const std::string&>());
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
        const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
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

    public_api::HttpResponseData EditKcImage(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image edit HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "KoboldCpp image edit file reader is required" };

        const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options);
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

        const nlohmann::json options = cfg.llm.api_options.empty() ? nlohmann::json::object() : internal::ParseGenerationJson(cfg.llm.api_options);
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
        const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
        const nlohmann::json options = cfg.llm.api_options.empty() ? nlohmann::json::object() : internal::ParseGenerationJson(cfg.llm.api_options);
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
        const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
        const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options);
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
        const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
        if (!response_json.is_object())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp cached image result response must be a JSON object" });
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

        const nlohmann::json options = cfg.llm.api_options.empty() ? nlohmann::json::object() : internal::ParseGenerationJson(cfg.llm.api_options);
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
        const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
            images.push_back(DecodeKcUpscaleImage(response.status_code, image.get_ref<const std::string&>()));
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

        const nlohmann::json options = cfg.llm.api_options.empty() ? nlohmann::json::object() : internal::ParseGenerationJson(cfg.llm.api_options);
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
    }}
