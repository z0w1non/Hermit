#ifndef HERMIT_PUBLIC_TYPES_HPP
#define HERMIT_PUBLIC_TYPES_HPP

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
        bool secure_transport{};
        std::vector<int> accepted_status_codes;
        HttpTransportOptions options;
        std::map<std::string, std::string> headers;
    };

    struct HttpResponseData
    {
        int status_code{};
        std::string body;
        std::string content_type;
        bool is_binary{};
        std::vector<std::pair<std::string, std::string>> headers;
    };

    using HttpExecutor = std::function<HttpResponseData(const HttpRequestData&)>;
    using WebsocketHandshakeExecutor = std::function<void(const HttpRequestData&)>;
    struct WebsocketMessage
    {
        std::string data;
        bool binary{};
    };
    using WebsocketMessageHandler = std::function<bool(const WebsocketMessage&)>;
    using WebsocketExecutor = std::function<void(const HttpRequestData&, const std::vector<WebsocketMessage>&,
        std::size_t, const WebsocketMessageHandler&)>;
    inline std::vector<WebsocketMessage> MakeWebsocketTextFrames(const std::vector<std::string>& messages)
    {
        std::vector<WebsocketMessage> frames;
        frames.reserve(messages.size());
        for (const auto& message : messages) frames.push_back({ message, false });
        return frames;
    }
    enum class WebsocketMessageSourceResult
    {
        kMessage,
        kWait,
        kDone
    };
    using WebsocketMessageSource = std::function<WebsocketMessageSourceResult(std::string&)>;
    using WebsocketSessionExecutor = std::function<void(const HttpRequestData&, const WebsocketMessageSource&,
        const WebsocketMessageHandler&)>;
    using WebsocketFrameSource = std::function<WebsocketMessageSourceResult(WebsocketMessage&)>;
    using WebsocketFrameSessionExecutor = std::function<void(const HttpRequestData&, const WebsocketFrameSource&,
        const WebsocketMessageHandler&)>;
    using HttpStreamHandler = std::function<bool(std::string_view)>;
    struct HttpStreamResponseData
    {
        int status_code{};
        std::string content_type;
        bool stopped_by_handler{};
        std::size_t delivered_bytes{};
        std::vector<std::pair<std::string, std::string>> headers;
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
