#include "llm.hpp"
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
    std::string GetKcImageMimeType(std::string_view base64_image)
    {
        std::string image_bytes;
        try
        {
            image_bytes = hermit::string_utils::base64_decode(base64_image);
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
        nlohmann::json result{ messages };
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
            content.push_back({ { "type", "image_url" }, { "image_url", { { "url", hermit::filesystem::base64_image_to_url(image, mime_type) } } } });
        }
        return result;
    }
}

namespace hermit
{
    std::size_t string_hash::operator()(std::string_view sv) const noexcept
    {
        return std::hash<std::string_view>{}(sv);
    }

    std::size_t string_hash::operator()(const std::string& s) const noexcept
    {
        return std::hash<std::string_view>{}(s);
    }

    std::size_t string_hash::operator()(const char* s) const noexcept
    {
        return std::hash<std::string_view>{}(s);
    }

    image_info_type image_info_type::from_file(std::string_view path, const config& cfg)
    {
        return from_file(path, cfg, [](const std::filesystem::path& resolved_path, std::ios_base::openmode mode)
        {
            return filesystem::read_file_to_string(resolved_path, mode);
        });
    }

    image_info_type image_info_type::from_file(std::string_view path, const config& cfg, const filesystem::file_reader& reader)
    {
        const std::string base64_image{ string_utils::base64_encode(filesystem::read_binary_file_to_string(path, cfg, reader)) };
        const std::string mime_type{ filesystem::extension_to_mime_type(std::filesystem::path{ path }.extension().string()) };
        return image_info_type{ base64_image, mime_type };
    }

    nlohmann::json tg_parameters::get_request_for_completions(std::string_view prompt, int max_tokens) const
    {
        if (openai_compatible)
        {
            nlohmann::json json{ nlohmann::json::object() };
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

        nlohmann::json json{ nlohmann::json::object() };
        json.update(nlohmann::json(common));
        json.update(nlohmann::json(completions));

        json["prompt"] = prompt;
        json["max_tokens"] = max_tokens;

        if (common.seed != -1)
        {
            json["seed"] = common.seed;
        }

        return json;
    }

    std::string tg_parameters::parse_response_for_completions(const std::string& response) const
    {
        const nlohmann::json response_json{ nlohmann::json::parse(response) };
        return response_json.at("choices").at(0).at("text").get<std::string>();
    }

    nlohmann::json tg_parameters::get_request_for_token_count(std::string_view prompt) const
    {
        if (openai_compatible)
        {
            nlohmann::json json{ get_request_for_completions(prompt, 0) };
            json["echo"] = true;
            return json;
        }
        nlohmann::json json{ nlohmann::json::object() };
        json["text"] = prompt;
        return json;
    }

    int tg_parameters::parse_response_for_token_count(const std::string& response) const
    {
        const nlohmann::json response_json{ nlohmann::json::parse(response) };
        if (openai_compatible)
        {
            return response_json.at("usage").at("prompt_tokens").get<int>();
        }
        return response_json.at("length").get<int>();
    }

    nlohmann::json tg_parameters::get_request_for_chat_completions(const nlohmann::json& messages) const
    {
        if (openai_compatible)
        {
            nlohmann::json json{ nlohmann::json::object() };
            json["model"] = common.model;
            json["messages"] = messages;
            json["max_tokens"] = get_max_tokens();
            json["temperature"] = common.temperature;
            json["top_p"] = common.top_p;
            json["stop"] = common.stop;
            json["stream"] = false;
            if (common.frequency_penalty != 0.0) json["frequency_penalty"] = common.frequency_penalty;
            if (common.presence_penalty != 0.0) json["presence_penalty"] = common.presence_penalty;
            if (common.seed != -1) json["seed"] = common.seed;
            return json;
        }
        nlohmann::json json{ nlohmann::json::object() };
        json.update(nlohmann::json(common));
        json.update(nlohmann::json(chat_completions));

        json["max_tokens"] = get_max_tokens();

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

    std::string tg_parameters::parse_response_for_chat_completions(const std::string& response) const
    {
        const nlohmann::json response_json{ nlohmann::json::parse(response) };
        return response_json.at("choices").at(0).at("message").at("content").get<std::string>();
    }

    nlohmann::json kc_parameters::get_request_for_completions(std::string_view prompt, int max_tokens) const
    {
        if (ollama_compatible)
        {
            nlohmann::json json{ nlohmann::json::object() };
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
            return json;
        }
        nlohmann::json json{ nlohmann::json::object() };
        json.update(nlohmann::json(common));
        json.update(nlohmann::json(completions));

        json["max_length"] = max_tokens;
        json["prompt"] = prompt;

        if (common.sampler_seed != -1)
        {
            json["sampler_seed"] = common.sampler_seed;
        }

        return json;
    }

    std::string kc_parameters::parse_response_for_completions(const std::string& response) const
    {
        const nlohmann::json response_json{ nlohmann::json::parse(response) };
        if (ollama_compatible) return response_json.at("response").get<std::string>();
        return response_json.at("results").at(0).at("text").get<std::string>();
    }

    nlohmann::json kc_parameters::get_request_for_token_count(std::string_view prompt) const
    {
        if (ollama_compatible)
        {
            return get_request_for_completions(prompt, 0);
        }
        nlohmann::json json{ nlohmann::json::object() };
        json["prompt"] = prompt;
        return json;
    }

    int kc_parameters::parse_response_for_token_count(const std::string& response) const
    {
        const nlohmann::json response_json{ nlohmann::json::parse(response) };
        if (ollama_compatible) return response_json.at("prompt_eval_count").get<int>();
        return response_json.at("value").get<int>();
    }

    nlohmann::json kc_parameters::get_request_for_chat_completions(const nlohmann::json& messages) const
    {
        const nlohmann::json request_messages{ chat_completions.images.empty()
            ? messages : GetKcChatMessagesWithImages(messages, chat_completions.images, ollama_compatible) };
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
            return json;
        }
        nlohmann::json json{ nlohmann::json::object() };
        json.update(nlohmann::json(common));

        //json["max_length"] = max_tokens;
        json["max_tokens"] = get_max_tokens();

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

    std::string kc_parameters::parse_response_for_chat_completions(const std::string& response) const
    {
        const nlohmann::json response_json{ nlohmann::json::parse(response) };
        if (ollama_compatible) return response_json.at("message").at("content").get<std::string>();
        return response_json.at("choices").at(0).at("message").at("content").get<std::string>();
    }

    int send_token_count_request(const config& cfg, std::string_view prompt)
    {
        const std::string_view host{ cfg.llm.host };
        const std::string_view port{ cfg.llm.port };
        const std::string_view target{ cfg.llm.token_count_target };

        tcp tcp;
        tcp.expires_after(std::chrono::seconds{ cfg.timeout_connect }).connect(host, port);

        const std::string request_body{ cfg.llm.backend->get_request_for_token_count(prompt).dump() };
        HERMIT_LOG(trace) << "Send JSON\n```\n" << request_body << "\n```";

        tcp::request_type request{ tcp::make_post_json_request(host, target, request_body) };
        if (!cfg.llm.api_key.empty()) request.set(boost::beast::http::field::authorization, "Bearer " + cfg.llm.api_key);
        request.prepare_payload();

        const tcp::response_type response{ tcp.expires_after(std::chrono::seconds{ cfg.timeout_request }).request(request) };
        HERMIT_LOG(trace) << "Recieve JSON\n```\n" << response.body() << "\n```";

        return cfg.llm.backend->parse_response_for_token_count(response.body());
    }

    int llm::send_token_count_request(const config& cfg, std::string_view prompt, const tcp::request_executor& executor)
    {
        const std::string_view host{ cfg.llm.host };
        const std::string_view port{ cfg.llm.port };
        const std::string_view target{ cfg.llm.token_count_target };
        const std::string body{ cfg.llm.backend->get_request_for_token_count(prompt).dump() };
        tcp::request_type request{ tcp::make_post_json_request(host, target, body) };
        if (!cfg.llm.api_key.empty()) request.set(boost::beast::http::field::authorization, "Bearer " + cfg.llm.api_key);
        request.prepare_payload();
        const tcp::response_type response{ executor(host, port, request) };
        tcp::ensure_success(response);
        return cfg.llm.backend->parse_response_for_token_count(response.body());
    }

    int llm::send_token_count_request(const config& cfg, std::string_view prompt, const public_api::http_executor& executor)
    {
        public_api::http_transport_options options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;
        const std::string body{ cfg.llm.backend->get_request_for_token_count(prompt).dump() };
        public_api::http_request_data request{ public_api::make_http_request_data(
            cfg.llm.host, cfg.llm.port, cfg.llm.token_count_target, body, std::move(options)) };
        request.method = public_api::http_method::post;
        request.content_type = "application/json";
        const public_api::http_response_data response{ executor(request) };
        public_api::ensure_success(response);
        return cfg.llm.backend->parse_response_for_token_count(response.body);
    }

} // namespace Hermit
