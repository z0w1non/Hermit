#include <algorithm>
#include <chrono>
#include <cctype>
#include <filesystem>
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
    namespace
    {
        public_api::HttpResponseData DecodeKcImageResponse(const public_api::HttpResponseData& response)
        {
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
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

        public_api::HttpResponseData DecodeKcUpscaleResponse(const public_api::HttpResponseData& response)
        {
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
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
        const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
        KcImagePrompt(body, "image generation");
        if (body.contains("n") && !body.at("n").is_number_integer())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image generation n must be an integer" });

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
        return DecodeKcImageResponse(response);
    }

    public_api::HttpResponseData EditKcImage(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image edit HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "KoboldCpp image edit file reader is required" };

        const nlohmann::json options{ nlohmann::json::parse(cfg.llm.api_options) };
        KcImagePrompt(options, "image edit");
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
            cfg.llm.host, cfg.llm.port, api_path, std::move(multipart_body), std::move(transport_options)) };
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

        const nlohmann::json options{ cfg.llm.api_options.empty() ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options) };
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
            cfg.llm.host, cfg.llm.port, "/sdapi/v1/interrogate", body.dump(), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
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
        const nlohmann::json options{ cfg.llm.api_options.empty() ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options) };
        if (!options.is_object() || options.size() > 2U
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
            cfg.llm.host, cfg.llm.port, target.encoded_target(), {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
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

    std::string ListKcImageUpscalers(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp image upscaler list HTTP executor is required" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.llm.host, cfg.llm.port, "/sdapi/v1/upscalers", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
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

        const nlohmann::json options{ cfg.llm.api_options.empty() ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options) };
        if (!IsValidKcUpscaleOptions(options))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image batch upscale options must use documented A1111 field names and types; show_extras_results must be true" });

        nlohmann::json image_list{ nlohmann::json::array() };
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

        nlohmann::json body{ options };
        body["imageList"] = std::move(image_list);
        body["show_extras_results"] = true;
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.llm.host, cfg.llm.port,
            "/sdapi/v1/extra-batch-images", body.dump(), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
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

        const nlohmann::json options{ cfg.llm.api_options.empty() ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options) };
        if (!IsValidKcUpscaleOptions(options))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image upscale options must use documented A1111 field names and types; show_extras_results must be true" });

        const std::filesystem::path image_path{ filesystem::StringToPathByConfig(cfg.llm.image_file, cfg) };
        const std::string image_data{ filesystem::ReadFileToString(image_path, std::ios::binary, reader) };
        if (image_data.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image upscale input file must not be empty" });
        nlohmann::json body{ options };
        body["image"] = string_utils::Base64Encode(image_data);
        body["show_extras_results"] = true;

        const std::string_view target{ cfg.llm.api_path == "/sdapi/v1/extra-single-image"
            ? "/sdapi/v1/extra-single-image" : "/sdapi/v1/upscale" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.llm.host, cfg.llm.port, target, body.dump(), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        return DecodeKcUpscaleResponse(response);
    }
}
