#include <algorithm>
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "json_object_keys_internal.hpp"
#include "filesystem.hpp"
#include "public_http_api.hpp"
#include "public_http_adapter.hpp"
#include "sd_api_request_internal.hpp"

namespace hermit::sd::internal
{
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
            const nlohmann::json options = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_options);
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
        public_api::AddHttpHeaders(cfg.http_headers, request);
        return request;
    }
} // namespace hermit::sd::internal
