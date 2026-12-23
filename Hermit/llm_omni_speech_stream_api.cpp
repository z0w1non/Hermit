#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    using internal::BuildApiRequestData;
    void RunVllmOmniDuplexSession(const Config& cfg, const public_api::WebsocketSessionExecutor& executor,
        const filesystem::FileReader& reader, const public_api::HttpStreamHandler& writer)
    {
        const bool resume_mode{ cfg.vllm_omni_duplex.resume_mode };
        if (cfg.llm.backend_name != "vllm" || cfg.vllm_omni_duplex.response_count <= 0 || !executor || !reader || !writer
            || (resume_mode && (cfg.vllm_omni_duplex.resume_session_id.empty() || cfg.vllm_omni_duplex.resume_token.empty()))
            || (resume_mode && !cfg.llm.api_websocket_messages.empty())
            || (!resume_mode && (cfg.llm.model.empty() || cfg.llm.api_options.empty() || cfg.llm.api_websocket_messages.empty())))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni duplex requires either a new session configuration and events or complete resume credentials" });
        }

        nlohmann::json session = nlohmann::json::object();
        if (!resume_mode)
        {
            session = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            if (!session.is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex session configuration must be a JSON object" });
            }
            session["model"] = cfg.llm.model;
        }
        for (const std::string& message : cfg.llm.api_websocket_messages)
        {
            const nlohmann::json event = llm::internal::ParseGenerationJson(message);
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_string()
                || event.at("type").get_ref<const std::string&>().empty()
                || event.at("type") == "session.created" || event.at("type") == "session.closed"
                || event.at("type") == "session.close" || event.at("type") == "session.resume")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex client events must have a non-empty type; session lifecycle events are managed by Hermit" });
            }
        }

        Config request_config{};
        request_config.timeout_connect = cfg.timeout_connect;
        request_config.timeout_request = cfg.timeout_request;
        request_config.backend_connection = cfg.backend_connection;
        request_config.http_headers = cfg.http_headers;
        const std::string request_target{ resume_mode ? "/v1/realtime?duplex=1&autostart=0" : "/v1/realtime?duplex=1" };
        const public_api::HttpRequestData request{ BuildApiRequestData(request_config, reader, "GET", request_target) };
        constexpr std::string_view kReservedHeaders[]{
            "host", "connection", "content-length", "transfer-encoding", "content-type", "upgrade",
            "sec-websocket-key", "sec-websocket-version", "sec-websocket-accept", "sec-websocket-protocol",
            "sec-websocket-extensions"
        };
        for (const auto& header : request.headers)
        {
            std::string normalized_name{ header.first };
            std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (std::ranges::find(kReservedHeaders, normalized_name) != std::end(kReservedHeaders))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex contains a reserved WebSocket header" });
            }
        }

        std::mutex state_mutex;
        bool session_update_sent{};
        bool session_created{};
        nlohmann::json session_capabilities = nlohmann::json::object();
        bool session_close_sent{};
        bool session_closed{};
        bool has_server_event_sequence{ resume_mode };
        std::uint64_t last_server_event_sequence{ resume_mode ? cfg.vllm_omni_duplex.last_received_server_event_seq : 0 };
        bool has_acknowledged_server_event_sequence{ resume_mode };
        std::uint64_t last_acknowledged_server_event_sequence{ resume_mode
            ? cfg.vllm_omni_duplex.last_received_server_event_seq : 0 };
        std::uint64_t pending_server_event_ack{};
        bool has_pending_server_event_ack{};
        std::size_t next_event{};
        std::size_t completed_responses{};
        bool response_pending{};
        bool response_active{};
        std::chrono::steady_clock::time_point last_heartbeat{};
        const public_api::WebsocketMessageSource source{ [&]
            (std::string& message)
        {
            const std::lock_guard lock{ state_mutex };
            if (!session_update_sent)
            {
                if (resume_mode)
                {
                    message = nlohmann::json::object({ { "type", "session.resume" },
                        { "session_id", cfg.vllm_omni_duplex.resume_session_id },
                        { "resume_token", cfg.vllm_omni_duplex.resume_token },
                        { "last_received_server_event_seq", cfg.vllm_omni_duplex.last_received_server_event_seq } }).dump();
                }
                else
                {
                    message = nlohmann::json::object({ { "type", "session.update" }, { "session", session } }).dump();
                }
                session_update_sent = true;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            if (!session_created || session_closed) return public_api::WebsocketMessageSourceResult::kWait;
            if (has_pending_server_event_ack)
            {
                message = nlohmann::json::object({ { "type", "session.event_ack" },
                    { "server_event_seq", pending_server_event_ack } }).dump();
                last_acknowledged_server_event_sequence = pending_server_event_ack;
                has_acknowledged_server_event_sequence = true;
                has_pending_server_event_ack = false;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            if (completed_responses >= static_cast<std::size_t>(cfg.vllm_omni_duplex.response_count))
            {
                if (!session_close_sent)
                {
                    message = R"({"type":"session.close"})";
                    session_close_sent = true;
                    return public_api::WebsocketMessageSourceResult::kMessage;
                }
                return public_api::WebsocketMessageSourceResult::kWait;
            }
            const std::chrono::steady_clock::time_point now{ std::chrono::steady_clock::now() };
            if (last_heartbeat == std::chrono::steady_clock::time_point{}
                || now - last_heartbeat >= std::chrono::seconds{ 30 })
            {
                message = R"({"type":"session.heartbeat"})";
                last_heartbeat = now;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            if (next_event < cfg.llm.api_websocket_messages.size())
            {
                const std::string& next_message{ cfg.llm.api_websocket_messages[next_event] };
            const nlohmann::json event = llm::internal::ParseGenerationJson(next_message);
                const std::string& type{ event.at("type").get_ref<const std::string&>() };
                const auto require_capability = [&](std::string_view capability)
                {
                    const std::string capability_name{ capability };
                    if (!session_capabilities.contains(capability_name)
                        || !session_capabilities.at(capability_name).is_boolean()
                        || !session_capabilities.at(capability_name).get<bool>())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni duplex event requires an unavailable advertised capability" });
                    }
                };
                if (response_pending && type == "response.create")
                {
                    return public_api::WebsocketMessageSourceResult::kWait;
                }
                if (type == "response.cancel" && !response_active)
                {
                    return public_api::WebsocketMessageSourceResult::kWait;
                }
                if (type == "barge_in" || (type == "turn.signal" && event.contains("event")
                    && event.at("event").is_string() && event.at("event") == "barge_in"))
                {
                    require_capability("supports_barge_in");
                }
                if (type == "input.text.append")
                {
                    if (!event.contains("text") || !event.at("text").is_string()
                        || event.at("text").get_ref<const std::string&>().empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni duplex input.text.append requires non-empty text" });
                    }
                    bool supports_text_input{};
                    if (session_capabilities.contains("optional_input_modalities")
                        && session_capabilities.at("optional_input_modalities").is_array())
                    {
                        const auto& modalities{ session_capabilities.at("optional_input_modalities") };
                        supports_text_input = std::any_of(modalities.begin(), modalities.end(), [](const auto& modality)
                        {
                            return modality.is_string() && modality == "text";
                        });
                    }
                    const nlohmann::json* extra_body{};
                    if (session.contains("extra_body")) extra_body = &session.at("extra_body");
                    const bool auto_response_enabled{ extra_body == nullptr
                        || (extra_body->is_object() && (!extra_body->contains("auto_response")
                            || (extra_body->at("auto_response").is_boolean()
                                && extra_body->at("auto_response").get<bool>()))) };
                    if (!supports_text_input || !auto_response_enabled)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni duplex input.text.append requires advertised text input and enabled auto_response" });
                    }
                }
                if (type == "conversation.item.truncate"
                    || (type == "playback.ack" && event.contains("truncate")
                        && event.at("truncate").is_boolean() && event.at("truncate").get<bool>()))
                {
                    require_capability("supports_audio_truncate");
                }
                message = next_message;
                ++next_event;
                if (type == "response.create") response_pending = true;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            return public_api::WebsocketMessageSourceResult::kWait;
        } };
        const public_api::WebsocketMessageHandler handler{ [&](const public_api::WebsocketMessage& message)
        {
            if (message.binary)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex returned an unexpected binary frame" });
            }
            const nlohmann::json event = internal::ParseStreamJson(message.data);
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex server event must be a JSON object with a string type" });
            }
            const std::string& type{ event.at("type").get_ref<const std::string&>() };
            if (type == "error")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex server reported an error" });
            }
            // The upstream handshake is unjournaled. Session statistics are
            // also unjournaled and never require an acknowledgement.
            const bool unjournaled{ !event.contains("server_event_seq")
                && (type == "session.created" || type == "session.stats") };
            if (!unjournaled && (!event.contains("server_event_seq")
                || (!event.at("server_event_seq").is_number_unsigned()
                    && (!event.at("server_event_seq").is_number_integer()
                        || event.at("server_event_seq").get<std::int64_t>() < 0))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex server event requires a non-negative server_event_seq" });
            }
            const std::uint64_t sequence{ unjournaled ? 0 : event.at("server_event_seq").get<std::uint64_t>() };
            if (!unjournaled && has_server_event_sequence && sequence <= last_server_event_sequence)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex server_event_seq must increase for every received event" });
            }
            if (!unjournaled)
            {
                last_server_event_sequence = sequence;
                has_server_event_sequence = true;
            }
            if (type == "session.created" || type == "session.resumed")
            {
                const bool expected_event{ resume_mode ? type == "session.resumed" : type == "session.created" };
                const bool valid_session_id{ event.contains("session") && event.at("session").is_object()
                    && event.at("session").contains("id") && event.at("session").at("id").is_string()
                    && !event.at("session").at("id").get_ref<const std::string&>().empty() };
                const bool valid_session_capabilities{ event.contains("session") && event.at("session").is_object()
                    && event.at("session").contains("capabilities") && event.at("session").at("capabilities").is_object() };
                const bool valid_resume_token{ event.contains("resume_token") && event.at("resume_token").is_string()
                    && !event.at("resume_token").get_ref<const std::string&>().empty() };
                const bool valid_resume_session_id{ event.contains("session_id") && event.at("session_id").is_string()
                    && event.at("session_id") == cfg.vllm_omni_duplex.resume_session_id };
                const bool expected_session{ resume_mode
                    ? valid_session_id && valid_resume_session_id
                        && event.at("session").at("id") == cfg.vllm_omni_duplex.resume_session_id && valid_resume_token
                    : valid_session_id && valid_session_capabilities };
                if (!expected_event || session_created || !expected_session)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        resume_mode ? "vLLM-Omni session.resumed must match the requested session and contain a rotated resume token"
                            : "vLLM-Omni duplex session.created requires a session ID and capabilities object" });
                }
                const std::lock_guard lock{ state_mutex };
                session_created = true;
                session_capabilities = valid_session_capabilities
                    ? event.at("session").at("capabilities") : nlohmann::json::object();
                last_heartbeat = std::chrono::steady_clock::now();
            }
            else
            {
                std::lock_guard lock{ state_mutex };
                if (!session_created)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        resume_mode ? "vLLM-Omni duplex event arrived before session.resumed"
                            : "vLLM-Omni duplex event arrived before session.created" });
                }
                if (type == "session.resync_required" || type == "session.expired" || type == "session.replaced")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni duplex resume cannot continue because the server session is unavailable" });
                }
                if (type == "response.created") response_active = true;
                if (type == "response.done")
                {
                    ++completed_responses;
                    response_pending = false;
                    response_active = false;
                }
                if (type == "session.closed")
                {
                    if (!session_close_sent)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni duplex session.closed arrived before Hermit sent session.close" });
                    }
                    session_closed = true;
                }
            }
            std::string output_line{ message.data };
            output_line.push_back('\n');
            if (!writer(output_line))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex output handler stopped" });
            }
            if (type != "session.closed" && !unjournaled)
            {
                const std::lock_guard lock{ state_mutex };
                if (!has_acknowledged_server_event_sequence || sequence > last_acknowledged_server_event_sequence)
                {
                    pending_server_event_ack = sequence;
                    has_pending_server_event_ack = true;
                }
            }
            return type != "session.closed";
        } };
        executor(request, source, handler);
        if (!session_closed)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni duplex session ended before response completion and graceful close" });
        }
    }

    std::vector<std::string> CreateVllmOmniSpeechStream(const Config& cfg,
        const public_api::WebsocketSessionExecutor& executor, const filesystem::FileReader& reader)
    {
        if (cfg.llm.backend_name != "vllm" || !executor || !reader || cfg.llm.api_path != "/"
            || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech WebSocket requires backend vllm, a session executor, and no HTTP body or route override" });
        }
        std::string text{ cfg.llm.prompt };
        if (text.empty() && !cfg.llm.prompt_file.empty())
        {
            text = filesystem::ReadTextFileToString(cfg.llm.prompt_file, cfg, reader);
        }
        if (text.empty())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech WebSocket requires non-empty --prompt or --prompt-file input" });
        }

        using Json = nlohmann::json;
        Json session_config = internal::ParseGenerationJson(cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
        if (!session_config.is_object() || session_config.contains("type") || session_config.contains("input")
            || session_config.contains("stream") || session_config.contains("stream_format"))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni session configuration must be an object without type, input, stream, or stream_format" });
        }
        if (!cfg.llm.model.empty()) session_config["model"] = cfg.llm.model;
        const std::string response_format{ session_config.value("response_format", std::string{ "wav" }) };
        if (response_format != "wav" && response_format != "pcm")
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech WebSocket response_format must be wav or pcm" });
        }
        if (session_config.contains("split_granularity") && !session_config.at("split_granularity").is_string())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni split_granularity must be a string" });
        }
        if (session_config.contains("text_input_mode")
            && (!session_config.at("text_input_mode").is_string()
                || (session_config.at("text_input_mode") != "buffered" && session_config.at("text_input_mode") != "commitment")))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni text_input_mode must be buffered or commitment" });
        }
        if (session_config.contains("stream_audio") && !session_config.at("stream_audio").is_boolean())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni stream_audio must be a boolean" });
        }
        session_config["response_format"] = response_format;
        session_config["stream_audio"] = session_config.value("stream_audio", false);

        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty())
            transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
            cfg.backend_connection.port, "/v1/audio/speech/stream", {}, std::move(transport_options)) };
        request.method = public_api::HttpMethod::kGet;
        internal::AddApiHeaders(cfg, request);
        enum class Stage { kSendConfiguration, kSendText, kSendInputDone, kAwaitSessionDone, kCompleted };
        Stage stage{ Stage::kSendConfiguration };
        std::size_t text_offset{};
        std::vector<std::string> segments;
        std::string current_segment;
        bool segment_started{};
        std::size_t expected_segment_index{};
        const public_api::WebsocketMessageSource source{ [&stage, &text_offset, &text, &session_config](std::string& message)
        {
            if (stage == Stage::kSendConfiguration)
            {
                session_config["type"] = "session.config";
                message = session_config.dump();
                session_config.erase("type");
                stage = Stage::kSendText;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            if (stage == Stage::kSendText)
            {
                if (text_offset < text.size())
                {
                    std::size_t end{ std::min(text.size(), text_offset + 4096U) };
                    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xc0U) == 0x80U) --end;
                    const std::string_view chunk{ text.data() + text_offset, end - text_offset };
                    Json input_event = Json::object();
                    input_event["type"] = "input.text";
                    input_event["text"] = std::string{ chunk };
                    message = input_event.dump();
                    text_offset = end;
                    return public_api::WebsocketMessageSourceResult::kMessage;
                }
                stage = Stage::kSendInputDone;
            }
            if (stage == Stage::kSendInputDone)
            {
                message = R"({"type":"input.done"})";
                stage = Stage::kAwaitSessionDone;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            return stage == Stage::kCompleted ? public_api::WebsocketMessageSourceResult::kDone
                : public_api::WebsocketMessageSourceResult::kWait;
        } };
        const public_api::WebsocketMessageHandler handler{ [&stage, &segments, &current_segment, &segment_started,
            &expected_segment_index, response_format](const public_api::WebsocketMessage& message)
        {
            if (message.binary)
            {
                if (!segment_started)
                    throw std::runtime_error{ "vLLM-Omni binary audio arrived outside an audio segment" };
                current_segment.append(message.data);
                return true;
            }
            const Json event = internal::ParseStreamJson(message.data);
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
                throw std::runtime_error{ "vLLM-Omni speech WebSocket event requires a string type" };
            const std::string& type{ event.at("type").get_ref<const std::string&>() };
            if (type == "error")
            {
                const std::string detail{ event.contains("message") && event.at("message").is_string()
                    ? event.at("message").get<std::string>() : "vLLM-Omni speech WebSocket request failed" };
                throw std::runtime_error{ detail };
            }
            if (type == "audio.start")
            {
                if (stage != Stage::kAwaitSessionDone || segment_started || !event.contains("utterance_index")
                    || !event.at("utterance_index").is_number_integer() || event.at("utterance_index") != 0
                    || !event.contains("sentence_index") || !event.at("sentence_index").is_number_integer()
                    || event.at("sentence_index").get<std::size_t>() != expected_segment_index
                    || !event.contains("format") || event.at("format") != response_format
                    || (event.contains("sample_rate") && (!event.at("sample_rate").is_number_integer()
                        || event.at("sample_rate") <= 0))
                    || (event.contains("channels") && (!event.at("channels").is_number_integer()
                        || event.at("channels") <= 0)))
                    throw std::runtime_error{ "vLLM-Omni audio.start has an invalid utterance, segment index, or audio format" };
                current_segment.clear();
                segment_started = true;
                return true;
            }
            if (type == "audio.done")
            {
                if (!segment_started || !event.contains("utterance_index") || event.at("utterance_index") != 0
                    || !event.contains("sentence_index") || !event.at("sentence_index").is_number_integer()
                    || event.at("sentence_index").get<std::size_t>() != expected_segment_index
                    || !event.contains("total_bytes") || !event.at("total_bytes").is_number_unsigned()
                    || event.at("total_bytes").get<std::size_t>() != current_segment.size()
                    || !event.contains("error") || !event.at("error").is_boolean() || event.at("error").get<bool>())
                    throw std::runtime_error{ "vLLM-Omni audio.done has invalid metadata, byte count, or error status" };
                if (current_segment.empty())
                    throw std::runtime_error{ "vLLM-Omni audio segment must contain binary audio data" };
                segments.push_back(std::move(current_segment));
                current_segment.clear();
                segment_started = false;
                ++expected_segment_index;
                return true;
            }
            if (type == "session.done")
            {
                if (segment_started || !event.contains("utterance_index") || event.at("utterance_index") != 0
                    || !event.contains("total_sentences") || !event.at("total_sentences").is_number_integer()
                    || event.at("total_sentences").get<std::size_t>() != expected_segment_index || segments.empty())
                    throw std::runtime_error{ "vLLM-Omni session.done does not match completed audio segments" };
                stage = Stage::kCompleted;
                return false;
            }
            if (type == "session.pong") return true;
            throw std::runtime_error{ "vLLM-Omni speech WebSocket returned an unsupported event" };
        } };
        executor(request, source, handler);
        if (stage != Stage::kCompleted)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech WebSocket ended before session.done" });
        }
        return segments;
    }
}
