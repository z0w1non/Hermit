#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_audio_internal.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit::llm
{
    using internal::AppendAudioField;
    using internal::AudioFilename;
    using internal::AudioMimeType;
    using internal::IsJsonResponseContentType;
    std::string ListKcSpeakers(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp speaker list HTTP executor is required" };
        const std::string& api_path{ cfg.llm.api_path };
        const bool openai_compatible{ api_path == "/v1/audio/voices" || api_path == "/audio/voices" };
        const bool xtts_compatible{ api_path == "/speakers_list" };
        const bool xtts_details{ api_path == "/speakers" };
        const std::string_view request_path{ openai_compatible || xtts_compatible || xtts_details
            ? std::string_view{ api_path } : std::string_view{ "/api/extra/speakers_list" } };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
            request_path, {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (!IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp speaker list response must use a JSON content type" });
        const nlohmann::json response_json = nlohmann::json::parse(response.body);
        if (xtts_details && (!response_json.is_array() || !std::all_of(response_json.begin(), response_json.end(),
            [](const nlohmann::json& speaker) { return speaker.is_object(); })))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp XTTS speaker details response must be an array of objects" });
        if (openai_compatible && (!response_json.is_object() || !response_json.contains("status")
            || !response_json.at("status").is_string() || response_json.at("status") != "ok"
            || !response_json.contains("voices")))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp OpenAI-compatible voice list response requires status 'ok' and a voices array" });
        const nlohmann::json& speakers{ openai_compatible ? response_json.at("voices") : response_json };
        if (!speakers.is_array() || (!xtts_details && !std::all_of(speakers.begin(), speakers.end(),
            [](const nlohmann::json& speaker) { return speaker.is_string(); }))
            )
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp speaker list response must contain an array of strings" });
        return response.body;
    }

    std::string ListVllmOmniVoices(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni voice list HTTP executor is required" };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty())
            transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/audio/voices", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (!IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni voice list response must use a JSON content type" });
        const nlohmann::json body = nlohmann::json::parse(response.body);
        const auto string_array = [](const nlohmann::json& value)
        {
            return value.is_array() && std::all_of(value.begin(), value.end(),
                [](const nlohmann::json& item) { return item.is_string(); });
        };
        if (!body.is_object() || !body.contains("voices") || !string_array(body.at("voices"))
            || !body.contains("uploaded_voices") || !body.at("uploaded_voices").is_array()
            || !std::all_of(body.at("uploaded_voices").begin(), body.at("uploaded_voices").end(),
                [](const nlohmann::json& voice)
                {
                    return voice.is_object() && voice.contains("name") && voice.at("name").is_string()
                        && voice.contains("consent") && voice.at("consent").is_string()
                        && voice.contains("created_at") && voice.at("created_at").is_number()
                        && voice.contains("file_size") && voice.at("file_size").is_number()
                        && voice.contains("mime_type") && voice.at("mime_type").is_string();
                }))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni voice list response must contain voices and uploaded_voices arrays" });
        return response.body;
    }

    namespace
    {
        static bool IsVllmVoiceName(std::string_view name)
        {
            if (name == "." || name == "..") return false;
            return !name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char character)
            {
                return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                    || (character >= '0' && character <= '9') || character == '_' || character == '-' || character == '.';
            });
        }

        static bool IsUploadedVllmVoice(const nlohmann::json& registry, std::string_view name)
        {
            return std::any_of(registry.at("uploaded_voices").begin(), registry.at("uploaded_voices").end(),
                [name](const nlohmann::json& voice)
                { return voice.at("name").get_ref<const std::string&>() == name; });
        }

        static public_api::HttpTransportOptions VllmVoiceTransportOptions(const Config& cfg)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty())
                options.authorization = "Bearer " + cfg.backend_connection.api_key;
            return options;
        }
    }

    std::string UploadVllmOmniVoice(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni voice upload HTTP executor is required" };
        if (!reader) throw std::invalid_argument{ "vLLM-Omni voice upload file reader is required" };
        if (!IsVllmVoiceName(cfg.vllm_omni_voice.name) || cfg.vllm_omni_voice.consent_record_id.empty() || cfg.llm.audio_file.empty())
            throw std::invalid_argument{ "voice upload requires --voice-name, --consent-record-id, and --input-audio; voice names may contain only ASCII letters, digits, dot, underscore, and hyphen" };

        const nlohmann::json registry = nlohmann::json::parse(ListVllmOmniVoices(cfg, executor));
        const bool already_uploaded{ IsUploadedVllmVoice(registry, cfg.vllm_omni_voice.name) };
        const bool collides_with_builtin{ std::any_of(registry.at("voices").begin(), registry.at("voices").end(),
            [&cfg](const nlohmann::json& voice) { return voice.get_ref<const std::string&>() == cfg.vllm_omni_voice.name; }) };
        if (already_uploaded && !cfg.vllm_omni_voice.replace_existing)
            throw std::invalid_argument{ "voice already exists; pass --replace-voice to overwrite it" };
        if (!already_uploaded && cfg.vllm_omni_voice.replace_existing)
            throw std::invalid_argument{ "--replace-voice requires an existing uploaded voice with the same name" };
        if (collides_with_builtin && !already_uploaded)
            throw std::invalid_argument{ "voice name conflicts with a built-in voice" };

        const std::filesystem::path audio_path{ filesystem::StringToPathByConfig(cfg.llm.audio_file, cfg) };
        std::string extension{ audio_path.extension().string() };
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
        { return static_cast<char>(std::tolower(character)); });
        if (extension != ".wav" && extension != ".mp3" && extension != ".flac" && extension != ".ogg"
            && extension != ".aac" && extension != ".webm" && extension != ".mp4" && extension != ".m4a")
            throw std::invalid_argument{ "voice audio must use a .wav, .mp3, .flac, .ogg, .aac, .webm, .mp4, or .m4a file" };
        const std::string audio{ filesystem::ReadFileToString(audio_path, std::ios::binary, reader) };
        constexpr std::size_t max_voice_audio_size{ 10U * 1024U * 1024U };
        if (audio.empty() || audio.size() > max_voice_audio_size)
            throw std::invalid_argument{ "voice audio must be non-empty and no larger than 10 MiB" };

        const std::string boundary{ "HermitBoundary" + GenerateUuidV4() };
        std::string body;
        std::string mime_type{ AudioMimeType(audio_path) };
        if (extension == ".aac") mime_type = "audio/aac";
        body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"audio_sample\"; filename=\"")
            .append(AudioFilename(audio_path)).append("\"\r\nContent-Type: ").append(mime_type)
            .append("\r\n\r\n").append(audio).append("\r\n");
        AppendAudioField(body, boundary, "name", cfg.vllm_omni_voice.name);
        AppendAudioField(body, boundary, "consent", cfg.vllm_omni_voice.consent_record_id);
        if (!cfg.vllm_omni_voice.reference_text.empty()) AppendAudioField(body, boundary, "ref_text", cfg.vllm_omni_voice.reference_text);
        if (!cfg.vllm_omni_voice.description.empty()) AppendAudioField(body, boundary, "speaker_description", cfg.vllm_omni_voice.description);
        body.append("--").append(boundary).append("--\r\n");

        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/audio/voices", {}, VllmVoiceTransportOptions(cfg)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "multipart/form-data; boundary=" + boundary;
        request.body = std::move(body);
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (!IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni voice upload response must use a JSON content type" });
        const nlohmann::json result = nlohmann::json::parse(response.body);
        if (!result.is_object() || !result.contains("success") || result.at("success") != true
            || !result.contains("voice") || !result.at("voice").is_object()
            || !result.at("voice").contains("name") || result.at("voice").at("name") != cfg.vllm_omni_voice.name)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni voice upload response must confirm success and return the requested voice name" });
        return response.body;
    }

    std::string DeleteVllmOmniVoice(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni voice deletion HTTP executor is required" };
        if (!IsVllmVoiceName(cfg.vllm_omni_voice.name))
            throw std::invalid_argument{ "voice deletion requires a --voice-name containing only ASCII letters, digits, dot, underscore, and hyphen" };
        const nlohmann::json registry = nlohmann::json::parse(ListVllmOmniVoices(cfg, executor));
        if (!IsUploadedVllmVoice(registry, cfg.vllm_omni_voice.name))
            throw std::invalid_argument{ "only an existing uploaded voice can be deleted" };

        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/audio/voices/" + cfg.vllm_omni_voice.name, {}, VllmVoiceTransportOptions(cfg)) };
        request.method = public_api::HttpMethod::kDelete;
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (!IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni voice deletion response must use a JSON content type" });
        const nlohmann::json result = nlohmann::json::parse(response.body);
        if (!result.is_object() || !result.contains("success") || result.at("success") != true)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni voice deletion response must confirm success" });
        return response.body;
    }
}
