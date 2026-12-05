#include <algorithm>
#include <cctype>
#include <chrono>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <boost/nowide/iostream.hpp>
#include <boost/url.hpp>
#include <nlohmann/json.hpp>

#include "generation.hpp"
#include "http.hpp"
#include "public_http_adapter.hpp"
#include "public_websocket_adapter.hpp"
#include "string_utils.hpp"

namespace hermit
{
    namespace cu
    {
        std::string MakeWebsocketTarget(const CuParameters& cfg)
        {
            boost::urls::url url{};
            if (cfg.api_prefix == "api") url.set_path("/api/ws");
            else if (cfg.api_prefix.empty() || cfg.api_prefix == "legacy") url.set_path("/ws");
            else throw std::invalid_argument{ "comfyui-api-prefix must be legacy or api" };
            UrlParamsSetter{ url }.set_if(!cfg.client_id.empty(), "clientId", cfg.client_id);
            const boost::urls::pct_string_view target{ url.encoded_target() };
            return std::string{ target.data(), target.size() };
        }

        void ReceiveEvents(const Config& cfg, const WebsocketExecutor& executor, const WebsocketEventWriter& writer)
        {
            if (!executor || !writer)
            {
                throw std::invalid_argument{ "ComfyUI WebSocket executor and writer are required" };
            }
            std::size_t event_count{};
            const WebsocketEventHandler handler{ [&cfg, &writer, &event_count](std::string_view message, bool binary)
            {
                if (binary)
                {
                    const nlohmann::json event{ { "type", "binary" }, { "data", string_utils::Base64Encode(message) } };
                    writer(event.dump());
                }
                else
                {
                    writer(message);
                }
                ++event_count;
                return cfg.cu.event_count == 0 || event_count < static_cast<std::size_t>(cfg.cu.event_count);
            } };
            executor(cfg.cu.host, cfg.cu.port, MakeWebsocketTarget(cfg.cu), handler);
        }

        void ReceiveEvents(const Config& cfg, const public_api::WebsocketSessionExecutor& executor,
            const WebsocketEventWriter& writer)
        {
            if (!executor || !writer)
                throw std::invalid_argument{ "ComfyUI WebSocket session executor and writer are required" };

            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.cu.host, cfg.cu.port, MakeWebsocketTarget(cfg.cu), {}) };
            request.method = public_api::HttpMethod::kGet;
            request.options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            request.options.request_timeout = std::chrono::seconds{ cfg.timeout_request };

            std::size_t event_count{};
            const public_api::WebsocketMessageSource source{ [](std::string&)
            {
                return public_api::WebsocketMessageSourceResult::kWait;
            } };
            const public_api::WebsocketMessageHandler handler{ [&cfg, &writer, &event_count](const public_api::WebsocketMessage& message)
            {
                if (message.binary)
                {
                    const nlohmann::json event{ { "type", "binary" }, { "data", string_utils::Base64Encode(message.data) } };
                    writer(event.dump());
                }
                else
                {
                    writer(message.data);
                }
                ++event_count;
                return cfg.cu.event_count == 0 || event_count < static_cast<std::size_t>(cfg.cu.event_count);
            } };
            executor(request, source, handler);
        }

        void ReceiveEvents(const Config& cfg)
        {
            const WebsocketEventWriter writer{ [](std::string_view message)
            {
                boost::nowide::cout << message << '\n' << std::flush;
            } };
            ReceiveEvents(cfg, public_api::MakeWebsocketSessionExecutor(), writer);
        }

        void PerformApiWebsocket(const Config& cfg, const public_api::WebsocketExecutor& executor,
            const filesystem::FileReader& reader, const public_api::WebsocketMessageHandler& handler)
        {
            if (!executor || !reader || !handler)
                throw std::invalid_argument{ "ComfyUI WebSocket executor, file reader, and handler are required" };
            if (cfg.cu.api_path.empty() || cfg.cu.api_path.front() != '/' || cfg.cu.api_path.starts_with("//")
                || cfg.cu.api_path.find('#') != std::string::npos || cfg.cu.api_path.find('\\') != std::string::npos
                || std::any_of(cfg.cu.api_path.begin(), cfg.cu.api_path.end(), [](unsigned char character)
                    { return character <= 0x20 || character == 0x7f; }))
                throw std::invalid_argument{ "comfyui websocket requires a safe absolute --comfyui-api-path" };
            const std::string_view path{ cfg.cu.api_path.substr(0, cfg.cu.api_path.find('?')) };
            const std::string decoded_path{ boost::urls::pct_string_view{ path }.decode() };
            std::size_t segment_start{};
            while (segment_start <= decoded_path.size())
            {
                const std::size_t segment_end{ decoded_path.find('/', segment_start) };
                const std::string_view segment{ decoded_path.data() + segment_start,
                    (segment_end == std::string::npos ? decoded_path.size() : segment_end) - segment_start };
                if (segment == "." || segment == "..")
                    throw std::invalid_argument{ "comfyui websocket path must not contain traversal segments" };
                if (segment_end == std::string::npos) break;
                segment_start = segment_end + 1;
            }
            if (cfg.cu.api_websocket_receive_count <= 0)
                throw std::invalid_argument{ "comfyui websocket requires a positive --comfyui-api-websocket-receive-count" };
            for (const std::string& message : cfg.cu.api_websocket_messages)
            {
                const nlohmann::json event = nlohmann::json::parse(message);
                if (!event.is_object()) throw std::invalid_argument{ "ComfyUI WebSocket text frames must be JSON objects" };
            }

            boost::urls::url target{ cfg.cu.api_path };
            UrlParamsSetter{ target }.set_if(!cfg.cu.api_websocket_token.empty(), "token", cfg.cu.api_websocket_token);
            const boost::urls::pct_string_view encoded_target{ target.encoded_target() };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.cu.host, cfg.cu.port,
                std::string_view{ encoded_target.data(), encoded_target.size() }, {}) };
            request.method = public_api::HttpMethod::kGet;
            request.options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            request.options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.cu.api_user_id.empty())
            {
                if (!std::all_of(cfg.cu.api_user_id.begin(), cfg.cu.api_user_id.end(), [](unsigned char character)
                    { return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                        || (character >= '0' && character <= '9') || character == '-' || character == '_'; }))
                    throw std::invalid_argument{ "comfyui websocket user ID contains invalid characters" };
                request.headers.emplace("comfy-user", cfg.cu.api_user_id);
            }
            if (!cfg.http_headers.empty())
            {
                const nlohmann::json headers = nlohmann::json::parse(cfg.http_headers);
                if (!headers.is_object()) throw std::invalid_argument{ "comfyui websocket headers must be a JSON object" };
                constexpr std::string_view kTokenCharacters{ "!#$%&'*+-.^_`|~" };
                constexpr std::string_view kReservedHeaders[]{ "host", "connection", "content-length", "transfer-encoding",
                    "upgrade", "content-type", "sec-websocket-key", "sec-websocket-version", "sec-websocket-accept",
                    "sec-websocket-protocol", "sec-websocket-extensions", "comfy-user" };
                for (const auto& [name, value] : headers.items())
                {
                    const bool valid_name{ !name.empty() && std::all_of(name.begin(), name.end(), [&kTokenCharacters](unsigned char character)
                    {
                        return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                            || (character >= '0' && character <= '9') || kTokenCharacters.find(static_cast<char>(character)) != std::string_view::npos;
                    }) };
                    std::string normalized_name{ name };
                    std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
                    {
                        return static_cast<char>(std::tolower(character));
                    });
                    if (!valid_name || !value.is_string()
                        || std::find(std::begin(kReservedHeaders), std::end(kReservedHeaders), normalized_name) != std::end(kReservedHeaders))
                        throw std::invalid_argument{ "comfyui websocket contains a reserved or non-string header" };
                    const std::string header_value{ value.get<std::string>() };
                    if (std::any_of(header_value.begin(), header_value.end(), [](unsigned char character)
                        { return (character < 0x20 && character != '\t') || character == 0x7f; }))
                        throw std::invalid_argument{ "comfyui websocket header contains an invalid control character" };
                    request.headers.emplace(name, header_value);
                }
            }
            auto outgoing_messages{ public_api::MakeWebsocketTextFrames(cfg.cu.api_websocket_messages) };
            for (const std::string& file : cfg.cu.api_websocket_binary_files)
            {
                const std::filesystem::path path{ filesystem::StringToPathByConfig(file, cfg) };
                outgoing_messages.push_back({ filesystem::ReadFileToString(path, std::ios::binary, reader), true });
            }
            executor(request, outgoing_messages,
                static_cast<std::size_t>(cfg.cu.api_websocket_receive_count), handler);
        }
    } // namespace cu
} // namespace hermit
