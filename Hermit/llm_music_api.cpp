#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit::llm
{
    std::string PrepareKcMusic(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp music prepare HTTP executor is required" };
        const nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
        if (!body.is_object() || body.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music prepare options must be a non-empty JSON object" });
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
            "/api/extra/music/prepare", body.dump(), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (!internal::IsJsonResponseContentType(response.content_type) || !llm::internal::ParseResponseJson(response.body).is_object())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music prepare response must be a JSON plan object" });
        return response.body;
    }

    public_api::HttpResponseData GenerateKcMusic(const Config& cfg, const public_api::HttpExecutor& executor,
        const filesystem::FileReader& reader)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp music generation HTTP executor is required" };
        std::string serialized_body{ cfg.llm.api_options };
        if (!cfg.llm.api_body_file.empty())
        {
            if (!reader) throw std::invalid_argument{ "KoboldCpp music generation file reader is required" };
            const std::filesystem::path body_path{ filesystem::StringToPathByConfig(cfg.llm.api_body_file, cfg) };
            serialized_body = filesystem::ReadFileToString(body_path, std::ios::binary, reader);
        }
        const nlohmann::json body = internal::ParseGenerationJson(serialized_body);
        if (!body.is_object() || body.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music generate options must be a non-empty JSON plan object" });
        if (body.contains("use_mp3") && !body.at("use_mp3").is_boolean())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music use_mp3 must be boolean" });
        if (body.contains("response_format") && (!body.at("response_format").is_string()
            || (body.at("response_format") != "wav" && body.at("response_format") != "mp3")))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music response_format must be wav or mp3" });
        const bool use_mp3{ body.value("use_mp3", false)
            || (body.contains("response_format") && body.at("response_format") == "mp3") };
        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
            "/api/extra/music/generate", body.dump(), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        std::string content_type{ response.content_type };
        std::transform(content_type.begin(), content_type.end(), content_type.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        const std::size_t media_type_end{ content_type.find(';') };
        if (media_type_end != std::string::npos) content_type.resize(media_type_end);
        const std::string_view expected_type{ use_mp3 ? "audio/mpeg" : "audio/wav" };
        if (content_type != expected_type || response.body.empty() || !response.is_binary)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music generation response must contain non-empty binary audio in the requested format" });
        return response;
    }

}
