#include "generation.hpp"
#include "filesystem.hpp"
#include "http.hpp"
#include "tcp.hpp"
#include "log.hpp"
#include "public_http_adapter.hpp"

#include <chrono>

namespace hermit
{
    namespace sb
    {
        namespace
        {
            std::string MakeQueryUrl(std::string_view target, std::string_view key, std::string_view value)
            {
                boost::urls::url request_url{ target };
                request_url.params().set(key, value);
                return std::string{ request_url.encoded_target() };
            }

            public_api::HttpResponseData execute_json_request(const Config& cfg, std::string_view target,
                public_api::HttpMethod method, std::string body, const public_api::HttpExecutor& executor)
            {
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                    cfg.sb.host, cfg.sb.port, target, std::move(body), std::move(options)) };
                request.method = method;
                if (method == public_api::HttpMethod::kPost)
                {
                    request.content_type = "application/json";
                }
                const public_api::HttpResponseData response{ executor(request) };
                public_api::EnsureSuccess(response);
                return response;
            }

            public_api::HttpExecutor make_default_executor(const Config& cfg, Tcp& transport)
            {
                return public_api::MakeHttpExecutor([&transport, &cfg](std::string_view host, std::string_view port,
                    const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                });
            }
        }

        std::string MakeTextRequestUrl(std::string_view target, std::string_view text)
        {
            return MakeQueryUrl(target, "text", text);
        }

        std::string MakeRequestUrl(std::string_view target, const SbParameters& params, std::string_view text)
        {
            boost::urls::url request_url{ target };
            UrlParamsSetter{ request_url }
                ("text", text)
                ("sdp_ratio", params.sdp_ratio)
                ("noise", params.noise)
                ("noisew", params.noisew)
                ("length", params.length)
                ("language", params.language)
                ("auto_split", params.auto_split)
                ("split_interval", params.split_interval)
                .set_if_else(!params.model_name.empty(),
                    "model_name", params.model_name,
                    "model_id", params.model_id)
                .set_if_else(!params.speaker_name.empty(),
                    "speaker_name", params.speaker_name,
                    "speaker_id", params.speaker_id)
                .set_if(!params.assist_text.empty(),
                    "assist_text", params.assist_text)
                .set_if(!params.assist_text.empty(),
                    "assist_text_weight", params.assist_text_weight)
                .set_if(!params.style.empty(),
                    "style", params.style)
                .set_if(!params.style.empty(),
                    "style_weight", params.style_weight)
                .set_if(!params.reference_audio_path.empty(),
                    "reference_audio_path", params.reference_audio_path);
            return std::string{ request_url.encoded_target() };
        }

        std::string SendRequest(const Config& cfg, std::string_view text)
        {
            Tcp transport;
            return SendRequest(cfg, text,
                [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                });
        }

        std::string SendRequest(const Config& cfg, std::string_view text, const Tcp::RequestExecutor& executor)
        {
            const std::string_view host{ cfg.sb.host };
            const std::string_view port{ cfg.sb.port };

            const std::string target{ MakeRequestUrl(cfg.sb.target, cfg.sb, text) };

            HERMIT_LOG(info) << "Send target\n```\n" << target.c_str() << "\n```";
            Tcp::Request request{ Tcp::MakeGetJsonRequest(host, target) };
            request.prepare_payload();
            const Tcp::Response response{ executor(host, port, request) };
            Tcp::EnsureSuccess(response);
            return response.body();
        }

        std::string SendRequest(const Config& cfg, std::string_view text, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string target{ MakeRequestUrl(cfg.sb.target, cfg.sb, text) };
            const auto request{ public_api::MakeHttpRequestData(cfg.sb.host, cfg.sb.port, target, {}, std::move(options)) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string SendPostRequest(const Config& cfg, std::string_view text, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string target{ MakeRequestUrl(cfg.sb.target, cfg.sb, text) };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.sb.host, cfg.sb.port, target, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string SendPostRequest(const Config& cfg, std::string_view text)
        {
            Tcp transport;
            return SendPostRequest(cfg, text, make_default_executor(cfg, transport));
        }

        nlohmann::json GetModelsInfo(const Config& cfg)
        {
            Tcp transport;
            return GetModelsInfo(cfg, make_default_executor(cfg, transport));
        }

        nlohmann::json GetModelsInfo(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const auto response{ execute_json_request(cfg, "/models/info", public_api::HttpMethod::kGet, {}, executor) };
            return nlohmann::json::parse(response.body);
        }

        nlohmann::json RefreshModels(const Config& cfg)
        {
            Tcp transport;
            return RefreshModels(cfg, make_default_executor(cfg, transport));
        }

        nlohmann::json RefreshModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const auto response{ execute_json_request(cfg, "/models/refresh", public_api::HttpMethod::kPost, "{}", executor) };
            return nlohmann::json::parse(response.body);
        }

        nlohmann::json GetStatus(const Config& cfg)
        {
            Tcp transport;
            return GetStatus(cfg, make_default_executor(cfg, transport));
        }

        nlohmann::json GetStatus(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const auto response{ execute_json_request(cfg, "/status", public_api::HttpMethod::kGet, {}, executor) };
            return nlohmann::json::parse(response.body);
        }

        nlohmann::json GetPhonemes(const Config& cfg, std::string_view text)
        {
            Tcp transport;
            return GetPhonemes(cfg, text, make_default_executor(cfg, transport));
        }

        nlohmann::json GetPhonemes(const Config& cfg, std::string_view text, const public_api::HttpExecutor& executor)
        {
            const std::string target{ MakeTextRequestUrl("/g2p", text) };
            const auto response{ execute_json_request(cfg, target, public_api::HttpMethod::kPost, {}, executor) };
            return nlohmann::json::parse(response.body);
        }

        std::string GetAudio(const Config& cfg, std::string_view path)
        {
            Tcp transport;
            return GetAudio(cfg, path, make_default_executor(cfg, transport));
        }

        std::string GetAudio(const Config& cfg, std::string_view path, const public_api::HttpExecutor& executor)
        {
            const std::string target{ MakeQueryUrl("/tools/GetAudio", "path", path) };
            const auto response{ execute_json_request(cfg, target, public_api::HttpMethod::kGet, {}, executor) };
            return response.body;
        }
    } // namespace sb

} // namespace Hermit

