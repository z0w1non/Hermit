#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <boost/beast/version.hpp>

#include "nlohmann/json.hpp"

#include "public_http_adapter.hpp"
#include "http_headers_internal.hpp"
#include "platform/platform_http_adapter.hpp"
#include "errors.hpp"
#include "backend_failure_internal.hpp"
#include "json_object_keys_internal.hpp"

namespace hermit::public_api
{
    namespace
    {
        constexpr boost::beast::http::verb ToBeastMethod(HttpMethod method) noexcept
        {
            using Verb = boost::beast::http::verb;
            switch (method)
            {
            case HttpMethod::kGet: return Verb::get;
            case HttpMethod::kPost: return Verb::post;
            case HttpMethod::kPut: return Verb::put;
            case HttpMethod::kPatch: return Verb::patch;
            case HttpMethod::kDelete: return Verb::delete_;
            case HttpMethod::kHead: return Verb::head;
            case HttpMethod::kOptions: return Verb::options;
            }
            return Verb::post;
        }

        constexpr HttpMethod FromBeastMethod(boost::beast::http::verb method) noexcept
        {
            using Verb = boost::beast::http::verb;
            switch (method)
            {
            case Verb::get: return HttpMethod::kGet;
            case Verb::put: return HttpMethod::kPut;
            case Verb::patch: return HttpMethod::kPatch;
            case Verb::delete_: return HttpMethod::kDelete;
            case Verb::head: return HttpMethod::kHead;
            case Verb::options: return HttpMethod::kOptions;
            default: return HttpMethod::kPost;
            }
        }

        static_assert([]
        {
            constexpr std::array methods{ HttpMethod::kGet, HttpMethod::kPost, HttpMethod::kPut,
                HttpMethod::kPatch, HttpMethod::kDelete, HttpMethod::kHead, HttpMethod::kOptions };
            for (const auto method : methods)
                if (FromBeastMethod(ToBeastMethod(method)) != method) return false;
            return true;
        }());

        std::optional<std::uint64_t> GetRetryAfterSeconds(const HttpResponseData& response)
        {
            std::optional<std::uint64_t> result;
            bool seen{};
            for (const auto& [name, value] : response.headers)
            {
                constexpr std::string_view header{ "retry-after" };
                if (!std::ranges::equal(name, header,
                    [](unsigned char left, unsigned char right) { return std::tolower(left) == right; })) continue;
                if (seen) return std::nullopt;
                seen = true;
                std::string_view text{ value };
                const auto begin{ text.find_first_not_of(" \t") };
                if (begin == std::string_view::npos) continue;
                text = text.substr(begin, text.find_last_not_of(" \t") - begin + 1);
                std::uint64_t seconds{};
                const auto parsed{ std::from_chars(text.data(), text.data() + text.size(), seconds) };
                if (parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size()) result = seconds;
            }
            return result;
        }

        std::string GetRustFrontendNotSupportedMessage(const HttpResponseData& response)
        {
            if (response.status_code != 501) return {};
            try
            {
                const nlohmann::json error = hermit::internal::ParseJsonWithUniqueKeys(response.body);
                if (error.is_object() && error.contains("error") && error.at("error").is_object()
                    && error.at("error").contains("message") && error.at("error").at("message").is_string())
                {
                    std::string message{ error.at("error").at("message").get<std::string>() };
                    if (message.find("Rust frontend") != std::string::npos) return message;
                }
            }
            catch (const nlohmann::json::exception&)
            {
                // Preserve the ordinary status exception for unrecognized response bodies.
            }
            catch (const std::invalid_argument&)
            {
                // Ambiguous error bodies cannot identify a frontend reliably.
            }
            return {};
        }

        bool IsBinaryContentType(std::string_view content_type)
        {
            if (content_type.empty()) return false;
            std::string media_type{ content_type.substr(0, content_type.find(';')) };
            std::transform(media_type.begin(), media_type.end(), media_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (media_type.starts_with("text/")) return false;
            if (media_type == "application/json" || media_type.ends_with("+json")
                || media_type == "application/xml" || media_type.ends_with("+xml")
                || media_type == "application/javascript" || media_type == "application/x-www-form-urlencoded"
                || media_type == "application/graphql-response+json") return false;
            return true;
        }

        Tcp::Request MakeTcpRequest(const HttpRequestData& data)
        {
            const auto method{ ToBeastMethod(data.method) };
            Tcp::Request request{ method, data.target, 11 };
            request.set(boost::beast::http::field::host, data.host);
            request.set(boost::beast::http::field::user_agent, BOOST_BEAST_VERSION_STRING);
            request.body() = data.body;
            request.prepare_payload();
            if (!data.content_type.empty())
                request.set(boost::beast::http::field::content_type, data.content_type);
            else if (data.method == HttpMethod::kPost || data.method == HttpMethod::kPut || data.method == HttpMethod::kPatch)
                request.set(boost::beast::http::field::content_type, "application/json");
            if (data.options.authorization) request.set(boost::beast::http::field::authorization, *data.options.authorization);
            for (const auto& [name, value] : data.headers) request.set(name, value);
            return request;
        }
    }

    void EnsureSuccess(const HttpResponseData& response, const std::vector<int>& accepted_status_codes)
    {
        if ((response.status_code < 200 || response.status_code >= 300)
            && std::find(accepted_status_codes.begin(), accepted_status_codes.end(), response.status_code) == accepted_status_codes.end())
        {
            if (const std::string message{ GetRustFrontendNotSupportedMessage(response) }; !message.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Rust frontend does not support this operation; set VLLM_USE_RUST_FRONTEND=0 to use the Python frontend" });
            }
            auto error{ HttpStatusException{}
                << hermit::internal::FailureInfo{ hermit::internal::ClassifyFailure(response.status_code, false, true, false) }
                << error_info::http::response::Status{ response.status_code }
                << error_info::http::response::Reason{ std::to_string(response.status_code) } };
            if (response.status_code == 429 || response.status_code == 503)
                if (const auto seconds{ GetRetryAfterSeconds(response) }; seconds)
                    error << hermit::internal::RetryAfterSeconds{ *seconds };
            hermit::ThrowException(error);
        }
    }

    HttpRequestData MakeHttpRequestData(std::string_view host, std::string_view port,
        std::string_view target, std::string body, HttpTransportOptions options)
    {
        HttpRequestData request{ std::string{ host }, std::string{ port }, std::string{ target }, std::move(body) };
        if (request.host.starts_with("https://"))
        {
            request.host.erase(0, 8);
            request.secure_transport = true;
            if (request.port.empty()) request.port = "443";
        }
        else if (request.host.starts_with("http://"))
        {
            request.host.erase(0, 7);
            if (request.port.empty()) request.port = "80";
        }
        request.options = std::move(options);
        internal::ValidateHttpHeaders(request);
        return request;
    }

    void AddHttpHeaders(std::string_view headers_json, HttpRequestData& request)
    {
        if (headers_json.empty()) return;
        std::set<std::string> parsed_names;
        const auto reject_duplicate_names = [&parsed_names](int, nlohmann::json::parse_event_t event, nlohmann::json& value)
        {
            if (event == nlohmann::json::parse_event_t::key)
            {
                std::string name{ value.get<std::string>() };
                std::transform(name.begin(), name.end(), name.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (!parsed_names.insert(name).second)
                    throw std::invalid_argument{ "HTTP headers contain a conflicting field" };
            }
            return true;
        };
        const nlohmann::json headers = nlohmann::json::parse(headers_json, reject_duplicate_names);
        if (!headers.is_object()) throw std::invalid_argument{ "HTTP headers must be a JSON object" };
        const std::string token_characters{ "!#$%&'*+-.^_`|~" };
        std::map<std::string, std::string> validated;
        std::set<std::string> existing_names;
        for (const auto& [name, value] : request.headers)
        {
            static_cast<void>(value);
            std::string normalized_name{ name };
            std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            existing_names.insert(std::move(normalized_name));
        }
        for (const auto& [name, value] : headers.items())
        {
            const bool valid_name{ !name.empty() && std::all_of(name.begin(), name.end(), [&token_characters](unsigned char character)
            {
                return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                    || (character >= '0' && character <= '9') || token_characters.find(static_cast<char>(character)) != std::string::npos;
            }) };
            std::string normalized_name{ name };
            std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (!valid_name || !value.is_string() || normalized_name == "host" || normalized_name == "content-length"
                || normalized_name == "transfer-encoding" || normalized_name == "connection" || normalized_name == "content-type")
            {
                throw std::invalid_argument{ "HTTP headers contain a reserved or non-string field" };
            }
            if ((normalized_name == "authorization" && request.options.authorization)
                || existing_names.contains(normalized_name))
                throw std::invalid_argument{ "HTTP headers contain a conflicting field" };
            const std::string& header_value{ value.get_ref<const std::string&>() };
            if (std::any_of(header_value.begin(), header_value.end(), [](unsigned char character)
                { return (character < 0x20 && character != '\t') || character == 0x7f; }))
            {
                throw std::invalid_argument{ "HTTP header contains an invalid control character" };
            }
            validated.emplace(name, header_value);
        }
        request.headers.merge(validated);
    }

    void AddHttpHeaders(std::string_view headers_json, Tcp::Request& request)
    {
        HttpRequestData parsed_headers;
        // Preserve the existing authentication boundary while validating additional headers.
        if (request.find(boost::beast::http::field::authorization) != request.end())
            parsed_headers.options.authorization = "present";
        AddHttpHeaders(headers_json, parsed_headers);
        for (const auto& [name, value] : parsed_headers.headers)
            request.set(name, value);
    }

    HttpRequest MakeHttpRequest(Tcp::RequestExecutor executor)
    {
        return [executor = std::move(executor)](std::string_view host, std::string_view target, std::string_view body)
        {
            const Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, body) };
            Tcp::Response response{ executor(host, target, request) };
            Tcp::EnsureSuccess(response);
            return std::move(response.body());
        };
    }

    HttpExecutor MakeHttpExecutor(Tcp::RequestExecutor executor, HttpExecutor secure_executor)
    {
        return MakeTimedHttpExecutor([executor = std::move(executor)](std::string_view host, std::string_view port,
            const Tcp::Request& request, const HttpTransportOptions&) { return executor(host, port, request); },
            std::move(secure_executor));
    }

    HttpExecutor MakeTimedHttpExecutor(TimedTcpExecutor executor, HttpExecutor secure_executor)
    {
        if (!secure_executor) secure_executor = MakePlatformHttpsExecutor();
        return [executor = std::move(executor), secure_executor = std::move(secure_executor)](const HttpRequestData& data)
        {
            internal::ValidateHttpHeaders(data);
            if (data.secure_transport) return secure_executor(data);
            const Tcp::Request request{ MakeTcpRequest(data) };
            Tcp::Response response{ executor(data.host, data.port, request, data.options) };
            HttpResponseData result;
            result.status_code = response.result_int();
            result.body = std::move(response.body());
            for (const auto& field : response)
                result.headers.emplace_back(std::string{ field.name_string() }, std::string{ field.value() });
            if (const auto content_type{ response[boost::beast::http::field::content_type] }; !content_type.empty())
            {
                result.content_type = std::string{ content_type };
            }
            result.is_binary = IsBinaryContentType(result.content_type);
            EnsureSuccess(result, data.accepted_status_codes);
            return result;
        };
    }

    HttpStreamExecutor MakeHttpStreamExecutor(Tcp::StreamRequestExecutor executor,
        HttpStreamExecutor secure_executor)
    {
        return MakeTimedHttpStreamExecutor([executor = std::move(executor)](std::string_view host, std::string_view port,
            const Tcp::Request& request, const Tcp::StreamHandler& handler, const HttpTransportOptions&)
            { return executor(host, port, request, handler); }, std::move(secure_executor));
    }

    HttpStreamExecutor MakeTimedHttpStreamExecutor(TimedTcpStreamExecutor executor,
        HttpStreamExecutor secure_executor)
    {
        if (!secure_executor) secure_executor = MakePlatformHttpsStreamExecutor();
        return [executor = std::move(executor), secure_executor = std::move(secure_executor)](const HttpRequestData& data, const HttpStreamHandler& handler)
        {
            internal::ValidateHttpHeaders(data);
            if (!handler) throw std::invalid_argument{ "HTTP stream handler is required" };
            bool stopped{};
            std::size_t delivered{};
            const auto forwarding_handler = [&handler, &stopped, &delivered](std::string_view chunk)
            {
                if (stopped) return false;
                if (chunk.size() > std::numeric_limits<std::size_t>::max() - delivered)
                    throw std::length_error{ "Stream byte count exceeds its range" };
                delivered += chunk.size();
                const bool proceed{ handler(chunk) };
                stopped = !proceed;
                return proceed;
            };
            if (data.secure_transport)
            {
                auto response = secure_executor(data, forwarding_handler);
                response.stopped_by_handler = response.stopped_by_handler || stopped;
                response.delivered_bytes = delivered;
                return response;
            }
            const Tcp::Request request{ MakeTcpRequest(data) };
            const Tcp::StreamResponse response{ executor(data.host, data.port, request, forwarding_handler, data.options) };
            HttpStreamResponseData result{ static_cast<int>(response.result_int()),
                std::string{ response[boost::beast::http::field::content_type] }, stopped, delivered };
            for (const auto& field : response.base())
                result.headers.emplace_back(std::string{ field.name_string() }, std::string{ field.value() });
            return result;
        };
    }

    Tcp::RequestExecutor MakeTcpExecutor(HttpExecutor executor)
    {
        return [executor = std::move(executor)](std::string_view host, std::string_view port, const Tcp::Request& request)
        {
            HttpRequestData data;
            data.host = host;
            data.port = port;
            data.target = request.target();
            data.body = request.body();
            const auto method{ request.method() };
            data.method = FromBeastMethod(method);
            data.content_type = std::string{ request[boost::beast::http::field::content_type] };
            for (const auto& field : request)
            {
                if (field.name() == boost::beast::http::field::content_type) continue;
                data.headers.emplace(std::string{ field.name_string() }, std::string{ field.value() });
            }
            HttpResponseData result{ executor(data) };
            EnsureSuccess(result);
            Tcp::Response response{ static_cast<boost::beast::http::status>(result.status_code), request.version() };
            response.body() = std::move(result.body);
            for (const auto& [name, value] : result.headers)
                response.insert(name, value);
            if (!result.content_type.empty() && response.find(boost::beast::http::field::content_type) == response.end())
                response.set(boost::beast::http::field::content_type, result.content_type);
            return response;
        };
    }
}
