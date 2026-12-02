#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "filesystem.hpp"
#include "generation.hpp"
#include "http.hpp"
#include "log.hpp"
#include "public_http_adapter.hpp"
#include "tcp.hpp"

namespace hermit
{
    namespace sb
    {
        namespace
        {
            using Json = nlohmann::json;

            void RequireObject(const Json& value, std::string_view endpoint, std::string_view field)
            {
                if (!value.is_object())
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 " + std::string{ endpoint }
                        + " response field '" + std::string{ field } + "' must be an object" };
                }
            }

            void RequireNonEmptyString(const Json& value, std::string_view endpoint, std::string_view field)
            {
                if (!value.is_string() || value.get_ref<const std::string&>().empty())
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 " + std::string{ endpoint }
                        + " response field '" + std::string{ field } + "' must be a non-empty string" };
                }
            }

            bool IsNonNegativeInteger(const Json& value)
            {
                return value.is_number_unsigned() || (value.is_number_integer() && value.get<std::int64_t>() >= 0);
            }

            bool IsNonNegativeNumber(const Json& value)
            {
                return value.is_number() && value.get<double>() >= 0.0;
            }

            void ValidateNameToIdMap(const Json& value, std::string_view endpoint, std::string_view field)
            {
                RequireObject(value, endpoint, field);
                for (const auto& [name, id] : value.items())
                {
                    if (name.empty() || !IsNonNegativeInteger(id))
                    {
                        throw std::invalid_argument{ "Style-Bert-VITS2 " + std::string{ endpoint }
                            + " response field '" + std::string{ field } + "' must map names to non-negative integer IDs" };
                    }
                }
            }

            void ValidateIdToNameMap(const Json& value, std::string_view endpoint, std::string_view field)
            {
                RequireObject(value, endpoint, field);
                for (const auto& [id, name] : value.items())
                {
                    const bool numeric_id{ !id.empty() && std::all_of(id.begin(), id.end(), [](unsigned char character)
                    {
                        return std::isdigit(character) != 0;
                    }) };
                    if (!numeric_id || !name.is_string() || name.get_ref<const std::string&>().empty())
                    {
                        throw std::invalid_argument{ "Style-Bert-VITS2 " + std::string{ endpoint }
                            + " response field '" + std::string{ field } + "' must map numeric IDs to names" };
                    }
                }
            }

            Json ParseModelInfoResponse(std::string_view body)
            {
                const Json models{ Json::parse(body) };
                RequireObject(models, "/models/info", "root");
                for (const auto& [model_id, model] : models.items())
                {
                    const bool numeric_id{ !model_id.empty() && std::all_of(model_id.begin(), model_id.end(), [](unsigned char character)
                    {
                        return std::isdigit(character) != 0;
                    }) };
                    if (!numeric_id) throw std::invalid_argument{ "Style-Bert-VITS2 /models/info model keys must be numeric IDs" };
                    RequireObject(model, "/models/info", model_id);
                    for (const std::string_view field : { "config_path", "model_path", "device" })
                    {
                        if (!model.contains(field))
                            throw std::invalid_argument{ "Style-Bert-VITS2 /models/info model record is missing '" + std::string{ field } + "'" };
                        RequireNonEmptyString(model.at(field), "/models/info", field);
                    }
                    for (const std::string_view field : { "spk2id", "style2id" })
                    {
                        if (!model.contains(field))
                            throw std::invalid_argument{ "Style-Bert-VITS2 /models/info model record is missing '" + std::string{ field } + "'" };
                        ValidateNameToIdMap(model.at(field), "/models/info", field);
                    }
                    if (!model.contains("id2spk"))
                        throw std::invalid_argument{ "Style-Bert-VITS2 /models/info model record is missing 'id2spk'" };
                    ValidateIdToNameMap(model.at("id2spk"), "/models/info", "id2spk");
                }
                return models;
            }

            Json ParseStatusResponse(std::string_view body)
            {
                const Json status{ Json::parse(body) };
                RequireObject(status, "/status", "root");
                for (const std::string_view field : { "devices", "gpu" })
                {
                    if (!status.contains(field) || !status.at(field).is_array())
                        throw std::invalid_argument{ "Style-Bert-VITS2 /status response field '" + std::string{ field } + "' must be an array" };
                }
                for (const std::string_view field : { "cpu_percent", "memory_total", "memory_available", "memory_used", "memory_percent" })
                {
                    if (!status.contains(field))
                        throw std::invalid_argument{ "Style-Bert-VITS2 /status response is missing '" + std::string{ field } + "'" };
                    const Json& value{ status.at(field) };
                    const bool valid{ field == "cpu_percent" || field == "memory_percent"
                        ? IsNonNegativeNumber(value) && value.get<double>() <= 100.0
                        : IsNonNegativeInteger(value) };
                    if (!valid)
                        throw std::invalid_argument{ "Style-Bert-VITS2 /status response field '" + std::string{ field } + "' has an invalid value" };
                }
                for (const Json& device : status.at("devices"))
                {
                    RequireNonEmptyString(device, "/status", "devices[]");
                }
                for (const Json& gpu : status.at("gpu"))
                {
                    RequireObject(gpu, "/status", "gpu[]");
                    if (!gpu.contains("gpu_id") || !IsNonNegativeInteger(gpu.at("gpu_id")))
                        throw std::invalid_argument{ "Style-Bert-VITS2 /status gpu record requires a non-negative integer gpu_id" };
                    if (!gpu.contains("gpu_load") || !IsNonNegativeNumber(gpu.at("gpu_load")) || gpu.at("gpu_load").get<double>() > 1.0)
                        throw std::invalid_argument{ "Style-Bert-VITS2 /status gpu record requires gpu_load from 0 to 1" };
                    if (!gpu.contains("gpu_memory"))
                        throw std::invalid_argument{ "Style-Bert-VITS2 /status gpu record is missing gpu_memory" };
                    RequireObject(gpu.at("gpu_memory"), "/status", "gpu[].gpu_memory");
                    for (const std::string_view field : { "total", "used", "free" })
                    {
                        if (!gpu.at("gpu_memory").contains(field) || !IsNonNegativeInteger(gpu.at("gpu_memory").at(field)))
                            throw std::invalid_argument{ "Style-Bert-VITS2 /status gpu_memory requires non-negative integer '" + std::string{ field } + "'" };
                    }
                }
                return status;
            }

            Json ParsePhonemesResponse(std::string_view body)
            {
                const Json phonemes{ Json::parse(body) };
                if (!phonemes.is_array())
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 /g2p response must be an array" };
                }
                for (const Json& phoneme : phonemes)
                {
                    if (!phoneme.is_array() || phoneme.size() != 2
                        || !phoneme.at(0).is_string() || phoneme.at(0).get_ref<const std::string&>().empty()
                        || !phoneme.at(1).is_number_integer())
                    {
                        throw std::invalid_argument{ "Style-Bert-VITS2 /g2p response entries must be [non-empty mora, integer tone] pairs" };
                    }
                }
                return phonemes;
            }

            void ValidateWavResponse(std::string_view content_type, std::string_view body, std::string_view endpoint)
            {
                const std::size_t media_type_end{ content_type.find(';') };
                std::string media_type{ content_type.substr(0, media_type_end) };
                while (!media_type.empty() && std::isspace(static_cast<unsigned char>(media_type.front())) != 0)
                    media_type.erase(media_type.begin());
                while (!media_type.empty() && std::isspace(static_cast<unsigned char>(media_type.back())) != 0)
                    media_type.pop_back();
                std::transform(media_type.begin(), media_type.end(), media_type.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });

                const bool is_wav_container{ body.size() >= 12
                    && (body.substr(0, 4) == "RIFF" || body.substr(0, 4) == "RIFX"
                        || body.substr(0, 4) == "RF64" || body.substr(0, 4) == "BW64")
                    && body.substr(8, 4) == "WAVE" };
                if (media_type != "audio/wav" || !is_wav_container)
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 " + std::string{ endpoint }
                        + " response must contain audio/wav with a RIFF/WAVE-compatible body" };
                }
            }

            std::string MakeQueryUrl(std::string_view target, std::string_view key, std::string_view value)
            {
                boost::urls::url request_url{ target };
                request_url.params().set(key, value);
                return std::string{ request_url.encoded_target() };
            }

            public_api::HttpResponseData ExecuteApiRequest(const Config& cfg, std::string_view target,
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

            public_api::HttpExecutor MakeDefaultExecutor(const Config& cfg, Tcp& transport)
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
                .set_if(!params.encoding.empty(), "encoding", params.encoding)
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
            ValidateWavResponse(response[boost::beast::http::field::content_type], response.body(), cfg.sb.target);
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
            ValidateWavResponse(response.content_type, response.body, cfg.sb.target);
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
            ValidateWavResponse(response.content_type, response.body, cfg.sb.target);
            return response.body;
        }

        std::string SendPostRequest(const Config& cfg, std::string_view text)
        {
            Tcp transport;
            return SendPostRequest(cfg, text, MakeDefaultExecutor(cfg, transport));
        }

        nlohmann::json GetModelsInfo(const Config& cfg)
        {
            Tcp transport;
            return GetModelsInfo(cfg, MakeDefaultExecutor(cfg, transport));
        }

        nlohmann::json GetModelsInfo(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const auto response{ ExecuteApiRequest(cfg, "/models/info", public_api::HttpMethod::kGet, {}, executor) };
            return ParseModelInfoResponse(response.body);
        }

        nlohmann::json RefreshModels(const Config& cfg)
        {
            Tcp transport;
            return RefreshModels(cfg, MakeDefaultExecutor(cfg, transport));
        }

        nlohmann::json RefreshModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const auto response{ ExecuteApiRequest(cfg, "/models/refresh", public_api::HttpMethod::kPost, "{}", executor) };
            return ParseModelInfoResponse(response.body);
        }

        nlohmann::json GetStatus(const Config& cfg)
        {
            Tcp transport;
            return GetStatus(cfg, MakeDefaultExecutor(cfg, transport));
        }

        nlohmann::json GetStatus(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const auto response{ ExecuteApiRequest(cfg, "/status", public_api::HttpMethod::kGet, {}, executor) };
            return ParseStatusResponse(response.body);
        }

        nlohmann::json GetPhonemes(const Config& cfg, std::string_view text)
        {
            Tcp transport;
            return GetPhonemes(cfg, text, MakeDefaultExecutor(cfg, transport));
        }

        nlohmann::json GetPhonemes(const Config& cfg, std::string_view text, const public_api::HttpExecutor& executor)
        {
            const std::string target{ MakeTextRequestUrl("/g2p", text) };
            const auto response{ ExecuteApiRequest(cfg, target, public_api::HttpMethod::kPost, {}, executor) };
            return ParsePhonemesResponse(response.body);
        }

        std::string GetAudio(const Config& cfg, std::string_view path)
        {
            Tcp transport;
            return GetAudio(cfg, path, MakeDefaultExecutor(cfg, transport));
        }

        std::string GetAudio(const Config& cfg, std::string_view path, const Tcp::RequestExecutor& executor)
        {
            const std::string target{ MakeQueryUrl(cfg.sb.audio_target, "path", path) };
            const Tcp::Response response{ executor(cfg.sb.host, cfg.sb.port, Tcp::MakeGetJsonRequest(cfg.sb.host, target)) };
            Tcp::EnsureSuccess(response);
            ValidateWavResponse(response[boost::beast::http::field::content_type], response.body(), cfg.sb.audio_target);
            return response.body();
        }

        std::string GetAudio(const Config& cfg, std::string_view path, const public_api::HttpExecutor& executor)
        {
            const std::string target{ MakeQueryUrl(cfg.sb.audio_target, "path", path) };
            const auto response{ ExecuteApiRequest(cfg, target, public_api::HttpMethod::kGet, {}, executor) };
            ValidateWavResponse(response.content_type, response.body, cfg.sb.audio_target);
            return response.body;
        }
    } // namespace sb

} // namespace Hermit

