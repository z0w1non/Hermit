#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "filesystem.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_adapter.hpp"

namespace hermit::llm::internal
{
    bool IsTgAudioTranscriptionTarget(const Config& cfg)
    {
        if (cfg.llm.backend_name != "text-generation-webui") return false;
        const std::string& path{ cfg.llm.api_path };
        return path.substr(0, path.find('?')) == "/v1/audio/transcriptions";
    }

    bool IsVllmAudioTarget(const Config& cfg)
    {
        if (cfg.llm.backend_name != "vllm") return false;
        const std::string& path{ cfg.llm.api_path };
        const std::size_t query_position{ path.find('?') };
        const std::string_view path_only{ path.data(), query_position == std::string::npos ? path.size() : query_position };
        return path_only == "/v1/audio/transcriptions" || path_only == "/v1/audio/translations";
    }

    bool IsTgBillingUsageTarget(const Config& cfg)
    {
        if (cfg.llm.backend_name != "text-generation-webui") return false;
        const std::string& path{ cfg.llm.api_path };
        return path.substr(0, path.find('?')) == "/v1/billing/usage";
    }

    void AddApiHeaders(const Config& cfg, public_api::HttpRequestData& request)
    {
        if (cfg.http_headers.empty()) return;
        const nlohmann::json headers = nlohmann::json::parse(cfg.http_headers);
        if (!headers.is_object()) throw std::invalid_argument{ "backend-api headers must be a JSON object" };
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
            if (!valid_name || !value.is_string() || normalized_name == "host" || normalized_name == "content-length"
                || normalized_name == "transfer-encoding" || normalized_name == "connection" || normalized_name == "content-type")
            {
                throw std::invalid_argument{ "backend-api contains a reserved or non-string header" };
            }
            const std::string header_value{ value.get<std::string>() };
            if (std::any_of(header_value.begin(), header_value.end(), [](unsigned char character)
                    { return (character < 0x20 && character != '\t') || character == 0x7f; }))
            {
                throw std::invalid_argument{ "backend-api header contains an invalid control character" };
            }
            request.headers.emplace(name, header_value);
        }
    }

    public_api::HttpRequestData BuildApiRequestData(const Config& cfg, const filesystem::FileReader& reader,
        std::string_view method_override, std::string_view path_override, std::string_view content_type_override,
        bool validate_backend_body)
    {
        using public_api::HttpMethod;
        HttpMethod method;
        const std::string_view method_name{ method_override.empty() ? std::string_view{ cfg.llm.api_method } : method_override };
        if (method_name == "GET") method = HttpMethod::kGet;
        else if (method_name == "POST") method = HttpMethod::kPost;
        else if (method_name == "PUT") method = HttpMethod::kPut;
        else if (method_name == "PATCH") method = HttpMethod::kPatch;
        else if (method_name == "DELETE") method = HttpMethod::kDelete;
        else if (method_name == "HEAD") method = HttpMethod::kHead;
        else if (method_name == "OPTIONS") method = HttpMethod::kOptions;
        else throw std::invalid_argument{ "backend-api method must be GET, POST, PUT, PATCH, DELETE, HEAD, or OPTIONS" };

        const std::string_view path{ path_override.empty() ? std::string_view{ cfg.llm.api_path } : path_override };
        const std::string_view path_only{ path.substr(0, path.find('?')) };
        const std::string decoded_path{ boost::urls::pct_string_view{ path_only }.decode() };
        const bool has_dot_segment{ [&decoded_path]
        {
            std::size_t segment_start{};
            while (segment_start <= decoded_path.size())
            {
                const std::size_t segment_end{ decoded_path.find('/', segment_start) };
                const std::string_view segment{ decoded_path.data() + segment_start,
                    (segment_end == std::string::npos ? decoded_path.size() : segment_end) - segment_start };
                if (segment == "." || segment == "..") return true;
                if (segment_end == std::string::npos) break;
                segment_start = segment_end + 1;
            }
            return false;
        }() };
        if (path.empty() || path.front() != '/' || path.starts_with("//") || path.find('#') != std::string::npos
            || path.find('\\') != std::string::npos || decoded_path.starts_with("//") || decoded_path.find('\\') != std::string::npos
            || has_dot_segment
            || std::any_of(path.begin(), path.end(), [](unsigned char character) { return character <= 0x20 || character == 0x7f; }))
        {
            throw std::invalid_argument{ "backend-api path must be a local absolute path without traversal, fragment, or whitespace" };
        }
        if (!cfg.llm.api_options.empty() && !cfg.llm.api_body_file.empty())
        {
            throw std::invalid_argument{ "backend-api accepts either --llm.api-options or --llm.api-body-file, not both" };
        }
        std::string body;
        if (!cfg.llm.api_body_file.empty())
        {
            const std::filesystem::path body_path{ filesystem::StringToPathByConfig(cfg.llm.api_body_file, cfg) };
            body = filesystem::ReadFileToString(body_path, std::ios::binary, reader);
        }
        else if (!cfg.llm.api_options.empty())
        {
            nlohmann::json json_body;
            try
            {
                json_body = nlohmann::json::parse(cfg.llm.api_options);
            }
            catch (const nlohmann::json::parse_error&)
            {
                throw std::invalid_argument{ "backend-api JSON request body is malformed" };
            }
            if (!json_body.is_object() && !json_body.is_array())
            {
                throw std::invalid_argument{ "backend-api JSON body must be an object or array" };
            }
            body = json_body.dump();
        }
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, path, std::move(body), std::move(transport_options)) };
        request.method = method;
        const std::string_view content_type{ content_type_override.empty()
            ? std::string_view{ cfg.llm.api_content_type } : content_type_override };
        if (std::any_of(content_type.begin(), content_type.end(), [](unsigned char character)
            { return character < 0x20 || character == 0x7f; }))
        {
            throw std::invalid_argument{ "backend-api Content-Type contains a control character" };
        }
        request.content_type = content_type;
        if (validate_backend_body && IsTgAudioTranscriptionTarget(cfg))
        {
            std::string content_type{ request.content_type };
            std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (method != HttpMethod::kPost || cfg.llm.api_body_file.empty() || request.body.empty()
                || !content_type.starts_with("multipart/form-data"))
            {
                throw std::invalid_argument{ "Text Generation Web UI audio transcription requires POST, --request-body-file, and multipart/form-data" };
            }
        }
        if (validate_backend_body && IsVllmAudioTarget(cfg))
        {
            std::string content_type{ request.content_type };
            std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            const std::size_t boundary_position{ content_type.find("boundary=") };
            const std::size_t boundary_value_start{ boundary_position == std::string::npos
                ? content_type.size() : boundary_position + std::string_view{ "boundary=" }.size() };
            const std::size_t boundary_value_end{ content_type.find(';', boundary_value_start) };
            const bool has_boundary{ boundary_position != std::string::npos
                && boundary_value_start < (boundary_value_end == std::string::npos ? content_type.size() : boundary_value_end) };
            if (method != HttpMethod::kPost || cfg.llm.api_body_file.empty() || request.body.empty()
                || !content_type.starts_with("multipart/form-data;") || !has_boundary)
            {
                throw std::invalid_argument{ "vLLM audio transcription and translation require POST, --request-body-file, and multipart/form-data" };
            }
        }
        AddApiHeaders(cfg, request);
        return request;
    }
    bool IsJsonResponseContentType(std::string_view content_type)
    {
        std::string normalized{ content_type };
        std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char character)
        {
            return static_cast<char>(std::tolower(character));
        });
        const std::size_t separator{ normalized.find(';') };
        normalized.resize(separator == std::string::npos ? normalized.size() : separator);
        while (!normalized.empty() && normalized.back() == ' ') normalized.pop_back();
        return normalized == "application/json" || normalized.ends_with("+json");
    }

}
