#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    using internal::IsJsonResponseContentType;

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
}
