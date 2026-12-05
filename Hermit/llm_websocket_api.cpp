#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <ios>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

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
}
