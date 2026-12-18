#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>
#include <nlohmann/json.hpp>

#include "command_line.hpp"
#include "config.hpp"
#include "json_object_keys_internal.hpp"
#include "text_backend_catalog.hpp"

namespace hermit::command_line::text_generation
{
    bool IsOpenAiCompatibleTextBackend(std::string_view backend_name)
    {
        return FindTextBackend(backend_name) != nullptr;
    }

    bool IsIsoCalendarDate(std::string_view value)
    {
        if (value.size() != 10 || value[4] != '-' || value[7] != '-') return false;
        int year{};
        unsigned int month{};
        unsigned int day{};
        for (std::size_t index{}; index < value.size(); ++index)
        {
            if (index == 4 || index == 7) continue;
            const char character{ value[index] };
            if (character < '0' || character > '9') return false;
            const unsigned int digit{ static_cast<unsigned int>(character - '0') };
            if (index < 4) year = year * 10 + static_cast<int>(digit);
            else if (index < 7) month = month * 10 + digit;
            else day = day * 10 + digit;
        }
        if (year < 1) return false;
        return std::chrono::year_month_day{ std::chrono::year{ year }, std::chrono::month{ month },
            std::chrono::day{ day } }.ok();
    }

    static std::string GetOpenAiCompatibleTextPort(std::string_view backend_name)
    {
        const auto* backend{ FindTextBackend(backend_name) };
        return backend ? std::string{ backend->default_port } : std::string{};
    }

    static bool IsOpenAiCompatibleTextRoute(std::string_view command, std::string_view backend_name, std::string_view path)
    {
        const std::string versioned_path{ command == "completions" ? "/v1/completions" : "/v1/chat/completions" };
        if (path == versioned_path) return true;
        if (command == "completions" && backend_name == "koboldcpp"
            && (path == "/v1/completion" || path == "/completions")) return true;
        if (backend_name == "llama-cpp"
            && path == (command == "completions" ? "/completions" : "/chat/completions")) return true;
        if (command == "chat-completions" && backend_name == "koboldcpp" && path == "/chat/completions") return true;
        return backend_name == "lm-studio"
            && path == (command == "completions" ? "/api/v0/completions" : "/api/v0/chat/completions");
    }

    ParseResult ApplyNativeGenerationOptions(
        Config& cfg, const boost::program_options::variables_map& vm, std::string_view backend_name)
    {
        const auto is_explicit = [&vm](const char* name)
        {
            const auto option{ vm.find(name) };
            return option != vm.end() && !option->second.defaulted();
        };
        const bool has_model{ is_explicit("model") };
        const bool has_max_tokens{ is_explicit("max-tokens") };
        const bool has_temperature{ is_explicit("temperature") };
        const bool has_top_p{ is_explicit("top-p") };
        const bool has_frequency_penalty{ is_explicit("frequency-penalty") };
        const bool has_presence_penalty{ is_explicit("presence-penalty") };
        const auto stop_sequence_option{ vm.find("stop-sequence") };
        const bool has_stop_sequences{ stop_sequence_option != vm.end() && !stop_sequence_option->second.defaulted() };
        if (!has_model && !has_max_tokens && !has_temperature && !has_top_p && !has_frequency_penalty
            && !has_presence_penalty && !has_stop_sequences)
            return ParseResult::kSuccess;

        using Json = nlohmann::json;
        Json body;
        try { body = hermit::internal::ParseJsonWithUniqueKeys(cfg.llm.api_options); }
        catch (const nlohmann::json::exception&)
        {
            boost::nowide::cerr << "native generation create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        catch (const std::invalid_argument&)
        {
            boost::nowide::cerr << "native generation create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (!body.is_object())
        {
            boost::nowide::cerr << "native generation create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (has_model) body["model"] = cfg.llm.model;
        if (backend_name == "lm-studio")
        {
            if (has_max_tokens) body["max_output_tokens"] = *cfg.text_generation.max_tokens;
            if (has_temperature) body["temperature"] = *cfg.text_generation.temperature;
            if (has_top_p) body["top_p"] = *cfg.text_generation.top_p;
        }
        else if (has_max_tokens || has_temperature || has_top_p || has_frequency_penalty
            || has_presence_penalty || has_stop_sequences)
        {
            if (!body.contains("options")) body["options"] = Json::object();
            if (!body["options"].is_object())
            {
                boost::nowide::cerr << "Ollama native generation request の options は JSON object で指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (has_max_tokens) body["options"]["num_predict"] = *cfg.text_generation.max_tokens;
            if (has_temperature) body["options"]["temperature"] = *cfg.text_generation.temperature;
            if (has_top_p) body["options"]["top_p"] = *cfg.text_generation.top_p;
            if (has_frequency_penalty) body["options"]["frequency_penalty"] = *cfg.text_generation.frequency_penalty;
            if (has_presence_penalty) body["options"]["presence_penalty"] = *cfg.text_generation.presence_penalty;
            if (has_stop_sequences)
                body["options"]["stop"] = stop_sequence_option->second.as<std::vector<std::string>>();
        }
        cfg.llm.api_options = body.dump();
        return ParseResult::kSuccess;
    }
    ParseResult ConfigureOpenAiCompatibleTextCreate(
        std::string_view command, std::string_view backend_name, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const std::string command_name{ command };
        using Json = nlohmann::json;
        Json body;
        try { body = hermit::internal::ParseJsonWithUniqueKeys(cfg.llm.api_options); }
        catch (const nlohmann::json::exception&)
        {
            boost::nowide::cerr << command_name << " create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        catch (const std::invalid_argument&)
        {
            boost::nowide::cerr << command_name << " create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        const bool request_shape_valid{ command == "completions"
            ? body.is_object() && body.contains("prompt")
                && (body.at("prompt").is_string() || body.at("prompt").is_array())
            : body.is_object() && body.contains("messages") && body.at("messages").is_array()
                && !body.at("messages").empty() };
        if (!request_shape_valid || (body.contains("stream") && !body.at("stream").is_boolean()))
        {
            boost::nowide::cerr << (command == "completions"
                ? "completions create は string または array の prompt が必要です。stream は boolean で指定してください。\n"
                : "chat-completions create は空でない messages 配列が必要です。stream は boolean で指定してください。\n");
            return ParseResult::kProgramOptionsError;
        }
        if (command == "chat-completions" && backend_name == "vllm"
            && body.contains("max_tokens") && body.contains("max_completion_tokens"))
        {
            const auto limit = vm.find("max-tokens");
            if (limit == vm.end() || limit->second.defaulted())
            {
                boost::nowide::cerr << "vLLM chat-completions create の max_tokens と max_completion_tokens は併用できません。\n";
                return ParseResult::kProgramOptionsError;
            }
        }
        bool has_generation_override{};
        if (const auto option = vm.find("model"); option != vm.end() && !option->second.defaulted())
        {
            body["model"] = cfg.llm.model;
            has_generation_override = true;
        }
        if (const auto option = vm.find("max-tokens"); option != vm.end() && !option->second.defaulted())
        {
            const bool uses_openai_chat_token_limit{ command == "chat-completions" && backend_name == "vllm" };
            const char* token_limit_field = uses_openai_chat_token_limit ? "max_completion_tokens" : "max_tokens";
            if (uses_openai_chat_token_limit) body.erase("max_tokens");
            body[token_limit_field] = *cfg.text_generation.max_tokens;
            has_generation_override = true;
        }
        if (const auto option = vm.find("temperature"); option != vm.end() && !option->second.defaulted())
        {
            body["temperature"] = *cfg.text_generation.temperature;
            has_generation_override = true;
        }
        if (const auto option = vm.find("top-p"); option != vm.end() && !option->second.defaulted())
        {
            body["top_p"] = *cfg.text_generation.top_p;
            has_generation_override = true;
        }
        if (const auto option = vm.find("seed"); option != vm.end() && !option->second.defaulted())
        {
            body["seed"] = *cfg.text_generation.seed;
            has_generation_override = true;
        }
        if (const auto option = vm.find("presence-penalty"); option != vm.end() && !option->second.defaulted())
        {
            body["presence_penalty"] = *cfg.text_generation.presence_penalty;
            has_generation_override = true;
        }
        if (const auto option = vm.find("frequency-penalty"); option != vm.end() && !option->second.defaulted())
        {
            body["frequency_penalty"] = *cfg.text_generation.frequency_penalty;
            has_generation_override = true;
        }
        if (const auto option = vm.find("stop-sequence"); option != vm.end() && !option->second.defaulted())
        {
            const auto stop_sequences{ option->second.as<std::vector<std::string>>() };
            if (stop_sequences.size() > 4)
            {
                boost::nowide::cerr << "OpenAI-compatible completions/chat-completions の --stop-sequence は最大4件です。\n";
                return ParseResult::kProgramOptionsError;
            }
            body["stop"] = stop_sequences;
            has_generation_override = true;
        }
        if (has_generation_override) cfg.llm.api_options = body.dump();
        if (cfg.llm.api_path == "/")
        {
            cfg.llm.api_path = command == "completions" ? "/v1/completions" : "/v1/chat/completions";
        }
        if (!IsOpenAiCompatibleTextRoute(command, backend_name, cfg.llm.api_path))
        {
            boost::nowide::cerr << command_name << " create の --http-path は選択 backend の対応 route を指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        cfg.llm.backend_name = backend_name;
        cfg.backend_connection.port = vm.at("backend-port").defaulted()
            ? GetOpenAiCompatibleTextPort(backend_name) : cfg.backend_connection.port;
        cfg.llm.api_method = "POST";
        cfg.llm.api_content_type = "application/json";
        cfg.command_mode = body.value("stream", false) ? CommandMode::kStreamLlmApi : CommandMode::kRequestLlmApi;
        return ParseResult::kSuccess;
    }

    ParseResult ApplyResponsesGenerationOptions(
        std::string_view backend_name, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const auto was_explicit = [&vm](const char* name)
        {
            const auto option = vm.find(name);
            return option != vm.end() && !option->second.defaulted();
        };
        if (!was_explicit("model") && !was_explicit("max-tokens") && !was_explicit("temperature") && !was_explicit("top-p"))
        {
            return ParseResult::kSuccess;
        }

        nlohmann::json body;
        try { body = hermit::internal::ParseJsonWithUniqueKeys(cfg.llm.api_options); }
        catch (const nlohmann::json::exception&)
        {
            boost::nowide::cerr << "responses create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        catch (const std::invalid_argument&)
        {
            boost::nowide::cerr << "responses create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (!body.is_object())
        {
            boost::nowide::cerr << "responses create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (was_explicit("model")) body["model"] = cfg.llm.model;
        if (was_explicit("max-tokens"))
        {
            const char* field = backend_name == "koboldcpp" ? "max_tokens" : "max_output_tokens";
            body[field] = *cfg.text_generation.max_tokens;
        }
        if (was_explicit("temperature")) body["temperature"] = *cfg.text_generation.temperature;
        if (was_explicit("top-p")) body["top_p"] = *cfg.text_generation.top_p;
        cfg.llm.api_options = body.dump();
        return ParseResult::kSuccess;
    }

    ParseResult ApplyAnthropicMessagesOptions(
        Config& cfg, const boost::program_options::variables_map& vm)
    {
        const auto model_option{ vm.find("model") };
        const auto max_tokens_option{ vm.find("max-tokens") };
        const auto stop_sequence_option{ vm.find("stop-sequence") };
        const bool has_model{ model_option != vm.end() && !model_option->second.defaulted() };
        const bool has_max_tokens{ max_tokens_option != vm.end() && !max_tokens_option->second.defaulted() };
        const bool has_stop_sequences{ stop_sequence_option != vm.end() && !stop_sequence_option->second.defaulted() };
        if (!has_model && !has_max_tokens && !has_stop_sequences) return ParseResult::kSuccess;
        nlohmann::json body;
        try { body = hermit::internal::ParseJsonWithUniqueKeys(cfg.llm.api_options); }
        catch (const nlohmann::json::exception&)
        {
            boost::nowide::cerr << "messages create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        catch (const std::invalid_argument&)
        {
            boost::nowide::cerr << "messages create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (!body.is_object())
        {
            boost::nowide::cerr << "messages create の --request-json は JSON object で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (has_model) body["model"] = cfg.llm.model;
        if (has_max_tokens) body["max_tokens"] = *cfg.text_generation.max_tokens;
        if (has_stop_sequences)
            body["stop_sequences"] = stop_sequence_option->second.as<std::vector<std::string>>();
        cfg.llm.api_options = body.dump();
        return ParseResult::kSuccess;
    }
}
