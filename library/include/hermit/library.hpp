#ifndef HERMIT_LIBRARY_HPP
#define HERMIT_LIBRARY_HPP

#include <filesystem>
#include <exception>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <boost/dll/import.hpp>

#include "abi.h"

namespace hermit
{
    struct LibraryResult
    {
        int status{};
        int http_status{};
        std::string data;
    };

    struct LibraryRequest
    {
        std::string backend;
        std::string operation;
        std::string host{ "localhost" };
        std::string port;
        std::string model;
        std::string prompt;
        std::string method;
        std::string path;
        std::string body_json;
        std::string headers_json;
        std::string action;
        std::string content_type;
        std::string inputs_json;
        std::string tokens_json;
        std::string data_base64;
        std::string filename;
        std::string parameters_json;
        std::string media_json;
        std::string messages_json;
        unsigned int receive_count{ 1 };
        std::string api_key;
        unsigned int connect_timeout{ 10 };
        unsigned int request_timeout{ 300 };
    };

    class Library
    {
    public:
        using ChunkHandler = std::function<bool(std::string_view)>;

        explicit Library(const std::filesystem::path& path)
            : get_api_{ boost::dll::import_alias<hermit_get_api_v1>(boost::dll::fs::path{ path.native() }, "hermit_get_api_v1") }
        {
            api_ = get_api_();
            if (!api_ || api_->version != 1 || api_->size < sizeof(hermit_api_v1) || !api_->execute || !api_->release)
                throw std::runtime_error{ "Unsupported Hermit library ABI" };
        }

        Library(const Library&) = delete;
        Library& operator=(const Library&) = delete;

        // The request is a UTF-8 JSON document. Results may contain arbitrary bytes.
        LibraryResult Execute(std::string_view request, const ChunkHandler& handler = {}) const
        {
            struct CallbackState
            {
                const ChunkHandler* handler;
                std::exception_ptr error;
            } state{ &handler, {} };
            const auto callback = [](void* user, const char* data, size_t size) noexcept -> int
            {
                auto& current{ *static_cast<CallbackState*>(user) };
                try { return (*current.handler)(std::string_view{ data, size }) ? 1 : 0; }
                catch (...) { current.error = std::current_exception(); return 0; }
            };
            hermit_result_v1 raw{ api_->execute(request.data(), request.size(), handler ? +callback : nullptr, &state) };
            struct Guard
            {
                const hermit_api_v1* api;
                hermit_result_v1* result;
                ~Guard() { api->release(result); }
            } guard{ api_, &raw };
            if (state.error) std::rethrow_exception(state.error);
            return { raw.status, raw.http_status, raw.data ? std::string{ raw.data, raw.size } : std::string{} };
        }

        LibraryResult Execute(const LibraryRequest& request, const ChunkHandler& handler = {}) const
        {
            std::string json{ "{" };
            const auto field = [&json](std::string_view name, std::string_view value)
            {
                if (json.size() > 1) json += ',';
                json += '"';
                json += name;
                json += "\":\"";
                for (unsigned char character : value)
                {
                    if (character == '"' || character == '\\') { json += '\\'; json += static_cast<char>(character); }
                    else if (character < 0x20)
                    {
                        constexpr char hex[]{ "0123456789abcdef" };
                        json += "\\u00";
                        json += hex[character >> 4];
                        json += hex[character & 15];
                    }
                    else json += static_cast<char>(character);
                }
                json += '"';
            };
            const auto raw = [&json](std::string_view name, std::string_view value)
            {
                if (json.size() > 1) json += ',';
                json += '"';
                json += name;
                json += "\":";
                json += value;
            };
            field("backend", request.backend);
            field("operation", request.operation);
            field("host", request.host);
            if (!request.port.empty()) field("port", request.port);
            if (!request.model.empty()) field("model", request.model);
            if (!request.prompt.empty()) field("prompt", request.prompt);
            if (!request.method.empty()) field("method", request.method);
            if (!request.path.empty()) field("path", request.path);
            if (!request.action.empty()) field("action", request.action);
            if (!request.content_type.empty()) field("content_type", request.content_type);
            if (!request.api_key.empty()) field("api_key", request.api_key);
            if (!request.body_json.empty()) field("body_json", request.body_json);
            if (!request.headers_json.empty()) field("headers_json", request.headers_json);
            if (!request.inputs_json.empty()) field("inputs_json", request.inputs_json);
            if (!request.tokens_json.empty()) field("tokens_json", request.tokens_json);
            if (!request.data_base64.empty()) field("data_base64", request.data_base64);
            if (!request.filename.empty()) field("filename", request.filename);
            if (!request.parameters_json.empty()) raw("parameters", request.parameters_json);
            if (!request.media_json.empty()) raw("media", request.media_json);
            if (!request.messages_json.empty()) raw("messages", request.messages_json);
            if (request.operation == "websocket") raw("receive_count", std::to_string(request.receive_count));
            raw("connect_timeout", std::to_string(request.connect_timeout));
            raw("request_timeout", std::to_string(request.request_timeout));
            json += '}';
            return Execute(std::string_view{ json }, handler);
        }

    private:
        // The imported alias keeps the module loaded for the lifetime of api_.
        decltype(boost::dll::import_alias<hermit_get_api_v1>(
            std::declval<const boost::dll::fs::path&>(), "hermit_get_api_v1")) get_api_;
        const hermit_api_v1* api_{};
    };
}

#endif
