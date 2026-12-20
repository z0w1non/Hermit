#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
#include "stream_buffer_internal.hpp"

namespace hermit::llm
{
    using internal::IsJsonResponseContentType;
    std::string SegmentVllmOmniImage(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni image segmentation HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "vLLM-Omni image segmentation file reader is required" };
        nlohmann::json options = cfg.llm.api_options.empty()
            ? nlohmann::json::object() : llm::internal::ParseGenerationJson(cfg.llm.api_options);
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
        if (options.contains("image") || options.contains("image[]"))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image segmentation image must be supplied through --input-image" });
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
        internal::AppendKcImageFile(multipart_body, boundary, "image", image_path, image_data);
        for (const auto& [field_name, value] : options.items())
        {
            if (value.is_null()) continue;
            internal::AppendKcImageField(multipart_body, boundary, field_name,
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
        const nlohmann::json result = llm::internal::ParseResponseJson(response.body);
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
                const auto& encoded{ instance.at("mask").get_ref<const std::string&>() };
                if (!string_utils::IsBase64(encoded, 12U))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni segmentation mask must be valid base64" });
                const std::string mask{ string_utils::Base64Decode(std::string_view{ encoded }.substr(0, 12)) };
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
            ? nlohmann::json::object() : llm::internal::ParseGenerationJson(cfg.llm.api_options);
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

        if (options.contains("image") || options.contains("image[]"))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit image fields must be supplied with --input-image or --input-images" });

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
            try { bytes = string_utils::Base64Decode(image.at("b64_json").get_ref<const std::string&>()); }
            catch (const std::invalid_argument&) { hermit::ThrowException(CommandLineException{} << error_info::Description{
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
            internal::AppendKcImageFile(multipart_body, boundary, "image", path, bytes);
        }
        if (!cfg.llm.image_mask_file.empty())
        {
            const std::filesystem::path path{ filesystem::StringToPathByConfig(cfg.llm.image_mask_file, cfg) };
            const std::string bytes{ filesystem::ReadFileToString(path, std::ios::binary, reader) };
            if (bytes.empty()) hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit mask file must not be empty" });
            internal::AppendKcImageFile(multipart_body, boundary, "mask_image", path, bytes);
        }
        for (const auto& [name, value] : options.items())
        {
            if (value.is_null()) continue;
            internal::AppendKcImageField(multipart_body, boundary, name,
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
            const nlohmann::json result = llm::internal::ParseResponseJson(response.body);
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
        std::size_t scanned{};
        std::string event_data;
        bool done{};
        bool saw_image{};
        const auto ProcessEvent = [&]()
        {
            if (event_data.empty()) return;
            std::string data{ std::move(event_data) };
            event_data.clear();
            if (data == "[DONE]") { done = true; return; }
            const nlohmann::json event = internal::ParseStreamJson(data);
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
            return internal::FeedStreamLines(pending, chunk, [&]
            {
                internal::ConsumeStreamLines(pending, scanned, [&](std::string_view line)
                {
                    line.remove_suffix(1);
                    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
                    if (line.empty()) ProcessEvent();
                    else if (line.starts_with("data:"))
                    {
                        std::string_view value{ line };
                        value.remove_prefix(5U);
                        if (value.starts_with(' ')) value.remove_prefix(1U);
                        if (!event_data.empty()) internal::AppendStreamEvent(event_data, "\n");
                        internal::AppendStreamEvent(event_data, value);
                    }
                    return true;
                });
                return !done;
            });
        } };
        const public_api::HttpStreamResponseData response{ stream_executor(request, stream_handler) };
        if (response.status_code < 200 || response.status_code >= 300)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit streaming request failed with HTTP status " + std::to_string(response.status_code) });
        if (!internal::IsEventStreamContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit streaming response must use text/event-stream" });
        if (!pending.empty())
        {
            if (pending.starts_with("data:"))
            {
                std::string_view value{ pending };
                value.remove_prefix(5U);
                if (value.starts_with(' ')) value.remove_prefix(1U);
                internal::AppendStreamEvent(event_data, value);
            }
        }
        ProcessEvent();
        if (!done || !saw_image || images.size() != expected_count)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni image edit SSE response ended without final image and [DONE]" });
        return images;
    }
}
