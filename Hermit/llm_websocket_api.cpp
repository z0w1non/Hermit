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
#include <vector>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "json_object_keys_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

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
            const nlohmann::json event = hermit::internal::ParseJsonWithUniqueKeys(message);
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




}
