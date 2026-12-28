#include "llm_tcp_api.hpp"
#include "config.hpp"
#include "filesystem.hpp"
#include "tcp.hpp"
#include "public_http_adapter.hpp"
#include "media_config.hpp"
#include "llm_types.hpp"
#include "string_utils.hpp"
#include "value.hpp"
#include "errors.hpp"
#include "log.hpp"

#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>

namespace
{
    int ReadTokenCount(const nlohmann::json& value)
    {
        if (!value.is_number_integer()
            || (value.is_number_unsigned() && value.get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
            || (!value.is_number_unsigned() && (value.get<std::int64_t>() < 0
                || value.get<std::int64_t>() > std::numeric_limits<int>::max())))
            throw std::invalid_argument{ "Token count must be a non-negative integer in range" };
        return value.get<int>();
    }

    int ParseBackendTokenCount(const hermit::LlmBackendParameters& backend, const std::string& response)
    {
        try { return backend.ParseResponseForTokenCount(response); }
        catch (const nlohmann::json::exception&) {}
        catch (const std::invalid_argument&) {}
        hermit::ThrowBackendResponse("Backend token count response must contain a non-negative integer in range");
    }

    void RemoveUnspecifiedFields(nlohmann::json& request, const std::set<std::string>& explicitly_set_fields,
        std::initializer_list<std::string_view> fields)
    {
        for (const std::string_view field : fields)
        {
            if (!explicitly_set_fields.contains(std::string{ field })) request.erase(std::string{ field });
        }
    }

    void ApplyOllamaGenerationOptions(nlohmann::json& request_options, const hermit::OllamaGenerationOptions& options)
    {
        if (options.num_ctx) request_options["num_ctx"] = *options.num_ctx;
        if (options.num_batch) request_options["num_batch"] = *options.num_batch;
        if (options.num_gpu) request_options["num_gpu"] = *options.num_gpu;
        if (options.main_gpu) request_options["main_gpu"] = *options.main_gpu;
        if (options.use_mmap) request_options["use_mmap"] = *options.use_mmap;
        if (options.num_thread) request_options["num_thread"] = *options.num_thread;
        if (options.num_keep) request_options["num_keep"] = *options.num_keep;
        if (options.draft_num_predict) request_options["draft_num_predict"] = *options.draft_num_predict;
        if (options.top_k) request_options["top_k"] = *options.top_k;
        if (options.min_p) request_options["min_p"] = *options.min_p;
        if (options.typical_p) request_options["typical_p"] = *options.typical_p;
        if (options.repeat_last_n) request_options["repeat_last_n"] = *options.repeat_last_n;
        if (options.repeat_penalty) request_options["repeat_penalty"] = *options.repeat_penalty;
    }

    void RemoveOllamaPredictionOptions(nlohmann::json& request_options, const hermit::OllamaGenerationOptions& options)
    {
        if (options.num_keep) request_options.erase("num_keep");
        if (options.draft_num_predict) request_options.erase("draft_num_predict");
        if (options.top_k) request_options.erase("top_k");
        if (options.min_p) request_options.erase("min_p");
        if (options.typical_p) request_options.erase("typical_p");
        if (options.repeat_last_n) request_options.erase("repeat_last_n");
        if (options.repeat_penalty) request_options.erase("repeat_penalty");
    }

    std::string GetKcImageMimeType(std::string_view base64_image)
    {
        std::string image_bytes;
        try
        {
            image_bytes = hermit::string_utils::Base64Decode(base64_image);
        }
        catch (const std::exception&)
        {
            throw std::invalid_argument("KoboldCpp image data must be valid base64.");
        }
        const std::string_view bytes{ image_bytes };
        if (bytes.starts_with("\x89PNG\r\n\x1a\n")) return "png";
        if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xff
            && static_cast<unsigned char>(bytes[1]) == 0xd8 && static_cast<unsigned char>(bytes[2]) == 0xff) return "jpg";
        if (bytes.starts_with("GIF87a") || bytes.starts_with("GIF89a")) return "gif";
        if (bytes.size() >= 12 && bytes.starts_with("RIFF") && bytes.substr(8, 4) == "WEBP") return "webp";
        if (bytes.starts_with("BM")) return "bmp";
        if (bytes.size() >= 4 && (bytes.substr(0, 4) == std::string_view{ "II*\0", 4 }
            || bytes.substr(0, 4) == std::string_view{ "MM\0*", 4 })) return "tiff";
        if (bytes.size() >= 4 && bytes.substr(0, 4) == std::string_view{ "\0\0\1\0", 4 }) return "x-icon";
        if (bytes.size() >= 12 && bytes.substr(4, 4) == "ftyp"
            && (bytes.substr(8, 4) == "avif" || bytes.substr(8, 4) == "avis")) return "avif";
        throw std::invalid_argument("KoboldCpp image data must be base64-encoded supported image bytes.");
    }

    nlohmann::json GetKcChatMessagesWithImages(const nlohmann::json& messages,
        const std::vector<std::string>& images, bool ollama_compatible)
    {
        nlohmann::json result = messages ;
        if (!result.is_array()) throw std::invalid_argument("KoboldCpp chat messages must be an array.");

        auto user_message = result.rend();
        for (auto message = result.rbegin(); message != result.rend(); ++message)
        {
            if (message->is_object() && message->value("role", std::string{}) == "user")
            {
                user_message = message;
                break;
            }
        }
        if (user_message == result.rend())
        {
            result.push_back({ { "role", "user" }, { "content", ollama_compatible ? nlohmann::json("") : nlohmann::json::array() } });
            user_message = result.rbegin();
        }

        if (ollama_compatible)
        {
            if (!user_message->contains("images")) (*user_message)["images"] = nlohmann::json::array();
            if (!user_message->at("images").is_array()) throw std::invalid_argument("Ollama-compatible user message images must be an array.");
            for (const std::string& image : images) (*user_message)["images"].push_back(image);
            return result;
        }

        nlohmann::json& content{ (*user_message)["content"] };
        if (content.is_string())
        {
            std::string text{ std::move(content.get_ref<std::string&>()) };
            content = nlohmann::json::array();
            if (!text.empty())
            {
                content.push_back({ { "type", "text" } });
                content.back()["text"] = std::move(text);
            }
        }
        if (!content.is_array()) throw std::invalid_argument("KoboldCpp user message content must be a string or array to attach images.");
        for (const std::string& image : images)
        {
            const std::string mime_type{ GetKcImageMimeType(image) };
            content.push_back({ { "type", "image_url" }, { "image_url", { { "url", hermit::filesystem::Base64ImageToUrl(image, mime_type) } } } });
        }
        return result;
    }
}

namespace hermit
{
    std::size_t StringHash::operator()(std::string_view sv) const noexcept
    {
        return std::hash<std::string_view>{}(sv);
    }

    std::size_t StringHash::operator()(const std::string& s) const noexcept
    {
        return std::hash<std::string_view>{}(s);
    }

    std::size_t StringHash::operator()(const char* s) const noexcept
    {
        return std::hash<std::string_view>{}(s);
    }

    ImageInfo ImageInfo::FromFile(std::string_view path, const Config& cfg)
    {
        return FromFile(path, cfg, [](const std::filesystem::path& resolved_path, std::ios_base::openmode mode)
        {
            return filesystem::ReadFileToString(resolved_path, mode);
        });
    }

    ImageInfo ImageInfo::FromFile(std::string_view path, const Config& cfg, const filesystem::FileReader& reader)
    {
        const std::string base64_image{ string_utils::Base64Encode(filesystem::ReadBinaryFileToString(path, cfg, reader)) };
        const std::string mime_type{ filesystem::ExtensionToMimeType(std::filesystem::path{ path }.extension().string()) };
        return ImageInfo{ base64_image, mime_type };
    }

    nlohmann::json TgParameters::GetRequestForCompletions(std::string_view prompt, int max_tokens) const
    {
        if (openai_compatible)
        {
            nlohmann::json json = nlohmann::json::object();
            json["model"] = common.model;
            json["prompt"] = prompt;
            if (common.explicitly_set_fields.contains("max_tokens")) json["max_tokens"] = max_tokens;
            json["stream"] = false;
            if (common.explicitly_set_fields.contains("temperature")) json["temperature"] = common.temperature;
            if (common.explicitly_set_fields.contains("top_p")) json["top_p"] = common.top_p;
            if (common.explicitly_set_fields.contains("stop")) json["stop"] = common.stop;
            if (common.explicitly_set_fields.contains("frequency_penalty")) json["frequency_penalty"] = common.frequency_penalty;
            if (common.explicitly_set_fields.contains("presence_penalty")) json["presence_penalty"] = common.presence_penalty;
            if (common.seed != -1) json["seed"] = common.seed;
            return json;
        }

        nlohmann::json json = nlohmann::json::object();
        json.update(nlohmann::json(common));
        json.update(nlohmann::json(completions));
        RemoveUnspecifiedFields(json, common.explicitly_set_fields, {
            "max_tokens", "truncation_length", "temperature", "top_p", "top_k", "frequency_penalty", "presence_penalty", "repetition_penalty",
            "encoder_repetition_penalty", "no_repeat_ngram_size", "repetition_penalty_range", "penalty_alpha",
            "dynamic_temperature", "dynatemp_low", "dynatemp_high", "dynatemp_exponent", "smoothing_factor",
            "smoothing_curve", "min_p", "typical_p", "xtc_threshold", "xtc_probability", "epsilon_cutoff",
            "eta_cutoff", "tfs", "top_a", "top_n_sigma", "dry_multiplier", "dry_allowed_length", "dry_base",
            "dry_sequence_breakers", "mirostat_mode", "mirostat_tau", "mirostat_eta", "do_sample", "temperature_last",
            "ban_eos_token", "add_bos_token", "skip_special_tokens", "static_cache",
            "auto_max_new_tokens", "max_tokens_second", "guidance_scale", "custom_token_bans", "grammar_string", "stop",
            "suffix", "echo", "n", "logprobs"
        });
        if (common.model.empty()) json.erase("model");
        if (common.user.empty()) json.erase("user");
        if (common.preset.empty()) json.erase("preset");
        json.erase("seed");
        if (common.stream) json.erase("n");

        json["prompt"] = prompt;
        if (common.explicitly_set_fields.contains("max_tokens")) json["max_tokens"] = max_tokens;
        if (common.explicitly_set_fields.contains("truncation_length") && common.truncation_length > 0)
            json["truncation_length"] = common.truncation_length;

        if (common.seed != -1)
        {
            json["seed"] = common.seed;
        }

        return json;
    }

    std::string TgParameters::ParseResponseForCompletions(const std::string& response) const
    {
        const nlohmann::json response_json = nlohmann::json::parse(response);
        return response_json.at("choices").at(0).at("text").get<std::string>();
    }

    nlohmann::json TgParameters::GetRequestForTokenCount(std::string_view prompt) const
    {
        if (openai_compatible)
        {
            nlohmann::json json = GetRequestForCompletions(prompt, 0) ;
            json["max_tokens"] = 0;
            json["echo"] = true;
            return json;
        }
        nlohmann::json json = nlohmann::json::object();
        json["text"] = prompt;
        return json;
    }

    int TgParameters::ParseResponseForTokenCount(const std::string& response) const
    {
        const nlohmann::json response_json = nlohmann::json::parse(response);
        if (openai_compatible)
        {
            return ReadTokenCount(response_json.at("usage").at("prompt_tokens"));
        }
        return ReadTokenCount(response_json.at("length"));
    }

    nlohmann::json TgParameters::GetRequestForChatCompletions(const nlohmann::json& messages) const
    {
        if (openai_compatible)
        {
            nlohmann::json json = nlohmann::json::object();
            json["model"] = common.model;
            json["messages"] = messages;
            if (common.explicitly_set_fields.contains("max_tokens")) json["max_tokens"] = GetMaxTokens();
            json["stream"] = false;
            if (common.explicitly_set_fields.contains("temperature")) json["temperature"] = common.temperature;
            if (common.explicitly_set_fields.contains("top_p")) json["top_p"] = common.top_p;
            if (common.explicitly_set_fields.contains("stop")) json["stop"] = common.stop;
            if (common.explicitly_set_fields.contains("frequency_penalty")) json["frequency_penalty"] = common.frequency_penalty;
            if (common.explicitly_set_fields.contains("presence_penalty")) json["presence_penalty"] = common.presence_penalty;
            if (common.seed != -1) json["seed"] = common.seed;
            return json;
        }
        nlohmann::json json = nlohmann::json::object();
        json.update(nlohmann::json(common));
        json.update(nlohmann::json(chat_completions));
        RemoveUnspecifiedFields(json, common.explicitly_set_fields, {
            "max_tokens", "truncation_length", "temperature", "top_p", "top_k", "frequency_penalty", "presence_penalty", "repetition_penalty",
            "encoder_repetition_penalty", "no_repeat_ngram_size", "repetition_penalty_range", "penalty_alpha",
            "dynamic_temperature", "dynatemp_low", "dynatemp_high", "dynatemp_exponent", "smoothing_factor",
            "smoothing_curve", "min_p", "typical_p", "xtc_threshold", "xtc_probability", "epsilon_cutoff",
            "eta_cutoff", "tfs", "top_a", "top_n_sigma", "dry_multiplier", "dry_allowed_length", "dry_base",
            "dry_sequence_breakers", "mirostat_mode", "mirostat_tau", "mirostat_eta", "do_sample", "temperature_last",
            "ban_eos_token", "add_bos_token", "skip_special_tokens", "static_cache",
            "auto_max_new_tokens", "max_tokens_second", "guidance_scale", "custom_token_bans", "grammar_string", "stop"
        });
        if (common.model.empty()) json.erase("model");
        if (common.user.empty()) json.erase("user");
        if (common.preset.empty()) json.erase("preset");
        json.erase("seed");

        if (common.explicitly_set_fields.contains("max_tokens")) json["max_tokens"] = GetMaxTokens();
        if (common.explicitly_set_fields.contains("truncation_length") && common.truncation_length > 0)
            json["truncation_length"] = common.truncation_length;

        if (common.seed != -1)
        {
            json["seed"] = common.seed;
        }

        const std::vector<std::string> stop_sequence
        {
            "{{[INPUT]}}",
            "{{[OUTPUT]}}"
        };
        json["stop_sequence"] = stop_sequence;
        json["messages"] = messages;

        return json;
    }

    std::string TgParameters::ParseResponseForChatCompletions(const std::string& response) const
    {
        const nlohmann::json response_json = nlohmann::json::parse(response);
        return response_json.at("choices").at(0).at("message").at("content").get<std::string>();
    }

    nlohmann::json KcParameters::GetRequestForCompletions(std::string_view prompt, int max_tokens) const
    {
        if (ollama_compatible)
        {
            nlohmann::json json = nlohmann::json::object();
            json["model"] = model;
            json["prompt"] = prompt;
            json["raw"] = true;
            json["options"] = nlohmann::json::object();
            if (common.max_length_explicit) json["options"]["num_predict"] = max_tokens;
            if (common.explicitly_set_fields.contains("temperature")) json["options"]["temperature"] = common.temperature;
            if (common.explicitly_set_fields.contains("top_p")) json["options"]["top_p"] = common.top_p;
            if (common.explicitly_set_fields.contains("stop_sequence")) json["options"]["stop"] = common.stop_sequence;
            if (common.explicitly_set_fields.contains("seed")) json["options"]["seed"] = common.sampler_seed;
            if (common.explicitly_set_fields.contains("frequency_penalty")) json["options"]["frequency_penalty"] = common.frequency_penalty;
            if (common.explicitly_set_fields.contains("presence_penalty")) json["options"]["presence_penalty"] = common.presence_penalty;
            ApplyOllamaGenerationOptions(json["options"], ollama_generation);
            return json;
        }
        nlohmann::json json = nlohmann::json::object();
        json.update(nlohmann::json(common));
        RemoveUnspecifiedFields(json, common.explicitly_set_fields, {
            "temperature", "tfs", "top_a", "top_k", "top_p", "min_p", "typical", "presence_penalty",
            "dynatemp_range", "smoothing_factor", "dynatemp_exponent", "mirostat", "mirostat_tau", "mirostat_eta",
            "dry_multiplier", "dry_base", "dry_allowed_length", "dry_penalty_last_n", "dry_sequence_breakers",
            "xtc_threshold", "xtc_probability", "nsigma", "rep_pen", "rep_pen_range", "use_default_badwordsids",
            "banned_tokens", "sampler_order", "stop_sequence", "grammar", "grammar_retain_state", "trim_stop",
            "render_special", "bypass_eos", "logprobs", "sampler_seed"
        });
        if (common.sampler_order.empty())
        {
            json.erase("sampler_order");
        }
        if (common.genkey.empty())
        {
            json.erase("genkey");
        }
        if (common.max_context_length < 1) json.erase("max_context_length");
        json.erase("frequency_penalty");
        json.update(nlohmann::json(completions));
        RemoveUnspecifiedFields(json, common.explicitly_set_fields, { "memory", "replace_instruct_placeholders" });

        json["max_length"] = max_tokens;
        if (!common.max_length_explicit) json.erase("max_length");
        json["prompt"] = prompt;

        if (common.sampler_seed != -1)
        {
            json["sampler_seed"] = common.sampler_seed;
        }

        return json;
    }

    std::string KcParameters::ParseResponseForCompletions(const std::string& response) const
    {
        const nlohmann::json response_json = nlohmann::json::parse(response);
        if (ollama_compatible) return response_json.at("response").get<std::string>();
        return response_json.at("results").at(0).at("text").get<std::string>();
    }

    nlohmann::json KcParameters::GetRequestForTokenCount(std::string_view prompt) const
    {
        if (ollama_compatible)
        {
            nlohmann::json request = GetRequestForCompletions(prompt, 0);
            request["stream"] = false;
            RemoveOllamaPredictionOptions(request.at("options"), ollama_generation);
            return request;
        }
        nlohmann::json json = nlohmann::json::object();
        json["prompt"] = prompt;
        return json;
    }

    int KcParameters::ParseResponseForTokenCount(const std::string& response) const
    {
        const nlohmann::json response_json = nlohmann::json::parse(response);
        if (ollama_compatible) return ReadTokenCount(response_json.at("prompt_eval_count"));
        return ReadTokenCount(response_json.at("value"));
    }

    nlohmann::json KcParameters::GetRequestForChatCompletions(const nlohmann::json& messages) const
    {
        const nlohmann::json request_messages = chat_completions.images.empty()
            ? messages : GetKcChatMessagesWithImages(messages, chat_completions.images, ollama_compatible) ;
        if (ollama_compatible)
        {
            nlohmann::json json{
                { "model", model },
                { "messages", request_messages },
                { "options", nlohmann::json::object() }
            };
            if (common.max_length_explicit) json["options"]["num_predict"] = common.max_length;
            if (common.explicitly_set_fields.contains("temperature")) json["options"]["temperature"] = common.temperature;
            if (common.explicitly_set_fields.contains("top_p")) json["options"]["top_p"] = common.top_p;
            if (common.explicitly_set_fields.contains("stop_sequence")) json["options"]["stop"] = common.stop_sequence;
            if (common.explicitly_set_fields.contains("seed")) json["options"]["seed"] = common.sampler_seed;
            if (common.explicitly_set_fields.contains("frequency_penalty")) json["options"]["frequency_penalty"] = common.frequency_penalty;
            if (common.explicitly_set_fields.contains("presence_penalty")) json["options"]["presence_penalty"] = common.presence_penalty;
            ApplyOllamaGenerationOptions(json["options"], ollama_generation);
            return json;
        }
        nlohmann::json json = nlohmann::json::object();
        json.update(nlohmann::json(common));
        RemoveUnspecifiedFields(json, common.explicitly_set_fields, {
            "temperature", "tfs", "top_a", "top_k", "top_p", "min_p", "typical", "presence_penalty",
            "dynatemp_range", "smoothing_factor", "dynatemp_exponent", "mirostat", "mirostat_tau", "mirostat_eta",
            "dry_multiplier", "dry_base", "dry_allowed_length", "dry_penalty_last_n", "dry_sequence_breakers",
            "xtc_threshold", "xtc_probability", "nsigma", "rep_pen", "rep_pen_range", "use_default_badwordsids",
            "banned_tokens", "sampler_order", "stop_sequence", "grammar", "grammar_retain_state", "trim_stop",
            "render_special", "bypass_eos", "logprobs", "sampler_seed"
        });
        if (common.sampler_order.empty())
        {
            json.erase("sampler_order");
        }
        if (common.genkey.empty())
        {
            json.erase("genkey");
        }
        if (common.max_context_length < 1) json.erase("max_context_length");
        json.erase("frequency_penalty");

        //json["max_length"] = max_tokens;
        if (common.max_length_explicit) json["max_tokens"] = GetMaxTokens();
        else json.erase("max_tokens");
        json.erase("max_length");

        if (common.sampler_seed != -1)
        {
            json["sampler_seed"] = common.sampler_seed;
        }

        std::vector<std::string> stop_sequence{ common.stop_sequence };
        stop_sequence.insert(stop_sequence.end(), { "{{[INPUT]}}", "{{[OUTPUT]}}" });

        json["stop"] = stop_sequence;
        if (common.sampler_seed != -1)
        {
            json["seed"] = common.sampler_seed;
        }
        json["stop_sequence"] = stop_sequence;
        json["messages"] = request_messages;

        return json;
    }

    std::string KcParameters::ParseResponseForChatCompletions(const std::string& response) const
    {
        const nlohmann::json response_json = nlohmann::json::parse(response);
        if (ollama_compatible) return response_json.at("message").at("content").get<std::string>();
        return response_json.at("choices").at(0).at("message").at("content").get<std::string>();
    }

    int SendTokenCountRequest(const Config& cfg, std::string_view prompt)
    {
        const std::string_view host{ cfg.backend_connection.host };
        const std::string_view port{ cfg.backend_connection.port };
        const std::string_view target{ cfg.llm.token_count_target };

        Tcp transport;
        transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);

        const std::string request_body{ cfg.llm.backend->GetRequestForTokenCount(prompt).dump() };
        HERMIT_LOG(debug) << "Sending HTTP request body (" << request_body.size() << " bytes)";

        Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, request_body) };
        if (!cfg.backend_connection.api_key.empty()) request.set(boost::beast::http::field::authorization, "Bearer " + cfg.backend_connection.api_key);
        public_api::AddHttpHeaders(cfg.http_headers, request);
        request.prepare_payload();

        const Tcp::Response response{ transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request) };
        HERMIT_LOG(trace) << "Received HTTP response body (" << response.body().size() << " bytes)";

        return ParseBackendTokenCount(*cfg.llm.backend, response.body());
    }

    int llm::SendTokenCountRequest(const Config& cfg, std::string_view prompt, const Tcp::RequestExecutor& executor)
    {
        const std::string_view host{ cfg.backend_connection.host };
        const std::string_view port{ cfg.backend_connection.port };
        const std::string_view target{ cfg.llm.token_count_target };
        const std::string body{ cfg.llm.backend->GetRequestForTokenCount(prompt).dump() };
        Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, body) };
        if (!cfg.backend_connection.api_key.empty()) request.set(boost::beast::http::field::authorization, "Bearer " + cfg.backend_connection.api_key);
        public_api::AddHttpHeaders(cfg.http_headers, request);
        request.prepare_payload();
        const Tcp::Response response{ executor(host, port, request) };
        Tcp::EnsureSuccess(response);
        return ParseBackendTokenCount(*cfg.llm.backend, response.body());
    }

    int llm::SendTokenCountRequest(const Config& cfg, std::string_view prompt, const public_api::HttpExecutor& executor)
    {
        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        const std::string body{ cfg.llm.backend->GetRequestForTokenCount(prompt).dump() };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.token_count_target, body, std::move(options)) };
        request.method = public_api::HttpMethod::kPost;
        request.content_type = "application/json";
        public_api::AddHttpHeaders(cfg.http_headers, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        return ParseBackendTokenCount(*cfg.llm.backend, response.body);
    }

} // namespace Hermit
