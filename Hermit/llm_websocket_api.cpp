#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_adapter.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
    using internal::BuildApiRequestData;

    void PerformApiWebsocketHandshake(const Config& cfg, const public_api::WebsocketHandshakeExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "backend-api handshake executor is required" };
        if (cfg.llm.api_method != "GET") throw std::invalid_argument{ "backend-api handshake only supports GET" };
        if (!cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
        {
            throw std::invalid_argument{ "backend-api handshake does not accept a request body or Content-Type" };
        }

        const filesystem::FileReader unused_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
        {
            return std::string{};
        } };
        const public_api::HttpRequestData request{ BuildApiRequestData(cfg, unused_reader) };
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
            if (std::find(std::begin(kReservedHeaders), std::end(kReservedHeaders), normalized_name) != std::end(kReservedHeaders))
            {
                throw std::invalid_argument{ "backend-api handshake contains a reserved WebSocket header" };
            }
        }
        executor(request);
    }

    void PerformApiWebsocket(const Config& cfg, const public_api::WebsocketExecutor& executor,
        const filesystem::FileReader& reader, const public_api::WebsocketMessageHandler& handler)
    {
        if (!executor || !reader || !handler)
            throw std::invalid_argument{ "backend-api WebSocket executor, file reader, and handler are required" };
        if (cfg.llm.api_method != "GET" || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty()
            || !cfg.llm.api_content_type.empty())
            throw std::invalid_argument{ "backend-api websocket requires GET and does not accept an HTTP request body or Content-Type" };
        if (cfg.llm.api_websocket_receive_count <= 0)
            throw std::invalid_argument{ "backend-api websocket requires a positive receive count" };
        for (const std::string& message : cfg.llm.api_websocket_messages)
        {
            const nlohmann::json event = nlohmann::json::parse(message);
            if (!event.is_object()) throw std::invalid_argument{ "backend-api WebSocket events must be JSON objects" };
        }
        const filesystem::FileReader unused_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
        {
            return std::string{};
        } };
        const public_api::HttpRequestData request{ BuildApiRequestData(cfg, unused_reader) };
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
            if (std::find(std::begin(kReservedHeaders), std::end(kReservedHeaders), normalized_name) != std::end(kReservedHeaders))
                throw std::invalid_argument{ "backend-api websocket contains a reserved WebSocket header" };
        }
        std::vector<public_api::WebsocketMessage> outgoing_messages;
        outgoing_messages.reserve(cfg.llm.api_websocket_messages.size() + cfg.llm.api_websocket_binary_files.size());
        for (const std::string& message : cfg.llm.api_websocket_messages)
            outgoing_messages.push_back({ message, false });
        for (const std::string& file : cfg.llm.api_websocket_binary_files)
        {
            const std::filesystem::path path{ filesystem::StringToPathByConfig(file, cfg) };
            outgoing_messages.push_back({ filesystem::ReadFileToString(path, std::ios::binary, reader), true });
        }
        executor(request, outgoing_messages, static_cast<std::size_t>(cfg.llm.api_websocket_receive_count), handler);
    }

    void TranscribeLlamaCppRealtime(const Config& cfg, const public_api::WebsocketSessionExecutor& executor,
        const filesystem::FileReader& reader, const public_api::HttpStreamHandler& writer)
    {
        if (!executor || !reader || !writer || cfg.llm.audio_file.empty()
            || cfg.llama_cpp.realtime_sample_rate < 8000 || cfg.llama_cpp.realtime_sample_rate > 192000)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "llama.cpp realtime transcription requires an audio file, a websocket executor, and a sample rate from 8000 to 192000" });
        }
        const std::filesystem::path audio_path{ filesystem::StringToPathByConfig(cfg.llm.audio_file, cfg) };
        const std::string audio_data{ filesystem::ReadFileToString(audio_path, std::ios::binary, reader) };
        if (audio_data.empty() || audio_data.size() % 2 != 0)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "llama.cpp realtime transcription input must be non-empty PCM16 mono data" });
        }

        boost::urls::url target{ "/v1/realtime" };
        target.params().set("intent", "transcription");
        if (!cfg.llm.model.empty()) target.params().set("model", cfg.llm.model);
        const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader, "GET", target.buffer()) };

        enum class Stage { kAwaitSessionCreated, kAwaitSessionUpdated, kSendingAudio, kCompleted };
        Stage stage{ Stage::kAwaitSessionCreated };
        bool session_update_sent{};
        std::size_t audio_offset{};
        const std::size_t kChunkSize{ std::max<std::size_t>(2,
            static_cast<std::size_t>(cfg.llama_cpp.realtime_sample_rate / 10) * 2) };
        const public_api::WebsocketMessageSource source{ [&stage, &session_update_sent, &audio_offset, &audio_data, kChunkSize,
            sample_rate = cfg.llama_cpp.realtime_sample_rate](std::string& message)
        {
            if (stage == Stage::kAwaitSessionUpdated && !session_update_sent)
            {
                message = nlohmann::json{ { "type", "session.update" }, { "session", {
                    { "type", "transcription" }, { "audio", { { "input", { { "format", {
                        { "type", "audio/pcm" }, { "rate", sample_rate } } } } } } } } } }.dump();
                session_update_sent = true;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            if (stage == Stage::kAwaitSessionCreated || stage == Stage::kAwaitSessionUpdated)
                return public_api::WebsocketMessageSourceResult::kWait;
            if (stage == Stage::kSendingAudio)
            {
                if (audio_offset < audio_data.size())
                {
                    const std::size_t length{ std::min(kChunkSize, audio_data.size() - audio_offset) };
                    message = nlohmann::json{ { "type", "input_audio_buffer.append" },
                        { "audio", string_utils::Base64Encode(std::string_view{ audio_data }.substr(audio_offset, length)) } }.dump();
                    audio_offset += length;
                    return public_api::WebsocketMessageSourceResult::kMessage;
                }
                message = nlohmann::json{ { "type", "input_audio_buffer.commit" }, { "final", true } }.dump();
                stage = Stage::kCompleted;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            return public_api::WebsocketMessageSourceResult::kDone;
        } };
        const public_api::WebsocketMessageHandler handler{ [&stage, &writer,
            sample_rate = cfg.llama_cpp.realtime_sample_rate](const public_api::WebsocketMessage& message)
        {
            if (message.binary)
                throw std::runtime_error{ "llama.cpp realtime transcription returned a binary event" };
            const nlohmann::json event = nlohmann::json::parse(message.data);
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
                throw std::runtime_error{ "llama.cpp realtime event must be an object with a string type" };
            const std::string& type{ event.at("type").get_ref<const std::string&>() };
            if (type == "error")
            {
                const std::string detail{ event.contains("error") && event.at("error").is_object()
                    && event.at("error").contains("message") && event.at("error").at("message").is_string()
                    ? event.at("error").at("message").get<std::string>() : "server error" };
                throw std::runtime_error{ "llama.cpp realtime transcription error: " + detail };
            }
            if (type == "session.created" && stage == Stage::kAwaitSessionCreated)
            {
                stage = Stage::kAwaitSessionUpdated;
                return true;
            }
            if (type == "session.updated" && stage == Stage::kAwaitSessionUpdated)
            {
                const auto& session{ event.at("session") };
                if (!session.is_object() || !session.contains("audio") || !session.at("audio").is_object()
                    || !session.at("audio").contains("input") || !session.at("audio").at("input").is_object()
                    || !session.at("audio").at("input").contains("format")
                    || !session.at("audio").at("input").at("format").is_object()
                    || !session.at("audio").at("input").at("format").contains("rate")
                    || !session.at("audio").at("input").at("format").at("rate").is_number_integer()
                    || session.at("audio").at("input").at("format").at("rate") != sample_rate)
                {
                    throw std::runtime_error{ "llama.cpp realtime session did not acknowledge the requested PCM sample rate" };
                }
                stage = Stage::kSendingAudio;
                return true;
            }
            if (type == "conversation.item.input_audio_transcription.delta")
            {
                if (!event.contains("delta") || !event.at("delta").is_string())
                    throw std::runtime_error{ "llama.cpp transcription delta must contain a string delta" };
                const std::string& delta{ event.at("delta").get_ref<const std::string&>() };
                if (!delta.empty() && !writer(delta))
                    throw std::runtime_error{ "llama.cpp realtime transcription output handler stopped" };
                return true;
            }
            if (type == "conversation.item.input_audio_transcription.completed")
            {
                if (!event.contains("transcript") || !event.at("transcript").is_string())
                    throw std::runtime_error{ "llama.cpp transcription completion must contain a string transcript" };
                if (stage != Stage::kCompleted)
                    throw std::runtime_error{ "llama.cpp transcription completed before final audio commit" };
                stage = Stage::kCompleted;
                return false;
            }
            return true;
        } };
        executor(request, source, handler);
        if (stage != Stage::kCompleted)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "llama.cpp realtime websocket session ended before transcription completed" });
        }
    }

    void TranscribeVllmRealtime(const Config& cfg, const public_api::WebsocketSessionExecutor& executor,
        const filesystem::FileReader& reader, const public_api::HttpStreamHandler& writer)
    {
        if (cfg.llm.backend_name != "vllm" || cfg.llm.model.empty() || !executor || !reader || !writer
            || cfg.llm.audio_file.empty())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM Realtime transcription requires a model, audio file, websocket executor, and output handler" });
        }
        const std::filesystem::path audio_path{ filesystem::StringToPathByConfig(cfg.llm.audio_file, cfg) };
        const std::string audio_data{ filesystem::ReadFileToString(audio_path, std::ios::binary, reader) };
        if (audio_data.empty() || audio_data.size() % 2 != 0)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM Realtime transcription input must be non-empty 16 kHz PCM16 mono data without a WAV header" });
        }

        const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader, "GET", "/v1/realtime") };
        enum class Stage { kAwaitSessionCreated, kConfigureSession, kSignalReady, kSendingAudio, kAwaitTranscriptionDone, kCompleted };
        Stage stage{ Stage::kAwaitSessionCreated };
        std::size_t audio_offset{};
        constexpr std::size_t kChunkSize{ 4096 };
        const public_api::WebsocketMessageSource source{ [&stage, &audio_offset, &audio_data, &cfg, &kChunkSize](std::string& message)
        {
            if (stage == Stage::kConfigureSession)
            {
                message = nlohmann::json{ { "type", "session.update" }, { "model", cfg.llm.model } }.dump();
                stage = Stage::kSignalReady;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            if (stage == Stage::kSignalReady)
            {
                message = nlohmann::json{ { "type", "input_audio_buffer.commit" } }.dump();
                stage = Stage::kSendingAudio;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            if (stage == Stage::kSendingAudio)
            {
                if (audio_offset < audio_data.size())
                {
                    const std::size_t length{ std::min(kChunkSize, audio_data.size() - audio_offset) };
                    message = nlohmann::json{ { "type", "input_audio_buffer.append" },
                        { "audio", string_utils::Base64Encode(std::string_view{ audio_data }.substr(audio_offset, length)) } }.dump();
                    audio_offset += length;
                    return public_api::WebsocketMessageSourceResult::kMessage;
                }
                message = nlohmann::json{ { "type", "input_audio_buffer.commit" }, { "final", true } }.dump();
                stage = Stage::kAwaitTranscriptionDone;
                return public_api::WebsocketMessageSourceResult::kMessage;
            }
            if (stage == Stage::kAwaitSessionCreated || stage == Stage::kAwaitTranscriptionDone)
                return public_api::WebsocketMessageSourceResult::kWait;
            return public_api::WebsocketMessageSourceResult::kDone;
        } };
        const public_api::WebsocketMessageHandler handler{ [&stage, &writer](const public_api::WebsocketMessage& message)
        {
            if (message.binary)
                throw std::runtime_error{ "vLLM Realtime transcription returned a binary event" };
            const nlohmann::json event = nlohmann::json::parse(message.data);
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
                throw std::runtime_error{ "vLLM Realtime event must be an object with a string type" };
            const std::string& type{ event.at("type").get_ref<const std::string&>() };
            if (type == "error")
            {
                const auto error_iterator{ event.find("error") };
                if (error_iterator == event.end())
                    throw std::runtime_error{ "vLLM Realtime transcription returned an error event without details" };
                const auto& error{ *error_iterator };
                const std::string detail{ error.is_string() ? error.get<std::string>()
                    : error.is_object() && error.contains("message") && error.at("message").is_string()
                        ? error.at("message").get<std::string>() : error.dump() };
                throw std::runtime_error{ "vLLM Realtime transcription error: " + detail };
            }
            if (type == "session.created" && stage == Stage::kAwaitSessionCreated)
            {
                stage = Stage::kConfigureSession;
                return true;
            }
            if (type == "transcription.delta")
            {
                if ((stage != Stage::kSendingAudio && stage != Stage::kAwaitTranscriptionDone)
                    || !event.contains("delta") || !event.at("delta").is_string())
                {
                    throw std::runtime_error{ "vLLM transcription delta requires string delta after session creation" };
                }
                const std::string& delta{ event.at("delta").get_ref<const std::string&>() };
                if (!delta.empty() && !writer(delta))
                    throw std::runtime_error{ "vLLM Realtime transcription output handler stopped" };
                return true;
            }
            if (type == "transcription.done")
            {
                if (stage != Stage::kAwaitTranscriptionDone || !event.contains("text") || !event.at("text").is_string()
                    || (event.contains("usage") && !event.at("usage").is_object()))
                {
                    throw std::runtime_error{ "vLLM transcription done requires string text, optional object usage, and a final audio commit" };
                }
                stage = Stage::kCompleted;
                return false;
            }
            return true;
        } };
        executor(request, source, handler);
        if (stage != Stage::kCompleted)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM Realtime websocket session ended before transcription completed" });
        }
    }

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
            session = nlohmann::json::parse(cfg.llm.api_options);
            if (!session.is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex session configuration must be a JSON object" });
            }
            session["model"] = cfg.llm.model;
        }
        for (const std::string& message : cfg.llm.api_websocket_messages)
        {
            const nlohmann::json event = nlohmann::json::parse(message);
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
            if (std::find(std::begin(kReservedHeaders), std::end(kReservedHeaders), normalized_name) != std::end(kReservedHeaders))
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
                const nlohmann::json event = nlohmann::json::parse(next_message);
                const std::string& type{ event.at("type").get_ref<const std::string&>() };
                const auto require_capability = [&](std::string_view capability)
                {
                    const std::string capability_name{ capability };
                    if (!session_capabilities.contains(capability_name)
                        || !session_capabilities.at(capability_name).is_boolean()
                        || !session_capabilities.at(capability_name).get<bool>())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni duplex event '" + type + "' requires advertised capability '"
                                + std::string{ capability } + "'" });
                    }
                };
                if (response_pending && type == "response.create")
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
            const nlohmann::json event = nlohmann::json::parse(message.data);
            if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex server event must be a JSON object with a string type" });
            }
            const std::string& type{ event.at("type").get_ref<const std::string&>() };
            if (type == "error")
            {
                const nlohmann::json* detail{};
                if (event.contains("error")) detail = &event.at("error");
                const std::string description{ detail == nullptr ? event.dump()
                    : detail->is_object() && detail->contains("message") && detail->at("message").is_string()
                        ? detail->at("message").get<std::string>() : detail->dump() };
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex server error: " + description });
            }
            if (!event.contains("server_event_seq")
                || (!event.at("server_event_seq").is_number_unsigned()
                    && (!event.at("server_event_seq").is_number_integer()
                        || event.at("server_event_seq").get<std::int64_t>() < 0)))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex server event requires a non-negative server_event_seq" });
            }
            const std::uint64_t sequence{ event.at("server_event_seq").get<std::uint64_t>() };
            if (has_server_event_sequence && sequence <= last_server_event_sequence)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni duplex server_event_seq must increase for every received event" });
            }
            last_server_event_sequence = sequence;
            has_server_event_sequence = true;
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
                        "vLLM-Omni duplex resume cannot continue: " + event.dump() });
                }
                if (type == "response.done")
                {
                    ++completed_responses;
                    response_pending = false;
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
            if (type != "session.closed")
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
            const std::filesystem::path prompt_path{ filesystem::StringToPathByConfig(cfg.llm.prompt_file, cfg) };
            text = filesystem::ReadFileToString(prompt_path, std::ios::binary, reader);
        }
        if (text.empty())
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni speech WebSocket requires non-empty --prompt or --prompt-file input" });
        }

        using Json = nlohmann::json;
        Json session_config = cfg.llm.api_options.empty() ? Json::object() : Json::parse(cfg.llm.api_options);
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
            const Json event = Json::parse(message.data);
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
        const Json input_events = Json::parse(filesystem::ReadFileToString(events_path, std::ios::binary, reader));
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

        Json session_config = cfg.llm.api_options.empty() ? Json::object() : Json::parse(cfg.llm.api_options);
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
            const Json event = Json::parse(message.data);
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
            const Json input_controls = Json::parse(filesystem::ReadFileToString(controls_path, std::ios::binary, reader));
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
                                || event.at("interaction").at("transition_chunks").get<std::int64_t>() < 0)))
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
        Json start = cfg.llm.api_options.empty() ? Json::object() : Json::parse(cfg.llm.api_options);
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
                if (!output_started)
                {
                    filesystem::WriteFile(cfg, "", 0U, output_path, std::ios::binary | std::ios::trunc, writer);
                    output_started = true;
                }
                filesystem::WriteFile(cfg, message.data.data(), message.data.size(), output_path,
                    std::ios::binary | std::ios::app, writer);
                chunk_pending = false;
                return true;
            }
            if (message.binary)
                throw std::runtime_error{ "vLLM-Omni video output returned binary data without chunk metadata" };

            const Json event = Json::parse(message.data);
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
                    || event.at("chunks").get<std::int64_t>() < 0
                    || static_cast<std::uint64_t>(event.at("chunks").get<std::int64_t>()) != chunk_count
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
