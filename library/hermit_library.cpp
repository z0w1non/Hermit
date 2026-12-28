#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

#define BOOST_DLL_FORCE_ALIAS_INSTANTIATION
#include <boost/dll/alias.hpp>
#include <nlohmann/json.hpp>

#include "hermit/abi.h"
#include "operation_dispatch.hpp"
#include "config.hpp"
#include "cu_api.hpp"
#include "cu_generation_api.hpp"
#include "cu_websocket_api.hpp"
#include "errors.hpp"
#include "http_target_internal.hpp"
#include "iso_calendar_date_internal.hpp"
#include "json_object_keys_internal.hpp"
#include "llm_api.hpp"
#include "platform/platform_http_adapter.hpp"
#include "public_http_adapter.hpp"
#include "public_websocket_adapter.hpp"
#include "sd_runtime_api.hpp"
#include "sd_gradio_api.hpp"
#include "sb_api.hpp"
#include "string_utils.hpp"
#include "stream_limit_internal.hpp"
#include "text_backend_catalog.hpp"
#include "tcp.hpp"
#include "vllm_cache_salt_internal.hpp"

namespace
{
    using Json = nlohmann::json;
    using namespace hermit;

    std::vector<int> ReadTokenIds(const Json& input)
    {
        if (input.contains("tokens") && input.contains("tokens_json")) throw std::invalid_argument{ "tokens" };
        const Json tokens = input.contains("tokens_json")
            ? internal::ParseJsonWithUniqueKeys(input.at("tokens_json").get<std::string>()) : input.at("tokens");
        if (!tokens.is_array() || tokens.empty()) throw std::invalid_argument{ "tokens" };
        std::vector<int> result;
        result.reserve(tokens.size());
        for (const auto& token : tokens)
        {
            if (!token.is_number() || token.get<double>() < 0 || token.get<double>() > std::numeric_limits<int>::max()
                || std::floor(token.get<double>()) != token.get<double>()) throw std::invalid_argument{ "tokens" };
            result.push_back(static_cast<int>(token.get<double>()));
        }
        return result;
    }
    struct CallbackCancelled {};

    hermit_result_v1 Result(std::string_view data, int status, int http_status = 0) noexcept
    {
        hermit_result_v1 result{ nullptr, data.size(), status, http_status };
        if (!data.empty())
        {
            result.data = static_cast<char*>(std::malloc(data.size()));
            if (!result.data) return { nullptr, 0, HERMIT_INTERNAL_ERROR, 0 };
            std::memcpy(result.data, data.data(), data.size());
        }
        return result;
    }

    void Release(hermit_result_v1* result) noexcept
    {
        if (result) { std::free(result->data); *result = {}; }
    }

    void Configure(const Json& input, Config& cfg)
    {
        if (!input.is_object()) throw std::invalid_argument{ "request" };
        for (const auto& [name, value] : input.items())
        {
            static_cast<void>(value);
            if (name != "backend" && name != "operation" && name != "host" && name != "port"
                && name != "model" && name != "prompt" && name != "method" && name != "path"
                && name != "body" && name != "body_json" && name != "headers" && name != "headers_json"
                && name != "api_key" && name != "connect_timeout" && name != "request_timeout"
                && name != "inputs" && name != "inputs_json" && name != "tokens" && name != "tokens_json"
                && name != "action" && name != "content_type" && name != "data_base64" && name != "filename"
                && name != "messages" && name != "receive_count" && name != "media" && name != "parameters")
                throw std::invalid_argument{ "unknown field" };
        }
        const std::string backend{ input.at("backend").get<std::string>() };
        const auto* text{ FindTextBackend(backend) };
        std::string port;
        if (text) port = text->default_port;
        else if (backend == "stable-diffusion-webui") port = "7860";
        else if (backend == "comfyui") port = "8188";
        else if (backend == "style-bert-vits2") port = "5000";
        else throw std::invalid_argument{ "backend" };
        cfg.backend_connection.host = input.value("host", std::string{ "localhost" });
        if (backend == "ollama" && cfg.backend_connection.host.starts_with("https://")
            && (input.at("operation") == "usage" || input.at("operation") == "balance"
                || ((input.at("operation") == "web-search" || input.at("operation") == "web-fetch")
                    && (!input.contains("parameters") || input.at("parameters").value("web_target", std::string{ "hosted" }) == "hosted"))))
            port = "443";
        cfg.backend_connection.port = input.value("port", port);
        const auto& p{ cfg.backend_connection.port };
        if (p.empty() || p.size() > 5 || p.find_first_not_of("0123456789") != std::string::npos
            || std::stoul(p) == 0 || std::stoul(p) > 65535 || cfg.backend_connection.host.empty()
            || std::any_of(cfg.backend_connection.host.begin(), cfg.backend_connection.host.end(),
                [](unsigned char c) { return c <= 0x20 || c == 0x7f; }))
            throw std::invalid_argument{ "connection" };
        cfg.backend_connection.api_key = input.value("api_key", std::string{});
        cfg.http_headers = input.contains("headers") ? input.at("headers").dump() : "";
        constexpr unsigned int max_seconds{ static_cast<unsigned int>(std::numeric_limits<int>::max() / 1000) };
        const auto timeout = [&](const char* name, unsigned int fallback)
        {
            if (!input.contains(name)) return fallback;
            const auto& value{ input.at(name) };
            // JSON Schema integers include JSON numbers such as 1.0 and 1e0.
            // Check the range before conversion, including for floating values.
            if (!value.is_number() || value.get<double>() < 1 || value.get<double>() > max_seconds
                || std::floor(value.get<double>()) != value.get<double>())
                throw std::invalid_argument{ "timeout" };
            return static_cast<unsigned int>(value.get<double>());
        };
        cfg.timeout_connect = timeout("connect_timeout", 10);
        cfg.timeout_request = timeout("request_timeout", 300);
        cfg.llm.backend_name = backend;
        cfg.llm.model = input.value("model", std::string{});
        cfg.llm.prompt = input.value("prompt", std::string{});
            cfg.llm.model_action = input.value("action", std::string{});
        cfg.llm.embedding_inputs = input.value("inputs", std::vector<std::string>{});
        if (input.contains("inputs_json"))
        {
            if (input.contains("inputs")) throw std::invalid_argument{ "inputs" };
            cfg.llm.embedding_inputs = internal::ParseJsonWithUniqueKeys(input.at("inputs_json").get<std::string>())
                .get<std::vector<std::string>>();
        }
        cfg.llm.embedding_target = text ? text->embedding_target : "";
        if (text) { cfg.llm.tokenize_target = text->tokenize_target; cfg.llm.detokenize_target = text->detokenize_target; }
        if (backend == "ollama") cfg.llm.models_target = "/api/tags";
        else if (backend == "koboldcpp") cfg.llm.models_target = "/api/tags";
        else if (backend == "lm-studio") cfg.llm.models_target = "/api/v1/models";
        else if (backend == "text-generation-webui") cfg.llm.models_target = "/v1/internal/model/list";
        else cfg.llm.models_target = "/v1/models";
        const auto operation{ input.at("operation").get<std::string>() };
        if (operation == "health" && !input.contains("action"))
            cfg.llm.model_action = "check";
        if (operation == "router-models" && backend == "llama-cpp")
            cfg.llm.models_target = input.contains("parameters") && input.at("parameters").value("reload", false) ? "/models?reload=1" : "/models";
        if (operation == "router-model-events" && backend == "llama-cpp")
        {
            if (input.contains("method") && input.at("method").get<std::string>() != "GET")
                throw std::invalid_argument{ "method" };
        }
        cfg.ollama.running_models_target = "/api/ps";
        cfg.ollama.model_info_target = "/api/show";
        if (backend == "lm-studio") cfg.llm.models_target = "/api/v1/models";
        if (input.contains("body") && input.contains("body_json")) throw std::invalid_argument{ "body" };
        if (backend == "llama-cpp" && input.at("operation") == "tools-list"
            && (input.contains("body") || input.contains("body_json") || input.contains("data_base64")))
            throw std::invalid_argument{ "body" };
        if (backend == "text-generation-webui" && (input.at("operation") == "model" || input.at("operation") == "lora")
            && input.value("action", std::string{}) == "unload" && (input.contains("body") || input.contains("body_json")))
            throw std::invalid_argument{ "body" };
        if (input.contains("data_base64") && input.at("operation") != "transcribe"
            && (input.contains("body") || input.contains("body_json")))
            throw std::invalid_argument{ "body" };
        if (input.contains("headers") && input.contains("headers_json")) throw std::invalid_argument{ "headers" };
        cfg.llm.api_options = input.contains("body_json") ? input.at("body_json").get<std::string>()
            : input.contains("body") ? input.at("body").dump() : "";
        if (input.contains("body_json") && !cfg.llm.api_options.empty())
            static_cast<void>(internal::ParseJsonWithUniqueKeys(cfg.llm.api_options));
        if (input.contains("headers_json")) cfg.http_headers = input.at("headers_json").get<std::string>();
        if ((backend == "stable-diffusion-webui" || backend == "comfyui") && !cfg.backend_connection.api_key.empty())
        {
            Json headers = cfg.http_headers.empty() ? Json::object() : internal::ParseJsonWithUniqueKeys(cfg.http_headers);
            if (!headers.is_object()) throw std::invalid_argument{ "headers" };
            for (const auto& [name, value] : headers.items())
            {
                static_cast<void>(value);
                std::string lower{ name };
                std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (lower == "authorization") throw std::invalid_argument{ "authorization" };
            }
            headers["Authorization"] = "Bearer " + cfg.backend_connection.api_key;
            cfg.http_headers = headers.dump();
        }
        cfg.llm.api_method = input.value("method", std::string{ "POST" });
        if (operation == "health" && !input.contains("method")) cfg.llm.api_method = "GET";
        cfg.llm.api_path = input.value("path", std::string{});
        cfg.llm.api_content_type = input.value("content_type", std::string{});
        if (operation == "vertex-predict")
        {
            if (!input.contains("path")) cfg.llm.api_path = "/predict";
            if (!input.contains("content_type")) cfg.llm.api_content_type = "application/json";
        }
        if (backend == "vllm" && !input.contains("path"))
        {
            if (operation == "render") cfg.llm.api_path = "/v1/chat/completions/render";
            if (operation == "derender") cfg.llm.api_path = "/v1/completions/derender";
            if (operation == "video-stream" || operation == "video-stream-output" || operation == "speech-stream")
                cfg.llm.api_path = "/";
        }
        cfg.stable_diffusion.host = cfg.cu.host = cfg.backend_connection.host;
        cfg.stable_diffusion.port = cfg.cu.port = cfg.backend_connection.port;
        cfg.stable_diffusion.api_method = cfg.cu.api_method = cfg.llm.api_method;
        cfg.stable_diffusion.api_path = cfg.cu.api_path = cfg.llm.api_path;
        cfg.stable_diffusion.api_options = cfg.cu.api_options = cfg.llm.api_options;
        cfg.stable_diffusion.api_content_type = cfg.cu.api_content_type = cfg.llm.api_content_type;
        cfg.cu.api_action = "request";
    }

    hermit_result_v1 Execute(const char* data, size_t size, hermit_chunk_v1 chunk, void* user) noexcept
    {
        int last_status{};
        bool cancelled{};
        try
        {
            if (!data || !size || size > 128ULL * 1024 * 1024) return Result("Invalid request.", 1);
            const Json input = internal::ParseJsonWithUniqueKeys(std::string_view{ data, size });
            Config cfg{};
            Configure(input, cfg);
            const std::string& operation{ input.at("operation").get_ref<const std::string&>() };
            const bool native_ollama_chat{ operation == "chat" && (cfg.llm.backend_name == "ollama"
                || (cfg.llm.backend_name == "koboldcpp" && input.contains("parameters")
                    && input.at("parameters").value("http_path", std::string{}) == "/api/chat")) };
            if (native_ollama_chat)
            {
                const Json body = cfg.llm.api_options.empty() ? Json::object()
                    : internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!cfg.llm.prompt.empty() || (!cfg.llm.model.empty()
                    && (!body.is_object() || !body.contains("model") || body.at("model") != cfg.llm.model)))
                    throw std::invalid_argument{ "native chat input" };
            }
            if (operation == "chat" && cfg.llm.backend_name == "lm-studio"
                && (!input.contains("parameters") || !input.at("parameters").contains("http_path")
                    || input.at("parameters").at("http_path") == "/api/v1/chat"))
            {
                const Json body = cfg.llm.api_options.empty() ? Json::object()
                    : internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!cfg.llm.prompt.empty() || (!cfg.llm.model.empty()
                    && (!body.is_object() || !body.contains("model") || body.at("model") != cfg.llm.model)))
                    throw std::invalid_argument{ "native chat input" };
            }
            if (cfg.llm.backend_name == "ollama" && (operation == "usage" || operation == "balance")
                && input.contains("path")) throw std::invalid_argument{ "cloud path" };
            if (operation == "systemone" && input.contains("body"))
                cfg.llm.api_options = internal::ParseOrderedJsonWithUniqueKeys(std::string_view{ data, size }).at("body").dump();
            if ((operation == "response-get" || operation == "response-cancel")
                && (input.contains("model") || input.contains("prompt") || input.contains("method")
                    || input.contains("path") || input.contains("parameters") || input.contains("action")
                    || (operation == "response-cancel" && chunk)))
                throw std::invalid_argument{ "response access options" };
            if (operation == "json-to-grammar") cfg.kc.json_to_grammar_options = cfg.llm.api_options;
            if (operation == "generate" || operation == "responses")
            {
                Json body = cfg.llm.api_options.empty() ? Json::object()
                    : internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!body.is_object()) throw std::invalid_argument{ "body" };
                const auto add = [&](const char* key, const std::string& value)
                {
                    if (value.empty()) return;
                    if (body.contains(key) && body.at(key) != value) throw std::invalid_argument{ "conflicting input" };
                    body[key] = value;
                };
                add("model", cfg.llm.model);
                add(operation == "generate" ? "prompt" : "input", cfg.llm.prompt);
                cfg.llm.api_options = body.dump();
                if (operation == "responses" && body.value("stream", false) != (chunk != nullptr))
                    throw std::invalid_argument{ "stream callback" };
            }
            const bool has_data{ input.contains("data_base64") };
            if (operation == "create-blob" && !has_data) throw std::invalid_argument{ "blob data" };
            if (input.contains("filename") && operation != "transcribe") throw std::invalid_argument{ "filename" };
            if (has_data && operation != "request" && operation != "stream" && operation != "transcribe" && operation != "create-blob"
                && !(operation == "tts" && cfg.llm.backend_name == "llama-cpp"))
                throw std::invalid_argument{ "data" };
            const std::string binary{ has_data ? string_utils::Base64Decode(input.at("data_base64").get_ref<const std::string&>()) : "" };
            if (has_data && binary.empty()) throw std::invalid_argument{ "data" };
            if (has_data && operation != "transcribe")
                cfg.llm.api_body_file = cfg.stable_diffusion.api_body_file = cfg.cu.api_body_file = "input.bin";
            if (operation == "transcribe")
            {
                if (!has_data) throw std::invalid_argument{ "audio" };
                cfg.llm.audio_file = input.value("filename", std::string{ "input.wav" });
                const auto& name{ cfg.llm.audio_file };
                if (name.empty() || name.size() > 128 || name == "." || name == ".."
                    || !std::all_of(name.begin(), name.end(), [](unsigned char c)
                        { return std::isalnum(c) || c == '.' || c == '-' || c == '_'; }))
                    throw std::invalid_argument{ "filename" };
                if (cfg.llm.backend_name == "llama-cpp")
                {
                    cfg.llm.audio_file.clear();
                    cfg.llm.api_body_file = "input.bin";
                }
            }
            std::map<std::string, std::string> media;
            if (input.contains("media"))
            {
                const auto& entries{ input.at("media") };
                if (!entries.is_object()) throw std::invalid_argument{ "media" };
                for (const auto& [name, encoded] : entries.items())
                {
                    if (name.empty() || name.size() > 128 || name == "." || name == ".."
                        || !std::all_of(name.begin(), name.end(), [](unsigned char c)
                            { return std::isalnum(c) || c == '.' || c == '-' || c == '_'; }))
                        throw std::invalid_argument{ "media name" };
                    auto bytes{ string_utils::Base64Decode(encoded.get_ref<const std::string&>()) };
                    if (bytes.empty()) throw std::invalid_argument{ "media data" };
                    media.emplace(name, std::move(bytes));
                }
            }
            const Json empty_parameters = Json::object();
            const Json& parameters{ input.contains("parameters") ? input.at("parameters") : empty_parameters };
            if (!parameters.is_object()) throw std::invalid_argument{ "parameters" };
            const std::vector<std::string> parameter_names{ "image", "mask", "audio", "video", "images", "uploads",
                "video_id", "variant", "voice", "consent", "reference_text", "description", "sample_rate",
                "slot_id", "slot_file", "conversation_id", "offset", "http_path", "prefix", "prompt_id",
                "asset_id", "asset_hash", "task_id", "export_name", "node_class", "model_folder", "model_file",
                "model_path_index", "metadata_folder", "user_id", "setting_id", "subgraph_id", "userdata_path",
                "userdata_destination", "template_path", "client_id", "upload", "fail_on_no_slot",
                "target", "audio_path", "model_id", "model_name", "encoding", "speaker_id", "speaker_name", "language",
                "assist_text", "assist_text_weight", "style", "style_weight", "sdp_ratio", "noise",
                "noisew", "length", "auto_split", "split_interval", "reference_audio_path",
                "prompt_target", "upload_target", "frames", "intrinsics", "negative_prompt",
                "events_file", "controls_file", "response_count", "resume_session_id", "resume_token",
                "last_received_server_event_seq", "resume_mode", "query", "url", "digest", "max_results",
                "web_target", "usage_range", "usage_scope", "usage_group_by", "account_key", "config_filename",
                "pause_mode", "pause_clear_cache", "server_info_format", "checkpoint_mode", "sleep_mode", "sleep_level", "sleep_reset_connector",
                "reset_running_requests", "reset_external_cache", "world_size_include_dp", "wake_up_tags",
                "abort_request_ids", "gradio_fn_index", "gradio_api_name", "gradio_files", "gradio_session_hash",
                "gradio_path_prefix", "gradio_output", "reload", "billing_start_date", "billing_end_date" };
            for (const auto& [name, value] : parameters.items())
            {
                static_cast<void>(value);
                if (std::find(parameter_names.begin(), parameter_names.end(), name) == parameter_names.end())
                    throw std::invalid_argument{ "parameter" };
                if (name == "pause_clear_cache" && (operation != "server-action" || cfg.llm.backend_name != "vllm"
                    || cfg.llm.model_action != "pause")) throw std::invalid_argument{ "pause parameter scope" };
                if (name == "server_info_format" && (operation != "server-action" || cfg.llm.backend_name != "vllm"
                    || cfg.llm.model_action != "info")) throw std::invalid_argument{ "info parameter scope" };
                if (name == "encoding" && (operation != "synthesize" || cfg.llm.backend_name != "style-bert-vits2"))
                    throw std::invalid_argument{ "synthesis parameter scope" };
                if (name == "model_name" && (cfg.llm.backend_name != "style-bert-vits2" || operation != "synthesize"))
                    throw std::invalid_argument{ "synthesis parameter scope" };
                if (name == "target" || name == "model_id" || name == "speaker_id" || name == "speaker_name"
                    || name == "language" || name == "assist_text" || name == "assist_text_weight"
                    || name == "style" || name == "style_weight" || name == "sdp_ratio" || name == "noise"
                    || name == "noisew" || name == "length" || name == "auto_split" || name == "split_interval"
                    || name == "reference_audio_path")
                {
                    if (cfg.llm.backend_name != "style-bert-vits2" || operation != "synthesize")
                        throw std::invalid_argument{ "synthesis parameter scope" };
                }
                if (name == "audio_path" && (cfg.llm.backend_name != "style-bert-vits2" || operation != "audio-get"))
                    throw std::invalid_argument{ "audio parameter scope" };
                if ((name == "query" && operation != "web-search")
                    || (name == "url" && operation != "web-fetch")
                    || ((name == "web_target" || name == "max_results")
                        && (cfg.llm.backend_name != "ollama" || (operation != "web-search" && operation != "web-fetch")))
                    || (name == "max_results" && operation != "web-search"))
                    throw std::invalid_argument{ "web parameter scope" };
                if ((name == "digest" && (cfg.llm.backend_name != "ollama" || (operation != "blob-check" && operation != "create-blob")))
                    || (name == "account_key" && (cfg.llm.backend_name != "ollama" || operation != "disconnect"))
                    || ((name == "usage_range" || name == "usage_scope" || name == "usage_group_by")
                        && (cfg.llm.backend_name != "ollama" || operation != "usage")))
                    throw std::invalid_argument{ "Ollama parameter scope" };
                if (operation == "web-search" || operation == "web-fetch")
                {
                    const bool allowed{ operation == "web-search"
                        ? name == "query" || (cfg.llm.backend_name == "ollama" && (name == "web_target" || name == "max_results"))
                        : cfg.llm.backend_name == "ollama" && (name == "url" || name == "web_target") };
                    if (!allowed) throw std::invalid_argument{ "web parameter scope" };
                }
            }
            const auto media_name = [&](const char* field) -> std::string
            {
                if (!parameters.contains(field)) return {};
                const auto& name{ parameters.at(field).get_ref<const std::string&>() };
                if (!media.contains(name)) throw std::invalid_argument{ "missing media" };
                return name;
            };
            cfg.llm.image_file = media_name("image");
            cfg.llm.image_mask_file = media_name("mask");
            cfg.llm.audio_file = operation == "transcribe" ? cfg.llm.audio_file : media_name("audio");
            cfg.llm.video_file = media_name("video");
            if (parameters.contains("images"))
            {
                cfg.llm.image_files = parameters.at("images").get<std::vector<std::string>>();
                for (const auto& name : cfg.llm.image_files)
                    if (!media.contains(name)) throw std::invalid_argument{ "missing image" };
            }
            if (parameters.contains("uploads"))
            {
                cfg.vllm_omni_video.upload_files = parameters.at("uploads").get<std::vector<std::string>>();
                for (const auto& upload : cfg.vllm_omni_video.upload_files)
                {
                    const auto separator{ upload.find('=') };
                    if (separator == std::string::npos || !media.contains(upload.substr(separator + 1)))
                        throw std::invalid_argument{ "missing upload" };
                }
            }
            cfg.vllm_omni_video.video_id = parameters.value("video_id", std::string{});
            cfg.vllm_omni_video.content_variant = parameters.value("variant", std::string{ "video" });
            cfg.vllm_omni_voice.name = parameters.value("voice", std::string{});
            cfg.vllm_omni_voice.consent_record_id = parameters.value("consent", std::string{});
            cfg.vllm_omni_voice.reference_text = parameters.value("reference_text", std::string{});
            cfg.vllm_omni_voice.description = parameters.value("description", std::string{});
            cfg.llama_cpp.realtime_sample_rate = parameters.value("sample_rate", 24000);
            cfg.llama_cpp.slot_id = parameters.value("slot_id", -1);
            cfg.llama_cpp.slot_cache_file = parameters.value("slot_file", std::string{});
            cfg.llama_cpp.conversation_id = parameters.value("conversation_id", std::string{});
            cfg.llama_cpp.stream_offset = parameters.value("offset", std::uint64_t{});
            cfg.llama_cpp.fail_on_no_slot = parameters.value("fail_on_no_slot", false);
            if (parameters.contains("http_path")) cfg.llm.api_path = parameters.at("http_path").get<std::string>();
            else if (cfg.llm.backend_name == "lm-studio" && (operation == "generate" || operation == "chat"))
                cfg.llm.api_path.clear();
            if (cfg.llm.backend_name == "koboldcpp" && operation == "models" && parameters.contains("http_path"))
            {
                if (cfg.llm.api_path != "/api/tags" && cfg.llm.api_path != "/v1/models")
                    throw std::invalid_argument{ "models path" };
                cfg.llm.models_target = cfg.llm.api_path;
            }
            if (cfg.llm.backend_name == "koboldcpp" && operation == "tts" && parameters.contains("http_path"))
            {
                const auto& path{ cfg.llm.api_path };
                if (path != "/api/extra/tts" && path != "/tts_to_audio" && path != "/v1/audio/speech"
                    && path != "/audio/speech" && path != "/voice/vits")
                    throw std::invalid_argument{ "tts path" };
            }
            if (cfg.llm.backend_name == "ollama" && (operation == "usage" || operation == "balance")
                && parameters.contains("http_path") && cfg.llm.api_path != (operation == "usage" ? "/api/usage" : "/api/balance"))
                throw std::invalid_argument{ "cloud proxy path" };
            if (cfg.llm.backend_name == "text-generation-webui" && operation == "models" && parameters.contains("http_path"))
            {
                if (cfg.llm.api_path != "/v1/models" && cfg.llm.api_path != "/v1/internal/model/list")
                    throw std::invalid_argument{ "models path" };
                cfg.llm.models_target = cfg.llm.api_path;
            }
            if (cfg.llm.backend_name == "ollama" && operation == "embeddings" && parameters.contains("http_path"))
            {
                const auto& path{ cfg.llm.api_path };
                if (path != "/api/embed" && path != "/api/embeddings" && path != "/v1/embeddings")
                    throw std::invalid_argument{ "embeddings path" };
                cfg.llm.embedding_target = path;
            }
            if (cfg.llm.backend_name == "llama-cpp" && operation == "embeddings" && parameters.contains("http_path"))
            {
                const auto& path{ cfg.llm.api_path };
                if (path != "/v1/embeddings" && path != "/embeddings" && path != "/embedding")
                    throw std::invalid_argument{ "embeddings path" };
                cfg.llm.embedding_target = path;
            }
            if (cfg.llm.backend_name == "koboldcpp" && operation == "embeddings" && parameters.contains("http_path"))
            {
                const auto& path{ cfg.llm.api_path };
                if (path != "/api/extra/embeddings" && path != "/v1/embeddings" && path != "/api/embed")
                    throw std::invalid_argument{ "embeddings path" };
                cfg.llm.embedding_target = path;
            }
            if (cfg.llm.backend_name == "lm-studio" && parameters.contains("http_path"))
            {
                const auto& path{ cfg.llm.api_path };
                if (operation == "models")
                {
                    if (path != "/api/v1/models" && path != "/api/v0/models" && path != "/v1/models")
                        throw std::invalid_argument{ "models path" };
                    cfg.llm.models_target = path;
                }
                else if (operation == "embeddings")
                {
                    if (path != "/v1/embeddings" && path != "/api/v0/embeddings")
                        throw std::invalid_argument{ "embeddings path" };
                    cfg.llm.embedding_target = path;
                }
                else if (operation == "generate" && path != "/v1/completions" && path != "/api/v0/completions")
                    throw std::invalid_argument{ "completion path" };
                else if (operation == "chat" && path != "/v1/chat/completions" && path != "/api/v0/chat/completions" && path != "/api/v1/chat")
                    throw std::invalid_argument{ "chat path" };
            }
            cfg.llm.web_query = parameters.value("query", std::string{});
            cfg.ollama.web_url = parameters.value("url", std::string{});
            cfg.ollama.blob_digest = parameters.value("digest", std::string{});
            cfg.ollama.web_max_results = parameters.value("max_results", 5);
            cfg.ollama.web_target = parameters.value("web_target", std::string{ "hosted" });
            cfg.ollama.usage_range = parameters.value("usage_range", std::string{ "7d" });
            cfg.ollama.usage_scope = parameters.value("usage_scope", std::string{ "self" });
            cfg.ollama.usage_group_by = parameters.value("usage_group_by", std::string{});
            if (cfg.llm.backend_name == "text-generation-webui" && operation == "billing")
            {
                cfg.tg.billing_start_date = parameters.value("billing_start_date", std::string{});
                cfg.tg.billing_end_date = parameters.value("billing_end_date", std::string{});
                if ((!cfg.tg.billing_start_date.empty() && !internal::IsIsoCalendarDate(cfg.tg.billing_start_date))
                    || (!cfg.tg.billing_end_date.empty() && !internal::IsIsoCalendarDate(cfg.tg.billing_end_date)))
                    throw std::invalid_argument{ "billing date" };
            }
            cfg.ollama.account_encoded_key = parameters.value("account_key", std::string{});
            cfg.kc.config_filename = parameters.value("config_filename", std::string{});
            cfg.vllm.pause_mode = parameters.value("pause_mode", std::string{ "abort" });
            cfg.vllm.pause_clear_cache = parameters.value("pause_clear_cache", true);
            cfg.vllm.server_info_format = parameters.value("server_info_format", std::string{ "json" });
            cfg.vllm.checkpoint_mode = parameters.value("checkpoint_mode", std::string{ "wait" });
            cfg.vllm.sleep_mode = parameters.value("sleep_mode", std::string{ "abort" });
            cfg.vllm.sleep_level = parameters.value("sleep_level", 1);
            cfg.vllm.sleep_reset_connector = parameters.value("sleep_reset_connector", true);
            cfg.vllm.reset_running_requests = parameters.value("reset_running_requests", false);
            cfg.vllm.reset_external_cache = parameters.value("reset_external_cache", false);
            cfg.vllm.world_size_include_dp = parameters.value("world_size_include_dp", true);
            cfg.vllm.wake_up_tags = parameters.value("wake_up_tags", std::vector<std::string>{});
            cfg.vllm.abort_request_ids = parameters.value("abort_request_ids", std::vector<std::string>{});
            if (operation == "server-action" && cfg.llm.model_action == "ping" && !input.contains("method"))
                cfg.llm.api_method = "GET";
            if (cfg.llm.model_action == "start-profile") cfg.vllm.profile_options = cfg.llm.api_options;
            if (cfg.llm.model_action == "scale-elastic-ep") cfg.vllm.elastic_ep_options = cfg.llm.api_options;
            if (cfg.llm.model_action == "collective-rpc") cfg.vllm.collective_rpc_options = cfg.llm.api_options;
            if (cfg.llm.model_action == "weight-checker") cfg.vllm.weight_checker_options = cfg.llm.api_options;
            if (cfg.llm.model_action == "init-weight-transfer" || cfg.llm.model_action == "start-weight-update"
                || cfg.llm.model_action == "start-draft-weight-update" || cfg.llm.model_action == "update-weights"
                || cfg.llm.model_action == "finish-weight-update" || cfg.llm.model_action == "set-weight-version"
                || cfg.llm.model_action == "shutdown-weight-transfer")
                cfg.vllm.weight_transfer_options = cfg.llm.api_options;
            cfg.cu.api_prefix = parameters.value("prefix", std::string{ "legacy" });
            cfg.cu.api_prompt_id = parameters.value("prompt_id", std::string{});
            cfg.cu.api_asset_id = parameters.value("asset_id", std::string{});
            cfg.cu.api_asset_hash = parameters.value("asset_hash", std::string{});
            cfg.cu.api_task_id = parameters.value("task_id", std::string{});
            cfg.cu.api_export_name = parameters.value("export_name", std::string{});
            cfg.cu.api_node_class = parameters.value("node_class", std::string{});
            cfg.cu.api_model_folder = parameters.value("model_folder", std::string{});
            cfg.cu.api_model_file = parameters.value("model_file", std::string{});
            cfg.cu.api_model_path_index = parameters.value("model_path_index", std::string{});
            cfg.cu.api_metadata_folder = parameters.value("metadata_folder", std::string{});
            cfg.cu.api_user_id = parameters.value("user_id", std::string{});
            cfg.cu.api_setting_id = parameters.value("setting_id", std::string{});
            cfg.cu.api_subgraph_id = parameters.value("subgraph_id", std::string{});
            cfg.cu.userdata_path = parameters.value("userdata_path", std::string{});
            cfg.cu.userdata_destination = parameters.value("userdata_destination", std::string{});
            cfg.cu.api_template_path = parameters.value("template_path", std::string{});
            cfg.cu.client_id = parameters.value("client_id", std::string{});
            cfg.cu.upload_file = media_name("upload");
            cfg.cu.prompt_target = parameters.value("prompt_target", std::string{ "/prompt" });
            cfg.cu.upload_image_target = parameters.value("upload_target", std::string{ "/upload/image" });
            cfg.sb.host = cfg.backend_connection.host;
            cfg.sb.port = cfg.backend_connection.port;
            cfg.sb.target = parameters.value("target", std::string{ "/voice" });
            cfg.sb.audio_path = parameters.value("audio_path", std::string{});
            const auto style_id = [&](const char* name)
            {
                if (!parameters.contains(name)) return 0;
                const auto& value{ parameters.at(name) };
                if (!value.is_number() || value.get<double>() < 0
                    || value.get<double>() > std::numeric_limits<int>::max()
                    || std::floor(value.get<double>()) != value.get<double>())
                    throw std::invalid_argument{ "style id" };
                return static_cast<int>(value.get<double>());
            };
            cfg.sb.model_id = style_id("model_id");
            cfg.sb.model_name = cfg.llm.backend_name == "style-bert-vits2" ? parameters.value("model_name", std::string{}) : std::string{};
            cfg.sb.encoding = parameters.value("encoding", std::string{});
            cfg.sb.speaker_id = style_id("speaker_id");
            cfg.sb.speaker_name = parameters.value("speaker_name", std::string{});
            cfg.sb.language = parameters.value("language", std::string{});
            if (!cfg.sb.language.empty() && cfg.sb.language != "JP" && cfg.sb.language != "EN" && cfg.sb.language != "ZH")
                throw std::invalid_argument{ "language" };
            cfg.sb.assist_text = parameters.value("assist_text", std::string{});
            cfg.sb.assist_text_weight = parameters.value("assist_text_weight", 1.0);
            cfg.sb.style = parameters.value("style", std::string{});
            cfg.sb.style_weight = parameters.value("style_weight", 1.0);
            cfg.sb.sdp_ratio = parameters.value("sdp_ratio", 0.2);
            cfg.sb.noise = parameters.value("noise", 0.6);
            cfg.sb.noisew = parameters.value("noisew", 0.8);
            cfg.sb.length = parameters.value("length", 1.0);
            cfg.sb.auto_split = parameters.value("auto_split", true);
            cfg.sb.split_interval = parameters.value("split_interval", 0.5);
            if (!std::isfinite(cfg.sb.split_interval) || cfg.sb.split_interval < 0)
                throw std::invalid_argument{ "split interval" };
            cfg.sb.reference_audio_path = parameters.value("reference_audio_path", std::string{});
            cfg.vllm_omni_video.frames_file = media_name("frames");
            cfg.vllm_omni_video.intrinsics_file = media_name("intrinsics");
            cfg.vllm_omni_video.stream_events_file = media_name("events_file");
            cfg.vllm_omni_video.output_controls_file = media_name("controls_file");
            cfg.vllm_omni_duplex.response_count = parameters.value("response_count", 1);
            cfg.vllm_omni_duplex.resume_mode = parameters.value("resume_mode", false);
            cfg.vllm_omni_duplex.resume_session_id = parameters.value("resume_session_id", std::string{});
            cfg.vllm_omni_duplex.resume_token = parameters.value("resume_token", std::string{});
            cfg.vllm_omni_duplex.last_received_server_event_seq = parameters.value("last_received_server_event_seq", std::uint64_t{});
            if (operation == "video-bodies" || !cfg.vllm_omni_video.frames_file.empty() || !cfg.vllm_omni_video.intrinsics_file.empty())
                cfg.llm.output_file = "memory";
            cfg.stable_diffusion.mode = cfg.llm.image_file.empty() ? StableDiffusionMode::kTxt2img : StableDiffusionMode::kImg2img;
            if (cfg.llm.backend_name == "stable-diffusion-webui" && operation == "sd-generate"
                && !cfg.llm.image_mask_file.empty() && cfg.llm.image_file.empty())
                throw std::invalid_argument{ "mask requires image" };
            auto& sd_common{ cfg.stable_diffusion.common };
            sd_common.subseed = sd_common.seed_resize_from_h = sd_common.seed_resize_from_w = -1;
            sd_common.batch_size = sd_common.n_iter = 1;
            sd_common.steps = 50;
            sd_common.width = sd_common.height = 512;
            sd_common.cfg_scale = 7.0;
            sd_common.denoising_strength = 0.75;
            sd_common.override_settings_restore_afterwards = true;
            sd_common.refiner_switch_at = 0.8;
            cfg.stable_diffusion.txt2img.target = "/sdapi/v1/txt2img";
            cfg.stable_diffusion.img2img.target = "/sdapi/v1/img2img";
            cfg.stable_diffusion.api_gradio_fn_index = parameters.value("gradio_fn_index", -1);
            cfg.stable_diffusion.api_gradio_api_name = parameters.value("gradio_api_name", std::string{});
            cfg.stable_diffusion.api_gradio_session_hash = parameters.value("gradio_session_hash", std::string{});
            cfg.stable_diffusion.api_gradio_path_prefix = parameters.value("gradio_path_prefix", std::string{});
            if (parameters.contains("gradio_files"))
                cfg.stable_diffusion.api_gradio_files = parameters.at("gradio_files").dump();
            if (parameters.value("gradio_output", false)) cfg.stable_diffusion.api_gradio_output_dir = "memory";
            if (!cfg.llm.image_file.empty()) cfg.stable_diffusion.img2img.init_images = { cfg.llm.image_file };
            cfg.stable_diffusion.img2img.mask = cfg.llm.image_mask_file;
            cfg.llm.model_action_options = cfg.llm.api_options;
            cfg.kc.generation_action = cfg.llm.model_action;
            if (operation == "server-feature" && cfg.llm.backend_name == "koboldcpp")
            {
                static const std::map<std::string, std::string> targets{
                    { "shared-story-status", "/api/extra/multiplayer/status" },
                    { "shared-story-get", "/api/extra/multiplayer/getstory" },
                    { "shared-story-set", "/api/extra/multiplayer/setstory" },
                    { "server-saves-list", "/api/extra/data/list" },
                    { "server-saves-load", "/api/extra/data/load" },
                    { "server-saves-save", "/api/extra/data/save" },
                    { "server-shutdown", "/api/extra/shutdown" }
                };
                const auto target{ targets.find(cfg.llm.model_action) };
                if (target == targets.end()) throw std::invalid_argument{ "action" };
                cfg.llm.api_path = target->second;
                cfg.llm.api_method = "POST";
                cfg.llm.api_content_type = "application/json";
            }
            if (operation == "slot") cfg.llama_cpp.slot_cache_file = parameters.value("slot_file", std::string{});
            const auto transport_executor{ public_api::MakeTimedHttpExecutor([&](std::string_view host, std::string_view port,
                const Tcp::Request& request, const public_api::HttpTransportOptions& options)
            {
                Tcp transport;
                const auto connect{ options.connect_timeout.count() > 0 ? options.connect_timeout : std::chrono::milliseconds{ 1000LL * cfg.timeout_connect } };
                const auto timeout{ options.request_timeout.count() > 0 ? options.request_timeout : std::chrono::milliseconds{ 1000LL * cfg.timeout_request } };
                transport.expires_after(connect).Connect(host, port, false);
                return transport.expires_after(timeout).PerformRequest(request, false);
            }) };
            const public_api::HttpExecutor executor{ [&](const public_api::HttpRequestData& request)
            {
                auto response{ transport_executor(request) };
                last_status = response.status_code;
                return response;
            } };
            const auto transport_stream{ public_api::MakeTimedHttpStreamExecutor([&](std::string_view host, std::string_view port,
                const Tcp::Request& request, const Tcp::StreamHandler& handler, const public_api::HttpTransportOptions& options)
            {
                Tcp transport;
                const auto connect{ options.connect_timeout.count() > 0 ? options.connect_timeout : std::chrono::milliseconds{ 1000LL * cfg.timeout_connect } };
                const auto timeout{ options.request_timeout.count() > 0 ? options.request_timeout : std::chrono::milliseconds{ 1000LL * cfg.timeout_request } };
                transport.expires_after(connect).Connect(host, port, false);
                return transport.expires_after(timeout).StreamRequest(request, handler);
            }) };
            const public_api::HttpStreamExecutor stream{ [&](const public_api::HttpRequestData& request,
                const public_api::HttpStreamHandler& callback)
            {
                auto response{ transport_stream(request, callback) };
                last_status = response.status_code;
                return response;
            } };
            const public_api::HttpStreamHandler handler{ [&](std::string_view bytes)
            {
                if (!chunk) throw std::invalid_argument{ "stream callback required" };
                cancelled = chunk(user, bytes.data(), bytes.size()) == 0;
                return !cancelled;
            } };
            const filesystem::FileReader no_files{ [&](const std::filesystem::path& path, std::ios_base::openmode) -> std::string
            {
                const auto normalized = path.lexically_normal();
                if (has_data && (normalized == filesystem::StringToPathByConfig("input.bin", cfg).lexically_normal()
                    || (!cfg.llm.audio_file.empty() && normalized == filesystem::StringToPathByConfig(cfg.llm.audio_file, cfg).lexically_normal())))
                    return binary;
                for (const auto& [name, bytes] : media)
                    if (normalized == filesystem::StringToPathByConfig(name, cfg).lexically_normal()) return bytes;
                throw std::invalid_argument{ "file access unavailable" };
            } };
            const auto& backend{ cfg.llm.backend_name };
            if (backend == "vllm" && !cfg.llm.model.empty()
                && (operation == "token-generation" || operation == "batch-chat" || operation == "rerank" || operation == "pooling"
                    || operation == "classify" || operation == "score" || operation == "generative-score"
                    || operation == "cohere-embed" || operation == "cohere-chat" || operation == "cohere-chat-stream"))
            {
                const Json body = internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!body.is_object() || (body.contains("model") && body.at("model") != cfg.llm.model))
                    throw std::invalid_argument{ "conflicting model" };
            }
            if (operation == "token-generation" && backend == "vllm")
            {
                Json body = internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!body.is_object() || (body.contains("stream") && !body.at("stream").is_null()
                    && !body.at("stream").is_boolean()) || (body.contains("stream") && body.at("stream") == true) != (chunk != nullptr))
                    throw std::invalid_argument{ "token generation stream callback" };
                if (!cfg.llm.model.empty())
                {
                    body["model"] = cfg.llm.model;
                    cfg.llm.api_options = body.dump();
                }
            }
            if (operation == "count-message-tokens" && chunk)
                throw std::invalid_argument{ "count message tokens does not support a stream callback" };
            if (operation == "speech" && (backend == "llama-cpp" || backend == "ollama" || backend == "vllm"))
            {
                const Json body = cfg.llm.api_options.empty() ? Json::object()
                    : internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!body.is_object()) throw std::invalid_argument{ "speech body" };
                const bool streaming{ backend == "vllm"
                    ? (body.value("stream", false) || (body.contains("stream_format") && body.at("stream_format") == "sse")
                        || (body.contains("stream_format") && body.at("stream_format") == "audio"))
                    : body.contains("stream_format") && body.at("stream_format") == "audio" };
                if (streaming != (chunk != nullptr)) throw std::invalid_argument{ "speech stream callback" };
            }
            if (operation == "tts" && backend == "llama-cpp" && !input.contains("data_base64"))
            {
                const Json body = cfg.llm.api_options.empty() ? Json::object()
                    : internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!body.is_object() || (body.contains("stream") && !body.at("stream").is_boolean())
                    || body.value("stream", false) != (chunk != nullptr))
                    throw std::invalid_argument{ "native TTS stream callback" };
            }
            if (operation == "messages")
            {
                const Json body = internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!body.is_object()) throw std::invalid_argument{ "messages body" };
                const bool streaming = body.contains("stream") && body.at("stream").is_boolean()
                    && body.at("stream").get<bool>();
                if (streaming != (chunk != nullptr)) throw std::invalid_argument{ "messages stream callback" };
            }
            if (operation == "image-edit" && backend == "vllm")
            {
                const Json body = internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!body.is_object() || body.value("stream", false) != (chunk != nullptr))
                    throw std::invalid_argument{ "image edit stream callback" };
            }
            if (operation == "response-get" && backend == "vllm" && chunk)
            {
                const Json body = internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!body.is_object() || !body.value("stream", false)) throw std::invalid_argument{ "stream" };
                const auto data{ llm::GetVllmResponse(cfg, executor, stream, handler) };
                return Result(data, cancelled ? HERMIT_CANCELLED : HERMIT_OK, last_status);
            }
            if (operation == "response-get" && backend == "vllm" && !cfg.llm.api_options.empty())
            {
                const Json body = internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (body.is_object() && body.value("stream", false)) throw std::invalid_argument{ "stream callback" };
            }
            if (backend == "koboldcpp" && (operation == "generate" || operation == "chat")
                && input.contains("parameters") && input.at("parameters").contains("http_path")
                && !(operation == "generate" && cfg.llm.api_path == "/v1/completions"))
            {
                const auto& path{ cfg.llm.api_path };
                if (path != (operation == "generate" ? "/api/generate" : "/api/chat"))
                    throw std::invalid_argument{ "native conversation path" };
                const auto data = operation == "generate"
                    ? (chunk ? llm::CreateOllamaGenerate(cfg, executor, stream, handler) : llm::CreateOllamaGenerate(cfg, executor))
                    : (chunk ? llm::CreateOllamaChat(cfg, executor, stream, handler) : llm::CreateOllamaChat(cfg, executor));
                return Result(data, cancelled ? HERMIT_CANCELLED : HERMIT_OK, last_status);
            }
            if ((operation == "generate" && backend != "ollama") || (operation == "chat" && backend != "ollama"
                && (backend != "lm-studio" || cfg.llm.api_path == "/v1/chat/completions" || cfg.llm.api_path == "/api/v0/chat/completions")))
            {
                if (!FindTextBackend(backend)) throw std::invalid_argument{ "backend" };
                auto body = cfg.llm.api_options.empty() ? Json::object() : internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                if (!body.is_object()) throw std::invalid_argument{ "body" };
                if (backend == "vllm" && body.contains("cache_salt")
                    && !llm::internal::IsValidVllmCacheSalt(body.at("cache_salt")))
                    throw std::invalid_argument{ "cache_salt" };
                if (!cfg.llm.model.empty())
                {
                    if (body.contains("model") && body.at("model") != cfg.llm.model) throw std::invalid_argument{ "model" };
                    body["model"] = cfg.llm.model;
                }
                if (!cfg.llm.prompt.empty())
                {
                    if (operation == "chat" || (body.contains("prompt") && body.at("prompt") != cfg.llm.prompt))
                        throw std::invalid_argument{ "prompt" };
                    body["prompt"] = cfg.llm.prompt;
                }
                if (!body.contains(operation == "chat" ? "messages" : "prompt"))
                    throw std::invalid_argument{ "input" };
                cfg.llm.api_options = body.dump();
                cfg.llm.api_path = backend == "koboldcpp" && operation == "generate" && cfg.llm.api_path == "/v1/completions"
                    ? cfg.llm.api_path : backend == "lm-studio" && !cfg.llm.api_path.empty() ? cfg.llm.api_path
                    : operation == "chat" ? "/v1/chat/completions"
                    : backend == "koboldcpp" ? "/api/v1/generate" : "/v1/completions";
                cfg.llm.api_method = "POST";
                if (chunk)
                {
                    cfg.llm.api_content_type = "application/json";
                    cfg.llm.api_options = [&] { body["stream"] = true; return body.dump(); }();
                    const auto response{ llm::StreamApiRequest(cfg, stream, handler, no_files) };
                    return Result({}, cancelled ? HERMIT_CANCELLED : HERMIT_OK, response.status_code);
                }
                if (body.value("stream", false)) throw std::invalid_argument{ "stream callback" };
                const auto response{ llm::MakeApiRequest(cfg, executor, no_files) };
                return Result(response.body, HERMIT_OK, last_status);
            }
            if (operation == "create-blob" && backend == "ollama")
            {
                const auto body{ llm::CreateOllamaBlob(cfg, executor, no_files) };
                return Result(body, HERMIT_OK, last_status);
            }
            if (operation == "mcp" && backend == "koboldcpp")
            {
                if ((!cfg.llm.api_path.empty() && cfg.llm.api_path != "/mcp") || cfg.llm.api_method != "POST" || has_data)
                    throw std::invalid_argument{ "mcp" };
                cfg.llm.api_path = "/mcp";
                const auto response{ llm::CallKcMcp(cfg, executor) };
                return Result(response.body, HERMIT_OK, last_status);
            }
            if (backend == "vllm" && (operation == "duplex" || operation == "openpi-session"
                || operation == "video-stream" || operation == "video-stream-output" || operation == "speech-stream"))
            {
                if (operation != "speech-stream" && !chunk) throw std::invalid_argument{ "callback" };
                cfg.llm.api_path = "/";
                cfg.llm.output_file = "output.mp4";
                if (input.contains("messages"))
                {
                    const auto messages = input.at("messages");
                    if (!messages.is_array()) throw std::invalid_argument{ "messages" };
                    for (const auto& message : messages)
                    {
                        if (!message.is_object() || message.size() != 1 || !message.contains("text"))
                            throw std::invalid_argument{ "messages" };
                        cfg.llm.api_websocket_messages.push_back(message.at("text").get<std::string>());
                    }
                }
                try
                {
                    const auto websocket{ public_api::MakeWebsocketSessionExecutor() };
                    if (operation == "duplex") llm::RunVllmOmniDuplexSession(cfg, websocket, no_files, handler);
                    else if (operation == "openpi-session")
                        llm::RunVllmOmniOpenPiSession(cfg, public_api::MakeWebsocketFrameSessionExecutor(), no_files, handler);
                    else if (operation == "video-stream") llm::StreamVllmOmniVideo(cfg, websocket, no_files, handler);
                    else if (operation == "video-stream-output")
                    {
                        const filesystem::FileWriter writer{ [&](const std::filesystem::path&, const char* bytes,
                            std::size_t size, std::ios_base::openmode)
                        {
                            Json event = Json::object();
                            event["video_chunk_base64"] = string_utils::Base64Encode({ bytes, size });
                            const auto encoded = event.dump();
                            if (!handler(encoded)) throw CallbackCancelled{};
                        } };
                        llm::StreamVllmOmniVideoOutput(cfg, websocket, no_files, writer, handler);
                    }
                    else
                    {
                        const auto audio = llm::CreateVllmOmniSpeechStream(cfg, websocket, no_files);
                        Json result = Json::array();
                        for (const auto& bytes : audio) result.push_back(string_utils::Base64Encode(bytes));
                        return Result(result.dump(), HERMIT_OK);
                    }
                }
                catch (const CallbackCancelled&) {}
                return Result({}, cancelled ? HERMIT_CANCELLED : HERMIT_OK);
            }
            if (operation == "comfy-generate" && backend == "comfyui")
            {
                if (cfg.cu.api_options.empty()) throw std::invalid_argument{ "workflow" };
                Json files = Json::array();
                cu::SendRequest(cfg, cfg.cu.api_options, executor, [&](std::string_view name, std::string_view bytes)
                {
                    files.push_back({ {"name", name} });
                    files.back()["data_base64"] = string_utils::Base64Encode(bytes);
                });
                return Result(files.dump(), HERMIT_OK, last_status);
            }
            if (operation == "stable-diffusion-api" && backend == "stable-diffusion-webui")
            {
                cfg.stable_diffusion.api_action = input.at("action").get<std::string>();
                const auto body{ sd::ManageApi(cfg, executor) };
                return Result(body, HERMIT_OK, last_status);
            }
            if (operation == "gradio" && backend == "stable-diffusion-webui")
            {
                if (!chunk) throw std::invalid_argument{ "callback" };
                cfg.stable_diffusion.api_action = input.value("action", std::string{ "gradio" });
                if (cfg.stable_diffusion.api_action != "gradio" && cfg.stable_diffusion.api_action != "gradio-call")
                    throw std::invalid_argument{ "action" };
                const public_api::WebsocketMessageHandler events{ [&](const public_api::WebsocketMessage& message)
                {
                    return handler(message.data);
                } };
                const public_api::BinaryStorage storage{ [&](std::string_view name, std::string_view bytes)
                {
                    Json payload{ {"name", name} };
                    payload["data_base64"] = string_utils::Base64Encode(bytes);
                    const auto event = payload.dump();
                    if (!handler(event)) throw CallbackCancelled{};
                } };
                sd::CallGradioApi(cfg, executor, public_api::MakeWebsocketSessionExecutor(), stream,
                    events, no_files, storage);
                return Result({}, cancelled ? HERMIT_CANCELLED : HERMIT_OK, last_status);
            }
            if (operation == "sd-generate" && backend == "stable-diffusion-webui")
            {
                const auto overlay = [&](const public_api::HttpRequestData& request)
                {
                    auto updated{ request };
                    if (!cfg.llm.api_options.empty())
                    {
                        auto body = internal::ParseJsonWithUniqueKeys(updated.body);
                        const auto options = internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                        if (!options.is_object()) throw std::invalid_argument{ "options" };
                        for (const auto& [key, value] : options.items())
                        {
                            if (key == "send_images" && (!value.is_boolean() || !value.get<bool>()))
                                throw std::invalid_argument{ "send_images" };
                            if ((key == "init_images" || key == "mask") && cfg.llm.image_file.empty())
                                throw std::invalid_argument{ "image media required" };
                            if ((key == "init_images" || key == "mask") && !cfg.llm.image_file.empty())
                                throw std::invalid_argument{ "conflicting image" };
                            body[key] = value;
                        }
                        updated.body = body.dump();
                    }
                    return executor(updated);
                };
                const auto body{ sd::SendRequest(cfg, cfg.llm.prompt,
                    parameters.value("negative_prompt", std::string{}), overlay, no_files) };
                return Result(body, HERMIT_OK, last_status);
            }
            if (backend == "style-bert-vits2" && operation != "request" && operation != "stream"
                && operation != "websocket" && operation != "websocket-handshake")
            {
                if ((operation == "synthesize" || operation == "phonemes") && cfg.llm.prompt.empty())
                    throw std::invalid_argument{ "style text" };
                if (operation == "audio-get" && cfg.sb.audio_path.empty())
                    throw std::invalid_argument{ "style audio path" };
                if (input.contains("body") || input.contains("body_json") || has_data)
                    throw std::invalid_argument{ "style request body scope" };
                if (!cfg.backend_connection.api_key.empty())
                {
                    public_api::HttpRequestData headers;
                    public_api::AddHttpHeaders(cfg.http_headers, headers);
                    for (const auto& [name, value] : headers.headers)
                    {
                        static_cast<void>(value);
                        std::string lower{ name };
                        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                        if (lower == "authorization") throw std::invalid_argument{ "authorization" };
                    }
                    headers.headers.emplace("Authorization", "Bearer " + cfg.backend_connection.api_key);
                    cfg.http_headers = Json(headers.headers).dump();
                }
                std::string body;
                if (operation == "synthesize") body = sb::SendPostRequest(cfg, cfg.llm.prompt, executor);
                else if (operation == "audio-get") body = sb::GetAudio(cfg, cfg.sb.audio_path, executor);
                else if (operation == "sb-models") body = sb::GetModelsInfo(cfg, executor).dump();
                else if (operation == "sb-refresh") body = sb::RefreshModels(cfg, executor).dump();
                else if (operation == "sb-status") body = sb::GetStatus(cfg, executor).dump();
                else if (operation == "phonemes") body = sb::GetPhonemes(cfg, cfg.llm.prompt, executor).dump();
                else throw std::invalid_argument{ "operation" };
                return Result(body, HERMIT_OK, last_status);
            }
            if (operation == "comfy" && backend == "comfyui")
            {
                cfg.cu.api_action = input.at("action").get<std::string>();
                if (cfg.cu.api_action == "request" || cfg.cu.api_action == "websocket")
                    throw std::invalid_argument{ "use request or websocket" };
                const std::string body{ cu::ManageApi(cfg, executor, no_files) };
                return Result(body, HERMIT_OK, last_status);
            }
            if (operation == "websocket" || operation == "websocket-handshake")
            {
                if (has_data
                    || !cfg.llm.api_options.empty() || !cfg.llm.api_content_type.empty() || cfg.llm.api_path.empty())
                    throw std::invalid_argument{ "websocket" };
                cfg.llm.api_method = input.value("method", std::string{ "GET" });
                if (cfg.llm.api_method != "GET") throw std::invalid_argument{ "websocket method" };
                if (operation == "websocket-handshake")
                {
                    if (input.contains("messages") || input.contains("receive_count"))
                        throw std::invalid_argument{ "handshake frames" };
                    if (!FindTextBackend(backend) && backend != "style-bert-vits2")
                        throw std::invalid_argument{ "backend" };
                    llm::PerformApiWebsocketHandshake(cfg, public_api::MakeWebsocketHandshakeExecutor());
                    return Result({}, HERMIT_OK);
                }
                if (!chunk) throw std::invalid_argument{ "websocket callback" };
                const Json messages = input.value("messages", Json::array());
                if (!messages.is_array()) throw std::invalid_argument{ "messages" };
                for (const auto& message : messages)
                {
                    if (!message.is_object() || message.size() != 1) throw std::invalid_argument{ "message" };
                    if (message.contains("text"))
                        cfg.llm.api_websocket_messages.push_back(message.at("text").get<std::string>());
                    else if (message.contains("binary_base64"))
                    {
                        // Resolve only in-memory frames through the injected reader.
                        const std::string key{ "frame" + std::to_string(cfg.llm.api_websocket_binary_files.size()) };
                        cfg.llm.api_websocket_binary_files.push_back(key);
                    }
                    else throw std::invalid_argument{ "message" };
                }
                cfg.llm.api_websocket_receive_count = input.value("receive_count", 1);
                if (cfg.llm.api_websocket_receive_count < 1 || cfg.llm.api_websocket_receive_count > 10000)
                    throw std::invalid_argument{ "receive count" };
                std::vector<std::string> frames;
                for (const auto& message : messages)
                {
                    if (message.contains("binary_base64"))
                        frames.push_back(string_utils::Base64Decode(message.at("binary_base64").get_ref<const std::string&>()));
                    else if (!frames.empty()) throw std::invalid_argument{ "text must precede binary frames" };
                }
                const filesystem::FileReader frame_reader{ [&](const std::filesystem::path& path, std::ios_base::openmode)
                {
                    for (std::size_t index{}; index < frames.size(); ++index)
                        if (path == std::filesystem::path{ "frame" + std::to_string(index) }) return frames[index];
                    throw std::invalid_argument{ "frame" };
                } };
                const auto receive = [&](const public_api::WebsocketMessage& message)
                {
                    Json payload = Json::object();
                    if (message.binary) payload["binary_base64"] = string_utils::Base64Encode(message.data);
                    else payload["text"] = message.data;
                    const std::string envelope{ payload.dump() };
                    cancelled = chunk(user, envelope.data(), envelope.size()) == 0;
                    return !cancelled;
                };
                if (backend == "comfyui")
                {
                    cfg.cu.api_path = cfg.llm.api_path;
                    cfg.cu.api_websocket_receive_count = cfg.llm.api_websocket_receive_count;
                    cfg.cu.api_websocket_messages = cfg.llm.api_websocket_messages;
                    cfg.cu.api_websocket_binary_files = cfg.llm.api_websocket_binary_files;
                    cu::PerformApiWebsocket(cfg, public_api::MakeWebsocketExecutor(), frame_reader, receive);
                }
                else if (backend == "stable-diffusion-webui")
                {
                    if (!frames.empty()) throw std::invalid_argument{ "SD websocket binary input" };
                    cfg.stable_diffusion.api_path = cfg.llm.api_path;
                    cfg.stable_diffusion.api_method = cfg.llm.api_method;
                    cfg.stable_diffusion.api_websocket_receive_count = cfg.llm.api_websocket_receive_count;
                    cfg.stable_diffusion.api_websocket_messages = cfg.llm.api_websocket_messages;
                    sd::PerformApiWebsocket(cfg, public_api::MakeWebsocketExecutor(), frame_reader, receive);
                }
                else if (FindTextBackend(backend) || backend == "style-bert-vits2")
                    llm::PerformApiWebsocket(cfg, public_api::MakeWebsocketExecutor(), frame_reader, receive);
                else throw std::invalid_argument{ "backend" };
                return Result({}, cancelled ? HERMIT_CANCELLED : HERMIT_OK);
            }
            if (operation == "transcribe-realtime" && (backend == "llama-cpp" || backend == "vllm"))
            {
                if (!chunk) throw std::invalid_argument{ "callback" };
                const auto websocket{ public_api::MakeWebsocketSessionExecutor() };
                try
                {
                    const public_api::HttpStreamHandler realtime_handler{ [&](std::string_view bytes)
                    {
                        if (!handler(bytes)) throw CallbackCancelled{};
                        return true;
                    } };
                    if (backend == "llama-cpp") llm::TranscribeLlamaCppRealtime(cfg, websocket, no_files, realtime_handler);
                    else llm::TranscribeVllmRealtime(cfg, websocket, no_files, realtime_handler);
                }
                catch (const CallbackCancelled&) {}
                return Result({}, cancelled ? HERMIT_CANCELLED : HERMIT_OK);
            }
            if (operation == "translate" && (backend == "ollama" || backend == "vllm"))
            {
                if (chunk)
                {
                    if (backend == "vllm")
                    {
                        auto body = cfg.llm.api_options.empty() ? Json::object() : internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                        if (!body.is_object()) throw std::invalid_argument{ "body" };
                        body["stream"] = true;
                        cfg.llm.api_options = body.dump();
                    }
                    if (backend == "ollama") llm::TranslateOllamaAudio(cfg, executor, stream, no_files, handler);
                    else llm::TranslateVllmAudio(cfg, executor, stream, no_files, handler);
                    return Result({}, cancelled ? HERMIT_CANCELLED : HERMIT_OK, last_status);
                }
                const auto body{ backend == "ollama" ? llm::TranslateOllamaAudio(cfg, executor, no_files)
                    : llm::TranslateVllmAudio(cfg, executor, no_files) };
                return Result(body, HERMIT_OK, last_status);
            }
            if (operation == "transcribe" && chunk && (backend == "ollama" || backend == "vllm"))
            {
                if (backend == "vllm")
                {
                    auto body = cfg.llm.api_options.empty() ? Json::object() : internal::ParseJsonWithUniqueKeys(cfg.llm.api_options);
                    if (!body.is_object()) throw std::invalid_argument{ "body" };
                    body["stream"] = true;
                    cfg.llm.api_options = body.dump();
                }
                if (backend == "ollama") llm::TranscribeOllamaAudio(cfg, executor, stream, no_files, handler);
                else llm::TranscribeVllmAudio(cfg, executor, stream, no_files, handler);
                return Result({}, cancelled ? HERMIT_CANCELLED : HERMIT_OK, last_status);
            }
            if (operation == "stream" || (operation == "router-model-events" && backend == "llama-cpp"))
            {
                if (operation == "router-model-events")
                {
                    cfg.llm.api_path = "/models/sse";
                    cfg.llm.api_method = "GET";
                }
                if (!chunk || cfg.llm.api_path.empty()) throw std::invalid_argument{ "stream" };
                public_api::HttpStreamResponseData response;
                if (backend == "stable-diffusion-webui") response = sd::StreamApiRequest(cfg, stream, handler, no_files);
                else if (FindTextBackend(backend) || backend == "style-bert-vits2")
                    response = llm::StreamApiRequest(cfg, stream, handler, no_files);
                else throw std::invalid_argument{ "operation" };
                return Result({}, cancelled ? 4 : 0, response.status_code);
            }
            if (operation == "request")
            {
                if (cfg.llm.api_path.empty()) throw std::invalid_argument{ "path" };
                public_api::HttpResponseData response;
                if (backend == "stable-diffusion-webui") response = sd::MakeApiRequest(cfg, executor, no_files);
                else if (backend == "comfyui")
                {
                    const std::string body{ cu::ManageApi(cfg, executor, no_files) };
                    return Result(body, 0, last_status);
                }
                else response = llm::MakeApiRequest(cfg, executor, no_files);
                return Result(response.body, 0, response.status_code);
            }
            if (!FindTextBackend(backend)) throw std::invalid_argument{ "operation" };
            std::string output;
            if (operation == "models" || (operation == "router-models" && backend == "llama-cpp"))
                output = (backend == "lm-studio" || backend == "text-generation-webui" || backend == "koboldcpp") && cfg.llm.models_target == "/v1/models"
                    ? llm::ListOpenaiModels(cfg, executor) : llm::ListModels(cfg, executor);
            else if (operation == "image" && backend == "vllm")
            {
                const auto responses{ llm::CreateVllmOmniImageGeneration(cfg, executor) };
                Json images = Json::array();
                for (const auto& response : responses)
                {
                    images.push_back({ { "content_type", response.content_type } });
                    images.back()["data_base64"] = string_utils::Base64Encode(response.body);
                }
                return Result(images.dump(), HERMIT_OK, last_status);
            }
            else if (operation == "embeddings")
            {
                cfg.llm.embedding_options = cfg.llm.api_options;
                output = llm::CreateEmbeddings(cfg, executor);
            }
            else if (operation == "tokenize" && backend == "text-generation-webui")
            {
                if (!input.contains("prompt") || input.contains("body") || input.contains("body_json") || input.contains("tokens")
                    || input.contains("tokens_json") || input.contains("inputs") || input.contains("inputs_json"))
                    throw std::invalid_argument{ "tokenize input" };
                output = llm::EncodeTgTokens(cfg, executor);
            }
            else if (operation == "detokenize" && backend == "text-generation-webui")
            {
                if (input.contains("body") || input.contains("body_json") || input.contains("prompt")
                    || input.contains("inputs") || input.contains("inputs_json")) throw std::invalid_argument{ "detokenize input" };
                cfg.llm.token_ids = ReadTokenIds(input);
                output = llm::DecodeTgTokens(cfg, executor);
            }
            else if (operation == "tokenize")
            {
                if (cfg.llm.tokenize_target.empty()) throw std::invalid_argument{ "operation" };
                cfg.llm.tokenize_options = cfg.llm.api_options;
                output = llm::Tokenize(cfg, executor);
            }
            else if (operation == "detokenize")
            {
                if (cfg.llm.detokenize_target.empty()) throw std::invalid_argument{ "operation" };
                if (input.contains("body") || input.contains("body_json") || input.contains("prompt")
                    || input.contains("inputs") || input.contains("inputs_json")) throw std::invalid_argument{ "detokenize input" };
                cfg.llm.token_ids = ReadTokenIds(input);
                output = llm::Detokenize(cfg, executor);
            }
            else if (operation == "generate" && backend == "ollama")
                output = chunk ? llm::CreateOllamaGenerate(cfg, executor, stream, handler) : llm::CreateOllamaGenerate(cfg, executor);
            else if (operation == "chat" && backend == "ollama")
                output = chunk ? llm::CreateOllamaChat(cfg, executor, stream, handler) : llm::CreateOllamaChat(cfg, executor);
            else if (operation == "responses" && (backend == "ollama" || backend == "llama-cpp" || backend == "koboldcpp" || backend == "vllm" || backend == "lm-studio"))
                output = chunk ? llm::CreateOpenAiResponse(cfg, executor, stream, handler) : llm::CreateOpenAiResponse(cfg, executor);
            else if (operation == "model" && backend == "ollama")
            {
                cfg.llm.model_action = input.at("action").get<std::string>();
                cfg.llm.model_action_options = cfg.llm.api_options;
                output = llm::ManageOllamaModel(cfg, executor);
            }
            else if (operation == "model" && (backend == "llama-cpp" || backend == "lm-studio" || backend == "text-generation-webui"))
            {
                cfg.llm.model_action = input.at("action").get<std::string>();
                if (backend == "llama-cpp" && (cfg.llm.model_action == "load" || cfg.llm.model_action == "unload")
                    && (input.contains("body") || input.contains("body_json")))
                    throw std::invalid_argument{ "model action body" };
                if (backend == "llama-cpp" && cfg.llm.model_action == "download" && !cfg.llm.model.empty())
                    throw std::invalid_argument{ "model" };
                cfg.llm.model_action_options = cfg.llm.api_options;
                if (backend == "llama-cpp" && cfg.llm.model_action == "download")
                    output = llm::DownloadLlamaCppModel(cfg, executor);
                else if (backend == "llama-cpp" && cfg.llm.model_action == "delete")
                    output = llm::DeleteLlamaCppModel(cfg, executor);
                else if (backend == "text-generation-webui") output = llm::ManageTgModel(cfg, executor);
                else output = backend == "llama-cpp" ? llm::ManageLlamaCppModel(cfg, executor) : llm::ManageLmstudioModel(cfg, executor);
            }
            else if (operation == "speech" && (backend == "ollama" || backend == "llama-cpp" || backend == "vllm"))
            {
                const auto callback{ chunk ? handler : public_api::HttpStreamHandler{} };
                const auto response{ backend == "ollama" ? llm::CreateOllamaSpeech(cfg, executor, stream, callback)
                    : backend == "llama-cpp" ? llm::CreateLlamaCppSpeech(cfg, executor, stream, callback)
                    : llm::CreateVllmOmniSpeech(cfg, executor, stream, callback) };
                return Result(response.body, cancelled ? HERMIT_CANCELLED : HERMIT_OK, last_status);
            }
            else if (operation == "transcribe")
            {
                if (backend == "ollama") output = llm::TranscribeOllamaAudio(cfg, executor, no_files);
                else if (backend == "vllm") output = llm::TranscribeVllmAudio(cfg, executor, no_files);
                else if (backend == "text-generation-webui") output = llm::TranscribeTgAudio(cfg, executor, no_files);
                else if (backend == "koboldcpp") output = llm::TranscribeKcAudio(cfg, executor, no_files);
                else if (backend == "llama-cpp") output = llm::CreateLlamaCppTranscription(cfg, executor, no_files);
                else throw std::invalid_argument{ "operation" };
            }
            else if (operation == "image" && backend == "koboldcpp")
            {
                const auto response{ llm::CreateKcImageGeneration(cfg, executor) };
                return Result(response.body, 0, response.status_code);
            }
            else if (const auto result{ library_internal::ExecuteMediaOperation(operation, cfg, executor, stream, no_files,
                chunk ? handler : public_api::HttpStreamHandler{}) })
            {
                return Result(result->body, cancelled ? HERMIT_CANCELLED : HERMIT_OK, last_status);
            }
            else if (const auto result{ library_internal::ExecuteTextOperation(operation, cfg, executor, stream,
                chunk ? handler : public_api::HttpStreamHandler{}) }) output = *result;
            else throw std::invalid_argument{ "operation" };
            return Result(output, cancelled ? 4 : 0, last_status);
        }
        catch (const CallbackCancelled&) { return Result({}, HERMIT_CANCELLED, last_status); }
        catch (const HttpStatusException& error)
        {
            const auto* status{ boost::get_error_info<error_info::http::response::Status>(error) };
            return Result("HTTP request failed.", 2, status ? *status : 0);
        }
        catch (const Json::exception&) { return Result("Invalid JSON request or response.", last_status ? 2 : 1, last_status); }
        catch (const std::invalid_argument&) { return Result("Invalid request or backend response.", last_status ? 2 : 1, last_status); }
        catch (const std::out_of_range&) { return Result("Invalid request or backend response.", last_status ? 2 : 1, last_status); }
        catch (const CommandLineException& error)
        {
            if (cancelled) return Result({}, HERMIT_CANCELLED, last_status);
            const auto* origin{ boost::get_error_info<error_info::Origin>(error) };
            if (origin && *origin == FailureOrigin::kBackendResponse)
                return Result("Invalid backend response.", 2, last_status);
            return Result("Invalid request or backend response.", last_status ? 2 : 1, last_status);
        }
        catch (const hermit::internal::StreamLimitException&)
        {
            return Result("Stream event exceeds the 16 MiB limit.", 2, last_status);
        }
        catch (const RuntimeException&) { return Result("Transport or backend failure.", 2); }
        catch (...) { return Result("Internal failure.", 3); }
    }

    const hermit_api_v1* GetApi() noexcept
    {
        static const hermit_api_v1 api{ 1, sizeof(hermit_api_v1), Execute, Release };
        return &api;
    }
}

BOOST_DLL_ALIAS(GetApi, hermit_get_api_v1)
