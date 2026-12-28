#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <ios>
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
        bool MatchesNativeTtsAudio(const std::string_view format, const std::string_view bytes)
        {
            if (format == "wav") return bytes.size() >= 12 && bytes.starts_with("RIFF") && bytes.substr(8, 4) == "WAVE";
            if (format == "pcm" || format == "pcm16") return !bytes.empty() && bytes.size() % 2 == 0;
            return false;
        }
    }

    public_api::HttpResponseData CreateLlamaCppTts(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler)
    {
        std::string body;
        std::string content_type;
        std::string response_format{ "wav" };
        const bool is_multipart{ !cfg.llm.api_body_file.empty() };
        if (is_multipart)
        {
            if (!cfg.llm.api_options.empty() || !cfg.llm.model.empty() || cfg.llm.api_content_type.empty()
                || !cfg.llm.api_content_type.starts_with("multipart/form-data;") || !reader)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native TTS multipart requests require --request-body-file and multipart/form-data content type with boundary, and cannot use --request-json or --model" });
            }
            const std::filesystem::path body_path{ filesystem::StringToPathByConfig(cfg.llm.api_body_file, cfg) };
            body = filesystem::ReadFileToString(body_path, std::ios::binary, reader);
            if (body.empty() || cfg.llm.api_content_type.find("boundary=") == std::string::npos)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native TTS multipart body must be non-empty and include a boundary" });
            }
            content_type = cfg.llm.api_content_type;
        }
        else
        {
            nlohmann::json options = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            const bool has_input{ options.is_object() && options.contains("input") && options.at("input").is_string()
                && !options.at("input").get_ref<const std::string&>().empty() };
            const bool has_prompt{ options.is_object() && options.contains("prompt") && options.at("prompt").is_string()
                && !options.at("prompt").get_ref<const std::string&>().empty() };
            const bool valid_optional_values{ options.is_object()
                && (!options.contains("top_k") || (options.at("top_k").is_number_integer()
                    && options.at("top_k").get<std::int64_t>() >= 0))
                && (!options.contains("seed") || (options.at("seed").is_number_integer()
                    && options.at("seed").get<std::int64_t>() >= -1))
                && (!options.contains("flow_steps") || (options.at("flow_steps").is_number_integer()
                    && options.at("flow_steps").get<std::int64_t>() >= 0 && options.at("flow_steps").get<std::int64_t>() <= 1024))
                && (!options.contains("n_predict") || (options.at("n_predict").is_number_integer()
                    && options.at("n_predict").get<std::int64_t>() > 0))
                && (!options.contains("top_p") || (options.at("top_p").is_number() && options.at("top_p").get<double>() >= 0.0
                    && options.at("top_p").get<double>() <= 1.0))
                && (!options.contains("temperature") || (options.at("temperature").is_number()
                    && options.at("temperature").get<double>() >= 0.0))
                && (!options.contains("repeat_penalty") || (options.at("repeat_penalty").is_number()
                    && options.at("repeat_penalty").get<double>() > 0.0))
                && (!options.contains("speed") || (options.at("speed").is_number()
                    && options.at("speed").get<double>() > 0.0))
                && (!options.contains("loudness") || (options.at("loudness").is_number()
                    && options.at("loudness").get<double>() <= 0.0))
                && (!options.contains("cfg_scale") || (options.at("cfg_scale").is_number()
                    && options.at("cfg_scale").get<double>() >= 0.0)) };
            if (!options.is_object() || (!has_input && !has_prompt)
                || (options.contains("input") && !options.at("input").is_string())
                || (options.contains("prompt") && !options.at("prompt").is_string())
                || (options.contains("lang") && !options.at("lang").is_string())
                || (options.contains("raw_prompt") && !options.at("raw_prompt").is_boolean())
                || (options.contains("voice") && !options.at("voice").is_string())
                || (options.contains("speaker_ref_b64") && !options.at("speaker_ref_b64").is_string())
                || (options.contains("speaker_ref_text") && !options.at("speaker_ref_text").is_string())
                || (options.contains("model") && !options.at("model").is_string())
                || (options.contains("response_format") && !options.at("response_format").is_string())
                || (options.contains("stream") && !options.at("stream").is_boolean()) || !valid_optional_values)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native TTS options require non-empty input or prompt and valid optional text, voice, format, raw_prompt, and stream fields" });
            }
            if (options.contains("response_format")) response_format = options.at("response_format").get<std::string>();
            if (response_format != "wav" && response_format != "pcm" && response_format != "pcm16")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native TTS response_format must be wav, pcm, or pcm16" });
            }
            if (!cfg.llm.model.empty()) options["model"] = cfg.llm.model;
            body = options.dump();
            content_type = "application/json";
        }

        public_api::HttpTransportOptions transport_options;
        transport_options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        transport_options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) transport_options.authorization = "Bearer " + cfg.backend_connection.api_key;
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/tts", std::move(body), std::move(transport_options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = content_type;
        internal::AddApiHeaders(cfg, request);

        public_api::HttpResponseData response;
        if ((is_multipart && stream_executor)
            || (!is_multipart && nlohmann::json::parse(request.body).value("stream", false)))
        {
            if (!stream_executor)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native TTS streaming requires a stream executor" });
            }
            std::string audio_data;
            bool cancelled{};
            const public_api::HttpStreamHandler audio_handler{ [&audio_data, &handler, &cancelled](std::string_view chunk)
            {
                audio_data.append(chunk);
                if (handler && !handler(chunk)) cancelled = true;
                return !cancelled;
            } };
            public_api::HttpStreamResponseData stream_response{ stream_executor(request, audio_handler) };
            response = { stream_response.status_code, std::move(audio_data), std::move(stream_response.content_type), true,
                std::move(stream_response.headers) };
            if (cancelled) return response;
        }
        else
        {
            response = executor(request);
        }
        public_api::EnsureSuccess(response);
        std::string normalized_content_type{ response.content_type };
        std::transform(normalized_content_type.begin(), normalized_content_type.end(), normalized_content_type.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        if (const auto semicolon{ normalized_content_type.find(';') }; semicolon != std::string::npos)
            normalized_content_type.resize(semicolon);
        const bool is_wav{ normalized_content_type == "audio/wav" };
        const bool is_pcm{ normalized_content_type == "audio/pcm" };
        const bool matches_format{ is_multipart ? (is_wav && MatchesNativeTtsAudio("wav", response.body))
                || (is_pcm && MatchesNativeTtsAudio("pcm", response.body))
            : (response_format == "wav" ? is_wav : is_pcm) && MatchesNativeTtsAudio(response_format, response.body) };
        if (!matches_format || !response.is_binary)
        {
            hermit::ThrowBackendResponse("llama.cpp native TTS response must contain non-empty binary audio in the requested format");
        }
        return response;
    }


}
