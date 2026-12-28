#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_audio_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    using internal::AppendAudioField;
    using internal::AudioFilename;
    using internal::AudioMimeType;

    static bool IsSafeMultipartFieldName(std::string_view name)
    {
        return !name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char character)
        {
            return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                || (character >= '0' && character <= '9') || character == '_' || character == '-'
                || character == '[' || character == ']';
        });
    }

    std::string internal::AudioMimeType(const std::filesystem::path& path)
    {
        std::string extension{ path.extension().string() };
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
        {
            return static_cast<char>(std::tolower(character));
        });
        if (extension == ".wav") return "audio/wav";
        if (extension == ".mp3" || extension == ".mpga" || extension == ".mpeg") return "audio/mpeg";
        if (extension == ".m4a" || extension == ".mp4") return "audio/mp4";
        if (extension == ".flac") return "audio/flac";
        if (extension == ".ogg") return "audio/ogg";
        if (extension == ".webm") return "audio/webm";
        return "application/octet-stream";
    }

    std::string internal::AudioFilename(const std::filesystem::path& path)
    {
        std::string filename{ path.filename().string() };
        for (char& character : filename)
        {
            const unsigned char value{ static_cast<unsigned char>(character) };
            if (value < 0x20 || value >= 0x7f || character == '"' || character == '\\' || character == ';')
                character = '_';
        }
        if (filename.empty() || filename == ".") filename = "audio.bin";
        return filename;
    }

    void internal::AppendAudioField(std::string& body, std::string_view boundary,
        std::string_view name, std::string_view value)
    {
        if (!IsSafeMultipartFieldName(name))
            throw std::invalid_argument{ "audio form field name contains unsupported characters" };
        body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"")
            .append(name).append("\"\r\n\r\n").append(value).append("\r\n");
    }

    static public_api::HttpResponseData CreateOpenAiSpeech(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const bool ollama_backend,
        const public_api::HttpStreamHandler& handler)
    {
        nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
        const bool valid_input_length{ !ollama_backend || !body.is_object() || !body.contains("input")
            || !body.at("input").is_string()
            || std::count_if(body.at("input").get_ref<const std::string&>().begin(),
                body.at("input").get_ref<const std::string&>().end(), [](unsigned char character)
                {
                    return (character & 0xC0U) != 0x80U;
                }) <= 4096 };
        const bool valid_voice{ !body.is_object() || !body.contains("voice")
            || (body.at("voice").is_string() && !body.at("voice").get_ref<const std::string&>().empty())
            || (!ollama_backend && body.at("voice").is_object() && body.at("voice").contains("id")
                && body.at("voice").at("id").is_string() && !body.at("voice").at("id").get_ref<const std::string&>().empty()) };
        std::string response_format{ "wav" };
        if (body.is_object() && body.contains("response_format"))
        {
            response_format = body.at("response_format").is_string()
                ? body.at("response_format").get<std::string>() : std::string{};
        }
        const bool valid_stream_format{ !body.is_object() || !body.contains("stream_format")
            || (body.at("stream_format").is_string() && body.at("stream_format") == "audio") };
        if (!body.is_object() || !body.contains("input") || !body.at("input").is_string()
            || body.at("input").get_ref<const std::string&>().empty() || !valid_voice
            || (body.contains("model") && (!body.at("model").is_string() || body.at("model").get_ref<const std::string&>().empty()))
            || (ollama_backend && !body.contains("model") && cfg.llm.model.empty())
            || (body.contains("voice") && !body.at("voice").is_string() && !body.at("voice").is_object())
            || (body.contains("response_format") && !body.at("response_format").is_string())
            || (response_format != "wav" && response_format != "pcm") || !valid_stream_format
            || (body.contains("speed") && (!body.at("speed").is_number()
                || (ollama_backend && body.at("speed").get<double>() != 1.0)))
            || !valid_input_length
            || (body.contains("instructions") && (!body.at("instructions").is_string()
                || (ollama_backend && !body.at("instructions").get_ref<const std::string&>().empty()))))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                ollama_backend
                    ? "Ollama speech options require model and non-empty input of at most 4096 UTF-8 characters; voice must be a string; speed must be 1; response_format must be wav or pcm; stream_format must be audio when present"
                    : "llama.cpp speech options require non-empty string input; voice must be a name or {id:string}; response_format must be wav or pcm; stream_format must be audio when present" });
        }
        if (!cfg.llm.model.empty()) body["model"] = cfg.llm.model;

        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        const std::string target{ !ollama_backend && cfg.llm.api_path == "/audio/speech"
            ? "/audio/speech" : "/v1/audio/speech" };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        public_api::HttpResponseData response;
        if (body.value("stream_format", std::string{}) == "audio")
        {
            if (!stream_executor)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    (ollama_backend ? "Ollama" : "llama.cpp") + std::string{" streamed speech requires a stream executor"} });
            }
            std::string audio_data;
            bool cancelled{};
            const public_api::HttpStreamHandler audio_handler{ [&audio_data, &handler, &cancelled](std::string_view chunk)
            {
                audio_data.append(chunk);
                cancelled = handler && !handler(chunk);
                return !cancelled;
            } };
            public_api::HttpStreamResponseData stream_response{ stream_executor(request, audio_handler) };
            response = { stream_response.status_code, std::move(audio_data), std::move(stream_response.content_type), true,
                std::move(stream_response.headers) };
            if (cancelled) return response;
        }
        else
        {
            response = executor(request);
        }
        public_api::EnsureSuccess(response);
        std::string normalized_content_type{ response.content_type };
        std::transform(normalized_content_type.begin(), normalized_content_type.end(), normalized_content_type.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        const std::size_t media_type_end{ normalized_content_type.find(';') };
        if (media_type_end != std::string::npos) normalized_content_type.resize(media_type_end);
        const std::string expected_content_type{ response_format == "pcm" ? "audio/pcm" : "audio/wav" };
        const std::string_view audio{ response.body };
        const bool valid_audio{ response_format == "wav"
            ? audio.size() >= 12 && audio.starts_with("RIFF") && audio.substr(8, 4) == "WAVE"
            : !audio.empty() && audio.size() % 2 == 0 };
        if (normalized_content_type != expected_content_type || !valid_audio
            || (!response.is_binary && body.value("stream_format", std::string{}) != "audio"))
        {
            hermit::ThrowBackendResponse((ollama_backend ? "Ollama" : "llama.cpp")
                + std::string{" speech response must contain non-empty binary audio with the requested response_format content type"});
        }
        return response;
    }

    public_api::HttpResponseData CreateLlamaCppSpeech(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
    {
        return CreateOpenAiSpeech(cfg, executor, stream_executor, false, handler);
    }

    public_api::HttpResponseData CreateOllamaSpeech(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
    {
        return CreateOpenAiSpeech(cfg, executor, stream_executor, true, handler);
    }

    public_api::HttpResponseData CreateKcTts(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp TTS HTTP executor is required" };
        nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
        if (cfg.llm.api_path == "/voice/vits")
        {
            if (!body.is_object() || body.size() != 1 || !body.contains("text")
                || !body.at("text").is_string() || body.at("text").get_ref<const std::string&>().empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp legacy VITS requires only a non-empty text field" });
            boost::urls::url target{ "/voice/vits" };
            target.params().set("text", body.at("text").get_ref<const std::string&>());
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const auto response{ executor(request) };
            public_api::EnsureSuccess(response);
            std::string type{ response.content_type };
            std::transform(type.begin(), type.end(), type.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (const auto separator{ type.find(';') }; separator != std::string::npos) type.resize(separator);
            if (type != "audio/wav" || !response.is_binary || response.body.empty())
                hermit::ThrowBackendResponse("KoboldCpp legacy VITS response must contain binary WAV audio");
            return response;
        }
        const bool xtts_compatible{ cfg.llm.api_path == "/tts_to_audio" };
        const bool openai_compatible{ cfg.llm.api_path == "/v1/audio/speech"
            || cfg.llm.api_path == "/audio/speech" };
        const std::string_view text_field{ xtts_compatible ? "text" : "input" };
        const bool valid_input{ body.is_object() && body.contains(text_field) && body.at(text_field).is_string()
            && !body.at(text_field).get_ref<const std::string&>().empty()
            && (xtts_compatible ? !body.contains("input") : !body.contains("text")) };
        const bool valid_optional_fields{ body.is_object()
            && (!body.contains("voice") || body.at("voice").is_string())
            && (!body.contains("speaker_wav") || body.at("speaker_wav").is_string())
            && (!body.contains("speaker_json") || body.at("speaker_json").is_string())
            && (!body.contains("instructions") || body.at("instructions").is_string())
            && (!body.contains("language") || body.at("language").is_string())
            && (!body.contains("response_format") || (body.at("response_format").is_string()
                && (body.at("response_format") == "wav" || body.at("response_format") == "mp3")))
            && (!xtts_compatible || (!body.contains("use_mp3") && !body.contains("speaker_json")
                && !body.contains("instructions") && !body.contains("seed") && !body.contains("reference_text")))
            && (xtts_compatible || !body.contains("speaker_id"))
            && (!body.contains("use_mp3") || body.at("use_mp3").is_boolean())
            && (!body.contains("seed") || body.at("seed").is_number_integer())
            && (!body.contains("reference_text") || body.at("reference_text").is_string()) };
        if (!valid_input || !valid_optional_fields)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp TTS options require non-empty input and valid optional voice, language, format, seed, or reference fields" });
        }

        std::string response_format{ body.value("response_format", std::string{ "wav" }) };
        if (body.value("use_mp3", false)) response_format = "mp3";
        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!xtts_compatible && !cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        const std::string_view target{ xtts_compatible ? "/tts_to_audio"
            : openai_compatible ? std::string_view{ cfg.llm.api_path } : "/api/extra/tts" };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, target,
            body.dump(), std::move(options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        std::string normalized_content_type{ response.content_type };
        std::transform(normalized_content_type.begin(), normalized_content_type.end(), normalized_content_type.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        const std::size_t media_type_end{ normalized_content_type.find(';') };
        if (media_type_end != std::string::npos) normalized_content_type.resize(media_type_end);
        const std::string_view expected_content_type{ response_format == "mp3" ? "audio/mpeg" : "audio/wav" };
        if (normalized_content_type != expected_content_type || response.body.empty() || !response.is_binary)
        {
            hermit::ThrowBackendResponse("KoboldCpp TTS response must contain non-empty binary audio in the requested format");
        }
        return response;
    }


}
