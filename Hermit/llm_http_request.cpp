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

#include "http_target_internal.hpp"
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "filesystem.hpp"
#include "json_object_keys_internal.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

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
        public_api::AddHttpHeaders(cfg.http_headers, request);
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
        if (!hermit::internal::IsSafeLocalHttpTarget(path))
        {
            throw std::invalid_argument{ "backend-api path must be a local absolute path without traversal, fragment, or whitespace" };
        }
        if (!cfg.llm.api_options.empty() && !cfg.llm.api_body_file.empty())
        {
            throw std::invalid_argument{ "backend-api accepts either --request-json or --request-body-file, not both" };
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
                json_body = hermit::internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
            }
            catch (const nlohmann::json::parse_error&)
            {
                throw std::invalid_argument{ "backend-api JSON request body is malformed" };
            }
            catch (const std::invalid_argument&)
            {
                throw std::invalid_argument{ "backend-api JSON request requires unique keys and at most 128 nesting levels" };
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
    bool IsEventStreamContentType(std::string_view content_type)
    {
        const std::size_t separator{ content_type.find(';') };
        content_type = content_type.substr(0, separator);
        while (!content_type.empty() && (content_type.front() == ' ' || content_type.front() == '\t'))
            content_type.remove_prefix(1);
        while (!content_type.empty() && (content_type.back() == ' ' || content_type.back() == '\t'))
            content_type.remove_suffix(1);
        constexpr std::string_view expected{ "text/event-stream" };
        return content_type.size() == expected.size() && std::equal(content_type.begin(), content_type.end(), expected.begin(),
            [](unsigned char actual, unsigned char wanted)
            {
                return (actual >= 'A' && actual <= 'Z' ? actual + ('a' - 'A') : actual) == wanted;
            });
    }

    bool IsJsonResponseContentType(std::string_view content_type)
    {
        content_type = content_type.substr(0, content_type.find(';'));
        while (!content_type.empty() && (content_type.front() == ' ' || content_type.front() == '\t')) content_type.remove_prefix(1);
        while (!content_type.empty() && (content_type.back() == ' ' || content_type.back() == '\t')) content_type.remove_suffix(1);
        const std::size_t slash{ content_type.find('/') };
        if (slash == 0 || slash == std::string_view::npos || slash + 1 == content_type.size()) return false;
        const auto token_character = [](unsigned char character)
        {
            return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                || (character >= '0' && character <= '9') || std::string_view{ "!#$%&'*+-.^_`|~" }.find(static_cast<char>(character)) != std::string_view::npos;
        };
        for (std::size_t index{}; index < content_type.size(); ++index)
            if (index != slash && !token_character(static_cast<unsigned char>(content_type[index]))) return false;
        const auto equals_ascii = [](std::string_view value, std::string_view expected)
        {
            return value.size() == expected.size() && std::equal(value.begin(), value.end(), expected.begin(),
                [](unsigned char actual, unsigned char wanted) { return (actual >= 'A' && actual <= 'Z' ? actual + ('a' - 'A') : actual) == wanted; });
        };
        const std::string_view subtype{ content_type.substr(slash + 1) };
        return (equals_ascii(content_type.substr(0, slash), "application") && equals_ascii(subtype, "json"))
            || (subtype.size() > 5 && equals_ascii(subtype.substr(subtype.size() - 5), "+json"));
    }

}
