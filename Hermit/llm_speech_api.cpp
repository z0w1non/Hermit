#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    using internal::BuildApiRequestData;
    using internal::IsJsonResponseContentType;
    using internal::StreamOpenAiChatCompletionRequest;
    using internal::ValidateAudioJsonResponse;
    using internal::ValidateVllmTranscriptionEvent;
    using internal::VllmTranscriptionEventResult;

    void internal::ValidateAudioJsonResponse(std::string_view body)
    {
        const nlohmann::json response = nlohmann::json::parse(body);
        if (!response.is_object() || !response.contains("text") || !response.at("text").is_string())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "audio JSON response must contain string text" });
        if (response.contains("task") && !response.at("task").is_string())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "audio response task must be a string" });
        if (response.contains("duration") && !response.at("duration").is_number())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "audio response duration must be numeric" });
        if (response.contains("language") && !response.at("language").is_string())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "audio response language must be a string" });
        if (response.contains("segments"))
        {
            if (!response.at("segments").is_array())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "audio response segments must be an array" });
            for (const auto& segment : response.at("segments"))
            {
                if (!segment.is_object() || !segment.contains("text") || !segment.at("text").is_string()
                    || !segment.contains("start") || !segment.at("start").is_number()
                    || !segment.contains("end") || !segment.at("end").is_number()
                    || segment.at("start").get<double>() < 0.0
                    || segment.at("end").get<double>() < segment.at("start").get<double>()
                    || (segment.contains("id") && !segment.at("id").is_string()
                        && !segment.at("id").is_number_integer() && !segment.at("id").is_number_unsigned())
                    || (segment.contains("speaker") && !segment.at("speaker").is_string()))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "audio response segments require valid start/end, string text, string or integer optional id, and string optional speaker" });
            }
        }
        if (response.contains("words"))
        {
            if (!response.at("words").is_array())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "audio response words must be an array" });
            for (const auto& word : response.at("words"))
            {
                if (!word.is_object() || !word.contains("word") || !word.at("word").is_string()
                    || !word.contains("start") || !word.at("start").is_number()
                    || !word.contains("end") || !word.at("end").is_number()
                    || word.at("start").get<double>() < 0.0
                    || word.at("end").get<double>() < word.at("start").get<double>())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "audio response words require string word and valid numeric start/end" });
            }
        }
        if (response.contains("usage") && !response.at("usage").is_object())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "audio response usage must be an object" });
    }

    VllmTranscriptionEventResult internal::ValidateVllmTranscriptionEvent(std::string_view event_block, bool strict)
    {
        std::string data;
        std::size_t line_start{};
        while (line_start <= event_block.size())
        {
            const std::size_t line_end{ event_block.find('\n', line_start) };
            const std::string_view line{ event_block.data() + line_start,
                (line_end == std::string_view::npos ? event_block.size() : line_end) - line_start };
            if (line.starts_with("data:"))
            {
                std::string_view value{ line.substr(5) };
                if (value.starts_with(' ')) value.remove_prefix(1);
                if (!data.empty()) data.push_back('\n');
                data.append(value);
            }
            if (line_end == std::string_view::npos) break;
            line_start = line_end + 1;
        }
        if (data.empty()) return VllmTranscriptionEventResult::kIgnored;
        if (data == "[DONE]") return VllmTranscriptionEventResult::kTerminated;
        nlohmann::json event;
        try { event = nlohmann::json::parse(data); }
        catch (const nlohmann::json::exception&)
        {
            if (strict)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcription stream contained invalid JSON event data" });
            return VllmTranscriptionEventResult::kIgnored;
        }
        if (!event.is_object())
            return VllmTranscriptionEventResult::kIgnored;
        if (event.contains("error"))
            return VllmTranscriptionEventResult::kError;
        if (!event.contains("type") || !event.at("type").is_string()) return VllmTranscriptionEventResult::kIgnored;
        const std::string& type{ event.at("type").get_ref<const std::string&>() };
        if (type == "transcript.text.delta")
        {
            if (!event.contains("delta") || !event.at("delta").is_string()
                || !event.contains("segment_id") || !event.at("segment_id").is_string())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcript delta event requires string delta and segment_id" });
        }
        else if (type == "transcript.text.segment")
        {
            if (!event.contains("id") || !event.at("id").is_string()
                || !event.contains("start") || !event.at("start").is_number()
                || !event.contains("end") || !event.at("end").is_number()
                || !event.contains("text") || !event.at("text").is_string()
                || event.at("start").get<double>() < 0.0
                || event.at("end").get<double>() < event.at("start").get<double>()
                || (event.contains("speaker") && !event.at("speaker").is_string()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcript segment event requires string id/text, numeric start/end, and string optional speaker" });
        }
        else if (type == "transcript.text.done")
        {
            if (!event.contains("text") || !event.at("text").is_string()
                || (event.contains("usage") && !event.at("usage").is_object()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcript done event requires string text and object optional usage" });
        }
        else
        {
            return VllmTranscriptionEventResult::kIgnored;
        }
        return type == "transcript.text.done"
            ? VllmTranscriptionEventResult::kCompleted : VllmTranscriptionEventResult::kIgnored;
    }

    static VllmTranscriptionEventResult ValidateVllmTranscriptionChunk(std::string_view event_block)
    {
        std::string data;
        std::size_t line_start{};
        while (line_start <= event_block.size())
        {
            const std::size_t line_end{ event_block.find('\n', line_start) };
            const std::string_view line{ event_block.data() + line_start,
                (line_end == std::string_view::npos ? event_block.size() : line_end) - line_start };
            if (line.starts_with("data:"))
            {
                std::string_view value{ line.substr(5) };
                if (value.starts_with(' ')) value.remove_prefix(1);
                if (!data.empty()) data.push_back('\n');
                data.append(value);
            }
            if (line_end == std::string_view::npos) break;
            line_start = line_end + 1;
        }
        if (data.empty()) return VllmTranscriptionEventResult::kIgnored;
        if (data == "[DONE]") return VllmTranscriptionEventResult::kTerminated;

        const nlohmann::json chunk = nlohmann::json::parse(data);
        if (chunk.contains("error")) return VllmTranscriptionEventResult::kError;
        if (!chunk.is_object() || !chunk.contains("id") || !chunk.at("id").is_string()
            || chunk.at("id").get<std::string>().empty() || !chunk.contains("object")
            || !chunk.at("object").is_string() || chunk.at("object") != "transcription.chunk"
            || !chunk.contains("created") || !chunk.at("created").is_number_integer()
            || !chunk.contains("model") || !chunk.at("model").is_string()
            || !chunk.contains("choices") || !chunk.at("choices").is_array())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM transcription chunk must contain id, transcription.chunk object, integer created, model, and choices" });
        }
        for (const nlohmann::json& choice : chunk.at("choices"))
        {
            if (!choice.is_object() || !choice.contains("delta") || !choice.at("delta").is_object()
                || (choice.contains("finish_reason") && !choice.at("finish_reason").is_null()
                    && !choice.at("finish_reason").is_string())
                || (choice.contains("stop_reason") && !choice.at("stop_reason").is_null()
                    && !choice.at("stop_reason").is_string() && !choice.at("stop_reason").is_number_integer()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcription chunk choices require delta objects and valid optional finish/stop reasons" });
            }
            const nlohmann::json& delta{ choice.at("delta") };
            if ((delta.contains("content") && !delta.at("content").is_string())
                || (delta.contains("role") && !delta.at("role").is_string()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcription chunk delta content and role must be strings when present" });
            }
        }
        if (chunk.contains("usage"))
        {
            const nlohmann::json& usage{ chunk.at("usage") };
            if (!usage.is_object() || !usage.contains("prompt_tokens") || !usage.at("prompt_tokens").is_number_integer()
                || usage.at("prompt_tokens") < 0 || !usage.contains("completion_tokens")
                || !usage.at("completion_tokens").is_number_integer() || usage.at("completion_tokens") < 0
                || !usage.contains("total_tokens") || !usage.at("total_tokens").is_number_integer()
                || usage.at("total_tokens") != usage.at("prompt_tokens").get<std::int64_t>()
                    + usage.at("completion_tokens").get<std::int64_t>())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcription chunk usage requires non-negative token counts with a consistent total" });
            }
        }
        return VllmTranscriptionEventResult::kCompleted;
    }

    static bool IsSafeMultipartFieldName(std::string_view name)
    {
        return !name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char character)
        {
            return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                || (character >= '0' && character <= '9') || character == '_' || character == '-'
                || character == '[' || character == ']';
        });
    }

    static std::string AudioMimeType(const std::filesystem::path& path)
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

    static std::string AudioFilename(const std::filesystem::path& path)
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

    static void AppendAudioField(std::string& body, std::string_view boundary,
        std::string_view name, std::string_view value)
    {
        if (!IsSafeMultipartFieldName(name))
            throw std::invalid_argument{ "audio form field name contains unsupported characters" };
        body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"")
            .append(name).append("\"\r\n\r\n").append(value).append("\r\n");
    }

    static std::string BuildAudioMultipartBody(const Config& cfg, const filesystem::FileReader& reader,
        std::string_view boundary, std::string_view default_model = {}, bool include_model = true)
    {
        const std::string_view model{ cfg.llm.model.empty() ? default_model : std::string_view{ cfg.llm.model } };
        if (cfg.llm.audio_file.empty() || (include_model && model.empty()))
            throw std::invalid_argument{ include_model
                ? "speech operation requires --input-audio and --model"
                : "speech operation requires --input-audio" };

        const std::filesystem::path audio_path{ filesystem::StringToPathByConfig(cfg.llm.audio_file, cfg) };
        const std::string audio_data{ filesystem::ReadFileToString(audio_path, std::ios::binary, reader) };
        if (audio_data.empty()) throw std::invalid_argument{ "speech operation requires a non-empty audio file" };

        std::string body;
        body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"file\"; filename=\"")
            .append(AudioFilename(audio_path)).append("\"\r\nContent-Type: ")
            .append(AudioMimeType(audio_path)).append("\r\n\r\n").append(audio_data).append("\r\n");
        if (include_model) AppendAudioField(body, boundary, "model", model);

        if (!cfg.llm.api_options.empty())
        {
            const nlohmann::json options = nlohmann::json::parse(cfg.llm.api_options);
            if (!options.is_object() || options.contains("file") || options.contains("model"))
                throw std::invalid_argument{ "speech --request-json must be an object without file or model" };

            for (const auto& [field_name, value] : options.items())
            {
                if (value.is_null()) continue;
                const std::string effective_name{ field_name == "timestamp_granularities"
                    ? "timestamp_granularities[]" : field_name };
                if (value.is_array() && field_name == "timestamp_granularities")
                {
                    for (const nlohmann::json& item : value)
                    {
                        if (!item.is_string())
                            throw std::invalid_argument{ "timestamp_granularities must contain strings" };
                        AppendAudioField(body, boundary, effective_name, item.get<std::string>());
                    }
                }
                else
                {
                    const std::string field_value{ value.is_string() ? value.get<std::string>() : value.dump() };
                    AppendAudioField(body, boundary, effective_name, field_value);
                }
            }
        }

        body.append("--").append(boundary).append("--\r\n");
        return body;
    }

    static public_api::HttpRequestData BuildAudioRequestData(const Config& cfg,
        const filesystem::FileReader& reader, std::string_view target, std::string_view default_model = {},
        bool include_model = true)
    {
        const std::string boundary{ "HermitBoundary" + GenerateUuidV4() };
        const std::string content_type{ "multipart/form-data; boundary=" + boundary };
        public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader,
            "POST", target, content_type, false) };
        request.body = BuildAudioMultipartBody(cfg, reader, boundary, default_model, include_model);
        return request;
    }

    static std::string CreateAudioRequest(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader, std::string_view target)
    {
        if (!executor) throw std::invalid_argument{ "speech HTTP executor is required" };
        const public_api::HttpRequestData request{ BuildAudioRequestData(cfg, reader, target) };
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (IsJsonResponseContentType(response.content_type)) ValidateAudioJsonResponse(response.body);
        return response.body;
    }

    std::string TranscribeVllmAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        return CreateAudioRequest(cfg, executor, reader, "/v1/audio/transcriptions");
    }

    std::string TranscribeTgAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "Text Generation Web UI speech HTTP executor is required" };
        const public_api::HttpRequestData request{ BuildAudioRequestData(cfg, reader,
            "/v1/audio/transcriptions", "tiny") };
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (!IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Text Generation Web UI transcription response must use a JSON content type" });
        ValidateAudioJsonResponse(response.body);
        return response.body;
    }

    std::string TranscribeKcAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp transcription HTTP executor is required" };
        const nlohmann::json options = nlohmann::json::parse(
            cfg.llm.api_options.empty() ? std::string_view{ "{}" } : std::string_view{ cfg.llm.api_options });
        const bool openai_compatible{ cfg.llm.api_path == "/v1/audio/transcriptions"
            || cfg.llm.api_path == "/audio/transcriptions" };
        const bool has_audio_file{ !cfg.llm.audio_file.empty() };
        const bool has_json_audio{ options.is_object() && options.contains("audio_data") };
        bool valid_fields{ options.is_object() && !options.contains("model") && !options.contains("file")
            && !(has_audio_file && has_json_audio) && (has_audio_file || has_json_audio)
            && (!openai_compatible || (has_audio_file && !has_json_audio)) };
        if (options.is_object())
        {
            for (const auto& [field_name, field_value] : options.items())
            {
                const bool string_field{ (field_name == "language" || field_name == "prompt") && field_value.is_string() };
                const bool native_string_field{ !openai_compatible && (field_name == "langcode") && field_value.is_string() };
                const bool audio_data_field{ !openai_compatible && field_name == "audio_data"
                    && field_value.is_string() && !field_value.get_ref<const std::string&>().empty() };
                const bool suppress_field{ !openai_compatible && field_name == "suppress_non_speech" && field_value.is_boolean() };
                if (!string_field && !native_string_field && !audio_data_field && !suppress_field)
                    valid_fields = false;
            }
        }
        if (!valid_fields)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp transcription requires either --input-audio or native JSON audio_data; native JSON accepts language/langcode/prompt strings and suppress_non_speech boolean" });
        }
        if (has_audio_file)
        {
            std::string extension{ filesystem::StringToPathByConfig(cfg.llm.audio_file, cfg).extension().string() };
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (extension != ".wav" && extension != ".mp3" && extension != ".flac")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp transcription supports WAV, MP3, or FLAC audio files" });
            }
        }
        const std::string_view target{ openai_compatible ? std::string_view{ cfg.llm.api_path }
            : "/api/extra/transcribe" };
        const public_api::HttpRequestData request{ has_json_audio
            ? BuildApiRequestData(cfg, reader, "POST", target, "application/json", false)
            : BuildAudioRequestData(cfg, reader, target, {}, false) };
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (!IsJsonResponseContentType(response.content_type))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp transcription response must use a JSON content type" });
        }
        ValidateAudioJsonResponse(response.body);
        return response.body;
    }

    std::string TranscribeKcMusic(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp music transcription HTTP executor is required" };
        const nlohmann::json options = nlohmann::json::parse(
            cfg.llm.api_options.empty() ? std::string_view{ "{}" } : std::string_view{ cfg.llm.api_options });
        const bool has_audio_file{ !cfg.llm.audio_file.empty() };
        const bool has_json_audio{ options.is_object() && options.contains("audio_data") };
        bool valid_fields{ options.is_object() && !options.contains("model") && !options.contains("file")
            && !(has_audio_file && has_json_audio) && (has_audio_file || has_json_audio) };
        if (options.is_object())
        {
            for (const auto& [field_name, field_value] : options.items())
            {
                const bool string_field{ (field_name == "language" || field_name == "langcode" || field_name == "prompt")
                    && field_value.is_string() };
                const bool audio_data_field{ field_name == "audio_data" && field_value.is_string()
                    && !field_value.get_ref<const std::string&>().empty() };
                const bool boolean_field{ field_name == "suppress_non_speech" && field_value.is_boolean() };
                if (!string_field && !audio_data_field && !boolean_field) valid_fields = false;
            }
        }
        if (!valid_fields)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music transcription requires either --input-audio or JSON audio_data; options accept language/langcode/prompt strings and suppress_non_speech boolean" });

        if (has_audio_file)
        {
            const std::filesystem::path audio_path{ filesystem::StringToPathByConfig(cfg.llm.audio_file, cfg) };
            if (AudioMimeType(audio_path) == "application/octet-stream")
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp music transcription requires a recognized audio file extension" });
        }
        const public_api::HttpRequestData request{ has_json_audio
            ? BuildApiRequestData(cfg, reader, "POST", "/api/extra/music/transcribe", "application/json", false)
            : BuildAudioRequestData(cfg, reader, "/api/extra/music/transcribe", {}, false) };
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (!IsJsonResponseContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music transcription response must use a JSON content type" });
        const nlohmann::json result = nlohmann::json::parse(response.body);
        if (!result.is_object() || !result.contains("text") || !result.at("text").is_string()
            || !result.contains("abc") || !result.at("abc").is_string())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music transcription response requires string text and abc fields" });
        return response.body;
    }

    bool TranscribeVllmAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler)
    {
        if (!executor || !stream_executor || !handler)
            throw std::invalid_argument{ "vLLM transcription HTTP executors and stream handler are required" };
        const nlohmann::json options = nlohmann::json::parse(
            cfg.llm.api_options.empty() ? std::string_view{ "{}" } : std::string_view{ cfg.llm.api_options });
        if (!options.is_object())
            throw std::invalid_argument{ "vLLM transcription --request-json must be a JSON object" };
        if (options.contains("stream") && !options.at("stream").is_boolean())
            throw std::invalid_argument{ "vLLM transcription stream option must be a boolean" };
        if (!options.contains("stream") || !options.at("stream").get<bool>())
        {
            const std::string response{ TranscribeVllmAudio(cfg, executor, reader) };
            handler(response);
            return false;
        }
        if (options.contains("response_format") && !options.at("response_format").is_string())
            throw std::invalid_argument{ "vLLM transcription response_format must be a string" };
        const std::string response_format{ options.value("response_format", std::string{ "json" }) };
        if (response_format != "diarized_json" && response_format != "json")
            throw std::invalid_argument{ "vLLM transcription streaming supports response_format json or diarized_json" };
        const bool diarized{ response_format == "diarized_json" };

        const public_api::HttpRequestData request{ BuildAudioRequestData(cfg, reader, "/v1/audio/transcriptions") };
        std::string event_buffer;
        bool saw_done_event{};
        bool saw_done_terminator{};
        bool saw_chunk{};
        const public_api::HttpStreamHandler validating_handler{ [&handler, &event_buffer, &saw_done_event,
            &saw_done_terminator, &saw_chunk, diarized](std::string_view chunk)
        {
            event_buffer.append(chunk);
            std::size_t line_ending{};
            while ((line_ending = event_buffer.find("\r\n")) != std::string::npos)
                event_buffer.replace(line_ending, 2, "\n");
            std::size_t event_end{};
            while ((event_end = event_buffer.find("\n\n")) != std::string::npos)
            {
                if (saw_done_terminator)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM transcription stream contains data after its terminal event" });
                const VllmTranscriptionEventResult event_status{ diarized
                    ? ValidateVllmTranscriptionEvent(std::string_view{ event_buffer }.substr(0, event_end), true)
                    : ValidateVllmTranscriptionChunk(std::string_view{ event_buffer }.substr(0, event_end)) };
                if (event_status == VllmTranscriptionEventResult::kError)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM transcription stream returned an error event" });
                saw_done_event = event_status == VllmTranscriptionEventResult::kCompleted || saw_done_event;
                saw_chunk = saw_chunk || event_status == VllmTranscriptionEventResult::kCompleted;
                saw_done_terminator = event_status == VllmTranscriptionEventResult::kTerminated || saw_done_terminator;
                event_buffer.erase(0, event_end + 2);
            }
            return handler(chunk);
        } };
        const public_api::HttpStreamResponseData response{ stream_executor(request, validating_handler) };
        public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
        std::string normalized_content_type{ response.content_type };
        std::transform(normalized_content_type.begin(), normalized_content_type.end(), normalized_content_type.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        if (normalized_content_type.find("text/event-stream") == std::string::npos)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM transcription streaming response must use text/event-stream" });
        if (!event_buffer.empty())
        {
            if (saw_done_terminator)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcription stream contains data after its terminal event" });
            const VllmTranscriptionEventResult event_status{ diarized
                ? ValidateVllmTranscriptionEvent(event_buffer, true) : ValidateVllmTranscriptionChunk(event_buffer) };
            if (event_status == VllmTranscriptionEventResult::kError)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcription stream returned an error event" });
            saw_done_event = event_status == VllmTranscriptionEventResult::kCompleted || saw_done_event;
            saw_chunk = saw_chunk || event_status == VllmTranscriptionEventResult::kCompleted;
            saw_done_terminator = event_status == VllmTranscriptionEventResult::kTerminated || saw_done_terminator;
        }
        if (!saw_done_terminator || (diarized ? !saw_done_event : !saw_chunk))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                diarized ? "vLLM transcription stream ended without transcript.text.done and [DONE]"
                    : "vLLM transcription stream ended without a transcription.chunk and [DONE]" });
        return true;
    }

    std::string TranslateVllmAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        return CreateAudioRequest(cfg, executor, reader, "/v1/audio/translations");
    }

    bool TranslateVllmAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler)
    {
        if (!executor || !stream_executor || !handler)
            throw std::invalid_argument{ "vLLM translation HTTP executors and stream handler are required" };
        const nlohmann::json options = nlohmann::json::parse(
            cfg.llm.api_options.empty() ? std::string_view{ "{}" } : std::string_view{ cfg.llm.api_options });
        if (!options.is_object())
            throw std::invalid_argument{ "vLLM translation --request-json must be a JSON object" };
        if (options.contains("stream") && !options.at("stream").is_boolean())
            throw std::invalid_argument{ "vLLM translation stream option must be a boolean" };
        if (!options.value("stream", false))
        {
            const std::string response{ TranslateVllmAudio(cfg, executor, reader) };
            handler(response);
            return false;
        }
        for (const char* option_name : { "stream_include_usage", "stream_continuous_usage_stats" })
        {
            if (options.contains(option_name) && !options.at(option_name).is_boolean())
                throw std::invalid_argument{ "vLLM translation stream usage options must be booleans" };
        }
        const bool include_usage{ options.value("stream_include_usage", false) };
        const bool continuous_usage_stats{ options.value("stream_continuous_usage_stats", false) };
        const public_api::HttpRequestData request{ BuildAudioRequestData(cfg, reader, "/v1/audio/translations") };
        StreamOpenAiChatCompletionRequest(request, stream_executor, handler, include_usage, continuous_usage_stats);
        return true;
    }

    static std::string CreateOllamaSpeechRequest(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader, std::string_view target)
    {
        if (!executor) throw std::invalid_argument{ "Ollama speech HTTP executor is required" };
        const nlohmann::json options = nlohmann::json::parse(
            cfg.llm.api_options.empty() ? std::string_view{ "{}" } : std::string_view{ cfg.llm.api_options });
        if (!options.is_object() || options.contains("file") || options.contains("model"))
            throw std::invalid_argument{ "Ollama speech --request-json must be an object without file or model" };
        if (options.contains("timestamp_granularities"))
            throw std::invalid_argument{ "Ollama speech does not support timestamp_granularities" };
        if (options.contains("stream") && (!options.at("stream").is_boolean() || options.at("stream").get<bool>()))
            throw std::invalid_argument{ "Ollama typed speech operations require stream:false; use backend-api stream for SSE" };
        if (options.contains("response_format") && (!options.at("response_format").is_string()
            || (options.at("response_format") != "json" && options.at("response_format") != "text"
                && options.at("response_format") != "verbose_json")))
            throw std::invalid_argument{ "Ollama speech response_format must be json, text, or verbose_json" };

        const public_api::HttpRequestData request{ BuildAudioRequestData(cfg, reader, target) };
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (IsJsonResponseContentType(response.content_type)) ValidateAudioJsonResponse(response.body);
        return response.body;
    }

    std::string TranscribeOllamaAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        return CreateOllamaSpeechRequest(cfg, executor, reader, "/v1/audio/transcriptions");
    }

    static bool ValidateOllamaTranscriptionEvent(std::string_view event_block)
    {
        std::string data;
        std::size_t line_start{};
        while (line_start <= event_block.size())
        {
            const std::size_t line_end{ event_block.find('\n', line_start) };
            const std::string_view line{ event_block.data() + line_start,
                (line_end == std::string_view::npos ? event_block.size() : line_end) - line_start };
            if (line.starts_with("data:"))
            {
                std::string_view value{ line.substr(5) };
                if (value.starts_with(' ')) value.remove_prefix(1);
                if (!data.empty()) data.push_back('\n');
                data.append(value);
            }
            if (line_end == std::string_view::npos) break;
            line_start = line_end + 1;
        }
        if (data.empty() || data == "[DONE]") return false;
        const nlohmann::json event = nlohmann::json::parse(data);
        if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama transcription stream event requires a string type" });
        if (event.contains("error") || event.at("type") == "error")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama transcription stream returned an error event" });
        const std::string& type{ event.at("type").get_ref<const std::string&>() };
        if (type == "transcript.text.delta"
            && (!event.contains("delta") || !event.at("delta").is_string()))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama transcript delta event requires string delta" });
        if (type == "transcript.text.done")
        {
            if (!event.contains("text") || !event.at("text").is_string()
                || (event.contains("usage") && !event.at("usage").is_object()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama transcript done event requires string text and object optional usage" });
            return true;
        }
        return false;
    }

    static bool StreamOllamaAudioRequest(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler, std::string_view target)
    {
        if (!executor || !stream_executor || !handler)
            throw std::invalid_argument{ "Ollama audio HTTP executors and stream handler are required" };
        const nlohmann::json options = nlohmann::json::parse(
            cfg.llm.api_options.empty() ? std::string_view{ "{}" } : std::string_view{ cfg.llm.api_options });
        if (!options.is_object())
            throw std::invalid_argument{ "Ollama audio --request-json must be a JSON object" };
        if (options.contains("stream") && !options.at("stream").is_boolean())
            throw std::invalid_argument{ "Ollama audio stream option must be a boolean" };
        if (!options.contains("stream") || !options.at("stream").get<bool>())
        {
            const std::string response{ CreateOllamaSpeechRequest(cfg, executor, reader, target) };
            handler(response);
            return false;
        }

        const public_api::HttpRequestData request{ BuildAudioRequestData(cfg, reader, target) };
        std::string event_buffer;
        bool saw_done_event{};
        const public_api::HttpStreamHandler validating_handler{ [&handler, &event_buffer, &saw_done_event](std::string_view chunk)
        {
            event_buffer.append(chunk);
            std::size_t line_ending{};
            while ((line_ending = event_buffer.find("\r\n")) != std::string::npos)
                event_buffer.replace(line_ending, 2, "\n");
            std::size_t event_end{};
            while ((event_end = event_buffer.find("\n\n")) != std::string::npos)
            {
                saw_done_event = ValidateOllamaTranscriptionEvent(
                    std::string_view{ event_buffer }.substr(0, event_end)) || saw_done_event;
                event_buffer.erase(0, event_end + 2);
            }
            return handler(chunk);
        } };
        const public_api::HttpStreamResponseData response{ stream_executor(request, validating_handler) };
        public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
        std::string normalized_content_type{ response.content_type };
        std::transform(normalized_content_type.begin(), normalized_content_type.end(), normalized_content_type.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        if (normalized_content_type.find("text/event-stream") == std::string::npos)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama audio streaming response must use text/event-stream" });
        if (!event_buffer.empty())
        {
            saw_done_event = ValidateOllamaTranscriptionEvent(event_buffer) || saw_done_event;
        }
        if (!saw_done_event)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama audio stream ended without transcript.text.done" });
        return true;
    }

    std::string TranslateOllamaAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        return CreateOllamaSpeechRequest(cfg, executor, reader, "/v1/audio/translations");
    }

    bool TranscribeOllamaAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler)
    {
        return StreamOllamaAudioRequest(cfg, executor, stream_executor, reader, handler,
            "/v1/audio/transcriptions");
    }

    bool TranslateOllamaAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler)
    {
        return StreamOllamaAudioRequest(cfg, executor, stream_executor, reader, handler,
            "/v1/audio/translations");
    }


    static public_api::HttpResponseData CreateOpenAiSpeech(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const bool ollama_backend)
    {
        nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
        const bool valid_input_length{ !ollama_backend || !body.is_object() || !body.contains("input")
            || !body.at("input").is_string()
            || std::count_if(body.at("input").get_ref<const std::string&>().begin(),
                body.at("input").get_ref<const std::string&>().end(), [](unsigned char character)
                {
                    return (character & 0xC0U) != 0x80U;
                }) <= 4096 };
        const bool valid_voice{ !body.is_object() || !body.contains("voice")
            || (body.at("voice").is_string() && !body.at("voice").get<std::string>().empty())
            || (!ollama_backend && body.at("voice").is_object() && body.at("voice").contains("id")
                && body.at("voice").at("id").is_string() && !body.at("voice").at("id").get<std::string>().empty()) };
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
            const public_api::HttpStreamHandler audio_handler{ [&audio_data](std::string_view chunk)
            {
                audio_data.append(chunk);
                return true;
            } };
            const public_api::HttpStreamResponseData stream_response{ stream_executor(request, audio_handler) };
            response = { stream_response.status_code, std::move(audio_data), stream_response.content_type, true };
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
        if (normalized_content_type != expected_content_type || response.body.empty()
            || (!response.is_binary && body.value("stream_format", std::string{}) != "audio"))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                (ollama_backend ? "Ollama" : "llama.cpp")
                    + std::string{" speech response must contain non-empty binary audio with the requested response_format content type"} });
        }
        return response;
    }

    public_api::HttpResponseData CreateLlamaCppSpeech(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor)
    {
        return CreateOpenAiSpeech(cfg, executor, stream_executor, false);
    }

    public_api::HttpResponseData CreateOllamaSpeech(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor)
    {
        return CreateOpenAiSpeech(cfg, executor, stream_executor, true);
    }

    namespace
    {
        bool IsVllmOmniAudioBase64(const std::string_view input)
        {
            if (input.empty() || input.size() % 4U != 0U) return false;
            std::size_t padding{};
            while (padding < input.size() && input[input.size() - padding - 1U] == '=') ++padding;
            if (padding > 2U) return false;
            for (std::size_t index{}; index < input.size() - padding; ++index)
            {
                const unsigned char character{ static_cast<unsigned char>(input[index]) };
                if (!std::isalnum(character) && character != '+' && character != '/') return false;
            }
            for (std::size_t index{ input.size() - padding }; index < input.size(); ++index)
            {
                if (input[index] != '=') return false;
            }
            return true;
        }

        struct VllmOmniSpeechSseState
        {
            bool saw_done{};
        };

        std::string ValidateVllmOmniSpeechSseEvent(const std::string_view event, VllmOmniSpeechSseState& state,
            const std::string_view response_format)
        {
            std::string event_name;
            std::string data;
            std::size_t line_start{};
            while (line_start <= event.size())
            {
                const std::size_t line_end{ event.find('\n', line_start) };
                const std::size_t line_size{ (line_end == std::string_view::npos ? event.size() : line_end) - line_start };
                std::string_view line{ event.substr(line_start, line_size) };
                if (line.ends_with('\r')) line.remove_suffix(1);
                if (!line.empty() && !line.starts_with(':'))
                {
                    const std::size_t separator{ line.find(':') };
                    const std::string_view field{ line.substr(0, separator) };
                    std::string_view value{ separator == std::string_view::npos ? std::string_view{} : line.substr(separator + 1) };
                    if (value.starts_with(' ')) value.remove_prefix(1);
                    if (field == "event") event_name.assign(value);
                    else if (field == "data")
                    {
                        if (!data.empty()) data.push_back('\n');
                        data.append(value);
                    }
                }
                if (line_end == std::string_view::npos) break;
                line_start = line_end + 1;
            }
            if (event_name.empty() && data.empty()) return {};
            if (event_name.empty() || data.empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni speech SSE events require event and data fields" });

            const nlohmann::json payload = nlohmann::json::parse(data);
            if (!payload.is_object() || !payload.contains("type") || !payload.at("type").is_string()
                || payload.at("type") != event_name)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni speech SSE event name must match the JSON type" });

            if (event_name == "speech.audio.delta")
            {
                if (state.saw_done || !payload.contains("audio") || !payload.at("audio").is_string()
                    || payload.at("audio").get_ref<const std::string&>().empty()
                    || !payload.contains("response_format") || !payload.at("response_format").is_string()
                    || payload.at("response_format") != response_format
                    || !payload.contains("sample_rate") || !payload.at("sample_rate").is_number_integer()
                    || payload.at("sample_rate") <= 0 || !payload.contains("channels")
                    || !payload.at("channels").is_number_integer() || payload.at("channels") <= 0)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni speech.audio.delta requires matching response_format, base64 audio, positive sample_rate and channels" });
                const std::string& encoded{ payload.at("audio").get_ref<const std::string&>() };
                if (!IsVllmOmniAudioBase64(encoded))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni speech.audio.delta audio must be valid base64" });
                try
                {
                    const std::string decoded{ string_utils::Base64Decode(encoded) };
                    if (decoded.empty())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni speech.audio.delta audio must decode to non-empty bytes" });
                    return decoded;
                }
                catch (const CommandLineException&)
                {
                    throw;
                }
                catch (...)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni speech.audio.delta audio must be valid base64" });
                }
            }
            if (event_name == "speech.audio.done")
            {
                if (state.saw_done || !payload.contains("usage") || !payload.at("usage").is_object())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni speech.audio.done requires a single usage object" });
                const nlohmann::json& usage{ payload.at("usage") };
                if (!usage.contains("input_tokens") || !usage.at("input_tokens").is_number_integer()
                    || usage.at("input_tokens") < 0 || !usage.contains("output_tokens")
                    || !usage.at("output_tokens").is_number_integer() || usage.at("output_tokens") < 0
                    || !usage.contains("total_tokens") || !usage.at("total_tokens").is_number_integer()
                    || usage.at("total_tokens") < 0
                    || (payload.contains("duration") && (!payload.at("duration").is_number()
                        || payload.at("duration").get<double>() < 0.0))
                    || (payload.contains("truncated") && !payload.at("truncated").is_boolean()))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni speech.audio.done usage or optional duration/truncated fields are invalid" });
                const std::uint64_t input_tokens{ usage.at("input_tokens").get<std::uint64_t>() };
                const std::uint64_t output_tokens{ usage.at("output_tokens").get<std::uint64_t>() };
                if (input_tokens > std::numeric_limits<std::uint64_t>::max() - output_tokens
                    || input_tokens + output_tokens != usage.at("total_tokens").get<std::uint64_t>())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni speech.audio.done usage token counts must add up to total_tokens" });
                state.saw_done = true;
                return {};
            }
            if (event_name == "speech.audio.error")
            {
                const std::string message{ payload.contains("error") && payload.at("error").is_object()
                    && payload.at("error").contains("message") && payload.at("error").at("message").is_string()
                    ? payload.at("error").at("message").get<std::string>() : "vLLM-Omni speech generation failed" };
                hermit::ThrowException(CommandLineException{} << error_info::Description{ message });
            }
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech stream contains an unsupported event" });
        }

        void ConsumeVllmOmniSpeechSseEvents(std::string& event_buffer, VllmOmniSpeechSseState& state,
            std::string& audio, const std::string_view response_format, const bool flush)
        {
            for (;;)
            {
                const std::size_t lf_end{ event_buffer.find("\n\n") };
                const std::size_t crlf_end{ event_buffer.find("\r\n\r\n") };
                if (lf_end == std::string::npos && crlf_end == std::string::npos) break;
                const bool crlf{ crlf_end != std::string::npos && (lf_end == std::string::npos || crlf_end <= lf_end) };
                const std::size_t event_end{ crlf ? crlf_end : lf_end };
                const std::size_t delimiter_size{ crlf ? 4U : 2U };
                audio += ValidateVllmOmniSpeechSseEvent(std::string_view{ event_buffer }.substr(0, event_end), state,
                    response_format);
                event_buffer.erase(0, event_end + delimiter_size);
            }
            if (flush && !event_buffer.empty())
            {
                audio += ValidateVllmOmniSpeechSseEvent(event_buffer, state, response_format);
                event_buffer.clear();
            }
        }
    }

    public_api::HttpResponseData CreateVllmOmniSpeech(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor)
    {
        nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
        if (!body.is_object() || !body.contains("input") || !body.at("input").is_string()
            || body.at("input").get_ref<const std::string&>().empty()
            || (body.contains("model") && (!body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty()))
            || (body.contains("voice") && (!body.at("voice").is_string()
                || body.at("voice").get_ref<const std::string&>().empty()))
            || (body.contains("response_format") && !body.at("response_format").is_string())
            || (body.contains("speed") && !body.at("speed").is_number())
            || (body.contains("stream") && !body.at("stream").is_boolean())
            || (body.contains("stream_format") && !body.at("stream_format").is_null()
                && !body.at("stream_format").is_string()))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech options require non-empty string input; model/voice must be non-empty strings when present" });
        }
        if (!cfg.llm.model.empty()) body["model"] = cfg.llm.model;
        const std::string response_format{ body.value("response_format", std::string{"wav"}) };
        const std::string stream_format{ body.contains("stream_format") && !body.at("stream_format").is_null()
            ? body.at("stream_format").get<std::string>() : std::string{} };
        const bool stream{ body.value("stream", false) };
        if (response_format != "wav" && response_format != "mp3" && response_format != "flac"
            && response_format != "pcm" && response_format != "opus")
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni response_format must be wav, mp3, flac, pcm, or opus" });
        }
        if (body.contains("speed") && (body.at("speed").get<double>() < 0.25
            || body.at("speed").get<double>() > 4.0))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speed must be between 0.25 and 4.0" });
        }
        const bool sse_stream{ stream_format == "sse" || (stream && stream_format.empty()) };
        if (!stream_format.empty() && stream_format != "audio" && stream_format != "sse")
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni stream_format must be audio or sse" });
        }
        if ((stream_format == "audio" || sse_stream) && (response_format != "wav" && response_format != "pcm"))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni streaming requires response_format wav or pcm" });
        }
        if ((stream_format == "audio" || sse_stream) && body.contains("speed") && body.at("speed").get<double>() != 1.0)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni streaming requires speed 1.0" });
        }

        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/v1/audio/speech", body.dump(), std::move(options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);

        public_api::HttpResponseData response;
        if (stream_format == "audio" || sse_stream)
        {
            if (!stream_executor)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni audio streaming requires a stream executor" });
            std::string audio;
            std::string event_buffer;
            VllmOmniSpeechSseState sse_state;
            const public_api::HttpStreamHandler handler{ [&audio, &event_buffer, &sse_state, sse_stream, &response_format](const std::string_view chunk)
            {
                if (sse_stream)
                {
                    event_buffer.append(chunk);
                    ConsumeVllmOmniSpeechSseEvents(event_buffer, sse_state, audio, response_format, false);
                }
                else audio.append(chunk);
                return true;
            } };
            const auto streamed{ stream_executor(request, handler) };
            if (sse_stream)
            {
                response = { streamed.status_code, {}, streamed.content_type, false };
                public_api::EnsureSuccess(response);
                std::string stream_content_type{ streamed.content_type };
                std::transform(stream_content_type.begin(), stream_content_type.end(), stream_content_type.begin(),
                    [](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
                if (const auto semicolon{ stream_content_type.find(';') }; semicolon != std::string::npos)
                    stream_content_type.resize(semicolon);
                if (stream_content_type != "text/event-stream")
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni speech SSE response must use text/event-stream content type" });
                ConsumeVllmOmniSpeechSseEvents(event_buffer, sse_state, audio, response_format, true);
                if (!sse_state.saw_done || audio.empty())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni speech SSE response requires audio delta bytes and a terminal done event" });
                const std::string audio_content_type{ response_format == "pcm" ? "audio/pcm" : "audio/wav" };
                response = { streamed.status_code, std::move(audio), audio_content_type, true };
            }
            else response = { streamed.status_code, std::move(audio), streamed.content_type, true };
        }
        else
        {
            if (!executor) throw std::invalid_argument{ "vLLM-Omni speech HTTP executor is required" };
            response = executor(request);
        }
        public_api::EnsureSuccess(response);
        std::string content_type{ response.content_type };
        std::transform(content_type.begin(), content_type.end(), content_type.begin(),
            [](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
        if (const auto semicolon{ content_type.find(';') }; semicolon != std::string::npos) content_type.resize(semicolon);
        const bool content_type_matches{ response_format == "wav" ? content_type == "audio/wav"
            : response_format == "mp3" ? content_type == "audio/mpeg"
            : response_format == "flac" ? content_type == "audio/flac" || content_type == "audio/x-flac"
            : response_format == "pcm" ? content_type == "audio/pcm"
            : content_type == "audio/ogg" || content_type == "audio/opus" };
        if (!content_type_matches || response.body.empty() || (!response.is_binary && stream_format != "audio"))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech response must contain non-empty binary audio matching response_format" });
        }
        return response;
    }

    public_api::HttpResponseData GenerateVllmOmniAudio(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni audio generation HTTP executor is required" };
        nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
        if (!body.is_object() || !body.contains("input") || !body.at("input").is_string()
            || body.at("input").get_ref<const std::string&>().empty()
            || (body.contains("model") && (!body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty()))
            || (body.contains("response_format") && !body.at("response_format").is_string())
            || (body.contains("speed") && !body.at("speed").is_number())
            || (body.contains("audio_length") && !body.at("audio_length").is_number())
            || (body.contains("audio_start") && !body.at("audio_start").is_number())
            || (body.contains("negative_prompt") && !body.at("negative_prompt").is_string())
            || (body.contains("guidance_scale") && !body.at("guidance_scale").is_number())
            || (body.contains("num_inference_steps") && !body.at("num_inference_steps").is_number_unsigned()
                && !body.at("num_inference_steps").is_number_integer())
            || (body.contains("seed") && !body.at("seed").is_number_integer()))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni audio generation requires non-empty string input and documented fields with valid JSON types" });
        }
        if (!cfg.llm.model.empty()) body["model"] = cfg.llm.model;
        const std::string response_format{ body.value("response_format", std::string{"wav"}) };
        if (response_format != "wav" && response_format != "mp3" && response_format != "flac"
            && response_format != "pcm" && response_format != "opus")
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni audio response_format must be wav, mp3, flac, pcm, or opus" });
        }
        if (body.contains("speed") && (!std::isfinite(body.at("speed").get<double>())
            || body.at("speed").get<double>() < 0.25 || body.at("speed").get<double>() > 4.0))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni audio speed must be finite and between 0.25 and 4.0" });
        }
        for (const std::string_view field : { "audio_length", "audio_start", "guidance_scale" })
        {
            if (body.contains(field) && !std::isfinite(body.at(field).get<double>()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni audio numeric parameters must be finite" });
            }
        }

        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/v1/audio/generate", body.dump(), std::move(options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);

        public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        std::string content_type{ response.content_type };
        std::transform(content_type.begin(), content_type.end(), content_type.begin(),
            [](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
        if (const std::size_t separator{ content_type.find(';') }; separator != std::string::npos)
            content_type.resize(separator);
        const bool content_type_matches{ response_format == "wav" ? content_type == "audio/wav"
            : response_format == "mp3" ? content_type == "audio/mpeg"
            : response_format == "flac" ? content_type == "audio/flac" || content_type == "audio/x-flac"
            : response_format == "pcm" ? content_type == "audio/pcm"
            : content_type == "audio/ogg" || content_type == "audio/opus" };
        if (!content_type_matches || response.body.empty() || !response.is_binary)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni audio response must contain non-empty binary audio matching response_format" });
        }
        return response;
    }

    std::string CreateVllmOmniSpeechBatch(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "vLLM-Omni batch speech HTTP executor is required" };
        nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
        if (!body.is_object() || !body.contains("items") || !body.at("items").is_array()
            || body.at("items").empty() || body.at("items").size() > 32U)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech batch requires between 1 and 32 items" });
        }
        const auto validate_item{ [](const nlohmann::json& item)
        {
            if (!item.is_object() || !item.contains("input") || !item.at("input").is_string()
                || (item.contains("voice") && !item.at("voice").is_string())
                || (item.contains("response_format") && (!item.at("response_format").is_string()
                    || (item.at("response_format") != "wav" && item.at("response_format") != "mp3"
                        && item.at("response_format") != "flac" && item.at("response_format") != "pcm"
                        && item.at("response_format") != "opus")))
                || (item.contains("speed") && (!item.at("speed").is_number()
                    || item.at("speed").get<double>() < 0.25 || item.at("speed").get<double>() > 4.0))
                || (item.contains("task_type") && !item.at("task_type").is_string())
                || (item.contains("language") && !item.at("language").is_string())
                || (item.contains("instructions") && !item.at("instructions").is_string())
                || (item.contains("ref_audio") && !item.at("ref_audio").is_string())
                || (item.contains("ref_text") && !item.at("ref_text").is_string())
                || (item.contains("max_new_tokens") && !item.at("max_new_tokens").is_number_integer())
                || (item.contains("non_streaming_mode") && !item.at("non_streaming_mode").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni speech batch items require non-empty input and valid optional speech fields" });
            }
        } };
        for (const nlohmann::json& item : body.at("items")) validate_item(item);
        const auto validate_defaults{ [&validate_item](const nlohmann::json& options)
        {
            nlohmann::json item = nlohmann::json::object();
            item["input"] = "batch-default-validation";
            for (const std::string_view field : { "voice", "response_format", "speed", "task_type", "language",
                "instructions", "ref_audio", "ref_text", "max_new_tokens", "non_streaming_mode" })
            {
                if (options.contains(field)) item[std::string{ field }] = options.at(field);
            }
            validate_item(item);
            if (options.contains("model") && (!options.at("model").is_string()
                || options.at("model").get_ref<const std::string&>().empty()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni speech batch model must be a non-empty string" });
            }
        } };
        validate_defaults(body);
        for (const nlohmann::json& item : body.at("items")) validate_defaults(item);
        if (!cfg.llm.model.empty()) body["model"] = cfg.llm.model;

        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/v1/audio/speech/batch", body.dump(), std::move(options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (!IsJsonResponseContentType(response.content_type))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech batch response must use a JSON content type" });
        }
        nlohmann::json response_json = nlohmann::json::parse(response.body);
        const std::size_t expected_count{ body.at("items").size() };
        if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
            || response_json.at("id").get_ref<const std::string&>().empty()
            || !response_json.contains("results") || !response_json.at("results").is_array()
            || response_json.at("results").size() != expected_count
            || !response_json.contains("total") || !response_json.at("total").is_number_unsigned()
            || response_json.at("total").get<std::size_t>() != expected_count
            || !response_json.contains("succeeded") || !response_json.at("succeeded").is_number_unsigned()
            || !response_json.contains("failed") || !response_json.at("failed").is_number_unsigned())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech batch response requires id, ordered results, and matching total/succeeded/failed counts" });
        }
        std::size_t succeeded{};
        std::size_t failed{};
        for (std::size_t index{}; index < expected_count; ++index)
        {
            const nlohmann::json& result{ response_json.at("results").at(index) };
            if (!result.is_object() || !result.contains("index") || !result.at("index").is_number_unsigned()
                || result.at("index").get<std::size_t>() != index || !result.contains("status")
                || !result.at("status").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni speech batch result indices must be ordered and each result requires a status" });
            }
            if (result.at("status") == "success")
            {
                if (!result.contains("audio_data") || !result.at("audio_data").is_string()
                    || !result.contains("media_type") || !result.at("media_type").is_string()
                    || !result.contains("usage") || !result.at("usage").is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "successful vLLM-Omni speech batch results require audio_data, media_type, and usage" });
                }
                const std::string media_type{ result.at("media_type").get<std::string>() };
                if (media_type != "audio/wav" && media_type != "audio/mpeg" && media_type != "audio/flac"
                    && media_type != "audio/x-flac" && media_type != "audio/pcm" && media_type != "audio/opus"
                    && media_type != "audio/ogg")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni speech batch returned an unsupported media_type" });
                }
                std::string audio;
                try
                {
                    audio = string_utils::Base64Decode(result.at("audio_data").get<std::string>());
                }
                catch (const std::exception&)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "successful vLLM-Omni speech batch results must contain valid base64 audio" });
                }
                if (audio.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "successful vLLM-Omni speech batch results must contain non-empty audio" });
                }
                const nlohmann::json& usage{ result.at("usage") };
                const nlohmann::json& details{ usage.contains("input_token_details") ? usage.at("input_token_details")
                    : nlohmann::json{} };
                if (!usage.contains("input_tokens") || !usage.at("input_tokens").is_number_unsigned()
                    || !usage.contains("output_tokens") || !usage.at("output_tokens").is_number_unsigned()
                    || !usage.contains("total_tokens") || !usage.at("total_tokens").is_number_unsigned()
                    || !details.is_object() || !details.contains("text_tokens") || !details.at("text_tokens").is_number_unsigned()
                    || !details.contains("audio_tokens") || !details.at("audio_tokens").is_number_unsigned()
                    || usage.at("input_tokens").get<std::size_t>() != details.at("text_tokens").get<std::size_t>()
                        + details.at("audio_tokens").get<std::size_t>()
                    || usage.at("total_tokens").get<std::size_t>() != usage.at("input_tokens").get<std::size_t>()
                        + usage.at("output_tokens").get<std::size_t>())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni speech batch usage token counts are invalid" });
                }
                ++succeeded;
            }
            else if (result.at("status") == "error")
            {
                if (!result.contains("error") || !result.at("error").is_string()
                    || result.at("error").get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "failed vLLM-Omni speech batch results require a non-empty error" });
                }
                ++failed;
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni speech batch result status must be success or error" });
            }
        }
        if (response_json.at("succeeded").get<std::size_t>() != succeeded
            || response_json.at("failed").get<std::size_t>() != failed || succeeded + failed != expected_count)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech batch result counts do not match the results" });
        }
        return response_json.dump();
    }

    public_api::HttpResponseData CreateKcTts(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp TTS HTTP executor is required" };
        nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp TTS response must contain non-empty binary audio in the requested format" });
        }
        return response;
    }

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

    std::string PrepareKcMusic(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp music prepare HTTP executor is required" };
        const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
        if (!body.is_object() || body.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music prepare options must be a non-empty JSON object" });
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
            "/api/extra/music/prepare", body.dump(), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (!IsJsonResponseContentType(response.content_type) || !nlohmann::json::parse(response.body).is_object())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music prepare response must be a JSON plan object" });
        return response.body;
    }

    public_api::HttpResponseData GenerateKcMusic(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp music generation HTTP executor is required" };
        std::string serialized_body{ cfg.llm.api_options };
        if (!cfg.llm.api_body_file.empty())
        {
            if (!reader) throw std::invalid_argument{ "KoboldCpp music generation file reader is required" };
            const std::filesystem::path body_path{ filesystem::StringToPathByConfig(cfg.llm.api_body_file, cfg) };
            serialized_body = filesystem::ReadFileToString(body_path, std::ios::binary, reader);
        }
        const nlohmann::json body = nlohmann::json::parse(serialized_body);
        if (!body.is_object() || body.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music generate options must be a non-empty JSON plan object" });
        if (body.contains("use_mp3") && !body.at("use_mp3").is_boolean())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music use_mp3 must be boolean" });
        if (body.contains("response_format") && (!body.at("response_format").is_string()
            || (body.at("response_format") != "wav" && body.at("response_format") != "mp3")))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music response_format must be wav or mp3" });
        const bool use_mp3{ body.value("use_mp3", false)
            || (body.contains("response_format") && body.at("response_format") == "mp3") };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
            "/api/extra/music/generate", body.dump(), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        std::string content_type{ response.content_type };
        std::transform(content_type.begin(), content_type.end(), content_type.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        const std::size_t media_type_end{ content_type.find(';') };
        if (media_type_end != std::string::npos) content_type.resize(media_type_end);
        const std::string_view expected_type{ use_mp3 ? "audio/mpeg" : "audio/wav" };
        if (content_type != expected_type || response.body.empty() || !response.is_binary)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music generation response must contain non-empty binary audio in the requested format" });
        return response;
    }

    public_api::HttpResponseData CreateLlamaCppTts(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader)
    {
        std::string body;
        std::string content_type;
        std::string response_format{ "wav" };
        const bool is_multipart{ !cfg.llm.api_body_file.empty() };
        if (is_multipart)
        {
            if (!cfg.llm.api_options.empty() || !cfg.llm.model.empty() || cfg.llm.api_content_type.empty()
                || !cfg.llm.api_content_type.starts_with("multipart/form-data;") || !reader)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native TTS multipart requests require --request-body-file and multipart/form-data content type with boundary, and cannot use --request-json or --model" });
            }
            const std::filesystem::path body_path{ filesystem::StringToPathByConfig(cfg.llm.api_body_file, cfg) };
            body = filesystem::ReadFileToString(body_path, std::ios::binary, reader);
            if (body.empty() || cfg.llm.api_content_type.find("boundary=") == std::string::npos)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native TTS multipart body must be non-empty and include a boundary" });
            }
            content_type = cfg.llm.api_content_type;
        }
        else
        {
            nlohmann::json options = nlohmann::json::parse(cfg.llm.api_options);
            const bool has_input{ options.is_object() && options.contains("input") && options.at("input").is_string()
                && !options.at("input").get_ref<const std::string&>().empty() };
            const bool has_prompt{ options.is_object() && options.contains("prompt") && options.at("prompt").is_string()
                && !options.at("prompt").get_ref<const std::string&>().empty() };
            const bool valid_optional_values{ options.is_object()
                && (!options.contains("top_k") || (options.at("top_k").is_number_integer()
                    && options.at("top_k").get<std::int64_t>() >= 0))
                && (!options.contains("seed") || (options.at("seed").is_number_integer()
                    && options.at("seed").get<std::int64_t>() >= -1))
                && (!options.contains("flow_steps") || (options.at("flow_steps").is_number_integer()
                    && options.at("flow_steps").get<std::int64_t>() >= 0 && options.at("flow_steps").get<std::int64_t>() <= 1024))
                && (!options.contains("n_predict") || (options.at("n_predict").is_number_integer()
                    && options.at("n_predict").get<std::int64_t>() > 0))
                && (!options.contains("top_p") || (options.at("top_p").is_number() && options.at("top_p").get<double>() >= 0.0
                    && options.at("top_p").get<double>() <= 1.0))
                && (!options.contains("temperature") || (options.at("temperature").is_number()
                    && options.at("temperature").get<double>() >= 0.0))
                && (!options.contains("repeat_penalty") || (options.at("repeat_penalty").is_number()
                    && options.at("repeat_penalty").get<double>() > 0.0))
                && (!options.contains("speed") || (options.at("speed").is_number()
                    && options.at("speed").get<double>() > 0.0))
                && (!options.contains("loudness") || (options.at("loudness").is_number()
                    && options.at("loudness").get<double>() <= 0.0))
                && (!options.contains("cfg_scale") || (options.at("cfg_scale").is_number()
                    && options.at("cfg_scale").get<double>() >= 0.0)) };
            if (!options.is_object() || (!has_input && !has_prompt)
                || (options.contains("input") && !options.at("input").is_string())
                || (options.contains("prompt") && !options.at("prompt").is_string())
                || (options.contains("lang") && !options.at("lang").is_string())
                || (options.contains("raw_prompt") && !options.at("raw_prompt").is_boolean())
                || (options.contains("voice") && !options.at("voice").is_string())
                || (options.contains("speaker_ref_b64") && !options.at("speaker_ref_b64").is_string())
                || (options.contains("speaker_ref_text") && !options.at("speaker_ref_text").is_string())
                || (options.contains("model") && !options.at("model").is_string())
                || (options.contains("response_format") && !options.at("response_format").is_string())
                || (options.contains("stream") && !options.at("stream").is_boolean()) || !valid_optional_values)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native TTS options require non-empty input or prompt and valid optional text, voice, format, raw_prompt, and stream fields" });
            }
            if (options.contains("response_format")) response_format = options.at("response_format").get<std::string>();
            if (response_format != "wav" && response_format != "pcm" && response_format != "pcm16")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native TTS response_format must be wav, pcm, or pcm16" });
            }
            if (!cfg.llm.model.empty()) options["model"] = cfg.llm.model;
            body = options.dump();
            content_type = "application/json";
        }

        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/tts", std::move(body), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = content_type;
        internal::AddApiHeaders(cfg, request);

        public_api::HttpResponseData response;
        if ((is_multipart && stream_executor)
            || (!is_multipart && nlohmann::json::parse(request.body).value("stream", false)))
        {
            if (!stream_executor)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native TTS streaming requires a stream executor" });
            }
            std::string audio_data;
            const public_api::HttpStreamHandler audio_handler{ [&audio_data](std::string_view chunk)
            {
                audio_data.append(chunk);
                return true;
            } };
            const public_api::HttpStreamResponseData stream_response{ stream_executor(request, audio_handler) };
            response = { stream_response.status_code, std::move(audio_data), stream_response.content_type, true };
        }
        else
        {
            response = executor(request);
        }
        public_api::EnsureSuccess(response);
        std::string normalized_content_type{ response.content_type };
        std::transform(normalized_content_type.begin(), normalized_content_type.end(), normalized_content_type.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        const bool valid_audio_type{ is_multipart
            ? normalized_content_type.starts_with("audio/wav") || normalized_content_type.starts_with("audio/pcm")
            : response_format == "wav" ? normalized_content_type.starts_with("audio/wav")
                : normalized_content_type.starts_with("audio/pcm") };
        if (!valid_audio_type || response.body.empty() || !response.is_binary)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "llama.cpp native TTS response must contain non-empty binary audio in the requested format" });
        }
        return response;
    }

    std::string CreateLlamaCppTranscription(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        std::string normalized_content_type{ cfg.llm.api_content_type };
        std::transform(normalized_content_type.begin(), normalized_content_type.end(), normalized_content_type.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        const std::size_t boundary_position{ normalized_content_type.find("boundary=") };
        const std::size_t boundary_value_start{ boundary_position == std::string::npos
            ? normalized_content_type.size() : boundary_position + std::string_view{ "boundary=" }.size() };
        const std::size_t boundary_value_end{ normalized_content_type.find(';', boundary_value_start) };
        const bool has_boundary{ boundary_position != std::string::npos
            && boundary_value_start < (boundary_value_end == std::string::npos ? normalized_content_type.size() : boundary_value_end) };
        if (cfg.llm.api_body_file.empty() || !normalized_content_type.starts_with("multipart/form-data;") || !has_boundary)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "llama.cpp speech transcription requires --request-body-file with a complete multipart/form-data body and boundary" });
        }

        const std::string_view target{ cfg.llm.api_path == "/audio/transcriptions"
            ? "/audio/transcriptions" : "/v1/audio/transcriptions" };
        const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader,
            "POST", target, cfg.llm.api_content_type) };
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        std::string normalized_response_type{ response.content_type };
        std::transform(normalized_response_type.begin(), normalized_response_type.end(), normalized_response_type.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        if (normalized_response_type.starts_with("application/json"))
        {
            const nlohmann::json body = nlohmann::json::parse(response.body);
            if (!body.is_object() || !body.contains("text") || !body.at("text").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp transcription JSON response must contain a string text field" });
            }
        }
        return response.body;
    }

}
