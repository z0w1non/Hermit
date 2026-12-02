#include <algorithm>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <ios>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "llm_http_api_internal.hpp"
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
        const public_api::WebsocketMessageHandler& handler)
    {
        if (!executor || !handler) throw std::invalid_argument{ "backend-api WebSocket executor and handler are required" };
        if (cfg.llm.api_method != "GET" || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty()
            || !cfg.llm.api_content_type.empty())
            throw std::invalid_argument{ "backend-api websocket requires GET and does not accept an HTTP request body or Content-Type" };
        if (cfg.llm.api_websocket_receive_count <= 0)
            throw std::invalid_argument{ "backend-api websocket requires a positive receive count" };
        for (const std::string& message : cfg.llm.api_websocket_messages)
        {
            const nlohmann::json event{ nlohmann::json::parse(message) };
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
        executor(request, cfg.llm.api_websocket_messages, static_cast<std::size_t>(cfg.llm.api_websocket_receive_count), handler);
    }

    void TranscribeLlamaCppRealtime(const Config& cfg, const public_api::WebsocketSessionExecutor& executor,
        const filesystem::FileReader& reader, const public_api::HttpStreamHandler& writer)
    {
        if (!executor || !reader || !writer || cfg.llm.audio_file.empty()
            || cfg.llm.llama_cpp_realtime_sample_rate < 8000 || cfg.llm.llama_cpp_realtime_sample_rate > 192000)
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
            static_cast<std::size_t>(cfg.llm.llama_cpp_realtime_sample_rate / 10) * 2) };
        const public_api::WebsocketMessageSource source{ [&stage, &session_update_sent, &audio_offset, &audio_data, kChunkSize,
            sample_rate = cfg.llm.llama_cpp_realtime_sample_rate](std::string& message)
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
            sample_rate = cfg.llm.llama_cpp_realtime_sample_rate](const public_api::WebsocketMessage& message)
        {
            if (message.binary)
                throw std::runtime_error{ "llama.cpp realtime transcription returned a binary event" };
            const nlohmann::json event{ nlohmann::json::parse(message.data) };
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
            const nlohmann::json event{ nlohmann::json::parse(message.data) };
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
}
