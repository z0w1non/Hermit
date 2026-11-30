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
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "public_http_adapter.hpp"
#include "tcp.hpp"

namespace hermit
{
    namespace llm
    {
        public_api::HttpResponseData MakeApiRequest(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            return MakeApiRequest(cfg, executor, [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            });
        }

        static bool IsTgAudioTranscriptionTarget(const Config& cfg)
        {
            if (cfg.llm.backend_name != "tg") return false;
            const std::string& path{ cfg.llm.api_path };
            return path.substr(0, path.find('?')) == "/v1/audio/transcriptions";
        }

        static bool IsVllmAudioTarget(const Config& cfg)
        {
            if (cfg.llm.backend_name != "vllm") return false;
            const std::string& path{ cfg.llm.api_path };
            const std::size_t query_position{ path.find('?') };
            const std::string_view path_only{ path.data(), query_position == std::string::npos ? path.size() : query_position };
            return path_only == "/v1/audio/transcriptions" || path_only == "/v1/audio/translations";
        }

        static bool IsTgBillingUsageTarget(const Config& cfg)
        {
            if (cfg.llm.backend_name != "tg") return false;
            const std::string& path{ cfg.llm.api_path };
            return path.substr(0, path.find('?')) == "/v1/billing/usage";
        }

        static public_api::HttpRequestData BuildApiRequestData(const Config& cfg, const filesystem::FileReader& reader)
        {
            using public_api::HttpMethod;
            HttpMethod method;
            const std::string& method_name{ cfg.llm.api_method };
            if (method_name == "GET") method = HttpMethod::kGet;
            else if (method_name == "POST") method = HttpMethod::kPost;
            else if (method_name == "PUT") method = HttpMethod::kPut;
            else if (method_name == "PATCH") method = HttpMethod::kPatch;
            else if (method_name == "DELETE") method = HttpMethod::kDelete;
            else if (method_name == "HEAD") method = HttpMethod::kHead;
            else if (method_name == "OPTIONS") method = HttpMethod::kOptions;
            else throw std::invalid_argument{ "backend-api method must be GET, POST, PUT, PATCH, DELETE, HEAD, or OPTIONS" };

            const std::string& path{ cfg.llm.api_path };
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
                const nlohmann::json json_body{ nlohmann::json::parse(cfg.llm.api_options) };
                if (!json_body.is_object() && !json_body.is_array())
                {
                    throw std::invalid_argument{ "backend-api JSON body must be an object or array" };
                }
                body = json_body.dump();
            }
            public_api::HttpTransportOptions transport_options;
            transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) transport_options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, path, std::move(body), std::move(transport_options)) };
            request.method = method;
            if (std::any_of(cfg.llm.api_content_type.begin(), cfg.llm.api_content_type.end(), [](unsigned char character)
                { return character < 0x20 || character == 0x7f; }))
            {
                throw std::invalid_argument{ "backend-api Content-Type contains a control character" };
            }
            request.content_type = cfg.llm.api_content_type;
            if (IsTgAudioTranscriptionTarget(cfg))
            {
                std::string content_type{ request.content_type };
                std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (method != HttpMethod::kPost || cfg.llm.api_body_file.empty() || request.body.empty()
                    || !content_type.starts_with("multipart/form-data"))
                {
                    throw std::invalid_argument{ "Text Generation Web UI audio transcription requires POST, --llm-api-body-file, and multipart/form-data" };
                }
            }
            if (IsVllmAudioTarget(cfg))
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
                    throw std::invalid_argument{ "vLLM audio transcription and translation require POST, --llm-api-body-file, and multipart/form-data" };
                }
            }
            if (!cfg.llm.api_headers.empty())
            {
                const nlohmann::json headers{ nlohmann::json::parse(cfg.llm.api_headers) };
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
            return request;
        }

        void PerformApiWebsocketHandshake(const Config& cfg, const public_api::WebsocketHandshakeExecutor& executor)
        {
            if (!executor) throw std::invalid_argument{ "backend-api handshake executor is required" };
            if (cfg.llm.api_method != "GET") throw std::invalid_argument{ "backend-api handshake only supports GET" };
            if (!cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
            {
                throw std::invalid_argument{ "backend-api handshake does not accept a request body or Content-Type" };
            }

            const filesystem::FileReader unused_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
            {
                return std::string{};
            } };
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, unused_reader) };
            constexpr std::string_view reserved_headers[]{
                "host", "connection", "content-length", "transfer-encoding", "content-type", "upgrade",
                "sec-websocket-key", "sec-websocket-version", "sec-websocket-accept", "sec-websocket-protocol",
                "sec-websocket-extensions"
            };
            for (const auto& header : request.headers)
            {
                std::string normalized_name{ header.first };
                std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (std::find(std::begin(reserved_headers), std::end(reserved_headers), normalized_name) != std::end(reserved_headers))
                {
                    throw std::invalid_argument{ "backend-api handshake contains a reserved WebSocket header" };
                }
            }
            executor(request);
        }

        public_api::HttpResponseData MakeApiRequest(const Config& cfg, const public_api::HttpExecutor& executor,
            const filesystem::FileReader& reader)
        {
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (IsTgAudioTranscriptionTarget(cfg))
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("text") || !response_json.at("text").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI audio transcription response must contain string text" });
                }
            }
            if (IsTgBillingUsageTarget(cfg))
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("total_usage")
                    || !response_json.at("total_usage").is_number())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI billing usage response must contain numeric total_usage" });
                }
            }
            return response;
        }

        public_api::HttpStreamResponseData StreamApiRequest(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            if (!executor || !handler) throw std::invalid_argument{ "backend-api stream executor and handler are required" };
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader) };
            const public_api::HttpStreamResponseData response{ executor(request, handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
            return response;
        }

        std::string CreateEmbeddings(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model.empty() && cfg.llm.backend_name != "tg")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "embeddings create requires --llm.model" });
            }

            const bool lmstudio_rest_v0{ cfg.llm.backend_name == "lmstudio" && cfg.llm.embedding_target == "/api/v0/embeddings" };
            nlohmann::json input = cfg.llm.prompt;
            if (!cfg.llm.embedding_inputs.empty())
            {
                if (lmstudio_rest_v0)
                {
                    if (cfg.llm.embedding_inputs.size() != 1)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LM Studio REST v0 embeddings accepts one input text; use --llm-prompt or one --llm-embedding-input" });
                    }
                    input = cfg.llm.embedding_inputs.front();
                }
                else
                {
                    input = nlohmann::json::array();
                    for (const std::string& text : cfg.llm.embedding_inputs) input.push_back(text);
                }
            }

            nlohmann::json body{ { "input", std::move(input) } };
            if (!cfg.llm.model.empty()) body["model"] = cfg.llm.model;
            if (cfg.llm.backend_name != "ollama" && !lmstudio_rest_v0)
            {
                body["encoding_format"] = "float";
            }
            if (!cfg.llm.embedding_options.empty())
            {
                const nlohmann::json extra_options{ nlohmann::json::parse(cfg.llm.embedding_options) };
                if (!extra_options.is_object() || extra_options.contains("input") || extra_options.contains("model")
                    || (lmstudio_rest_v0 && extra_options.contains("encoding_format")))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        lmstudio_rest_v0
                            ? "--llm-embedding-options for LM Studio REST v0 must be a JSON object without input, model, or encoding_format"
                            : "--llm-embedding-options must be a JSON object without reserved input/model fields" });
                }
                body.update(extra_options);
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;

            const public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, cfg.llm.embedding_target, body.dump(), std::move(options)) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (lmstudio_rest_v0)
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("object") || response_json.at("object") != "list"
                    || !response_json.contains("data") || !response_json.at("data").is_array()
                    || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& item)
                    {
                        return item.is_object() && item.contains("object") && item.at("object") == "embedding"
                            && item.contains("embedding") && item.at("embedding").is_array()
                            && std::all_of(item.at("embedding").begin(), item.at("embedding").end(), [](const nlohmann::json& value)
                            {
                                return value.is_number();
                            })
                            && item.contains("index") && item.at("index").is_number_integer();
                    })
                    || !response_json.contains("model") || !response_json.at("model").is_string()
                    || !response_json.contains("usage") || !response_json.at("usage").is_object()
                    || !response_json.at("usage").contains("prompt_tokens") || !response_json.at("usage").at("prompt_tokens").is_number()
                    || !response_json.at("usage").contains("total_tokens") || !response_json.at("usage").at("total_tokens").is_number())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio REST v0 embeddings response must contain embedding records, model, and usage" });
                }
            }
            return response.body;
        }

        std::string Tokenize(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const bool is_kc{ cfg.llm.backend_name == "kc" };
            nlohmann::json body{ { is_kc ? "prompt" : "content", cfg.llm.prompt } };
            if (!cfg.llm.tokenize_options.empty())
            {
                const nlohmann::json extra_options{ nlohmann::json::parse(cfg.llm.tokenize_options) };
                if (!extra_options.is_object() || extra_options.contains(is_kc ? "prompt" : "content"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        is_kc ? "--llm-tokenize-options must be a JSON object without the reserved prompt field"
                            : "--llm-tokenize-options must be a JSON object without the reserved content field" });
                }
                body.update(extra_options);
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            const std::string target{ is_kc && cfg.llm.tokenize_target.empty() ? "/api/extra/Tokenize" : cfg.llm.tokenize_target };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (is_kc)
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("value") || !response_json.at("value").is_number()
                    || !response_json.contains("tokens") || !response_json.at("tokens").is_array()
                    || !std::all_of(response_json.at("tokens").begin(), response_json.at("tokens").end(),
                        [](const nlohmann::json& token) { return token.is_number_integer(); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Tokenize response must contain numeric value and integer tokens" });
                }
            }
            return response.body;
        }

        std::string Detokenize(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const bool is_kc{ cfg.llm.backend_name == "kc" };
            const nlohmann::json body{ { is_kc ? "ids" : "tokens", cfg.llm.token_ids } };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            const std::string target{ is_kc && cfg.llm.detokenize_target.empty() ? "/api/extra/Detokenize" : cfg.llm.detokenize_target };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, target, body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (is_kc)
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                if (!response_json.is_object() || !response_json.contains("result") || !response_json.at("result").is_string()
                    || !response_json.contains("success") || !response_json.at("success").is_boolean())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Detokenize response must contain string result and boolean success" });
                }
            }
            return response.body;
        }

        std::string ConvertKcJsonToGrammar(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.json_to_grammar_options) };
            if (!body.is_object() || !body.contains("schema") || !body.at("schema").is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--llm-json-to-grammar-options must be an object containing a schema object" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/api/extra/json_to_grammar", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("grammar") || !response_json.at("grammar").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp JSON-to-grammar response must contain string grammar" });
            }
            return response.body;
        }

        public_api::HttpStreamResponseData StreamKcGeneration(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body{ nlohmann::json::parse(cfg.llm.api_options) };
            if (!body.is_object() || !body.contains("prompt") || !body.at("prompt").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--llm-api-options must be a KoboldCpp generation object containing a string prompt" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.llm.host, cfg.llm.port, "/api/extra/generate/stream", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            if (!executor || !handler) throw std::invalid_argument{ "KoboldCpp stream executor and handler are required" };
            const public_api::HttpStreamResponseData response{ executor(request, handler) };
            if (response.status_code < 200 || response.status_code >= 300)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp generation stream returned HTTP status " + std::to_string(response.status_code) });
            }
            return response;
        }

        std::string ManageKcGeneration(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string& action{ cfg.llm.kc_generation_action };
            const bool has_body{ !cfg.llm.api_options.empty() };
            nlohmann::json body{ nlohmann::json::object() };
            if (has_body)
            {
                body = nlohmann::json::parse(cfg.llm.api_options);
                if (!body.is_object() || (body.contains("genkey") && (!body.at("genkey").is_string() || body.at("genkey").get<std::string>().empty())))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--llm-api-options must be an object with an optional non-empty string genkey" });
                }
            }
            if ((action == "check" || action == "logprobs") && has_body && !body.contains("genkey"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "generation check POST requires genkey" });
            }
            if (action != "check" && action != "abort" && action != "logprobs")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Unsupported KoboldCpp generation action" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.llm.host, cfg.llm.port,
                action == "check" ? "/api/extra/generate/check" : action == "abort" ? "/api/extra/abort" : "/api/extra/last_logprobs",
                has_body ? body.dump() : std::string{}, std::move(options)) };
            request.method = (action == "check" || action == "logprobs") && !has_body
                ? public_api::HttpMethod::kGet : public_api::HttpMethod::kPost;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (action == "abort")
            {
                const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
                const auto is_boolean_string = [](const nlohmann::json& value)
                {
                    return value.is_string() && (value == "true" || value == "false");
                };
                if (!response_json.is_object() || !response_json.contains("success") || !is_boolean_string(response_json.at("success"))
                    || !response_json.contains("done") || !is_boolean_string(response_json.at("done")))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp abort response must contain string success and done fields set to true or false" });
                }
            }
            return response.body;
        }
    } // namespace llm
} // namespace hermit
