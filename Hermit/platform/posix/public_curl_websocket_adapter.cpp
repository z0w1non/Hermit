#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <curl/curl.h>
#include <curl/websockets.h>

#include "public_websocket_adapter.hpp"
#include "errors.hpp"
#include "http_headers_internal.hpp"
#include "websocket_message_limit_internal.hpp"
#include "platform/posix/curl_runtime.hpp"
#include "tcp.hpp"

#if LIBCURL_VERSION_NUM < 0x075600
#error "libcurl 7.86.0 or newer is required for WebSocket support"
#endif

namespace hermit::public_api
{
    namespace
    {
        struct CurlHandleDeleter
        {
            void operator()(CURL* handle) const noexcept
            {
                if (handle) curl_easy_cleanup(handle);
            }
        };
        using CurlHandle = std::unique_ptr<CURL, CurlHandleDeleter>;

        struct CurlHeaderListDeleter
        {
            void operator()(curl_slist* headers) const noexcept
            {
                if (headers) curl_slist_free_all(headers);
            }
        };
        using CurlHeaderList = std::unique_ptr<curl_slist, CurlHeaderListDeleter>;

        void EnsureCurl(CURLcode result, std::string_view, const char* = nullptr)
        {
            if (result == CURLE_OK) return;
            throw HttpReceiveException{};
        }

        template<typename Value>
        void SetCurlOption(CURL* handle, CURLoption option, Value value)
        {
            EnsureCurl(curl_easy_setopt(handle, option, value), "curl_easy_setopt(WebSocket)");
        }

        long TimeoutMilliseconds(std::chrono::milliseconds timeout)
        {
            if (timeout.count() <= 0) return 0;
            return static_cast<long>(std::min<std::int64_t>(timeout.count(), std::numeric_limits<long>::max()));
        }

        std::optional<std::chrono::steady_clock::time_point> MakeDeadline(std::chrono::milliseconds timeout)
        {
            if (timeout <= std::chrono::milliseconds::zero()) return std::nullopt;
            return std::chrono::steady_clock::now() + timeout;
        }

        std::string BuildWebsocketUrl(const HttpRequestData& request)
        {
            if (request.host.empty()) throw std::runtime_error{ "WebSocket request host is empty" };
            std::string host{ request.host };
            if ((host.front() == '[') != (host.back() == ']'))
                throw std::runtime_error{ "WebSocket request host has mismatched IPv6 brackets" };
            if (host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
            if (host.empty() || std::any_of(host.begin(), host.end(), [](unsigned char character)
                { return character <= 0x20 || character == 0x7f || character == '/' || character == '?'
                    || character == '#' || character == '@' || character == '\\'; }))
            {
                throw std::runtime_error{ "WebSocket request host is invalid" };
            }
            if (!request.port.empty())
            {
                unsigned int port{};
                const auto [end, error]{ std::from_chars(request.port.data(), request.port.data() + request.port.size(), port) };
                if (error != std::errc{} || end != request.port.data() + request.port.size() || port == 0 || port > 65535)
                    throw std::runtime_error{ "WebSocket request port is invalid" };
            }
            if (request.target.empty() || request.target.front() != '/'
                || request.target.find_first_of("#\\\r\n\t ") != std::string::npos)
            {
                throw std::runtime_error{ "WebSocket request target must be an absolute path without fragments or whitespace" };
            }

            const bool ipv6{ host.find(':') != std::string::npos };
            std::string url{ request.secure_transport ? "wss://" : "ws://" };
            if (ipv6) url += '[';
            url += host;
            if (ipv6) url += ']';
            if (!request.port.empty()) url += ':' + request.port;
            else if (request.secure_transport) url += ":443";
            else url += ":80";
            url += request.target;
            return url;
        }

        bool HeaderNameEquals(std::string_view lhs, std::string_view rhs)
        {
            return lhs.size() == rhs.size() && std::equal(lhs.begin(), lhs.end(), rhs.begin(),
                [](unsigned char left, unsigned char right) { return std::tolower(left) == std::tolower(right); });
        }

        void AppendHeader(CurlHeaderList& headers, std::string_view name, std::string_view value)
        {
            if (name.empty() || name.find_first_of(":\r\n") != std::string_view::npos
                || value.find_first_of("\r\n") != std::string_view::npos)
            {
                throw std::runtime_error{ "Invalid WebSocket header name or value" };
            }
            const std::string header{ std::string{ name } + ": " + std::string{ value } };
            curl_slist* appended{ curl_slist_append(headers.get(), header.c_str()) };
            if (!appended) throw std::bad_alloc{};
            headers.release();
            headers.reset(appended);
        }

        class CurlWebsocketConnection
        {
        public:
            explicit CurlWebsocketConnection(const HttpRequestData& request)
                : request_timeout_{ request.options.request_timeout }
            {
                internal::ValidateHttpHeaders(request);
                posix::EnsureCurlInitialized();
                handle_.reset(curl_easy_init());
                if (!handle_) throw std::bad_alloc{};
                error_buffer_.fill('\0');
                const std::string url{ BuildWebsocketUrl(request) };
                SetCurlOption(handle_.get(), CURLOPT_ERRORBUFFER, error_buffer_.data());
                SetCurlOption(handle_.get(), CURLOPT_URL, url.c_str());
                SetCurlOption(handle_.get(), CURLOPT_PROTOCOLS_STR, "ws,wss");
                SetCurlOption(handle_.get(), CURLOPT_FOLLOWLOCATION, 0L);
                SetCurlOption(handle_.get(), CURLOPT_NOSIGNAL, 1L);
                SetCurlOption(handle_.get(), CURLOPT_SSL_VERIFYPEER, 1L);
                SetCurlOption(handle_.get(), CURLOPT_SSL_VERIFYHOST, 2L);
                SetCurlOption(handle_.get(), CURLOPT_PATH_AS_IS, 1L);
                SetCurlOption(handle_.get(), CURLOPT_CONNECT_ONLY, 2L);
                SetCurlOption(handle_.get(), CURLOPT_USERAGENT, "Hermit");

                const long connect_timeout{ TimeoutMilliseconds(request.options.connect_timeout) };
                if (connect_timeout > 0) SetCurlOption(handle_.get(), CURLOPT_CONNECTTIMEOUT_MS, connect_timeout);
                const long request_timeout{ TimeoutMilliseconds(request.options.request_timeout) };
                if (request_timeout > 0) SetCurlOption(handle_.get(), CURLOPT_TIMEOUT_MS, request_timeout);

                bool authorization_header{};
                for (const auto& [name, value] : request.headers)
                {
                    AppendHeader(headers_, name, value);
                    if (HeaderNameEquals(name, "authorization")) authorization_header = true;
                }
                if (request.options.authorization && !authorization_header)
                    AppendHeader(headers_, "Authorization", *request.options.authorization);
                if (headers_) SetCurlOption(handle_.get(), CURLOPT_HTTPHEADER, headers_.get());

                const CURLcode handshake_result{ curl_easy_perform(handle_.get()) };
                long status{};
                EnsureCurl(curl_easy_getinfo(handle_.get(), CURLINFO_RESPONSE_CODE, &status), "curl_easy_getinfo(WebSocket status)");
                if (status != 0 && status != 101)
                    throw HttpStatusException{} << error_info::http::response::Status{ static_cast<int>(status) };
                if (handshake_result != CURLE_OK) throw HttpReceiveException{};
                if (status != 101) throw HttpReceiveException{};
                EnsureCurl(curl_easy_getinfo(handle_.get(), CURLINFO_ACTIVESOCKET, &socket_),
                    "curl_easy_getinfo(WebSocket socket)");
                if (socket_ == CURL_SOCKET_BAD) throw HttpReceiveException{};
            }

            bool Receive(WebsocketMessage& message,
                const std::optional<std::chrono::steady_clock::time_point>& deadline,
                const std::function<void()>& on_wait = {})
            {
                std::array<char, 64 * 1024> buffer{};
                std::string payload;
                std::optional<bool> is_binary;
                for (;;)
                {
                    size_t received{};
                    const curl_ws_frame* metadata{};
                    const CURLcode result{ curl_ws_recv(handle_.get(), buffer.data(), buffer.size(), &received, &metadata) };
                    if (result == CURLE_AGAIN)
                    {
                        WaitSocket(POLLIN, deadline, on_wait);
                        continue;
                    }
                    if (result == CURLE_GOT_NOTHING) return false;
                    EnsureCurl(result, "curl_ws_recv", error_buffer_.data());
                    if (!metadata) throw HttpReceiveException{};

                    if ((metadata->flags & CURLWS_CLOSE) != 0)
                    {
                        peer_closed_ = true;
                        SendFrame(buffer.data(), received, CURLWS_CLOSE);
                        return false;
                    }
                    if ((metadata->flags & (CURLWS_PING | CURLWS_PONG)) != 0) continue;

                    const bool frame_starts_message{ !is_binary.has_value() };
                    const bool frame_is_binary{ (metadata->flags & CURLWS_BINARY) != 0 };
                    const unsigned int frame_type{ static_cast<unsigned int>(metadata->flags)
                        & (CURLWS_TEXT | CURLWS_BINARY) };
                    if (frame_type != CURLWS_TEXT && frame_type != CURLWS_BINARY)
                        throw HttpReceiveException{};
                    if (frame_starts_message && !is_binary) is_binary = frame_is_binary;
                    else if (*is_binary != frame_is_binary)
                        throw HttpReceiveException{};

                    internal::CheckWebsocketMessageSize(payload.size(), received, Tcp::kMaxResponseBodySize);
                    payload.append(buffer.data(), received);
                    if (metadata->bytesleft == 0 && (metadata->flags & CURLWS_CONT) == 0)
                    {
                        message.data = std::move(payload);
                        message.binary = *is_binary;
                        return true;
                    }
                }
            }

            void SendText(std::string_view message)
            {
                SendFrame(message.data(), message.size(), CURLWS_TEXT);
            }

            void SendBinary(std::string_view message)
            {
                SendFrame(message.data(), message.size(), CURLWS_BINARY);
            }

            void Close()
            {
                if (peer_closed_) return;
                SendFrame("", 0, CURLWS_CLOSE);
                const auto deadline{ MakeDeadline(request_timeout_) };
                for (;;)
                {
                    WebsocketMessage ignored;
                    if (!Receive(ignored, deadline)) return;
                    if (deadline && std::chrono::steady_clock::now() >= *deadline)
                        throw HttpReceiveException{};
                }
            }

        private:
            void WaitSocket(short events, const std::optional<std::chrono::steady_clock::time_point>& deadline,
                const std::function<void()>& on_wait = {})
            {
                for (;;)
                {
                    int timeout{ 50 };
                    if (deadline)
                    {
                        const auto remaining{ std::chrono::duration_cast<std::chrono::milliseconds>(
                            *deadline - std::chrono::steady_clock::now()).count() };
                        if (remaining <= 0) throw HttpReceiveException{};
                        timeout = static_cast<int>(std::min<std::int64_t>(remaining, timeout));
                    }
                    pollfd descriptor{ static_cast<int>(socket_), events, 0 };
                    const int result{ poll(&descriptor, 1, timeout) };
                    if (result > 0)
                    {
                        if ((descriptor.revents & POLLNVAL) != 0)
                            throw HttpReceiveException{};
                        return;
                    }
                    if (result == 0)
                    {
                        if (deadline && std::chrono::steady_clock::now() >= *deadline)
                            throw HttpReceiveException{};
                        if (on_wait) on_wait();
                        continue;
                    }
                    if (errno == EINTR) continue;
                    throw HttpReceiveException{};
                }
            }

            void SendFrame(const char* data, size_t size, unsigned int flags)
            {
                size_t offset{};
                const auto deadline{ MakeDeadline(request_timeout_) };
                do
                {
                    size_t sent{};
                    const CURLcode result{ curl_ws_send(handle_.get(), data + offset, size - offset,
                        &sent, 0, flags) };
                    if (result == CURLE_AGAIN)
                    {
                        WaitSocket(POLLOUT, deadline);
                        continue;
                    }
                    EnsureCurl(result, "curl_ws_send", error_buffer_.data());
                    if (sent == 0 && offset < size)
                    {
                        WaitSocket(POLLOUT, deadline);
                        continue;
                    }
                    offset += sent;
                } while (offset < size);
            }

            CurlHandle handle_;
            CurlHeaderList headers_;
            std::array<char, CURL_ERROR_SIZE> error_buffer_{};
            curl_socket_t socket_{ CURL_SOCKET_BAD };
            std::chrono::milliseconds request_timeout_{};
            bool peer_closed_{};
        };

        void RunWebsocket(const HttpRequestData& request, const std::vector<WebsocketMessage>& outgoing_messages,
            std::size_t incoming_message_count, const WebsocketMessageHandler& handler)
        {
            CurlWebsocketConnection connection{ request };
            for (const auto& message : outgoing_messages)
            {
                if (message.binary) connection.SendBinary(message.data);
                else connection.SendText(message.data);
            }
            bool handler_completed{};
            std::size_t received_count{};
            for (std::size_t index{}; index < incoming_message_count; ++index)
            {
                WebsocketMessage message;
                if (!connection.Receive(message, MakeDeadline(request.options.request_timeout))) break;
                ++received_count;
                if (handler && !handler(message)) { handler_completed = true; break; }
            }
            if (handler_completed || (incoming_message_count > 0 && received_count == incoming_message_count))
            {
                try { connection.Close(); }
                catch (const HttpReceiveException&) {}
            }
            else connection.Close();
        }
    }

    WebsocketHandshakeExecutor MakeWebsocketHandshakeExecutor()
    {
        const WebsocketExecutor executor{ MakeWebsocketExecutor() };
        return [executor](const HttpRequestData& request) { executor(request, {}, 0, {}); };
    }

    WebsocketExecutor MakeWebsocketExecutor()
    {
        return [](const HttpRequestData& request, const std::vector<WebsocketMessage>& outgoing_messages,
            std::size_t incoming_message_count, const WebsocketMessageHandler& handler)
        {
            RunWebsocket(request, outgoing_messages, incoming_message_count, handler);
        };
    }

    WebsocketSessionExecutor MakeWebsocketSessionExecutor()
    {
        const WebsocketFrameSessionExecutor executor{ MakeWebsocketFrameSessionExecutor() };
        return [executor](const HttpRequestData& request, const WebsocketMessageSource& source,
            const WebsocketMessageHandler& handler)
        {
            if (!source) throw std::invalid_argument{ "WebSocket session source is required" };
            const WebsocketFrameSource frame_source{ [&source](WebsocketMessage& message)
            {
                message.binary = false;
                return source(message.data);
            } };
            executor(request, frame_source, handler);
        };
    }

    WebsocketFrameSessionExecutor MakeWebsocketFrameSessionExecutor()
    {
        return [](const HttpRequestData& request, const WebsocketFrameSource& source,
            const WebsocketMessageHandler& handler)
        {
            if (!source || !handler) throw std::invalid_argument{ "WebSocket frame session source and handler are required" };
            CurlWebsocketConnection connection{ request };
            bool source_done{};
            const auto pump_source{ [&]
            {
                if (source_done) return;
                WebsocketMessage outgoing;
                const WebsocketMessageSourceResult result{ source(outgoing) };
                if (result == WebsocketMessageSourceResult::kMessage)
                {
                    if (outgoing.binary) connection.SendBinary(outgoing.data);
                    else connection.SendText(outgoing.data);
                }
                else if (result == WebsocketMessageSourceResult::kDone) source_done = true;
            } };
            bool handler_completed{};
            for (;;)
            {
                pump_source();

                WebsocketMessage incoming;
                if (!connection.Receive(incoming, MakeDeadline(request.options.request_timeout), pump_source)) break;
                if (!handler(incoming)) { handler_completed = true; break; }
            }
            if (handler_completed)
            {
                try { connection.Close(); }
                catch (const HttpReceiveException&) {}
            }
            else connection.Close();
        };
    }
}
