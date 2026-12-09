#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "filesystem.hpp"
#include "public_http_api.hpp"
#include "sd_api_request_internal.hpp"

namespace hermit::sd::internal
{
    std::map<std::string, std::string> ParseApiHeaders(std::string_view configured_headers)
    {
        std::map<std::string, std::string> parsed_headers{};
        if (configured_headers.empty()) return parsed_headers;
        const nlohmann::json headers = nlohmann::json::parse(configured_headers);
        if (!headers.is_object()) throw std::invalid_argument{ "stable-diffusion-api request headers must be a JSON object of string values" };
        const std::string token_characters{ "!#$%&'*+-.^_`|~" };
        for (const auto& [name, value] : headers.items())
        {
            const bool valid_name{ !name.empty() && std::all_of(name.begin(), name.end(), [&](unsigned char character)
            {
                return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                    || (character >= '0' && character <= '9') || token_characters.find(static_cast<char>(character)) != std::string::npos;
            }) };
            std::string normalized_name{ name };
            std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (!valid_name || normalized_name == "host" || normalized_name == "content-length"
                || normalized_name == "transfer-encoding" || normalized_name == "connection" || normalized_name == "content-type"
                || !value.is_string())
            {
                throw std::invalid_argument{ "stable-diffusion-api request contains an invalid, reserved, or non-string header" };
            }
            const std::string header_value{ value.get<std::string>() };
            if (std::any_of(header_value.begin(), header_value.end(), [](unsigned char character)
                { return (character < 0x20 && character != '\t') || character == 0x7f; }))
            {
                throw std::invalid_argument{ "stable-diffusion-api request header value contains a control character" };
            }
            parsed_headers.emplace(name, header_value);
        }
        return parsed_headers;
    }

    public_api::HttpRequestData BuildApiRequestData(const Config& cfg, const filesystem::FileReader& reader)
    {
        using public_api::HttpMethod;
        HttpMethod method;
        const std::string& method_name{ cfg.stable_diffusion.api_method };
        if (method_name == "GET") method = HttpMethod::kGet;
        else if (method_name == "POST") method = HttpMethod::kPost;
        else if (method_name == "PUT") method = HttpMethod::kPut;
        else if (method_name == "PATCH") method = HttpMethod::kPatch;
        else if (method_name == "DELETE") method = HttpMethod::kDelete;
        else if (method_name == "HEAD") method = HttpMethod::kHead;
        else if (method_name == "OPTIONS") method = HttpMethod::kOptions;
        else throw std::invalid_argument{ "stable-diffusion-api request method must be GET, POST, PUT, PATCH, DELETE, HEAD, or OPTIONS" };

        const std::string& path{ cfg.stable_diffusion.api_path };
        const std::string decoded_path{ boost::urls::pct_string_view{ path }.decode() };
        const std::size_t file_route_position{ decoded_path.find("/file=") };
        const bool is_gradio_file_route{ file_route_position != std::string::npos };
        const std::string_view file_route_path{ is_gradio_file_route
            ? std::string_view{ decoded_path }.substr(file_route_position + 6) : std::string_view{} };
        const bool has_dot_segment{ [&decoded_path]
        {
            std::size_t segment_start{};
            while (segment_start <= decoded_path.size())
            {
                const std::size_t segment_end{ decoded_path.find_first_of("/\\", segment_start) };
                const std::string_view segment{ decoded_path.data() + segment_start,
                    (segment_end == std::string::npos ? decoded_path.size() : segment_end) - segment_start };
                if (segment == "." || segment == "..") return true;
                if (segment_end == std::string::npos) break;
                segment_start = segment_end + 1;
            }
            return false;
        }() };
        if (path.empty() || path.front() != '/' || path.find('#') != std::string::npos
            || path.find('\\') != std::string::npos || (decoded_path.find('\\') != std::string::npos && !is_gradio_file_route)
            || path.starts_with("//") || decoded_path.starts_with("//") || has_dot_segment
            || (is_gradio_file_route && (file_route_path.starts_with("//") || file_route_path.starts_with("\\\\")))
            || std::any_of(path.begin(), path.end(), [](unsigned char character)
                { return character <= 0x20 || character == 0x7f; }))
        {
            throw std::invalid_argument{ "stable-diffusion-api request path must be an absolute local path without traversal or fragment" };
        }
        if (!cfg.stable_diffusion.api_options.empty() && !cfg.stable_diffusion.api_body_file.empty())
        {
            throw std::invalid_argument{ "stable-diffusion-api request accepts either --stable-diffusion-api-options or --stable-diffusion-api-body-file, not both" };
        }
        std::string body;
        if (!cfg.stable_diffusion.api_body_file.empty())
        {
            const std::filesystem::path body_path{ filesystem::StringToPathByConfig(cfg.stable_diffusion.api_body_file, cfg) };
            body = filesystem::ReadFileToString(body_path, std::ios::binary, reader);
        }
        else if (!cfg.stable_diffusion.api_options.empty())
        {
            const nlohmann::json options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
            if (!options.is_object() && !options.is_array())
            {
                throw std::invalid_argument{ "stable-diffusion-api request body must be a JSON object or array" };
            }
            body = options.dump();
        }
        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.stable_diffusion.host, cfg.stable_diffusion.port, path, std::move(body), std::move(options)) };
        request.method = method;
        if (!cfg.stable_diffusion.api_content_type.empty())
        {
            if (std::any_of(cfg.stable_diffusion.api_content_type.begin(), cfg.stable_diffusion.api_content_type.end(), [](unsigned char character)
                { return character < 0x20 || character == 0x7f; }))
            {
                throw std::invalid_argument{ "stable-diffusion-api request Content-Type contains a control character" };
            }
            request.content_type = cfg.stable_diffusion.api_content_type;
        }
        request.headers = ParseApiHeaders(cfg.http_headers);
        return request;
    }
} // namespace hermit::sd::internal
