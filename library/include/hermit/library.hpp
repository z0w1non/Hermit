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
    /** Result of a synchronous call. data may contain arbitrary bytes. */
    struct LibraryResult
    {
        int status{};       /**< hermit_status_v1 value. */
        int http_status{};  /**< HTTP status, or zero when unavailable. */
        std::string data;   /**< Response bytes or a diagnostic message. */
    };

    /** Structured request. Empty optional strings are omitted from the JSON request. */
    struct LibraryRequest
    {
        std::string backend; /**< Backend identifier. */
        std::string operation; /**< Operation identifier. */
        std::string host{ "localhost" }; /**< Backend host. */
        std::string port; /**< Decimal port, or empty for the backend default. */
        std::string model; /**< Model identifier for operations that accept it. */
        std::string prompt; /**< Text input for operations that accept it. */
        std::string method; /**< HTTP method for generic requests. */
        std::string path; /**< Local HTTP target for generic requests. */
        std::string body_json; /**< JSON request body. */
        std::string headers_json; /**< JSON object of HTTP headers. */
        std::string action; /**< Operation-specific action. */
        std::string content_type; /**< Content-Type for raw requests. */
        std::string inputs_json; /**< JSON array of embedding inputs. */
        std::string tokens_json; /**< JSON array of token IDs. */
        std::string data_base64; /**< Base64-encoded binary input. */
        std::string filename; /**< Safe basename for transcription input. */
        std::string parameters_json; /**< JSON object of operation parameters. */
        std::string media_json; /**< JSON object mapping media names to base64. */
        std::string messages_json; /**< JSON array of WebSocket frames. */
        unsigned int receive_count{ 1 }; /**< Number of WebSocket frames to receive. */
        std::string api_key; /**< Optional backend authentication key. */
        unsigned int connect_timeout{ 10 }; /**< Connection timeout in seconds. */
        unsigned int request_timeout{ 300 }; /**< Request timeout in seconds. */
    };

    /** Owns the imported DLL alias for the lifetime of the wrapper. */
    class Library
    {
    public:
        /** Return false to cancel. The view is valid only during the callback. */
        using ChunkHandler = std::function<bool(std::string_view)>;

        /** Load the specified library and validate its ABI. Throws on load or version failure. */
        explicit Library(const std::filesystem::path& path)
            : get_api_{ boost::dll::import_alias<hermit_get_api_v1>(boost::dll::fs::path{ path.native() }, "hermit_get_api_v1") }
        {
            api_ = get_api_();
            if (!api_ || api_->version != 1 || api_->size < sizeof(hermit_api_v1) || !api_->execute || !api_->release)
                throw std::runtime_error{ "Unsupported Hermit library ABI" };
        }

        Library(const Library&) = delete;
        Library& operator=(const Library&) = delete;

        /** Execute UTF-8 JSON. Callback exceptions are rethrown after releasing the result. */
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

        /** Serialize a structured request and execute it synchronously. */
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
