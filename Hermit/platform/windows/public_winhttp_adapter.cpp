#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "public_http_adapter.hpp"
#include "http_headers_internal.hpp"
#include "transport_timeout_internal.hpp"
#include "platform/platform_http_adapter.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef STRICT
#define STRICT
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <winhttp.h>
#ifdef IN
#undef IN
#endif
#ifdef OUT
#undef OUT
#endif
#ifdef NEAR
#undef NEAR
#endif
#ifdef FAR
#undef FAR
#endif

namespace hermit::public_api
{
    namespace
    {
        struct WinHttpHandleDeleter
        {
            void operator()(void* handle) const noexcept { if (handle) WinHttpCloseHandle(handle); }
        };
        using WinHttpHandle = std::unique_ptr<void, WinHttpHandleDeleter>;
        struct WinHttpRequestHandles
        {
            WinHttpHandle session;
            WinHttpHandle connection;
            WinHttpHandle request;
        };

        std::wstring ToWide(std::string_view value)
        {
            if (value.empty()) return {};
            const int length{ MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                internal::WindowsConversionLength(value.size()), nullptr, 0) };
            if (length == 0) throw std::runtime_error{ "Invalid UTF-8 in HTTPS request" };
            std::wstring result(static_cast<std::size_t>(length), L'\0');
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), internal::WindowsConversionLength(value.size()),
                result.data(), length);
            return result;
        }

        std::string ToUtf8(std::wstring_view value)
        {
            if (value.empty()) return {};
            const int length{ WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr) };
            std::string result(static_cast<std::size_t>(length), '\0');
            WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), length, nullptr, nullptr);
            return result;
        }

        void EnsureWinHttp(BOOL result, std::string_view operation)
        {
            if (!result) throw std::runtime_error{ std::string{ operation } + " failed with WinHTTP error "
                + std::to_string(GetLastError()) };
        }

        WinHttpRequestHandles OpenRequest(const HttpRequestData& data)
        {
            internal::ValidateHttpHeaders(data);
            WinHttpHandle session{ WinHttpOpen(L"Hermit", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0) };
            if (!session) throw std::runtime_error{ "WinHttpOpen failed with WinHTTP error " + std::to_string(GetLastError()) };
            EnsureWinHttp(WinHttpSetTimeouts(session.get(), internal::WinHttpTimeoutMilliseconds(data.options.connect_timeout),
                internal::WinHttpTimeoutMilliseconds(data.options.connect_timeout),
                internal::WinHttpTimeoutMilliseconds(data.options.request_timeout),
                internal::WinHttpTimeoutMilliseconds(data.options.request_timeout)), "WinHttpSetTimeouts");
            const std::wstring host{ ToWide(data.host) };
            WinHttpHandle connection{ WinHttpConnect(session.get(), host.c_str(),
                internal::WindowsNetworkPort(data.port), 0) };
            if (!connection) throw std::runtime_error{ "WinHttpConnect failed with WinHTTP error " + std::to_string(GetLastError()) };
            const wchar_t* method{ data.method == HttpMethod::kGet ? L"GET" : data.method == HttpMethod::kPost ? L"POST"
                : data.method == HttpMethod::kPut ? L"PUT" : data.method == HttpMethod::kPatch ? L"PATCH"
                : data.method == HttpMethod::kDelete ? L"DELETE" : data.method == HttpMethod::kHead ? L"HEAD" : L"OPTIONS" };
            const std::wstring target{ ToWide(data.target) };
            WinHttpHandle request{ WinHttpOpenRequest(connection.get(), method, target.c_str(), nullptr,
                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) };
            if (!request) throw std::runtime_error{ "WinHttpOpenRequest failed with WinHTTP error " + std::to_string(GetLastError()) };
            DWORD disabled_features{ WINHTTP_DISABLE_REDIRECTS };
            EnsureWinHttp(WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE,
                &disabled_features, sizeof(disabled_features)), "WinHttpSetOption(DISABLE_REDIRECTS)");
            std::wstring headers;
            if (data.options.authorization) headers += L"Authorization: " + ToWide(*data.options.authorization) + L"\r\n";
            if (!internal::HasHttpHeader(data, "Content-Type"))
            {
                if (!data.content_type.empty()) headers += L"Content-Type: " + ToWide(data.content_type) + L"\r\n";
                else if (data.method == HttpMethod::kPost || data.method == HttpMethod::kPut || data.method == HttpMethod::kPatch)
                    headers += L"Content-Type: application/json\r\n";
            }
            for (const auto& [name, value] : data.headers) headers += ToWide(name) + L": " + ToWide(value) + L"\r\n";
            EnsureWinHttp(WinHttpSendRequest(request.get(), headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                headers.empty() ? 0 : internal::WinHttpBufferLength(headers.size()),
                data.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(data.body.data()),
                internal::WinHttpBufferLength(data.body.size()), internal::WinHttpBufferLength(data.body.size()), 0), "WinHttpSendRequest");
            EnsureWinHttp(WinHttpReceiveResponse(request.get(), nullptr), "WinHttpReceiveResponse");
            return { std::move(session), std::move(connection), std::move(request) };
        }

        DWORD QueryStatus(HINTERNET request)
        {
            DWORD status{};
            DWORD size{ sizeof(status) };
            EnsureWinHttp(WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX), "WinHttpQueryHeaders(status)");
            return status;
        }

        std::string QueryContentType(HINTERNET request)
        {
            DWORD size{};
            WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size,
                WINHTTP_NO_HEADER_INDEX);
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size < sizeof(wchar_t)) return {};
            std::wstring value(size / sizeof(wchar_t), L'\0');
            if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                value.data(), &size, WINHTTP_NO_HEADER_INDEX)) return {};
            value.resize(size / sizeof(wchar_t));
            while (!value.empty() && value.back() == L'\0') value.pop_back();
            const int length{ WideCharToMultiByte(CP_UTF8, 0, value.data(), internal::WindowsConversionLength(value.size()), nullptr, 0, nullptr, nullptr) };
            std::string result(static_cast<std::size_t>(length), '\0');
            WideCharToMultiByte(CP_UTF8, 0, value.data(), internal::WindowsConversionLength(value.size()), result.data(), length, nullptr, nullptr);
            return result;
        }

        std::vector<std::pair<std::string, std::string>> QueryResponseHeaders(HINTERNET request)
        {
            DWORD size{};
            WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size,
                WINHTTP_NO_HEADER_INDEX);
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size < sizeof(wchar_t)) return {};
            std::wstring raw_headers(size / sizeof(wchar_t), L'\0');
            if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                raw_headers.data(), &size, WINHTTP_NO_HEADER_INDEX)) return {};
            raw_headers.resize(size / sizeof(wchar_t));
            while (!raw_headers.empty() && raw_headers.back() == L'\0') raw_headers.pop_back();

            std::vector<std::pair<std::string, std::string>> headers{};
            std::size_t line_start{};
            while (line_start < raw_headers.size())
            {
                const std::size_t line_end{ raw_headers.find(L"\r\n", line_start) };
                const std::wstring_view line{ raw_headers.data() + line_start,
                    (line_end == std::wstring::npos ? raw_headers.size() : line_end) - line_start };
                const std::size_t separator{ line.find(L':') };
                if (separator != std::wstring_view::npos)
                {
                    std::size_t value_start{ separator + 1 };
                    while (value_start < line.size() && (line[value_start] == L' ' || line[value_start] == L'\t')) ++value_start;
                    std::size_t value_end{ line.size() };
                    while (value_end > value_start && (line[value_end - 1] == L' ' || line[value_end - 1] == L'\t')) --value_end;
                    headers.emplace_back(ToUtf8(line.substr(0, separator)), ToUtf8(line.substr(value_start, value_end - value_start)));
                }
                if (line_end == std::wstring::npos) break;
                line_start = line_end + 2;
            }
            return headers;
        }

        bool ReadResponse(HINTERNET request, const HttpStreamHandler& handler, std::string* body,
            std::size_t* delivered_bytes = nullptr)
        {
            std::array<char, 16 * 1024> buffer{};
            std::uint64_t total_size{};
            for (;;)
            {
                DWORD available{};
                EnsureWinHttp(WinHttpQueryDataAvailable(request, &available), "WinHttpQueryDataAvailable");
                if (available == 0) return true;
                DWORD received{};
                EnsureWinHttp(WinHttpReadData(request, buffer.data(), static_cast<DWORD>(std::min<std::size_t>(buffer.size(), available)), &received), "WinHttpReadData");
                if (received == 0) return true;
                const std::string_view chunk{ buffer.data(), received };
                total_size += received;
                if (total_size > Tcp::kMaxResponseBodySize)
                    throw std::runtime_error{ "HTTPS response body exceeds the 128 MiB limit" };
                if (body) body->append(chunk);
                if (handler)
                {
                    if (delivered_bytes) *delivered_bytes += chunk.size();
                    if (!handler(chunk)) return false;
                }
            }
        }

        bool IsBinaryContentType(std::string_view content_type)
        {
            std::string type{ content_type.substr(0, content_type.find(';')) };
            std::transform(type.begin(), type.end(), type.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return !type.empty() && !type.starts_with("text/") && type != "application/json" && !type.ends_with("+json")
                && type != "application/xml" && !type.ends_with("+xml") && type != "application/javascript"
                && type != "application/x-www-form-urlencoded";
        }
    }

    HttpExecutor MakePlatformHttpsExecutor()
    {
        return [](const HttpRequestData& data)
        {
            WinHttpRequestHandles handles{ OpenRequest(data) };
            HINTERNET request{ handles.request.get() };
            HttpResponseData response;
            response.status_code = static_cast<int>(QueryStatus(request));
            response.content_type = QueryContentType(request);
            response.headers = QueryResponseHeaders(request);
            ReadResponse(request, {}, &response.body);
            response.is_binary = IsBinaryContentType(response.content_type);
            EnsureSuccess(response, data.accepted_status_codes);
            return response;
        };
    }

    HttpStreamExecutor MakePlatformHttpsStreamExecutor()
    {
        return [](const HttpRequestData& data, const HttpStreamHandler& handler)
        {
            if (!handler) throw std::invalid_argument{ "HTTP stream handler is required" };
            WinHttpRequestHandles handles{ OpenRequest(data) };
            HINTERNET request{ handles.request.get() };
            HttpStreamResponseData response{ static_cast<int>(QueryStatus(request)), QueryContentType(request) };
            response.headers = QueryResponseHeaders(request);
            if (response.status_code < 200 || response.status_code >= 300) return response;
            response.stopped_by_handler = !ReadResponse(request, handler, nullptr, &response.delivered_bytes);
            return response;
        };
    }
}
