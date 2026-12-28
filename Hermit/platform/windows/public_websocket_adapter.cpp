#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "public_websocket_adapter.hpp"
#include "errors.hpp"
#include "http_headers_internal.hpp"
#include "transport_timeout_internal.hpp"
#include "websocket_message_limit_internal.hpp"
#include "tcp.hpp"
#include "platform/windows/windows_api.hpp"

#include <winhttp.h>

namespace hermit::public_api
{
    namespace
    {
        struct WinHttpHandleDeleter
        {
            void operator()(void* handle) const noexcept { if (handle) WinHttpCloseHandle(handle); }
        };
        using WinHttpHandle = std::unique_ptr<void, WinHttpHandleDeleter>;

        std::wstring ToWide(std::string_view value)
        {
            if (value.empty()) return {};
            const int length{ MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                internal::WindowsConversionLength(value.size()), nullptr, 0) };
            if (length == 0) throw std::invalid_argument{ "Invalid UTF-8 in WebSocket request" };
            std::wstring result(static_cast<std::size_t>(length), L'\0');
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), internal::WindowsConversionLength(value.size()), result.data(), length);
            return result;
        }

        void EnsureWinHttp(DWORD result, std::string_view)
        {
            if (result != NO_ERROR)
                throw HttpReceiveException{} << error_info::system::ErrorCode{ boost::system::error_code{ static_cast<int>(result),
                    boost::system::system_category() } };
        }

        void EnsureWinHttp(BOOL result, std::string_view)
        {
            if (!result)
                throw HttpReceiveException{} << error_info::system::ErrorCode{ boost::system::error_code{ static_cast<int>(GetLastError()),
                    boost::system::system_category() } };
        }

        class WinHttpWebsocketConnection
        {
        public:
            explicit WinHttpWebsocketConnection(const HttpRequestData& request)
            {
                internal::ValidateHttpHeaders(request);
                session_.reset(WinHttpOpen(L"Hermit", WINHTTP_ACCESS_TYPE_NO_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
                if (!session_) throw HttpReceiveException{};
                EnsureWinHttp(WinHttpSetTimeouts(session_.get(), internal::WinHttpTimeoutMilliseconds(request.options.connect_timeout),
                    internal::WinHttpTimeoutMilliseconds(request.options.connect_timeout),
                    internal::WinHttpTimeoutMilliseconds(request.options.request_timeout),
                    internal::WinHttpTimeoutMilliseconds(request.options.request_timeout)), "WinHttpSetTimeouts");

                const std::wstring host{ ToWide(request.host) };
                connection_.reset(WinHttpConnect(session_.get(), host.c_str(),
                    internal::WindowsNetworkPort(request.port), 0));
                if (!connection_) throw HttpReceiveException{};

                const std::wstring target{ ToWide(request.target) };
                const DWORD flags{ request.secure_transport ? static_cast<DWORD>(WINHTTP_FLAG_SECURE) : 0UL };
                request_.reset(WinHttpOpenRequest(connection_.get(), L"GET", target.c_str(), nullptr,
                    WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
                if (!request_) throw HttpReceiveException{};
                DWORD disabled_features{ WINHTTP_DISABLE_REDIRECTS };
                EnsureWinHttp(WinHttpSetOption(request_.get(), WINHTTP_OPTION_DISABLE_FEATURE,
                    &disabled_features, sizeof(disabled_features)), "WinHttpSetOption(DISABLE_REDIRECTS)");
                EnsureWinHttp(WinHttpSetOption(request_.get(), WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0),
                    "WinHttpSetOption(UPGRADE_TO_WEB_SOCKET)");

                std::wstring headers{ L"User-Agent: Hermit\r\n" };
                if (request.options.authorization)
                    headers += L"Authorization: " + ToWide(*request.options.authorization) + L"\r\n";
                for (const auto& [name, value] : request.headers)
                    headers += ToWide(name) + L": " + ToWide(value) + L"\r\n";
                EnsureWinHttp(WinHttpSendRequest(request_.get(), headers.c_str(), internal::WinHttpBufferLength(headers.size()),
                    WINHTTP_NO_REQUEST_DATA, 0, 0, 0), "WinHttpSendRequest(WebSocket)");
                EnsureWinHttp(WinHttpReceiveResponse(request_.get(), nullptr), "WinHttpReceiveResponse(WebSocket)");

                DWORD status{};
                DWORD status_size{ sizeof(status) };
                EnsureWinHttp(WinHttpQueryHeaders(request_.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX),
                    "WinHttpQueryHeaders(WebSocket status)");
                if (status != 101)
                    throw HttpStatusException{} << error_info::http::response::Status{ static_cast<int>(status) };
                websocket_.reset(WinHttpWebSocketCompleteUpgrade(request_.get(), 0));
                if (!websocket_) throw HttpReceiveException{};
            }

            void SendText(std::string_view message)
            {
                constexpr std::size_t kChunkSize{ 64 * 1024 };
                if (message.empty())
                {
                    EnsureWinHttp(WinHttpWebSocketSend(websocket_.get(), WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                        nullptr, 0), "WinHttpWebSocketSend");
                    return;
                }
                std::size_t offset{};
                while (offset < message.size())
                {
                    const std::size_t length{ std::min(kChunkSize, message.size() - offset) };
                    const bool final_chunk{ offset + length == message.size() };
                    const WINHTTP_WEB_SOCKET_BUFFER_TYPE buffer_type{ final_chunk
                        ? WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE : WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE };
                    EnsureWinHttp(WinHttpWebSocketSend(websocket_.get(), buffer_type,
                        const_cast<char*>(message.data() + offset), static_cast<DWORD>(length)), "WinHttpWebSocketSend");
                    offset += length;
                }
            }

            void SendBinary(std::string_view message)
            {
                constexpr std::size_t kChunkSize{ 64 * 1024 };
                if (message.empty())
                {
                    EnsureWinHttp(WinHttpWebSocketSend(websocket_.get(), WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE,
                        nullptr, 0), "WinHttpWebSocketSend");
                    return;
                }
                std::size_t offset{};
                while (offset < message.size())
                {
                    const std::size_t length{ std::min(kChunkSize, message.size() - offset) };
                    const bool final_chunk{ offset + length == message.size() };
                    const WINHTTP_WEB_SOCKET_BUFFER_TYPE buffer_type{ final_chunk
                        ? WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE : WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE };
                    EnsureWinHttp(WinHttpWebSocketSend(websocket_.get(), buffer_type,
                        const_cast<char*>(message.data() + offset), static_cast<DWORD>(length)), "WinHttpWebSocketSend");
                    offset += length;
                }
            }

            bool Receive(WebsocketMessage& message)
            {
                std::array<char, 16 * 1024> buffer{};
                bool first_fragment{ true };
                bool is_binary{};
                for (;;)
                {
                    DWORD received{};
                    WINHTTP_WEB_SOCKET_BUFFER_TYPE buffer_type{};
                    EnsureWinHttp(WinHttpWebSocketReceive(websocket_.get(), buffer.data(),
                        static_cast<DWORD>(buffer.size()), &received, &buffer_type), "WinHttpWebSocketReceive");
                    if (buffer_type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return false;
                    const bool binary_fragment{ buffer_type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE
                        || buffer_type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE };
                    const bool text_fragment{ buffer_type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE
                        || buffer_type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE };
                    if (!binary_fragment && !text_fragment)
                        throw HttpReceiveException{};
                    if (first_fragment)
                    {
                        is_binary = binary_fragment;
                        first_fragment = false;
                    }
                    else if (is_binary != binary_fragment)
                    {
                        throw HttpReceiveException{};
                    }
                    internal::CheckWebsocketMessageSize(message.data.size(), received, Tcp::kMaxResponseBodySize);
                    message.data.append(buffer.data(), received);
                    if (buffer_type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE
                        || buffer_type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE)
                    {
                        message.binary = is_binary;
                        return true;
                    }
                }
            }

            void Close()
            {
                if (!websocket_) return;
                const DWORD result{ WinHttpWebSocketClose(websocket_.get(), WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS,
                    nullptr, 0) };
                if (result != NO_ERROR && result != ERROR_WINHTTP_OPERATION_CANCELLED)
                    EnsureWinHttp(result, "WinHttpWebSocketClose");
                websocket_.reset();
            }

            void ShutdownSend() noexcept
            {
                if (websocket_)
                    WinHttpWebSocketShutdown(websocket_.get(), WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
            }

        private:
            WinHttpHandle session_;
            WinHttpHandle connection_;
            WinHttpHandle request_;
            WinHttpHandle websocket_;
        };

        void RunWebsocket(const HttpRequestData& request, const std::vector<WebsocketMessage>& outgoing_messages,
            std::size_t incoming_message_count, const WebsocketMessageHandler& handler)
        {
            WinHttpWebsocketConnection connection{ request };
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
                if (!connection.Receive(message)) break;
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
            WinHttpWebsocketConnection connection{ request };
            std::atomic_bool stop{};
            std::exception_ptr first_error;
            std::mutex error_mutex;
            const auto record_error = [&]
            {
                const std::lock_guard lock{ error_mutex };
                if (!first_error) first_error = std::current_exception();
            };
            std::mutex callback_mutex;
            std::thread sender{ [&]
            {
                try
                {
                    while (!stop.load())
                    {
                        WebsocketMessage message;
                        WebsocketMessageSourceResult result;
                        {
                            const std::lock_guard lock{ callback_mutex };
                            if (stop.load()) break;
                            result = source(message);
                        }
                        if (result == WebsocketMessageSourceResult::kMessage)
                        {
                            if (message.binary) connection.SendBinary(message.data);
                            else connection.SendText(message.data);
                        }
                        else if (result == WebsocketMessageSourceResult::kDone) break;
                        else std::this_thread::sleep_for(std::chrono::milliseconds{ 5 });
                    }
                }
                catch (...)
                {
                    record_error();
                    stop.store(true);
                    // WinHTTP permits send-side shutdown during a receive.
                    connection.ShutdownSend();
                }
            } };

            bool handler_completed{};
            try
            {
                while (!stop.load())
                {
                    WebsocketMessage message;
                    if (!connection.Receive(message)) break;
                    const std::lock_guard lock{ callback_mutex };
                    try
                    {
                        if (!handler(message))
                        {
                            handler_completed = true;
                            stop.store(true);
                            break;
                        }
                    }
                    catch (...)
                    {
                        stop.store(true);
                        throw;
                    }
                }
            }
            catch (...)
            {
                record_error();
            }
            stop.store(true);
            sender.join();
            if (first_error) std::rethrow_exception(first_error);
            if (handler_completed)
            {
                // The peer may already have closed after the terminal message.
                try { connection.Close(); }
                catch (const HttpReceiveException&) {}
            }
            else connection.Close();
        };
    }
}
