#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <ios>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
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
    namespace
    {
        bool IsValidKcMusicPlan(const nlohmann::json& plan)
        {
            if (!plan.is_object()) return false;
            const auto valid_fields = [&plan](std::initializer_list<const char*> fields, auto predicate)
            {
                for (const char* field : fields)
                    if (plan.contains(field) && !predicate(plan.at(field))) return false;
                return true;
            };
            if (!valid_fields({ "caption", "lyrics", "keyscale", "timesignature", "vocal_language",
                    "task_type", "audio_codes", "abc", "musicfamily" }, [](const auto& v) { return v.is_string(); })
                || !valid_fields({ "bpm", "duration" }, [](const auto& v) { return v.is_number(); })
                || !valid_fields({ "rewrite_caption" }, [](const auto& v) { return v.is_boolean(); })) return false;
            const auto integer = [](const auto& v)
            {
                return v.is_number_integer() || (v.is_number_float() && std::isfinite(v.template get<double>())
                    && std::trunc(v.template get<double>()) == v.template get<double>());
            };
            if (plan.contains("seed") && !integer(plan.at("seed"))) return false;
            if (plan.contains("semantic_prefix"))
            {
                const auto& prefix = plan.at("semantic_prefix");
                if (!prefix.is_array()) return false;
                for (const auto& value : prefix) if (!integer(value)) return false;
            }
            return true;
        }

        bool IsValidKcMusicOptions(const nlohmann::json& body, bool generation)
        {
            if (!body.is_object() || body.empty()) return false;
            const auto valid_fields = [&body](std::initializer_list<const char*> fields, auto predicate)
            {
                for (const char* field : fields)
                    if (body.contains(field) && !predicate(body.at(field))) return false;
                return true;
            };
            const auto is_integer = [](const auto& v)
            {
                return v.is_number_integer() || (v.is_number_float()
                    && std::isfinite(v.template get<double>())
                    && std::trunc(v.template get<double>()) == v.template get<double>());
            };
            if (!valid_fields({ "caption", "lyrics", "keyscale", "timesignature", "vocal_language", "audio_codes",
                    "music_reference_audio_data", "abc" }, [](const auto& v) { return v.is_string(); })
                || !valid_fields({ "bpm", "duration", "audio_cover_strength", "lm_temperature", "lm_cfg_scale",
                    "lm_top_p", "lm_rep_pen", "guidance_scale", "shift", "codes_top_p", "codes_temperature",
                    "semantic_top_p", "semantic_temperature", "abc_temperature", "abc_top_p", "semantic_repetition_penalty" },
                    [](const auto& v) { return v.is_number(); })
                || !valid_fields({ "seed", "lm_top_k", "codes_top_k", "num_inference_steps",
                    "semantic_top_k", "abc_top_k", "semantic_min_tokens", "semantic_max_tokens" },
                    is_integer)
                || !valid_fields({ "gen_codes", "rewrite_caption", "stereo", "use_mp3" },
                    [](const auto& v) { return v.is_boolean(); })) return false;
            if (body.contains("inference_steps") && (generation
                ? !body.at("inference_steps").is_number() : !is_integer(body.at("inference_steps")))) return false;
            const auto valid_choice = [&body](const char* field, std::initializer_list<const char*> allowed)
            {
                if (!body.contains(field)) return true;
                if (!body.at(field).is_string()) return false;
                for (const char* value : allowed) if (body.at(field) == value) return true;
                return false;
            };
            if (!valid_choice("musicfamily", { "acestep", "yue2" })
                || !valid_choice("response_format", { "wav", "mp3" })
                || !valid_choice("cot", { "full", "melody", "off" })) return false;
            if (body.contains("semantic_prefix"))
            {
                const auto& prefix = body.at("semantic_prefix");
                if (!prefix.is_array()) return false;
                for (const auto& value : prefix) if (!is_integer(value)) return false;
            }
            return true;
        }
    }

    std::string PrepareKcMusic(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!executor) throw std::invalid_argument{ "KoboldCpp music prepare HTTP executor is required" };
        const nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
        if (!IsValidKcMusicOptions(body, false))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music prepare options must be a non-empty JSON object with valid documented field types" });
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
        if (!internal::IsJsonResponseContentType(response.content_type)
            || !IsValidKcMusicPlan(llm::internal::ParseResponseJson(response.body)))
            hermit::ThrowBackendResponse("KoboldCpp music prepare response must be a JSON plan with valid documented fields");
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
        if (!IsValidKcMusicOptions(body, true))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp music generate options must be a non-empty JSON plan object with valid documented field types" });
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
        const std::string_view bytes{ response.body };
        const bool signature{ use_mp3
            ? bytes.size() >= 4 && (bytes.starts_with("ID3")
                || (static_cast<unsigned char>(bytes[0]) == 0xff
                    && (static_cast<unsigned char>(bytes[1]) & 0xe0) == 0xe0))
            : bytes.size() >= 12 && bytes.starts_with("RIFF") && bytes.substr(8, 4) == "WAVE" };
        if (content_type != expected_type || !signature || !response.is_binary)
            hermit::ThrowBackendResponse("KoboldCpp music generation response must contain binary audio in the requested format");
        return response;
    }

}
