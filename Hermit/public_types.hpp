#ifndef HERMIT_PUBLIC_TYPES_HPP
#define HERMIT_PUBLIC_TYPES_HPP

#include <functional>
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace hermit::public_api
{
    enum class HttpMethod { kGet, kPost, kPut, kPatch, kDelete, kHead, kOptions };

    using WaitCallback = std::function<void(std::chrono::milliseconds)>;
    using BinaryStorage = std::function<void(std::string_view path, std::string_view data)>;

    struct HttpTransportOptions
    {
        std::chrono::milliseconds connect_timeout{ 0 };
        std::chrono::milliseconds request_timeout{ 0 };
        std::optional<std::string> authorization;
    };

    struct HttpRequestData
    {
        std::string host;
        std::string port;
        std::string target;
        std::string body;
        std::string content_type;
        HttpMethod method{ HttpMethod::kPost };
        HttpTransportOptions options;
        std::map<std::string, std::string> headers;
    };

    struct HttpResponseData
    {
        int status_code{};
        std::string body;
        std::string content_type;
        bool is_binary{};
    };

    using HttpExecutor = std::function<HttpResponseData(const HttpRequestData&)>;
    using WebsocketHandshakeExecutor = std::function<void(const HttpRequestData&)>;
    using HttpStreamHandler = std::function<bool(std::string_view)>;
    struct HttpStreamResponseData
    {
        int status_code{};
        std::string content_type;
    };
    using HttpStreamExecutor = std::function<HttpStreamResponseData(const HttpRequestData&, const HttpStreamHandler&)>;

    // Legacy string-only boundary retained for source compatibility.
    using HttpRequest = std::function<std::string(std::string_view host, std::string_view target, std::string_view body)>;

    struct LlmBackend
    {
        virtual ~LlmBackend() = default;
        virtual std::string Complete(std::string_view prompt, int max_tokens) = 0;
        virtual std::string Chat(std::string_view messages, int max_tokens) = 0;
    };
}

#endif
