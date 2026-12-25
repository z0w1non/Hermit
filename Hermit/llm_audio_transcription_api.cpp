#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_audio_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "token_usage_internal.hpp"
#include "public_http_api.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    using internal::BuildApiRequestData;
    using internal::BuildAudioRequestData;
    using internal::IsJsonResponseContentType;
    using internal::ValidateAudioJsonResponse;
    using internal::ValidateVllmTranscriptionEvent;
    using internal::VllmTranscriptionEventResult;
    void internal::ValidateAudioJsonResponse(std::string_view body)
    {
        const nlohmann::json response = internal::ParseResponseJson(std::string{ body });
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
        try { event = internal::ParseStreamJson(data); }
        catch (const CommandLineException&) { throw; }
        catch (const std::bad_alloc&) { throw; }
        catch (const std::exception&)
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

    static VllmTranscriptionEventResult ValidateVllmTranscriptionChunk(std::string_view event_block, bool translation = false,
        bool* final_usage = nullptr, bool include_usage = false, bool continuous_usage = false)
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
        if (data == "[DONE]")
        {
            if (include_usage && final_usage && !*final_usage)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM translation stream requires final usage" });
            return VllmTranscriptionEventResult::kTerminated;
        }

        const nlohmann::json chunk = internal::ParseStreamJson(data);
        if (chunk.contains("error")) return VllmTranscriptionEventResult::kError;
        if (!chunk.is_object() || !chunk.contains("id") || !chunk.at("id").is_string()
            || chunk.at("id").get_ref<const std::string&>().empty() || !chunk.contains("object")
            || !chunk.at("object").is_string() || chunk.at("object") != (translation ? "translation.chunk" : "transcription.chunk")
            || !chunk.contains("created") || !chunk.at("created").is_number_integer()
            || !chunk.contains("model") || !chunk.at("model").is_string()
            || !chunk.contains("choices") || !chunk.at("choices").is_array())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                translation ? "vLLM translation chunk must contain id, translation.chunk object, integer created, model, and choices"
                    : "vLLM transcription chunk must contain id, transcription.chunk object, integer created, model, and choices" });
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
        const bool has_usage{ chunk.contains("usage") && !chunk.at("usage").is_null() };
        if (translation && ((final_usage && *final_usage) || (continuous_usage && !has_usage)))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM translation stream usage sequence is invalid" });
        if (has_usage)
        {
            const nlohmann::json& usage{ chunk.at("usage") };
            bool valid{};
            try
            {
                const auto counts{ internal::ParseOpenAiTokenUsage(usage) };
                valid = counts.input.has_value() && counts.output.has_value() && counts.total.has_value();
            }
            catch (const std::invalid_argument&) {}
            if (!valid)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcription chunk usage requires non-negative token counts with a consistent total" });
            }
        }
        if (final_usage && has_usage && chunk.at("choices").size() == 0) *final_usage = true;
        return VllmTranscriptionEventResult::kCompleted;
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
        std::string audio_data{ filesystem::ReadFileToString(audio_path, std::ios::binary, reader) };
        if (audio_data.empty()) throw std::invalid_argument{ "speech operation requires a non-empty audio file" };

        std::string body;
        // Reserve space for the file and typical multipart fields before appending.
        constexpr std::size_t kMultipartOverhead{ 4096U };
        if (audio_data.size() >= 64U * 1024U && audio_data.size() <= body.max_size() - kMultipartOverhead)
            body.reserve(audio_data.size() + kMultipartOverhead);
        body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"file\"; filename=\"")
            .append(internal::AudioFilename(audio_path)).append("\"\r\nContent-Type: ")
            .append(internal::AudioMimeType(audio_path)).append("\r\n\r\n").append(audio_data).append("\r\n");
        std::string{}.swap(audio_data);
        if (include_model) internal::AppendAudioField(body, boundary, "model", model);

        if (!cfg.llm.api_options.empty())
        {
            const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!options.is_object() || options.contains("file") || options.contains("model"))
                throw std::invalid_argument{ "speech --request-json must be an object without file or model" };
            if (options.contains("timestamp_granularities") && options.contains("timestamp_granularities[]"))
                throw std::invalid_argument{ "speech --request-json contains conflicting timestamp fields" };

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
                        internal::AppendAudioField(body, boundary, effective_name, item.get_ref<const std::string&>());
                    }
                }
                else
                {
                    if (value.is_string())
                        internal::AppendAudioField(body, boundary, effective_name, value.get_ref<const std::string&>());
                    else
                        internal::AppendAudioField(body, boundary, effective_name, value.dump());
                }
            }
        }

        body.append("--").append(boundary).append("--\r\n");
        return body;
    }

    public_api::HttpRequestData internal::BuildAudioRequestData(const Config& cfg,
        const filesystem::FileReader& reader, std::string_view target, std::string_view default_model,
        bool include_model)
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
        public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (IsJsonResponseContentType(response.content_type)) ValidateAudioJsonResponse(response.body);
        return std::move(response.body);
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
        const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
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
        const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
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
            if (internal::AudioMimeType(audio_path) == "application/octet-stream")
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
        const nlohmann::json result = internal::ParseResponseJson(response.body);
        if (!result.is_object() || !result.contains("text") || !result.at("text").is_string()
            || !result.contains("abc") || !result.at("abc").is_string())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music transcription response requires string text and abc fields" });
        return response.body;
    }

    static bool StreamVllmSpeech(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler, bool translation)
    {
        if (!executor || !stream_executor || !handler)
            throw std::invalid_argument{ "vLLM transcription HTTP executors and stream handler are required" };
        const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
        if (!options.is_object())
            throw std::invalid_argument{ "vLLM transcription --request-json must be a JSON object" };
        if (options.contains("stream") && !options.at("stream").is_boolean())
            throw std::invalid_argument{ "vLLM transcription stream option must be a boolean" };
        if (!options.contains("stream") || !options.at("stream").get<bool>())
        {
            const std::string response{ translation ? TranslateVllmAudio(cfg, executor, reader) : TranscribeVllmAudio(cfg, executor, reader) };
            handler(response);
            return false;
        }
        if (options.contains("response_format") && !options.at("response_format").is_string())
            throw std::invalid_argument{ "vLLM transcription response_format must be a string" };
        const std::string response_format{ options.value("response_format", std::string{ "json" }) };
        if ((!translation && response_format != "diarized_json" && response_format != "json")
            || (translation && response_format != "json"))
            throw std::invalid_argument{ "vLLM transcription streaming supports response_format json or diarized_json" };
        const bool diarized{ response_format == "diarized_json" };
        for (const char* name : { "stream_include_usage", "stream_continuous_usage_stats" })
            if (options.contains(name) && !options.at(name).is_boolean())
                throw std::invalid_argument{ "vLLM speech stream usage options must be booleans" };

        const public_api::HttpRequestData request{ BuildAudioRequestData(cfg, reader,
            translation ? "/v1/audio/translations" : "/v1/audio/transcriptions") };
        std::string event_buffer;
        std::size_t scanned{};
        bool saw_done_event{};
        bool saw_done_terminator{};
        bool saw_chunk{};
        bool final_usage{};
        const bool include_usage{ options.value("stream_include_usage", false) };
        const bool continuous_usage{ options.value("stream_continuous_usage_stats", false) };
        const public_api::HttpStreamHandler validating_handler{ [&handler, &event_buffer, &scanned, &saw_done_event,
            &saw_done_terminator, &saw_chunk, &final_usage, include_usage, continuous_usage, diarized, translation](std::string_view chunk)
        {
            internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t previous_size)
            {
                internal::NormalizeAppendedStreamLineEndings(event_buffer, previous_size, &scanned);
                internal::ConsumeStreamFrames(event_buffer, scanned, [&](std::string_view frame)
                {
                    if (saw_done_terminator)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM transcription stream contains data after its terminal event" });
                    const VllmTranscriptionEventResult event_status{ diarized
                        ? ValidateVllmTranscriptionEvent(frame, true) : ValidateVllmTranscriptionChunk(frame, translation,
                            &final_usage, include_usage, continuous_usage) };
                    if (event_status == VllmTranscriptionEventResult::kError)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM transcription stream returned an error event" });
                    saw_done_event = event_status == VllmTranscriptionEventResult::kCompleted || saw_done_event;
                    saw_chunk = saw_chunk || event_status == VllmTranscriptionEventResult::kCompleted;
                    saw_done_terminator = event_status == VllmTranscriptionEventResult::kTerminated || saw_done_terminator;
                });
                return true;
            });
            return handler(chunk);
        } };
        const public_api::HttpStreamResponseData response{ stream_executor(request, validating_handler) };
        public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
        if (response.stopped_by_handler) return true;
        if (!internal::IsEventStreamContentType(response.content_type))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM transcription streaming response must use text/event-stream" });
        if (!event_buffer.empty())
        {
            if (saw_done_terminator)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM transcription stream contains data after its terminal event" });
            const VllmTranscriptionEventResult event_status{ diarized
                ? ValidateVllmTranscriptionEvent(event_buffer, true) : ValidateVllmTranscriptionChunk(event_buffer, translation,
                    &final_usage, include_usage, continuous_usage) };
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

    bool TranscribeVllmAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler)
    {
        return StreamVllmSpeech(cfg, executor, stream_executor, reader, handler, false);
    }

    bool TranslateVllmAudio(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler)
    {
        return StreamVllmSpeech(cfg, executor, stream_executor, reader, handler, true);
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
        if (internal::IsJsonResponseContentType(response.content_type))
        {
            const nlohmann::json body = internal::ParseResponseJson(response.body);
            if (!body.is_object() || !body.contains("text") || !body.at("text").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp transcription JSON response must contain a string text field" });
            }
        }
        return response.body;
    }
}
