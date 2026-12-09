#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <limits>
#include <map>
#include <set>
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
#include "llm_api.hpp"
#include "llm_video_types.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    namespace
    {
        bool IsVideoUploadField(std::string_view field)
        {
            return field == "input_reference" || field == "input_references" || field == "guide_files"
                || field == "control_reference" || field == "source_reference" || field == "mask_reference"
                || field == "source_video" || field == "source_audio" || field == "video_noise_mask"
                || field == "audio_noise_mask";
        }

        bool IsSafeVideoFieldName(std::string_view field)
        {
            return !field.empty() && std::all_of(field.begin(), field.end(), [](unsigned char character)
            {
                return std::isalnum(character) || character == '_' || character == '-' || character == '.'
                    || character == '[' || character == ']';
            });
        }

        std::string VideoFilename(const std::filesystem::path& path)
        {
            std::string filename{ path.filename().string() };
            for (char& character : filename)
                if (!(std::isalnum(static_cast<unsigned char>(character)) || character == '.' || character == '-'
                    || character == '_')) character = '_';
            if (filename.empty() || filename == "." || filename == "..") return "upload.bin";
            return filename;
        }

        std::string VideoUploadContentType(const std::filesystem::path& path, std::string_view field)
        {
            if (field == "frames" || field == "intrinsics") return "application/json";
            if (field == "video_noise_mask" || field == "audio_noise_mask") return "application/json";
            std::string extension{ path.extension().string() };
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (extension == ".mp4" || extension == ".m4v") return "video/mp4";
            if (extension == ".mov") return "video/quicktime";
            if (extension == ".mkv") return "video/x-matroska";
            if (extension == ".webm") return "video/webm";
            if (extension == ".png") return "image/png";
            if (extension == ".jpg" || extension == ".jpeg") return "image/jpeg";
            if (extension == ".webp") return "image/webp";
            if (extension == ".wav") return "audio/wav";
            if (extension == ".mp3") return "audio/mpeg";
            if (extension == ".flac") return "audio/flac";
            return "application/octet-stream";
        }

        void AppendVideoField(std::string& body, std::string_view boundary, std::string_view name,
            std::string_view value)
        {
            if (!IsSafeVideoFieldName(name))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video multipart field names contain unsupported characters" });
            body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"")
                .append(name).append("\"\r\n\r\n").append(value).append("\r\n");
        }

        void AppendVideoFile(std::string& body, std::string_view boundary, std::string_view field,
            const std::filesystem::path& path, std::string_view contents)
        {
            body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"")
                .append(field).append("\"; filename=\"").append(VideoFilename(path))
                .append("\"\r\nContent-Type: ").append(VideoUploadContentType(path, field)).append("\r\n\r\n")
                .append(contents).append("\r\n");
        }

        void ValidateVideoJob(const nlohmann::json& value, std::string_view description)
        {
            if (!value.is_object() || !value.contains("id") || !value.at("id").is_string()
                || value.at("id").get_ref<const std::string&>().empty()
                || !value.contains("status") || !value.at("status").is_string()
                || value.at("status").get_ref<const std::string&>().empty()
                || (value.contains("created_at") && !value.at("created_at").is_number_integer()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni " + std::string{ description } + " response requires a non-empty id and status" });
        }

        std::string VideoJobTarget(std::string_view video_id, bool content)
        {
            if (video_id.empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video job operations require a video ID" });
            boost::urls::url target;
            target.set_path("/");
            target.segments().push_back("v1");
            target.segments().push_back("videos");
            target.segments().push_back(video_id);
            if (content) target.segments().push_back("content");
            return std::string{ target.encoded_target() };
        }

        public_api::HttpTransportOptions VideoTransportOptions(const Config& cfg)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            return options;
        }

        public_api::HttpRequestData BuildVideoCreateRequest(const Config& cfg, const filesystem::FileReader& reader,
            std::string_view path)
        {
            if (!reader) throw std::invalid_argument{ "vLLM-Omni video file reader is required" };
            nlohmann::json fields = nlohmann::json::parse(cfg.llm.api_options);
            if (!fields.is_object() || !fields.contains("prompt") || !fields.at("prompt").is_string()
                || fields.at("prompt").get_ref<const std::string&>().empty()
                || (fields.contains("model") && (!fields.at("model").is_string()
                    || fields.at("model").get_ref<const std::string&>().empty())))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video generation requires a non-empty prompt and an optional non-empty model" });
            if (!cfg.llm.model.empty()) fields["model"] = cfg.llm.model;

            std::vector<std::pair<std::string, std::filesystem::path>> uploads;
            for (const std::string& specification : cfg.vllm_omni_video.upload_files)
            {
                const std::size_t separator{ specification.find('=') };
                if (separator == std::string::npos || separator == 0U || separator + 1U >= specification.size())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--video-upload values must use field=path" });
                const std::string field{ specification.substr(0, separator) };
                if (!IsVideoUploadField(field) || fields.contains(field))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--video-upload field must be a documented video file field and must not duplicate request-json" });
                uploads.emplace_back(field, filesystem::StringToPathByConfig(
                    std::string_view{ specification }.substr(separator + 1U), cfg));
            }
            for (const std::string_view field : { "input_reference", "input_references", "guide_files", "control_reference",
                "source_reference", "mask_reference", "source_video", "source_audio", "video_noise_mask", "audio_noise_mask" })
                if (fields.contains(field))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video file fields must be supplied with --video-upload" });

            const std::string boundary{ "HermitBoundary" + GenerateUuidV4() };
            std::string multipart_body;
            for (const auto& [name, value] : fields.items())
            {
                if (value.is_null()) continue;
                AppendVideoField(multipart_body, boundary, name,
                    value.is_string() ? value.get_ref<const std::string&>() : value.dump());
            }
            for (const auto& [field, file_path] : uploads)
            {
                const std::string data{ filesystem::ReadFileToString(file_path, std::ios::binary, reader) };
                if (data.empty())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video upload files must not be empty" });
                AppendVideoFile(multipart_body, boundary, field, file_path, data);
            }
            multipart_body.append("--").append(boundary).append("--\r\n");
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
                cfg.backend_connection.port, path, std::move(multipart_body), VideoTransportOptions(cfg)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "multipart/form-data; boundary=" + boundary;
            internal::AddApiHeaders(cfg, request);
            return request;
        }

        bool IsNonEmptyString(const nlohmann::json& value)
        {
            return value.is_string() && !value.get_ref<const std::string&>().empty();
        }

        nlohmann::json BuildVideoSegmentationOptions(const Config& cfg)
        {
            nlohmann::json fields = cfg.llm.api_options.empty()
                ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options);
            static const std::set<std::string> allowed_fields{ "prompt", "prompts", "mask_video", "model" };
            if (!fields.is_object())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation request options must be a JSON object" });
            for (const auto& [name, value] : fields.items())
            {
                if (!allowed_fields.contains(name))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video segmentation has an unsupported request field: " + name });
                if (name == "prompt" && !value.is_string())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video segmentation prompt must be a string" });
                if (name == "prompts" && (!value.is_array()
                    || !std::all_of(value.begin(), value.end(), IsNonEmptyString)))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video segmentation prompts must be an array of non-empty strings" });
                if (name == "mask_video" && !value.is_boolean())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video segmentation mask_video must be boolean" });
                if (name == "model" && !IsNonEmptyString(value))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video segmentation model must be a non-empty string" });
            }
            std::set<std::string> unique_prompts;
            if (fields.contains("prompt") && IsNonEmptyString(fields.at("prompt")))
                unique_prompts.insert(fields.at("prompt").get<std::string>());
            if (fields.contains("prompts"))
                for (const nlohmann::json& prompt : fields.at("prompts")) unique_prompts.insert(prompt.get<std::string>());
            if (unique_prompts.empty() || unique_prompts.size() > 16U)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation requires 1 to 16 distinct non-empty prompts" });
            if (!cfg.llm.model.empty()) fields["model"] = cfg.llm.model;
            return fields;
        }

        void ValidateVideoSegmentationResponse(const nlohmann::json& result, bool mask_video_requested)
        {
            if (!result.is_object() || !result.contains("created") || !result.at("created").is_number_integer()
                || !result.contains("model") || !IsNonEmptyString(result.at("model"))
                || !result.contains("width") || !result.at("width").is_number_integer() || result.at("width") <= 0
                || !result.contains("height") || !result.at("height").is_number_integer() || result.at("height") <= 0
                || !result.contains("num_frames") || !result.at("num_frames").is_number_integer()
                || result.at("num_frames") <= 0 || result.at("num_frames") > 2048
                || !result.contains("fps") || !result.at("fps").is_number()
                || !std::isfinite(result.at("fps").get<double>()) || result.at("fps") <= 0
                || !result.contains("objects") || !result.at("objects").is_array()
                || !result.contains("frames") || !result.at("frames").is_array())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation response requires valid model, dimensions, frame metadata, objects, and frames" });

            const std::uint64_t width{ result.at("width").get<std::uint64_t>() };
            const std::uint64_t height{ result.at("height").get<std::uint64_t>() };
            const std::uint64_t num_frames{ result.at("num_frames").get<std::uint64_t>() };
            if (height > std::numeric_limits<std::uint64_t>::max() / width
                || result.at("frames").size() != num_frames)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation dimensions and frame count are inconsistent" });
            const std::uint64_t pixel_count{ width * height };
            std::set<std::int64_t> object_ids;
            for (const nlohmann::json& object : result.at("objects"))
            {
                if (!object.is_object() || !object.contains("id") || !object.at("id").is_number_integer()
                    || object.at("id") < 0 || !IsNonEmptyString(object.value("prompt", nlohmann::json{}))
                    || !object.contains("mask_video")
                    || (!object.at("mask_video").is_null() && !object.at("mask_video").is_string()))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video segmentation objects require non-negative id, prompt, and optional mask_video" });
                const std::int64_t id{ object.at("id").get<std::int64_t>() };
                if (!object_ids.insert(id).second)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video segmentation object IDs must be unique" });
                if (mask_video_requested && !object.at("mask_video").is_string())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video segmentation mask_video request requires a mask video per object" });
                if (object.at("mask_video").is_string())
                {
                    std::string mask_video;
                    try { mask_video = string_utils::Base64Decode(object.at("mask_video").get<std::string>()); }
                    catch (...) { hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni segmentation mask_video must contain valid base64" }); }
                    if (mask_video.size() < 12U || std::string_view{ mask_video }.substr(4U, 4U) != "ftyp")
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni segmentation mask_video must decode to MP4 bytes" });
                }
            }

            std::vector<bool> frame_seen(static_cast<std::size_t>(num_frames));
            for (const nlohmann::json& frame : result.at("frames"))
            {
                if (!frame.is_object() || !frame.contains("frame_index") || !frame.at("frame_index").is_number_integer()
                    || frame.at("frame_index") < 0 || frame.at("frame_index") >= num_frames
                    || !frame.contains("instances") || !frame.at("instances").is_array())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni segmentation frames require a valid frame_index and instances array" });
                const std::size_t frame_index{ frame.at("frame_index").get<std::size_t>() };
                if (frame_seen[frame_index])
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni segmentation frame indices must be unique" });
                frame_seen[frame_index] = true;
                for (const nlohmann::json& instance : frame.at("instances"))
                {
                    if (!instance.is_object() || !instance.contains("id") || !instance.at("id").is_number_integer()
                        || instance.at("id") < 0 || !instance.contains("score") || !instance.at("score").is_number()
                        || !std::isfinite(instance.at("score").get<double>()) || instance.at("score") < 0 || instance.at("score") > 1
                        || !instance.contains("box") || !instance.at("box").is_array() || instance.at("box").size() != 4U
                        || !instance.contains("mask") || !instance.at("mask").is_object())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni segmentation instances require id, score, box, and RLE mask" });
                    const std::int64_t id{ instance.at("id").get<std::int64_t>() };
                    const nlohmann::json& box{ instance.at("box") };
                    if (!object_ids.contains(id)
                        || !std::all_of(box.begin(), box.end(), [](const nlohmann::json& coordinate)
                            { return coordinate.is_number() && std::isfinite(coordinate.get<double>()); })
                        || box.at(0).get<double>() < 0 || box.at(1).get<double>() < 0
                        || box.at(2).get<double>() > static_cast<double>(width)
                        || box.at(3).get<double>() > static_cast<double>(height)
                        || box.at(0).get<double>() > box.at(2).get<double>()
                        || box.at(1).get<double>() > box.at(3).get<double>())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni segmentation instance ID and box must match the video objects and dimensions" });
                    const nlohmann::json& mask{ instance.at("mask") };
                    if (!mask.contains("size") || !mask.at("size").is_array() || mask.at("size").size() != 2U
                        || mask.at("size").at(0) != result.at("height") || mask.at("size").at(1) != result.at("width")
                        || !mask.contains("counts") || !mask.at("counts").is_array())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni segmentation RLE mask size and counts must match the video frame" });
                    std::uint64_t covered_pixels{};
                    for (const nlohmann::json& count : mask.at("counts"))
                    {
                        if (!count.is_number_integer() || count < 0
                            || count.get<std::uint64_t>() > std::numeric_limits<std::uint64_t>::max() - covered_pixels)
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "vLLM-Omni segmentation RLE counts must be non-negative integers without overflow" });
                        covered_pixels += count.get<std::uint64_t>();
                    }
                    if (covered_pixels != pixel_count)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni segmentation RLE counts must cover every video frame pixel" });
                }
            }
        }

        nlohmann::json BuildVideoDepthOptions(const Config& cfg)
        {
            nlohmann::json fields = cfg.llm.api_options.empty()
                ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options);
            static const std::set<std::string> allowed_fields{
                "input_size", "max_res", "frame_stride", "colormap", "return_depth", "model" };
            if (!fields.is_object())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth request options must be a JSON object" });
            for (const auto& [name, value] : fields.items())
            {
                if (!allowed_fields.contains(name))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth has an unsupported request field: " + name });
                if (name == "input_size" && (!value.is_number_integer() || value < 14 || value > 1022
                    || value.get<std::int64_t>() % 14 != 0))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth input_size must be a multiple of 14 from 14 to 1022" });
                if (name == "max_res" && (!value.is_number_integer() || (value != -1 && value <= 0)))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth max_res must be a positive integer or -1" });
                if (name == "frame_stride" && (!value.is_number_integer() || value <= 0))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth frame_stride must be a positive integer" });
                if (name == "colormap" && (!value.is_string()
                    || (value != "grayscale" && value != "inferno")))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth colormap must be grayscale or inferno" });
                if (name == "return_depth" && !value.is_boolean())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth return_depth must be boolean" });
                if (name == "model" && !IsNonEmptyString(value))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth model must be a non-empty string" });
            }
            if (!cfg.llm.model.empty()) fields["model"] = cfg.llm.model;
            return fields;
        }

        bool IsFiniteJsonNumber(const nlohmann::json& value)
        {
            return value.is_number() && std::isfinite(value.get<double>());
        }

        void ValidateVideoDepthResponse(const nlohmann::json& result, bool depth_requested,
            const nlohmann::json& fields)
        {
            if (!result.is_object() || !result.contains("created") || !result.at("created").is_number_integer()
                || !result.contains("model") || !IsNonEmptyString(result.at("model"))
                || !result.contains("width") || !result.at("width").is_number_integer() || result.at("width") <= 0
                || !result.contains("height") || !result.at("height").is_number_integer() || result.at("height") <= 0
                || !result.contains("num_frames") || !result.at("num_frames").is_number_integer()
                || result.at("num_frames") <= 0 || result.at("num_frames") > 2048
                || !result.contains("fps") || (!result.at("fps").is_null() && !IsFiniteJsonNumber(result.at("fps")))
                || (!result.at("fps").is_null() && result.at("fps") <= 0)
                || !result.contains("metric") || !result.at("metric").is_boolean()
                || !result.contains("inverse") || !result.at("inverse").is_boolean()
                || !result.contains("depth_min") || !IsFiniteJsonNumber(result.at("depth_min"))
                || !result.contains("depth_max") || !IsFiniteJsonNumber(result.at("depth_max"))
                || result.at("depth_min") > result.at("depth_max")
                || !result.contains("video") || !IsNonEmptyString(result.at("video"))
                || !result.contains("depth")
                || (!result.at("depth").is_null() && !IsNonEmptyString(result.at("depth")))
                || (depth_requested && !IsNonEmptyString(result.at("depth")))
                || !result.contains("cameras") || (!result.at("cameras").is_null() && !result.at("cameras").is_object())
                || !result.contains("frame_indices") || !result.at("frame_indices").is_array())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth response has an invalid metadata or media field" });

            const std::size_t num_frames{ result.at("num_frames").get<std::size_t>() };
            const nlohmann::json& frame_indices{ result.at("frame_indices") };
            if (frame_indices.size() != num_frames)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth frame_indices must match num_frames" });
            std::int64_t previous_frame_index{ -1 };
            for (const nlohmann::json& frame_index : frame_indices)
            {
                if (!frame_index.is_number_integer() || frame_index < 0 || frame_index >= 2048
                    || frame_index.get<std::int64_t>() <= previous_frame_index)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth frame_indices must be strictly increasing input indices below 2048" });
                previous_frame_index = frame_index.get<std::int64_t>();
            }
            if (fields.contains("frame_stride"))
            {
                const std::uint64_t frame_stride{ fields.at("frame_stride").get<std::uint64_t>() };
                for (std::size_t index{}; index < frame_indices.size(); ++index)
                    if (index != 0U && (frame_stride > 2047U || index > 2047U / frame_stride))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video depth frame_indices do not match the requested frame_stride" });
                    else if (frame_indices.at(index).get<std::uint64_t>() != index * frame_stride)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video depth frame_indices do not match the requested frame_stride" });
            }

            if (result.at("cameras").is_object())
            {
                const nlohmann::json& cameras{ result.at("cameras") };
                if (!cameras.contains("convention") || !IsNonEmptyString(cameras.at("convention"))
                    || !cameras.contains("intrinsics") || !cameras.at("intrinsics").is_array()
                    || cameras.at("intrinsics").size() != num_frames
                    || !cameras.contains("extrinsics") || !cameras.at("extrinsics").is_array()
                    || cameras.at("extrinsics").size() != num_frames)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth cameras require a convention and one intrinsics/extrinsics matrix per frame" });
                for (std::size_t index{}; index < num_frames; ++index)
                {
                    const nlohmann::json& intrinsics{ cameras.at("intrinsics").at(index) };
                    const nlohmann::json& extrinsics{ cameras.at("extrinsics").at(index) };
                    if (!intrinsics.is_array() || intrinsics.size() != 3U
                        || !extrinsics.is_array() || extrinsics.size() != 3U)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video depth camera matrices must have three rows" });
                    for (const nlohmann::json& row : intrinsics)
                        if (!row.is_array() || row.size() != 3U
                            || !std::all_of(row.begin(), row.end(), IsFiniteJsonNumber))
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "vLLM-Omni video depth camera intrinsics must be finite 3x3 matrices" });
                    for (const nlohmann::json& row : extrinsics)
                        if (!row.is_array() || row.size() != 4U
                            || !std::all_of(row.begin(), row.end(), IsFiniteJsonNumber))
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "vLLM-Omni video depth camera extrinsics must be finite 3x4 matrices" });
                }
            }
        }

        std::string DecodeVideoMedia(const nlohmann::json& value, std::string_view operation,
            std::string_view label, bool npz_archive)
        {
            std::string bytes;
            try { bytes = string_utils::Base64Decode(value.get_ref<const std::string&>()); }
            catch (...) { hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni " + std::string{ operation } + " " + std::string{ label } + " must contain valid base64" }); }
            const bool valid_mp4{ !npz_archive && bytes.size() >= 12U && std::string_view{ bytes }.substr(4U, 4U) == "ftyp" };
            const bool valid_npz{ npz_archive && bytes.size() >= 4U && bytes[0] == 'P' && bytes[1] == 'K'
                && ((static_cast<unsigned char>(bytes[2]) == 3U && static_cast<unsigned char>(bytes[3]) == 4U)
                    || (static_cast<unsigned char>(bytes[2]) == 5U && static_cast<unsigned char>(bytes[3]) == 6U)
                    || (static_cast<unsigned char>(bytes[2]) == 7U && static_cast<unsigned char>(bytes[3]) == 8U)) };
            if (!valid_mp4 && !valid_npz)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni " + std::string{ operation } + " " + std::string{ label } + " does not have the expected "
                    + (npz_archive ? "NPZ/ZIP" : "MP4") + " signature" });
            return bytes;
        }

        using VideoBodyIds = std::map<std::int64_t, std::set<std::int64_t>>;

        bool IsFiniteArray(const nlohmann::json& value, std::size_t size)
        {
            return value.is_array() && value.size() == size
                && std::all_of(value.begin(), value.end(), IsFiniteJsonNumber);
        }

        bool IsFiniteMatrix(const nlohmann::json& value, std::size_t rows, std::size_t columns)
        {
            return value.is_array() && value.size() == rows
                && std::all_of(value.begin(), value.end(), [columns](const nlohmann::json& row)
                { return IsFiniteArray(row, columns); });
        }

        void ValidateVideoBodiesIntrinsics(const nlohmann::json& intrinsics, const VideoBodyIds& frame_ids)
        {
            const auto validate_matrix = [](const nlohmann::json& matrix)
            {
                if (!IsFiniteMatrix(matrix, 3U, 3U)) return false;
                const double fx{ matrix.at(0).at(0).get<double>() };
                const double fy{ matrix.at(1).at(1).get<double>() };
                const double cx{ matrix.at(0).at(2).get<double>() };
                const double cy{ matrix.at(1).at(2).get<double>() };
                return fx >= 1.0 && fx <= 1.0e7 && fy >= 1.0 && fy <= 1.0e7
                    && std::abs(cx) <= 1.0e7 && std::abs(cy) <= 1.0e7;
            };
            const bool single_matrix{ IsFiniteMatrix(intrinsics, 3U, 3U) };
            if (single_matrix)
            {
                if (!validate_matrix(intrinsics))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies intrinsics focal lengths and principal point are out of range" });
                return;
            }
            if (intrinsics.is_array())
            {
                if (intrinsics.empty())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies intrinsics array must not be empty" });
                const std::int64_t maximum_frame{ frame_ids.rbegin()->first };
                if (intrinsics.size() <= static_cast<std::size_t>(maximum_frame))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies intrinsics array must include every requested frame index" });
                for (const auto& [frame_index, ids] : frame_ids)
                {
                    (void)ids;
                    if (!validate_matrix(intrinsics.at(static_cast<std::size_t>(frame_index))))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video bodies intrinsics must contain a valid 3x3 matrix for each requested frame" });
                }
                return;
            }
            if (!intrinsics.is_object())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video bodies intrinsics must be one matrix, a per-frame matrix array, or an index-to-matrix object" });
            for (const auto& [frame_index, ids] : frame_ids)
            {
                (void)ids;
                const std::string key{ std::to_string(frame_index) };
                if (!intrinsics.contains(key) || !validate_matrix(intrinsics.at(key)))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies intrinsics object must provide a valid 3x3 matrix for each requested frame" });
            }
        }

        VideoBodyIds ValidateVideoBodiesFrames(const nlohmann::json& frames, bool return_vertices)
        {
            if (!frames.is_array() || frames.empty() || frames.size() > 2048U)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video bodies frames must be a non-empty array with at most 2048 frame entries" });
            VideoBodyIds frame_ids;
            std::size_t instance_count{};
            const std::size_t maximum_instances{ return_vertices ? 1024U : 4096U };
            for (const nlohmann::json& frame : frames)
            {
                if (!frame.is_object() || !frame.contains("frame_index") || !frame.at("frame_index").is_number_integer()
                    || frame.at("frame_index") < 0 || frame.at("frame_index") >= 2048
                    || !frame.contains("instances") || !frame.at("instances").is_array())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies frames require frame_index and instances" });
                const std::int64_t frame_index{ frame.at("frame_index").get<std::int64_t>() };
                auto [frame_iterator, inserted]{ frame_ids.emplace(frame_index, std::set<std::int64_t>{}) };
                if (!inserted)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies frame_index values must be unique" });
                for (const nlohmann::json& instance : frame.at("instances"))
                {
                    if (!instance.is_object() || !instance.contains("id") || !instance.at("id").is_number_integer()
                        || instance.at("id") < std::numeric_limits<std::int32_t>::min()
                        || instance.at("id") > std::numeric_limits<std::int32_t>::max()
                        || !instance.contains("box") || !IsFiniteArray(instance.at("box"), 4U))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video bodies instances require a 32-bit integer id and four finite box coordinates" });
                    const std::int64_t id{ instance.at("id").get<std::int64_t>() };
                    const nlohmann::json& box{ instance.at("box") };
                    if (box.at(0).get<double>() < 0 || box.at(1).get<double>() < 0
                        || box.at(0).get<double>() > box.at(2).get<double>()
                        || box.at(1).get<double>() > box.at(3).get<double>())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video bodies boxes must use non-negative top-left and ordered corners" });
                    if (!frame_iterator->second.insert(id).second)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video bodies instance IDs must be unique within each frame" });
                    if (instance.contains("mask"))
                    {
                        const nlohmann::json& mask{ instance.at("mask") };
                        if (!mask.is_object() || !mask.contains("size") || !mask.at("size").is_array()
                            || mask.at("size").size() != 2U || !mask.contains("counts") || !mask.at("counts").is_array())
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "vLLM-Omni video bodies mask must use COCO uncompressed RLE size and counts" });
                        std::uint64_t covered_pixels{};
                        for (const nlohmann::json& count : mask.at("counts"))
                        {
                            if (!count.is_number_integer() || count < 0
                                || count.get<std::uint64_t>() > std::numeric_limits<std::uint64_t>::max() - covered_pixels)
                                hermit::ThrowException(CommandLineException{} << error_info::Description{
                                    "vLLM-Omni video bodies RLE counts must be non-negative integers without overflow" });
                            covered_pixels += count.get<std::uint64_t>();
                        }
                    }
                    ++instance_count;
                    if (instance_count > maximum_instances)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            return_vertices
                                ? "vLLM-Omni video bodies requests with vertices allow at most 1024 instances"
                                : "vLLM-Omni video bodies allow at most 4096 instances" });
                }
            }
            return frame_ids;
        }

        void ValidateVideoBodiesResponse(const nlohmann::json& result, const VideoBodyIds& expected_frame_ids,
            const nlohmann::json& requested_frames, bool vertices_requested, std::string& vertices_data)
        {
            if (!result.is_object() || !result.contains("created") || !result.at("created").is_number_integer()
                || !result.contains("model") || !IsNonEmptyString(result.at("model"))
                || !result.contains("width") || !result.at("width").is_number_integer() || result.at("width") <= 0
                || !result.contains("height") || !result.at("height").is_number_integer() || result.at("height") <= 0
                || !result.contains("num_frames") || !result.at("num_frames").is_number_integer()
                || result.at("num_frames") <= 0 || result.at("num_frames") > 2048
                || !result.contains("fps") || (!result.at("fps").is_null() && !IsFiniteJsonNumber(result.at("fps")))
                || (!result.at("fps").is_null() && result.at("fps") <= 0)
                || !result.contains("keypoint_names") || !result.at("keypoint_names").is_array()
                || result.at("keypoint_names").size() != 70U
                || !std::all_of(result.at("keypoint_names").begin(), result.at("keypoint_names").end(), IsNonEmptyString)
                || !result.contains("skeleton") || !result.at("skeleton").is_array()
                || !result.contains("convention") || !IsNonEmptyString(result.at("convention"))
                || !result.contains("frames") || !result.at("frames").is_array()
                || result.at("frames").size() != expected_frame_ids.size()
                || !result.contains("vertices")
                || (!result.at("vertices").is_null() && !IsNonEmptyString(result.at("vertices")))
                || (vertices_requested && !IsNonEmptyString(result.at("vertices")))
                || (!vertices_requested && !result.at("vertices").is_null()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video bodies response has invalid metadata, keypoint or media fields" });

            const std::uint64_t width{ result.at("width").get<std::uint64_t>() };
            const std::uint64_t height{ result.at("height").get<std::uint64_t>() };
            if (height > std::numeric_limits<std::uint64_t>::max() / width)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video bodies response dimensions overflow" });
            const std::uint64_t pixel_count{ width * height };
            for (const nlohmann::json& frame : requested_frames)
                for (const nlohmann::json& instance : frame.at("instances"))
                {
                    const nlohmann::json& box{ instance.at("box") };
                    if (box.at(2).get<double>() > static_cast<double>(width)
                        || box.at(3).get<double>() > static_cast<double>(height))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video bodies request boxes must fit the returned frame dimensions" });
                    if (!instance.contains("mask")) continue;
                    const nlohmann::json& mask{ instance.at("mask") };
                    if (!mask.at("size").at(0).is_number_integer() || mask.at("size").at(0) != height
                        || !mask.at("size").at(1).is_number_integer() || mask.at("size").at(1) != width)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video bodies mask dimensions must match the returned video frame" });
                    std::uint64_t covered_pixels{};
                    for (const nlohmann::json& count : mask.at("counts"))
                    {
                        if (count.get<std::uint64_t>() > std::numeric_limits<std::uint64_t>::max() - covered_pixels)
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "vLLM-Omni video bodies RLE counts overflow" });
                        covered_pixels += count.get<std::uint64_t>();
                    }
                    if (covered_pixels != pixel_count)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video bodies RLE counts must cover every video frame pixel" });
                }
            for (const nlohmann::json& edge : result.at("skeleton"))
                if (!edge.is_array() || edge.size() != 2U
                    || !std::all_of(edge.begin(), edge.end(), [](const nlohmann::json& point)
                        { return point.is_number_integer() && point >= 0 && point < 70; }))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies skeleton edges must reference keypoint indices 0 through 69" });

            std::set<std::int64_t> seen_frames;
            for (const nlohmann::json& frame : result.at("frames"))
            {
                if (!frame.is_object() || !frame.contains("frame_index") || !frame.at("frame_index").is_number_integer()
                    || frame.at("frame_index") < 0 || frame.at("frame_index") >= 2048
                    || !frame.contains("bodies") || !frame.at("bodies").is_array())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies response frames require a valid index and bodies array" });
                const std::int64_t frame_index{ frame.at("frame_index").get<std::int64_t>() };
                const auto expected{ expected_frame_ids.find(frame_index) };
                if (expected == expected_frame_ids.end() || !seen_frames.insert(frame_index).second
                    || frame_index >= result.at("num_frames").get<std::int64_t>()
                    || frame.at("bodies").size() != expected->second.size())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies response must include exactly the requested frames and instances" });
                std::set<std::int64_t> seen_ids;
                for (const nlohmann::json& body : frame.at("bodies"))
                {
                    if (!body.is_object() || !body.contains("id") || !body.at("id").is_number_integer()
                        || body.at("id") < std::numeric_limits<std::int32_t>::min()
                        || body.at("id") > std::numeric_limits<std::int32_t>::max()
                        || !body.contains("box") || !IsFiniteArray(body.at("box"), 4U)
                        || !body.contains("focal_length") || !IsFiniteJsonNumber(body.at("focal_length"))
                        || body.at("focal_length") <= 0
                        || !body.contains("camera_translation") || !IsFiniteArray(body.at("camera_translation"), 3U)
                        || !body.contains("keypoints_3d") || !IsFiniteMatrix(body.at("keypoints_3d"), 70U, 3U)
                        || !body.contains("keypoints_2d") || !IsFiniteMatrix(body.at("keypoints_2d"), 70U, 2U)
                        || !body.contains("global_rotation") || !IsFiniteArray(body.at("global_rotation"), 3U)
                        || !body.contains("body_pose") || !IsFiniteArray(body.at("body_pose"), 133U)
                        || !body.contains("hand_pose") || !IsFiniteArray(body.at("hand_pose"), 108U)
                        || !body.contains("shape") || !IsFiniteArray(body.at("shape"), 45U)
                        || !body.contains("scale") || !IsFiniteArray(body.at("scale"), 28U))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video bodies entries require finite keypoint, camera and MHR rig arrays" });
                    const std::int64_t id{ body.at("id").get<std::int64_t>() };
                    if (!expected->second.contains(id) || !seen_ids.insert(id).second)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video bodies response IDs must match requested frame instances" });
                    const nlohmann::json& box{ body.at("box") };
                    if (box.at(0).get<double>() < 0 || box.at(1).get<double>() < 0
                        || box.at(2).get<double>() < box.at(0).get<double>()
                        || box.at(3).get<double>() < box.at(1).get<double>()
                        || box.at(2).get<double>() > static_cast<double>(width)
                        || box.at(3).get<double>() > static_cast<double>(height))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video bodies response boxes must be ordered and inside the returned frame" });
                }
            }
            if (vertices_requested)
                vertices_data = DecodeVideoMedia(result.at("vertices"), "video bodies", "vertices", true);
        }

        struct VideoBodiesOptions
        {
            nlohmann::json fields;
            VideoBodyIds frame_ids;
            std::filesystem::path frames_path;
            std::filesystem::path intrinsics_path;
            std::string frames_data;
            std::string intrinsics_data;
            bool frames_are_file{};
            bool intrinsics_are_file{};
            bool return_vertices{};
        };

        VideoBodiesOptions BuildVideoBodiesOptions(const Config& cfg, const filesystem::FileReader& reader)
        {
            VideoBodiesOptions options;
            options.fields = cfg.llm.api_options.empty()
                ? nlohmann::json::object() : nlohmann::json::parse(cfg.llm.api_options);
            static const std::set<std::string> allowed_fields{
                "frames", "intrinsics", "use_masks", "return_vertices", "model" };
            if (!options.fields.is_object())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video bodies request options must be a JSON object" });
            for (const auto& [name, value] : options.fields.items())
            {
                if (!allowed_fields.contains(name))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies has an unsupported request field: " + name });
                if (name == "use_masks" && !value.is_boolean())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies use_masks must be boolean" });
                if (name == "return_vertices" && !value.is_boolean())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies return_vertices must be boolean" });
                if (name == "model" && !IsNonEmptyString(value))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies model must be a non-empty string" });
            }
            if (cfg.vllm_omni_video.frames_file.empty())
            {
                if (!options.fields.contains("frames"))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies requires frames in --request-json or --video-frames-file" });
                if (options.fields.at("frames").dump().size() > 1024U * 1024U)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies inline frames are limited to 1 MiB; use --video-frames-file" });
            }
            else
            {
                if (options.fields.contains("frames"))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies must not combine request-json frames with --video-frames-file" });
                options.frames_path = filesystem::StringToPathByConfig(cfg.vllm_omni_video.frames_file, cfg);
                options.frames_data = filesystem::ReadFileToString(options.frames_path, std::ios::binary, reader);
                if (options.frames_data.empty() || options.frames_data.size() > 32U * 1024U * 1024U)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies frames file must be non-empty and no larger than 32 MiB" });
                options.fields["frames"] = nlohmann::json::parse(options.frames_data);
                options.frames_are_file = true;
            }
            if (!cfg.vllm_omni_video.intrinsics_file.empty())
            {
                if (options.fields.contains("intrinsics"))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies must not combine request-json intrinsics with --video-intrinsics-file" });
                options.intrinsics_path = filesystem::StringToPathByConfig(cfg.vllm_omni_video.intrinsics_file, cfg);
                options.intrinsics_data = filesystem::ReadFileToString(options.intrinsics_path, std::ios::binary, reader);
                if (options.intrinsics_data.empty() || options.intrinsics_data.size() > 32U * 1024U * 1024U)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video bodies intrinsics file must be non-empty and no larger than 32 MiB" });
                options.fields["intrinsics"] = nlohmann::json::parse(options.intrinsics_data);
                options.intrinsics_are_file = true;
            }
            else if (options.fields.contains("intrinsics") && options.fields.at("intrinsics").dump().size() > 1024U * 1024U)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video bodies inline intrinsics are limited to 1 MiB; use --video-intrinsics-file" });

            if (!cfg.llm.model.empty()) options.fields["model"] = cfg.llm.model;
            options.return_vertices = options.fields.value("return_vertices", false);
            if (options.return_vertices && cfg.llm.output_file.empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video bodies requires --output-file when return_vertices is true" });
            options.frame_ids = ValidateVideoBodiesFrames(options.fields.at("frames"), options.return_vertices);
            if (options.fields.contains("intrinsics"))
                ValidateVideoBodiesIntrinsics(options.fields.at("intrinsics"), options.frame_ids);
            return options;
        }

        public_api::HttpResponseData PerformVideoJobRequest(const Config& cfg,
            const public_api::HttpExecutor& executor, public_api::HttpMethod method, std::string target)
        {
            if (!executor) throw std::invalid_argument{ "vLLM-Omni video HTTP executor is required" };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
                cfg.backend_connection.port, std::move(target), {}, VideoTransportOptions(cfg)) };
            request.method = method;
            internal::AddApiHeaders(cfg, request);
            return executor(request);
        }
    }

    std::string CreateVllmOmniVideo(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni video HTTP executor is required" };
        const public_api::HttpResponseData response{ executor(BuildVideoCreateRequest(cfg, reader, "/v1/videos")) };
        public_api::EnsureSuccess(response);
        if (response.is_binary || !internal::IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video create response must use a JSON content type" });
        const nlohmann::json result = nlohmann::json::parse(response.body);
        ValidateVideoJob(result, "video create");
        return result.dump();
    }

    public_api::HttpResponseData CreateSyncVllmOmniVideo(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni video HTTP executor is required" };
        const public_api::HttpResponseData response{ executor(BuildVideoCreateRequest(cfg, reader, "/v1/videos/sync")) };
        public_api::EnsureSuccess(response);
        const std::string_view bytes{ response.body };
        if (!response.is_binary || response.content_type != "video/mp4" || bytes.size() < 12U
            || bytes.substr(4U, 4U) != "ftyp")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni synchronous video response must be MP4 video bytes" });
        return response;
    }

    std::string ListVllmOmniVideos(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        const public_api::HttpResponseData response{ PerformVideoJobRequest(cfg, executor,
            public_api::HttpMethod::kGet, "/v1/videos") };
        public_api::EnsureSuccess(response);
        if (response.is_binary || !internal::IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video list response must use a JSON content type" });
        const nlohmann::json result = nlohmann::json::parse(response.body);
        const nlohmann::json* jobs{ &result };
        if (result.is_object() && result.contains("data")) jobs = &result.at("data");
        if (!jobs->is_array())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video list response must be an array or contain a data array" });
        for (const nlohmann::json& job : *jobs) ValidateVideoJob(job, "video list item");
        return result.dump();
    }

    std::string GetVllmOmniVideo(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        const public_api::HttpResponseData response{ PerformVideoJobRequest(cfg, executor,
            public_api::HttpMethod::kGet, VideoJobTarget(cfg.vllm_omni_video.video_id, false)) };
        public_api::EnsureSuccess(response);
        if (response.is_binary || !internal::IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video status response must use a JSON content type" });
        const nlohmann::json result = nlohmann::json::parse(response.body);
        ValidateVideoJob(result, "video status");
        return result.dump();
    }

    public_api::HttpResponseData DownloadVllmOmniVideo(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        const std::string_view variant{ cfg.vllm_omni_video.content_variant };
        if (variant != "video" && variant != "lidar")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video content variant must be video or lidar" });
        boost::urls::url target{ VideoJobTarget(cfg.vllm_omni_video.video_id, true) };
        if (variant == "lidar") target.params().set("variant", variant);
        const public_api::HttpResponseData response{ PerformVideoJobRequest(cfg, executor,
            public_api::HttpMethod::kGet, std::string{ target.encoded_target() }) };
        public_api::EnsureSuccess(response);
        const std::string_view bytes{ response.body };
        constexpr std::string_view kZipSignature{ "PK\x03\x04", 4 };
        if (!response.is_binary || bytes.empty()
            || (variant == "video" && (response.content_type != "video/mp4" || bytes.size() < 12U
                || bytes.substr(4U, 4U) != "ftyp"))
            || (variant == "lidar" && !bytes.starts_with(kZipSignature)))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                variant == "video" ? "vLLM-Omni video content must be MP4 bytes"
                    : "vLLM-Omni LiDAR content must be an NPZ/ZIP archive" });
        return response;
    }

    std::string DeleteVllmOmniVideo(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        const public_api::HttpResponseData response{ PerformVideoJobRequest(cfg, executor,
            public_api::HttpMethod::kDelete, VideoJobTarget(cfg.vllm_omni_video.video_id, false)) };
        public_api::EnsureSuccess(response);
        if (response.body.empty()) return {};
        if (response.is_binary || !internal::IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video delete response must use JSON when the server returns a body" });
        const nlohmann::json result = nlohmann::json::parse(response.body);
        if (!result.is_object())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video delete response must be a JSON object" });
        return result.dump();
    }

    std::string SegmentVllmOmniVideo(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni video segmentation HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "vLLM-Omni video segmentation file reader is required" };
        if (cfg.llm.video_file.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video segmentation requires --input-video" });
        nlohmann::json fields = BuildVideoSegmentationOptions(cfg);
        const bool mask_video_requested{ fields.value("mask_video", false) };
        const std::filesystem::path video_path{ filesystem::StringToPathByConfig(cfg.llm.video_file, cfg) };
        const std::string video_data{ filesystem::ReadFileToString(video_path, std::ios::binary, reader) };
        constexpr std::size_t kMaximumVideoBytes{ 512U * 1024U * 1024U };
        if (video_data.empty() || video_data.size() > kMaximumVideoBytes)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni segmentation video must be non-empty and no larger than 512 MiB" });

        const std::string boundary{ "HermitBoundary" + GenerateUuidV4() };
        std::string multipart_body;
        AppendVideoFile(multipart_body, boundary, "video", video_path, video_data);
        for (const auto& [name, value] : fields.items())
        {
            if (value.is_null()) continue;
            AppendVideoField(multipart_body, boundary, name,
                value.is_string() ? value.get_ref<const std::string&>() : value.dump());
        }
        multipart_body.append("--").append(boundary).append("--\r\n");
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/videos/segmentations", std::move(multipart_body), VideoTransportOptions(cfg)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "multipart/form-data; boundary=" + boundary;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (response.is_binary || !internal::IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video segmentation response must use a JSON content type" });
        const nlohmann::json result = nlohmann::json::parse(response.body);
        ValidateVideoSegmentationResponse(result, mask_video_requested);
        return result.dump();
    }

    VllmOmniVideoDepthResult EstimateVllmOmniVideoDepth(const Config& cfg,
        const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni video depth HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "vLLM-Omni video depth file reader is required" };
        if (cfg.llm.video_file.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video depth requires --input-video" });
        nlohmann::json fields = BuildVideoDepthOptions(cfg);
        const bool depth_requested{ fields.value("return_depth", false) };
        const std::filesystem::path video_path{ filesystem::StringToPathByConfig(cfg.llm.video_file, cfg) };
        const std::string video_data{ filesystem::ReadFileToString(video_path, std::ios::binary, reader) };
        constexpr std::size_t kMaximumVideoBytes{ 512U * 1024U * 1024U };
        if (video_data.empty() || video_data.size() > kMaximumVideoBytes)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video depth input must be non-empty and no larger than 512 MiB" });

        const std::string boundary{ "HermitBoundary" + GenerateUuidV4() };
        std::string multipart_body;
        AppendVideoFile(multipart_body, boundary, "video", video_path, video_data);
        for (const auto& [name, value] : fields.items())
        {
            if (value.is_null()) continue;
            AppendVideoField(multipart_body, boundary, name,
                value.is_string() ? value.get_ref<const std::string&>() : value.dump());
        }
        multipart_body.append("--").append(boundary).append("--\r\n");
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/videos/depth", std::move(multipart_body), VideoTransportOptions(cfg)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "multipart/form-data; boundary=" + boundary;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (response.is_binary || !internal::IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video depth response must use a JSON content type" });
        nlohmann::json result = nlohmann::json::parse(response.body);
        ValidateVideoDepthResponse(result, depth_requested, fields);
        VllmOmniVideoDepthResult depth_result;
        depth_result.video_data = DecodeVideoMedia(result.at("video"), "video depth", "video", false);
        if (result.at("depth").is_string())
            depth_result.depth_data = DecodeVideoMedia(result.at("depth"), "video depth", "depth", true);
        result.erase("video");
        result.erase("depth");
        depth_result.metadata = std::move(result);
        return depth_result;
    }

    VllmOmniVideoBodiesResult EstimateVllmOmniVideoBodies(const Config& cfg,
        const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni video bodies HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "vLLM-Omni video bodies file reader is required" };
        if (cfg.llm.video_file.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video bodies requires --input-video" });
        VideoBodiesOptions options{ BuildVideoBodiesOptions(cfg, reader) };
        const std::filesystem::path video_path{ filesystem::StringToPathByConfig(cfg.llm.video_file, cfg) };
        const std::string video_data{ filesystem::ReadFileToString(video_path, std::ios::binary, reader) };
        constexpr std::size_t kMaximumVideoBytes{ 512U * 1024U * 1024U };
        if (video_data.empty() || video_data.size() > kMaximumVideoBytes)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video bodies input must be non-empty and no larger than 512 MiB" });

        const std::string boundary{ "HermitBoundary" + GenerateUuidV4() };
        std::string multipart_body;
        AppendVideoFile(multipart_body, boundary, "video", video_path, video_data);
        for (const auto& [name, value] : options.fields.items())
        {
            if (name == "frames" || name == "intrinsics" || value.is_null()) continue;
            AppendVideoField(multipart_body, boundary, name,
                value.is_string() ? value.get_ref<const std::string&>() : value.dump());
        }
        if (options.frames_are_file)
            AppendVideoFile(multipart_body, boundary, "frames", options.frames_path, options.frames_data);
        else AppendVideoField(multipart_body, boundary, "frames", options.fields.at("frames").dump());
        if (options.fields.contains("intrinsics"))
        {
            if (options.intrinsics_are_file)
                AppendVideoFile(multipart_body, boundary, "intrinsics", options.intrinsics_path, options.intrinsics_data);
            else AppendVideoField(multipart_body, boundary, "intrinsics", options.fields.at("intrinsics").dump());
        }
        multipart_body.append("--").append(boundary).append("--\r\n");
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/videos/bodies", std::move(multipart_body), VideoTransportOptions(cfg)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "multipart/form-data; boundary=" + boundary;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (response.is_binary || !internal::IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video bodies response must use a JSON content type" });
        nlohmann::json result = nlohmann::json::parse(response.body);
        VllmOmniVideoBodiesResult bodies_result;
        ValidateVideoBodiesResponse(result, options.frame_ids, options.fields.at("frames"),
            options.return_vertices, bodies_result.vertices_data);
        result.erase("vertices");
        bodies_result.metadata = std::move(result);
        return bodies_result;
    }
}
