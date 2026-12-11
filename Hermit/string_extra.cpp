#include "llm_tcp_api.hpp"
#include "config.hpp"
#include "filesystem.hpp"
#include "tcp.hpp"
#include "public_http_adapter.hpp"
#include "media_config.hpp"
#include "string_utils.hpp"
#include "value.hpp"
#include "errors.hpp"
#include "log.hpp"

#include <chrono>
#include <stdexcept>

namespace
{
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
            const std::string text{ content.get<std::string>() };
            content = nlohmann::json::array();
            if (!text.empty()) content.push_back({ { "type", "text" }, { "text", text } });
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
            json["max_tokens"] = max_tokens;
            json["temperature"] = common.temperature;
            json["top_p"] = common.top_p;
            json["stop"] = common.stop;
            json["stream"] = false;
            if (common.frequency_penalty != 0.0) json["frequency_penalty"] = common.frequency_penalty;
            if (common.presence_penalty != 0.0) json["presence_penalty"] = common.presence_penalty;
            if (common.seed != -1) json["seed"] = common.seed;
            return json;
        }

        nlohmann::json json = nlohmann::json::object();
        json.update(nlohmann::json(common));
        json.update(nlohmann::json(completions));
        json.erase("seed");
        if (common.stream) json.erase("n");

        json["prompt"] = prompt;
        json["max_tokens"] = max_tokens;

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
            return response_json.at("usage").at("prompt_tokens").get<int>();
        }
        return response_json.at("length").get<int>();
    }

    nlohmann::json TgParameters::GetRequestForChatCompletions(const nlohmann::json& messages) const
    {
        if (openai_compatible)
        {
            nlohmann::json json = nlohmann::json::object();
            json["model"] = common.model;
            json["messages"] = messages;
            json["max_tokens"] = GetMaxTokens();
            json["temperature"] = common.temperature;
            json["top_p"] = common.top_p;
            json["stop"] = common.stop;
            json["stream"] = false;
            if (common.frequency_penalty != 0.0) json["frequency_penalty"] = common.frequency_penalty;
            if (common.presence_penalty != 0.0) json["presence_penalty"] = common.presence_penalty;
            if (common.seed != -1) json["seed"] = common.seed;
            return json;
        }
        nlohmann::json json = nlohmann::json::object();
        json.update(nlohmann::json(common));
        json.update(nlohmann::json(chat_completions));
        json.erase("seed");

        json["max_tokens"] = GetMaxTokens();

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
            json["stream"] = false;
            json["raw"] = true;
            json["options"] = {
                { "num_predict", max_tokens },
                { "temperature", common.temperature },
                { "top_p", common.top_p }
            };
            if (!common.stop_sequence.empty()) json["options"]["stop"] = common.stop_sequence;
            if (common.sampler_seed != -1) json["options"]["seed"] = common.sampler_seed;
            if (common.frequency_penalty != 0.0) json["options"]["frequency_penalty"] = common.frequency_penalty;
            if (common.presence_penalty != 0.0) json["options"]["presence_penalty"] = common.presence_penalty;
            ApplyOllamaGenerationOptions(json["options"], ollama_generation);
            return json;
        }
        nlohmann::json json = nlohmann::json::object();
        json.update(nlohmann::json(common));
        if (common.sampler_order.empty())
        {
            json.erase("sampler_order");
        }
        if (common.genkey.empty())
        {
            json.erase("genkey");
        }
        json.erase("frequency_penalty");
        json.update(nlohmann::json(completions));

        json["max_length"] = max_tokens;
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
        if (ollama_compatible) return response_json.at("prompt_eval_count").get<int>();
        return response_json.at("value").get<int>();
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
                { "stream", false },
                { "options", {
                    { "num_predict", common.max_length },
                    { "temperature", common.temperature },
                    { "top_p", common.top_p }
                } }
            };
            if (!common.stop_sequence.empty()) json["options"]["stop"] = common.stop_sequence;
            if (common.sampler_seed != -1) json["options"]["seed"] = common.sampler_seed;
            if (common.frequency_penalty != 0.0) json["options"]["frequency_penalty"] = common.frequency_penalty;
            if (common.presence_penalty != 0.0) json["options"]["presence_penalty"] = common.presence_penalty;
            ApplyOllamaGenerationOptions(json["options"], ollama_generation);
            return json;
        }
        nlohmann::json json = nlohmann::json::object();
        json.update(nlohmann::json(common));
        if (common.sampler_order.empty())
        {
            json.erase("sampler_order");
        }
        if (common.genkey.empty())
        {
            json.erase("genkey");
        }
        json.erase("frequency_penalty");

        //json["max_length"] = max_tokens;
        json["max_tokens"] = GetMaxTokens();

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
        HERMIT_LOG(trace) << "Send JSON\n```\n" << request_body << "\n```";

        Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, request_body) };
        if (!cfg.backend_connection.api_key.empty()) request.set(boost::beast::http::field::authorization, "Bearer " + cfg.backend_connection.api_key);
        public_api::AddHttpHeaders(cfg.http_headers, request);
        request.prepare_payload();

        const Tcp::Response response{ transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request) };
        HERMIT_LOG(trace) << "Recieve JSON\n```\n" << response.body() << "\n```";

        return cfg.llm.backend->ParseResponseForTokenCount(response.body());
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
        return cfg.llm.backend->ParseResponseForTokenCount(response.body());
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
        return cfg.llm.backend->ParseResponseForTokenCount(response.body);
    }

} // namespace Hermit
