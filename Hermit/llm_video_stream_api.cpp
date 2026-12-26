#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.hpp"
#include "errors.hpp"
#include "generation_json_internal.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    void StreamVllmOmniVideo(const Config& cfg,
        const public_api::WebsocketSessionExecutor& executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& writer)
    {
        if (cfg.llm.backend_name != "vllm" || !executor || !reader || !writer || cfg.llm.api_path != "/"
            || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
            || cfg.vllm_omni_video.stream_events_file.empty())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video stream requires backend vllm, a session executor, and --video-stream-events-file" });
        }

        using Json = nlohmann::json;
        const std::filesystem::path events_path{ filesystem::StringToPathByConfig(cfg.vllm_omni_video.stream_events_file, cfg) };
        const Json input_events = internal::ParseGenerationJson(filesystem::ReadFileToString(events_path, std::ios::binary, reader));
        if (!input_events.is_array() || input_events.empty())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video stream events file must contain a non-empty JSON array" });
        }

        std::size_t frame_count{};
        std::size_t query_count{};
        for (const auto& event : input_events)
        {
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video stream input events require an object with a string type" });
            }
            const std::string& type{ event.at("type").get_ref<const std::string&>() };
            if (type == "video.frame" || type == "audio.chunk")
            {
                if (!event.contains("data") || !event.at("data").is_string() || event.at("data").get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video.frame and audio.chunk events require non-empty Base64 data" });
                }
                if (!string_utils::IsBase64(event.at("data").get_ref<const std::string&>(), 4U))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video.frame and audio.chunk data must be valid Base64" });
                }
                if (type == "video.frame") ++frame_count;
            }
            else if (type == "video.query")
            {
                if (!event.contains("text") || !event.at("text").is_string() || event.at("text").get_ref<const std::string&>().empty()
                    || frame_count == 0U)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video.query requires non-empty text after at least one video.frame" });
                }
                ++query_count;
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video stream input events support only video.frame, audio.chunk, and video.query" });
            }
        }
        if (frame_count == 0U || query_count == 0U)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video stream requires at least one frame and one query" });
        }

        Json session_config = internal::ParseGenerationJson(cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
        if (!session_config.is_object() || session_config.contains("type"))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni session configuration must be a JSON object without a type field" });
        }
        const auto is_valid_nullable_string{ [&session_config](const std::string& key)
        {
            return !session_config.contains(key) || session_config.at(key).is_null() || session_config.at(key).is_string();
        } };
        if (!is_valid_nullable_string("model") || !is_valid_nullable_string("system_prompt")
            || (session_config.contains("modalities") && (!session_config.at("modalities").is_array()
                || session_config.at("modalities").empty()
                || std::any_of(session_config.at("modalities").begin(), session_config.at("modalities").end(),
                    [](const Json& modality) { return !modality.is_string() || (modality != "text" && modality != "audio"); })))
            || (session_config.contains("num_frames") && (!session_config.at("num_frames").is_number_integer()
                || session_config.at("num_frames") < 1 || session_config.at("num_frames") > 128))
            || (session_config.contains("max_frames") && (!session_config.at("max_frames").is_number_integer()
                || session_config.at("max_frames") < 1 || session_config.at("max_frames") > 256))
            || (session_config.contains("use_audio_in_video") && !session_config.at("use_audio_in_video").is_boolean())
            || (session_config.contains("sampling_params_list") && !session_config.at("sampling_params_list").is_null()
                && (!session_config.at("sampling_params_list").is_array()
                    || std::any_of(session_config.at("sampling_params_list").begin(), session_config.at("sampling_params_list").end(),
                        [](const Json& params) { return !params.is_object(); })))
            || (session_config.contains("enable_frame_filter") && !session_config.at("enable_frame_filter").is_boolean())
            || (session_config.contains("frame_filter_threshold") && (!session_config.at("frame_filter_threshold").is_number()
                || !std::isfinite(session_config.at("frame_filter_threshold").get<double>())
                || session_config.at("frame_filter_threshold") < 0.0 || session_config.at("frame_filter_threshold") > 1.0)))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video session configuration has an invalid model, modality, frame limit, prompt, sampling, or frame-filter field" });
        }
        if (!cfg.llm.model.empty()) session_config["model"] = cfg.llm.model;
        session_config["type"] = "session.config";

        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty())
            transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/video/chat/stream", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);

        enum class Stage { kSendConfiguration, kSendEvents, kSendDone, kAwaitSessionDone, kCompleted };
        Stage stage{ Stage::kSendConfiguration };
        std::size_t event_index{};
        const public_api::WebsocketMessageSource source{ [&stage, &event_index, &session_config, &input_events](std::string& message)
        {
            if (stage == Stage::kSendConfiguration)
            {
                message = session_config.dump();
                stage = Stage::kSendEvents;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            if (stage == Stage::kSendEvents)
            {
                if (event_index < input_events.size())
                {
                    message = input_events.at(event_index++).dump();
                    return public_api::WebsocketMessageSourceResult::kMessage;
                }
                stage = Stage::kSendDone;
            }
            if (stage == Stage::kSendDone)
            {
                message = R"({"type":"video.done"})";
                stage = Stage::kAwaitSessionDone;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            return stage == Stage::kCompleted ? public_api::WebsocketMessageSourceResult::kDone
                : public_api::WebsocketMessageSourceResult::kWait;
        } };
        const public_api::WebsocketMessageHandler handler{ [&stage, &writer](const public_api::WebsocketMessage& message)
        {
            if (message.binary)
                throw std::runtime_error{ "vLLM-Omni streaming video input returned an unexpected binary event" };
            const Json event = internal::ParseStreamJson(message.data);
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
                throw std::runtime_error{ "vLLM-Omni streaming video response requires an object with a string type" };
            const std::string& type{ event.at("type").get_ref<const std::string&>() };
            if (type == "error" && (!event.contains("message") || !event.at("message").is_string()))
                throw std::runtime_error{ "vLLM-Omni error event requires a string message" };
            if (type == "response.text.delta" && (!event.contains("delta") || !event.at("delta").is_string()))
                throw std::runtime_error{ "vLLM-Omni response.text.delta requires a string delta" };
            if (type == "response.text.done" && (!event.contains("text") || !event.at("text").is_string()))
                throw std::runtime_error{ "vLLM-Omni response.text.done requires a string text" };
            if (type == "response.output_audio.delta" && (!event.contains("data") || !event.at("data").is_string()
                || !string_utils::IsBase64(event.at("data").get_ref<const std::string&>(), 4U)
                || !event.contains("format") || event.at("format") != "wav"))
                throw std::runtime_error{ "vLLM-Omni response.output_audio.delta requires string data and format" };
            if (type == "video.frames.consumed" && (!event.contains("frame_ids") || !event.at("frame_ids").is_array()
                || !event.contains("frames") || !event.at("frames").is_array() || !event.contains("latest_pts_ms")
                || (!event.at("latest_pts_ms").is_null() && !event.at("latest_pts_ms").is_number())))
                throw std::runtime_error{ "vLLM-Omni video.frames.consumed has an invalid frame or timestamp schema" };
            if (type == "session.done" && stage != Stage::kAwaitSessionDone)
                throw std::runtime_error{ "vLLM-Omni session.done arrived before video.done was sent" };
            const std::string serialized_event{ event.dump() };
            if (!writer(serialized_event))
                throw std::runtime_error{ "vLLM-Omni video event output handler stopped" };
            if (type == "session.done")
            {
                stage = Stage::kCompleted;
                return false;
            }
            return true;
        } };
        executor(request, source, handler);
        if (stage != Stage::kCompleted)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video WebSocket session ended before session.done" });
        }
    }

    void StreamVllmOmniVideoOutput(const Config& cfg,
        const public_api::WebsocketSessionExecutor& executor, const filesystem::FileReader& reader,
        const filesystem::FileWriter& writer,
        const public_api::HttpStreamHandler& event_writer)
    {
        if (cfg.llm.backend_name != "vllm" || !executor || !reader || !writer || !event_writer
            || cfg.llm.output_file.empty() || cfg.llm.api_path != "/"
            || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video output stream requires backend vllm, a session executor, and --output-file" });
        }

        using Json = nlohmann::json;
        std::vector<std::pair<double, Json>> controls;
        bool has_playback_control{};
        if (!cfg.vllm_omni_video.output_controls_file.empty())
        {
            const std::filesystem::path controls_path{ filesystem::StringToPathByConfig(
                cfg.vllm_omni_video.output_controls_file, cfg) };
            const Json input_controls = internal::ParseGenerationJson(filesystem::ReadFileToString(controls_path, std::ios::binary, reader));
            if (!input_controls.is_array())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video output controls file must contain a JSON array" });
            double previous_at{};
            double previous_position{};
            bool has_position{};
            bool stop_scheduled{};
            for (const Json& item : input_controls)
            {
                if (!item.is_object() || !item.contains("at") || !item.at("at").is_number()
                    || !std::isfinite(item.at("at").get<double>()) || item.at("at").get<double>() < 0.0
                    || item.at("at").get<double>() < previous_at || !item.contains("event")
                    || !item.at("event").is_object() || !item.at("event").contains("type")
                    || !item.at("event").at("type").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video output controls require sorted non-negative at times and typed event objects" });
                }
                const double at{ item.at("at").get<double>() };
                const Json& event{ item.at("event") };
                const std::string& type{ event.at("type").get_ref<const std::string&>() };
                if (stop_scheduled)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "session.stop must be the final scheduled vLLM-Omni video control" });
                if (type == "session.playback")
                {
                    if (!event.contains("position_seconds") || !event.at("position_seconds").is_number()
                        || !std::isfinite(event.at("position_seconds").get<double>())
                        || event.at("position_seconds").get<double>() < 0.0
                        || (has_position && event.at("position_seconds").get<double>() < previous_position))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "session.playback controls require finite non-negative, non-decreasing position_seconds" });
                    }
                    previous_position = event.at("position_seconds").get<double>();
                    has_position = true;
                    has_playback_control = true;
                }
                else if (type == "session.interaction")
                {
                    if (!event.contains("interaction") || !event.at("interaction").is_object()
                        || !event.at("interaction").contains("event") || !event.at("interaction").at("event").is_object()
                        || (event.at("interaction").contains("event_id")
                            && !event.at("interaction").at("event_id").is_string())
                        || (event.at("interaction").contains("transition_chunks")
                            && (!event.at("interaction").at("transition_chunks").is_number_integer()
                                || (!event.at("interaction").at("transition_chunks").is_number_unsigned()
                                    && event.at("interaction").at("transition_chunks").get<std::int64_t>() < 0))))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "session.interaction controls require an event object and valid optional event_id/transition_chunks" });
                    }
                }
                else if (type == "session.ping")
                {
                    if (event.size() != 1U)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "session.ping controls cannot contain additional fields" });
                }
                else if (type == "session.stop")
                {
                    if (event.size() != 1U)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "session.stop controls cannot contain additional fields" });
                    stop_scheduled = true;
                }
                else
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "video output controls support session.playback, session.interaction, session.ping, and session.stop" });
                }
                controls.emplace_back(at, event);
                previous_at = at;
            }
        }
        Json start = internal::ParseGenerationJson(cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
        if (!start.is_object() || start.contains("type")
            || !start.contains("prompt") || !start.at("prompt").is_string()
            || start.at("prompt").get_ref<const std::string&>().empty()
            || (start.contains("model") && (!start.at("model").is_string()
                || start.at("model").get_ref<const std::string&>().empty())))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video output requires --request-json with a non-empty prompt and no type field" });
        }
        if (start.contains("format") && start.at("format") != "m4s")
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video output currently requires the m4s format" });
        }
        if (start.contains("streaming_pacing") && (!start.at("streaming_pacing").is_object()
            || (start.at("streaming_pacing").contains("enabled")
                && !start.at("streaming_pacing").at("enabled").is_boolean())
            || (start.at("streaming_pacing").value("enabled", false) && !has_playback_control)))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni playback pacing requires at least one scheduled session.playback control" });
        }
        if (!cfg.llm.model.empty()) start["model"] = cfg.llm.model;
        start["type"] = "session.start";
        start["format"] = "m4s";

        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/realtime/video", {}, std::move(options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);

        const std::string output_path{ filesystem::ComplementExtension(cfg.llm.output_file, ".mp4") };
        bool start_sent{};
        bool started{};
        bool completed{};
        bool output_started{};
        bool chunk_pending{};
        std::size_t chunk_count{};
        std::size_t expected_bytes{};
        std::size_t control_index{};
        std::string request_id;
        std::optional<std::chrono::steady_clock::time_point> session_start_time;
        const public_api::WebsocketMessageSource source{ [&start, &start_sent, &started, &completed, &session_start_time,
            &controls, &control_index](std::string& message)
        {
            if (completed) return public_api::WebsocketMessageSourceResult::kDone;
            if (!start_sent)
            {
                message = start.dump();
                start_sent = true;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            if (control_index >= controls.size()) return public_api::WebsocketMessageSourceResult::kDone;
            if (!started || !session_start_time) return public_api::WebsocketMessageSourceResult::kWait;
            const double elapsed{ std::chrono::duration<double>(std::chrono::steady_clock::now() - *session_start_time).count() };
            if (elapsed < controls.at(control_index).first) return public_api::WebsocketMessageSourceResult::kWait;
            message = controls.at(control_index++).second.dump();
            return public_api::WebsocketMessageSourceResult::kMessage;
        } };
        const public_api::WebsocketMessageHandler handler{ [&](const public_api::WebsocketMessage& message)
        {
            if (chunk_pending)
            {
                if (!message.binary || message.data.size() != expected_bytes)
                    throw std::runtime_error{ "vLLM-Omni video.chunk_metadata must be followed by a binary frame of byte_length bytes" };
                writer(filesystem::StringToPathByConfig(output_path, cfg), message.data.data(), message.data.size(),
                    std::ios::binary | (output_started ? std::ios::app : std::ios::trunc));
                output_started = true;
                chunk_pending = false;
                return true;
            }
            if (message.binary)
                throw std::runtime_error{ "vLLM-Omni video output returned binary data without chunk metadata" };

            const Json event = internal::ParseStreamJson(message.data);
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
                throw std::runtime_error{ "vLLM-Omni video output event requires an object with a string type" };
            const std::string& type{ event.at("type").get_ref<const std::string&>() };
            if (type == "error")
            {
                if (!event.contains("message") || !event.at("message").is_string())
                    throw std::runtime_error{ "vLLM-Omni video output error event requires a string message" };
                if (!event_writer(event.dump()))
                    throw std::runtime_error{ "vLLM-Omni video output event handler stopped" };
                throw std::runtime_error{ "vLLM-Omni video output failed: " + event.at("message").get<std::string>() };
            }
            else if (type == "video.start")
            {
                if (started || !start_sent || !event.contains("format") || event.at("format") != "m4s"
                    || !event.contains("request_id") || !event.at("request_id").is_string()
                    || event.at("request_id").get_ref<const std::string&>().empty())
                    throw std::runtime_error{ "vLLM-Omni video.start must confirm m4s after session.start" };
                request_id = event.at("request_id").get<std::string>();
                started = true;
                session_start_time = std::chrono::steady_clock::now();
            }
            else if (type == "video.chunk_metadata")
            {
                if (!started || completed || !event.contains("byte_length")
                    || !event.contains("request_id") || event.at("request_id") != request_id
                    || (!event.at("byte_length").is_number_unsigned()
                        && (!event.at("byte_length").is_number_integer()
                            || event.at("byte_length").get<std::int64_t>() < 0)))
                    throw std::runtime_error{ "vLLM-Omni video.chunk_metadata requires a valid non-negative byte_length" };
                const std::uint64_t byte_length{ event.at("byte_length").get<std::uint64_t>() };
                if (byte_length > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
                    throw std::runtime_error{ "vLLM-Omni video.chunk_metadata byte_length exceeds the local size limit" };
                expected_bytes = static_cast<std::size_t>(byte_length);
                chunk_pending = true;
                ++chunk_count;
            }
            else if (type == "session.done")
            {
                if (!started || completed || !event.contains("request_id") || event.at("request_id") != request_id
                    || !event.contains("chunks") || !event.at("chunks").is_number_integer()
                    || (!event.at("chunks").is_number_unsigned() && event.at("chunks").get<std::int64_t>() < 0)
                    || event.at("chunks").get<std::uint64_t>() != chunk_count
                    || !event.contains("stopped") || !event.at("stopped").is_boolean())
                    throw std::runtime_error{ "vLLM-Omni session.done has an invalid chunk count, request ID, or lifecycle" };
                completed = true;
            }
            else if (!started || completed)
            {
                throw std::runtime_error{ "vLLM-Omni video output event arrived outside the active session" };
            }

            if (!event_writer(event.dump()))
                throw std::runtime_error{ "vLLM-Omni video output event handler stopped" };
            return !completed;
        } };
        executor(request, source, handler);
        if (!completed || chunk_pending)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video output stream ended before a complete session.done event" });
        }
    }
}
