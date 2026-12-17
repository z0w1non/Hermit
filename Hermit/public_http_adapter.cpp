#include <algorithm>
#include <cctype>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#include <boost/beast/version.hpp>

#include "nlohmann/json.hpp"

#include "public_http_adapter.hpp"
#include "platform/platform_http_adapter.hpp"
#include "errors.hpp"
#include "backend_failure_internal.hpp"

namespace hermit::public_api
{
    namespace
    {
        std::string GetRustFrontendNotSupportedMessage(const HttpResponseData& response)
        {
            if (response.status_code != 501) return {};
            try
            {
                const nlohmann::json error = nlohmann::json::parse(response.body);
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
            hermit::ThrowException
            (
                HttpStatusException{}
                << hermit::internal::FailureInfo{ hermit::internal::ClassifyFailure(response.status_code, false, true, false) }
                << error_info::http::response::Status{ response.status_code }
                << error_info::http::response::Reason{ std::to_string(response.status_code) }
            );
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
        return request;
    }

    void AddHttpHeaders(std::string_view headers_json, HttpRequestData& request)
    {
        if (headers_json.empty()) return;
        const nlohmann::json headers = nlohmann::json::parse(headers_json);
        if (!headers.is_object()) throw std::invalid_argument{ "HTTP headers must be a JSON object" };
        const std::string token_characters{ "!#$%&'*+-.^_`|~" };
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
            const std::string header_value{ value.get<std::string>() };
            if (std::any_of(header_value.begin(), header_value.end(), [](unsigned char character)
                { return (character < 0x20 && character != '\t') || character == 0x7f; }))
            {
                throw std::invalid_argument{ "HTTP header contains an invalid control character" };
            }
            request.headers.emplace(name, header_value);
        }
    }

    void AddHttpHeaders(std::string_view headers_json, Tcp::Request& request)
    {
        HttpRequestData parsed_headers;
        AddHttpHeaders(headers_json, parsed_headers);
        for (const auto& [name, value] : parsed_headers.headers)
            request.set(name, value);
    }

    HttpRequest MakeHttpRequest(Tcp::RequestExecutor executor)
    {
        return [executor = std::move(executor)](std::string_view host, std::string_view target, std::string_view body)
        {
            const Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, body) };
            const Tcp::Response response{ executor(host, target, request) };
            Tcp::EnsureSuccess(response);
            return response.body();
        };
    }

    HttpExecutor MakeHttpExecutor(Tcp::RequestExecutor executor, HttpExecutor secure_executor)
    {
        if (!secure_executor) secure_executor = MakePlatformHttpsExecutor();
        return [executor = std::move(executor), secure_executor = std::move(secure_executor)](const HttpRequestData& data)
        {
            if (data.secure_transport) return secure_executor(data);
            Tcp::Request request{ boost::beast::http::verb::get, data.target, 11 };
            request.set(boost::beast::http::field::host, data.host);
            request.set(boost::beast::http::field::user_agent, BOOST_BEAST_VERSION_STRING);
            switch (data.method)
            {
            case HttpMethod::kGet: request.method(boost::beast::http::verb::get); break;
            case HttpMethod::kPost: request.method(boost::beast::http::verb::post); break;
            case HttpMethod::kPut: request.method(boost::beast::http::verb::put); break;
            case HttpMethod::kPatch: request.method(boost::beast::http::verb::patch); break;
            case HttpMethod::kDelete: request.method(boost::beast::http::verb::delete_); break;
            case HttpMethod::kHead: request.method(boost::beast::http::verb::head); break;
            case HttpMethod::kOptions: request.method(boost::beast::http::verb::options); break;
            }
            request.body() = data.body;
            request.prepare_payload();
            if (!data.content_type.empty())
            {
                request.set(boost::beast::http::field::content_type, data.content_type);
            }
            else if (data.method == HttpMethod::kPost || data.method == HttpMethod::kPut || data.method == HttpMethod::kPatch)
            {
                request.set(boost::beast::http::field::content_type, "application/json");
            }
            if (data.options.authorization)
            {
                request.set(boost::beast::http::field::authorization, *data.options.authorization);
            }
            for (const auto& [name, value] : data.headers)
            {
                request.set(name, value);
            }
            const Tcp::Response response{ executor(data.host, data.port, request) };
            HttpResponseData result;
            result.status_code = response.result_int();
            result.body = response.body();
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
        if (!secure_executor) secure_executor = MakePlatformHttpsStreamExecutor();
        return [executor = std::move(executor), secure_executor = std::move(secure_executor)](const HttpRequestData& data, const HttpStreamHandler& handler)
        {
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
            const auto method{ data.method == HttpMethod::kGet ? boost::beast::http::verb::get
                : data.method == HttpMethod::kPut ? boost::beast::http::verb::put
                : data.method == HttpMethod::kPatch ? boost::beast::http::verb::patch
                : data.method == HttpMethod::kDelete ? boost::beast::http::verb::delete_
                : data.method == HttpMethod::kHead ? boost::beast::http::verb::head
                : data.method == HttpMethod::kOptions ? boost::beast::http::verb::options
                : boost::beast::http::verb::post };
            Tcp::Request request{ method, data.target, 11 };
            request.set(boost::beast::http::field::host, data.host);
            request.set(boost::beast::http::field::user_agent, BOOST_BEAST_VERSION_STRING);
            request.body() = data.body;
            request.prepare_payload();
            if (!data.content_type.empty())
            {
                request.set(boost::beast::http::field::content_type, data.content_type);
            }
            else if (data.method == HttpMethod::kPost || data.method == HttpMethod::kPut || data.method == HttpMethod::kPatch)
            {
                request.set(boost::beast::http::field::content_type, "application/json");
            }
            if (data.options.authorization) request.set(boost::beast::http::field::authorization, *data.options.authorization);
            for (const auto& [name, value] : data.headers) request.set(name, value);
            const Tcp::StreamResponse response{ executor(data.host, data.port, request, forwarding_handler) };
            return HttpStreamResponseData{ static_cast<int>(response.result_int()),
                std::string{ response[boost::beast::http::field::content_type] }, stopped, delivered };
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
            data.method = method == boost::beast::http::verb::get ? HttpMethod::kGet
                : method == boost::beast::http::verb::put ? HttpMethod::kPut
                : method == boost::beast::http::verb::patch ? HttpMethod::kPatch
                : method == boost::beast::http::verb::delete_ ? HttpMethod::kDelete
                : method == boost::beast::http::verb::head ? HttpMethod::kHead
                : method == boost::beast::http::verb::options ? HttpMethod::kOptions : HttpMethod::kPost;
            data.content_type = std::string{ request[boost::beast::http::field::content_type] };
            for (const auto& field : request)
            {
                data.headers.emplace(std::string{ field.name_string() }, std::string{ field.value() });
            }
            const HttpResponseData result{ executor(data) };
            EnsureSuccess(result);
            const unsigned body_size{ static_cast<unsigned>(std::min<std::size_t>(result.body.size(), static_cast<std::size_t>(std::numeric_limits<unsigned>::max()))) };
            Tcp::Response response{ static_cast<boost::beast::http::status>(result.status_code), body_size };
            response.body() = result.body;
            response.set(boost::beast::http::field::content_type, result.content_type);
            return response;
        };
    }
}
