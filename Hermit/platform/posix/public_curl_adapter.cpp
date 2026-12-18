#include "public_http_adapter.hpp"
#include "http_headers_internal.hpp"
#include "platform/platform_http_adapter.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <curl/curl.h>

#include "platform/posix/curl_runtime.hpp"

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

        struct CurlTransferState
        {
            std::string* response_body{};
            const HttpStreamHandler* stream_handler{};
            std::vector<std::pair<std::string, std::string>> response_headers;
            std::uint64_t received_size{};
            std::size_t delivered_bytes{};
            long response_status{};
            bool stopped_by_handler{};
            std::exception_ptr callback_exception;
        };

        void EnsureCurl(CURLcode result, std::string_view operation)
        {
            if (result != CURLE_OK)
            {
                throw std::runtime_error{ std::string{ operation } + " failed: " + curl_easy_strerror(result) };
            }
        }

        template<typename Value>
        void SetCurlOption(CURL* handle, CURLoption option, Value value)
        {
            EnsureCurl(curl_easy_setopt(handle, option, value), "curl_easy_setopt");
        }

        long TimeoutMilliseconds(std::chrono::milliseconds timeout)
        {
            if (timeout.count() <= 0) return 0;
            return static_cast<long>(std::min<std::int64_t>(timeout.count(), std::numeric_limits<long>::max()));
        }

        bool HeaderNameEquals(std::string_view lhs, std::string_view rhs)
        {
            return lhs.size() == rhs.size() && std::equal(lhs.begin(), lhs.end(), rhs.begin(),
                [](unsigned char left, unsigned char right)
                {
                    return std::tolower(left) == std::tolower(right);
                });
        }

        std::string BuildUrl(const HttpRequestData& data)
        {
            if (data.host.empty()) throw std::runtime_error{ "HTTPS request host is empty" };

            std::string host{ data.host };
            if ((host.front() == '[') != (host.back() == ']'))
            {
                throw std::runtime_error{ "HTTPS request host has mismatched IPv6 brackets" };
            }
            if (host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
            if (host.empty() || std::any_of(host.begin(), host.end(), [](unsigned char character)
                {
                    return character <= 0x20 || character == 0x7f || character == '/' || character == '?'
                        || character == '#' || character == '@' || character == '\\';
                }))
            {
                throw std::runtime_error{ "HTTPS request host is invalid" };
            }
            if (!data.port.empty())
            {
                unsigned int port{};
                const auto [end, error]{ std::from_chars(data.port.data(), data.port.data() + data.port.size(), port) };
                if (error != std::errc{} || end != data.port.data() + data.port.size() || port == 0 || port > 65535)
                {
                    throw std::runtime_error{ "HTTPS request port is invalid" };
                }
            }
            const bool is_ipv6{ host.find(':') != std::string::npos };
            std::string url{ "https://" };
            if (is_ipv6) url += '[';
            url += host;
            if (is_ipv6) url += ']';
            if (!data.port.empty()) url += ':' + data.port;
            if (data.target.empty() || data.target.front() != '/') url += '/';
            url += data.target;
            return url;
        }

        void AppendHeader(CurlHeaderList& headers, std::string_view name, std::string_view value)
        {
            if (name.empty() || name.find_first_of("\r\n:") != std::string_view::npos
                || value.find_first_of("\r\n") != std::string_view::npos)
            {
                throw std::runtime_error{ "Invalid HTTP header name or value" };
            }
            const std::string header{ std::string{ name } + ": " + std::string{ value } };
            curl_slist* appended{ curl_slist_append(headers.get(), header.c_str()) };
            if (!appended) throw std::bad_alloc{};
            headers.release();
            headers.reset(appended);
        }

        bool HasHeader(const HttpRequestData& data, std::string_view name)
        {
            return std::any_of(data.headers.begin(), data.headers.end(), [name](const auto& header)
            {
                return HeaderNameEquals(header.first, name);
            });
        }

        std::size_t WriteResponseBody(char* data, std::size_t element_size, std::size_t element_count,
            void* user_data) noexcept
        {
            auto& state{ *static_cast<CurlTransferState*>(user_data) };
            if (element_size != 0 && element_count > std::numeric_limits<std::size_t>::max() / element_size) return 0;
            const std::size_t size{ element_size * element_count };
            try
            {
                state.received_size += size;
                if (state.received_size > Tcp::kMaxResponseBodySize)
                {
                    throw std::runtime_error{ "HTTPS response body exceeds the 128 MiB limit" };
                }
                const std::string_view chunk{ data, size };
                if (state.response_body) state.response_body->append(chunk);
                if (state.response_status >= 200 && state.response_status < 300
                    && state.stream_handler && *state.stream_handler)
                {
                    state.delivered_bytes += size;
                    if (!(*state.stream_handler)(chunk))
                    {
                        state.stopped_by_handler = true;
                        return 0;
                    }
                }
                return size;
            }
            catch (...)
            {
                state.callback_exception = std::current_exception();
                return 0;
            }
        }

        std::size_t ReadResponseHeader(char* data, std::size_t element_size, std::size_t element_count,
            void* user_data) noexcept
        {
            auto& state{ *static_cast<CurlTransferState*>(user_data) };
            if (element_size != 0 && element_count > std::numeric_limits<std::size_t>::max() / element_size) return 0;
            const std::size_t size{ element_size * element_count };
            try
            {
                const std::string_view line{ data, size };
                if (line.starts_with("HTTP/"))
                {
                    state.response_headers.clear();
                    state.response_status = 0;
                    state.received_size = 0;
                    if (state.response_body) state.response_body->clear();
                    const std::size_t separator{ line.find(' ') };
                    if (separator != std::string_view::npos)
                    {
                        const std::size_t status_start{ line.find_first_not_of(' ', separator) };
                        if (status_start != std::string_view::npos)
                        {
                            const std::size_t status_end{ line.find_first_of(" \r\n", status_start) };
                            const std::string_view status_text{ line.substr(status_start,
                                status_end == std::string_view::npos ? line.size() - status_start : status_end - status_start) };
                            const auto [end, error]{ std::from_chars(status_text.data(), status_text.data() + status_text.size(),
                                state.response_status) };
                            if (error != std::errc{} || end != status_text.data() + status_text.size())
                            {
                                throw std::runtime_error{ "Invalid HTTP status line" };
                            }
                        }
                    }
                    return size;
                }

                const std::size_t separator{ line.find(':') };
                if (separator == std::string_view::npos) return size;

                std::size_t value_start{ separator + 1 };
                while (value_start < line.size() && (line[value_start] == ' ' || line[value_start] == '\t')) ++value_start;
                std::size_t value_end{ line.size() };
                while (value_end > value_start && (line[value_end - 1] == '\r' || line[value_end - 1] == '\n'
                    || line[value_end - 1] == ' ' || line[value_end - 1] == '\t')) --value_end;

                const std::string_view name{ line.substr(0, separator) };
                const std::string_view value{ line.substr(value_start, value_end - value_start) };
                state.response_headers.emplace_back(std::string{ name }, std::string{ value });
                return size;
            }
            catch (...)
            {
                state.callback_exception = std::current_exception();
                return 0;
            }
        }

        void ConfigureRequest(CURL* handle, const HttpRequestData& data, CurlTransferState& state,
            CurlHeaderList& request_headers, char* error_buffer)
        {
            internal::ValidateHttpHeaders(data);
            const std::string url{ BuildUrl(data) };
            SetCurlOption(handle, CURLOPT_ERRORBUFFER, error_buffer);
            SetCurlOption(handle, CURLOPT_URL, url.c_str());
            SetCurlOption(handle, CURLOPT_PROTOCOLS_STR, "https");
            SetCurlOption(handle, CURLOPT_FOLLOWLOCATION, 0L);
            SetCurlOption(handle, CURLOPT_NOSIGNAL, 1L);
            SetCurlOption(handle, CURLOPT_SSL_VERIFYPEER, 1L);
            SetCurlOption(handle, CURLOPT_SSL_VERIFYHOST, 2L);
            SetCurlOption(handle, CURLOPT_PATH_AS_IS, 1L);

            const long connect_timeout{ TimeoutMilliseconds(data.options.connect_timeout) };
            if (connect_timeout > 0) SetCurlOption(handle, CURLOPT_CONNECTTIMEOUT_MS, connect_timeout);
            const long request_timeout{ TimeoutMilliseconds(data.options.request_timeout) };
            if (request_timeout > 0) SetCurlOption(handle, CURLOPT_TIMEOUT_MS, request_timeout);

            const char* method{ data.method == HttpMethod::kGet ? "GET" : data.method == HttpMethod::kPost ? "POST"
                : data.method == HttpMethod::kPut ? "PUT" : data.method == HttpMethod::kPatch ? "PATCH"
                : data.method == HttpMethod::kDelete ? "DELETE" : data.method == HttpMethod::kHead ? "HEAD" : "OPTIONS" };
            SetCurlOption(handle, CURLOPT_CUSTOMREQUEST, method);
            if (!data.body.empty() || data.method == HttpMethod::kPost || data.method == HttpMethod::kPut
                || data.method == HttpMethod::kPatch)
            {
                SetCurlOption(handle, CURLOPT_POSTFIELDS, data.body.data());
                SetCurlOption(handle, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(data.body.size()));
            }
            if (data.method == HttpMethod::kHead) SetCurlOption(handle, CURLOPT_NOBODY, 1L);

            if (data.options.authorization) AppendHeader(request_headers, "Authorization", *data.options.authorization);
            if (!data.content_type.empty() && !HasHeader(data, "Content-Type"))
            {
                AppendHeader(request_headers, "Content-Type", data.content_type);
            }
            else if (!HasHeader(data, "Content-Type")
                && (data.method == HttpMethod::kPost || data.method == HttpMethod::kPut || data.method == HttpMethod::kPatch))
            {
                AppendHeader(request_headers, "Content-Type", "application/json");
            }
            for (const auto& [name, value] : data.headers) AppendHeader(request_headers, name, value);
            if (request_headers) SetCurlOption(handle, CURLOPT_HTTPHEADER, request_headers.get());

            SetCurlOption(handle, CURLOPT_HEADERFUNCTION, &ReadResponseHeader);
            SetCurlOption(handle, CURLOPT_HEADERDATA, &state);
            SetCurlOption(handle, CURLOPT_WRITEFUNCTION, &WriteResponseBody);
            SetCurlOption(handle, CURLOPT_WRITEDATA, &state);
        }

        void PerformRequest(CURL* handle, CurlTransferState& state, char* error_buffer)
        {
            const CURLcode result{ curl_easy_perform(handle) };
            if (state.callback_exception) std::rethrow_exception(state.callback_exception);
            if (state.stopped_by_handler && result == CURLE_WRITE_ERROR) return;
            if (result != CURLE_OK)
            {
                const std::string_view detail{ error_buffer[0] == '\0' ? curl_easy_strerror(result) : error_buffer };
                throw std::runtime_error{ std::string{ "HTTPS request failed: " } + std::string{ detail } };
            }
        }

        HttpResponseData GetResponse(CURL* handle, CurlTransferState& state)
        {
            HttpResponseData response;
            long status_code{};
            EnsureCurl(curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status_code), "curl_easy_getinfo(response code)");
            response.status_code = static_cast<int>(status_code);
            char* content_type{};
            EnsureCurl(curl_easy_getinfo(handle, CURLINFO_CONTENT_TYPE, &content_type), "curl_easy_getinfo(content type)");
            if (content_type) response.content_type = content_type;
            if (state.response_body) response.body = std::move(*state.response_body);
            response.headers = std::move(state.response_headers);

            std::string media_type{ response.content_type.substr(0, response.content_type.find(';')) };
            std::transform(media_type.begin(), media_type.end(), media_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            response.is_binary = !media_type.empty() && !media_type.starts_with("text/") && media_type != "application/json"
                && !media_type.ends_with("+json") && media_type != "application/xml" && !media_type.ends_with("+xml")
                && media_type != "application/javascript" && media_type != "application/x-www-form-urlencoded";
            return response;
        }

        template<typename Response>
        Response RunRequest(const HttpRequestData& data, const HttpStreamHandler* stream_handler)
        {
            posix::EnsureCurlInitialized();

            CurlHandle handle{ curl_easy_init() };
            if (!handle) throw std::runtime_error{ "curl_easy_init failed" };
            HttpResponseData full_response;
            CurlTransferState state;
            if constexpr (std::is_same_v<Response, HttpResponseData>) state.response_body = &full_response.body;
            state.stream_handler = stream_handler;
            CurlHeaderList request_headers;
            char error_buffer[CURL_ERROR_SIZE]{};
            ConfigureRequest(handle.get(), data, state, request_headers, error_buffer);
            PerformRequest(handle.get(), state, error_buffer);

            if constexpr (std::is_same_v<Response, HttpResponseData>)
            {
                full_response = GetResponse(handle.get(), state);
                EnsureSuccess(full_response, data.accepted_status_codes);
                return full_response;
            }
            else
            {
                HttpResponseData response{ GetResponse(handle.get(), state) };
                HttpStreamResponseData streamed{ response.status_code, std::move(response.content_type), state.stopped_by_handler };
                streamed.delivered_bytes = state.delivered_bytes;
                streamed.headers = std::move(response.headers);
                return streamed;
            }
        }
    }

    HttpExecutor MakePlatformHttpsExecutor()
    {
        return [](const HttpRequestData& data)
        {
            return RunRequest<HttpResponseData>(data, nullptr);
        };
    }

    HttpStreamExecutor MakePlatformHttpsStreamExecutor()
    {
        return [](const HttpRequestData& data, const HttpStreamHandler& handler)
        {
            if (!handler) throw std::invalid_argument{ "HTTP stream handler is required" };
            return RunRequest<HttpStreamResponseData>(data, &handler);
        };
    }
}
