#include <algorithm>
#include <cctype>
#include <chrono>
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
            return request;
        }

        public_api::HttpResponseData PerformVideoJobRequest(const Config& cfg,
            const public_api::HttpExecutor& executor, public_api::HttpMethod method, std::string target)
        {
            if (!executor) throw std::invalid_argument{ "vLLM-Omni video HTTP executor is required" };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
                cfg.backend_connection.port, std::move(target), {}, VideoTransportOptions(cfg)) };
            request.method = method;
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
}
