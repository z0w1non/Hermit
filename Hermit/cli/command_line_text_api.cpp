#include <optional>
#include <string>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options/variables_map.hpp>

#include "command_line_text_api_internal.hpp"
#include "command_line_api_options_internal.hpp"
#include "command_line_text_generation_internal.hpp"
#include "config.hpp"

namespace hermit::command_line::internal
{
    std::optional<ParseResult> ConfigureTextApiCommand(const std::string& command,
        const std::string& action, Config& cfg, const boost::program_options::variables_map& vm)
    {
        if (command == "native-chat")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || (backend_option->second.as<std::string>() != "lm-studio"
                    && backend_option->second.as<std::string>() != "ollama"
                    && backend_option->second.as<std::string>() != "koboldcpp"))
            {
                boost::nowide::cerr << "native-chat create は --backend lm-studio、ollama、または koboldcpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "native-chat create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ text_generation::ApplyNativeGenerationOptions(cfg, vm, backend_option->second.as<std::string>()) };
            if (model_result != ParseResult::kSuccess) return model_result;
            const std::string backend_name{ backend_option->second.as<std::string>() };
            cfg.llm.backend_name = backend_name;
            cfg.backend_connection.port = vm.at("backend-port").defaulted()
                ? (backend_name == "ollama" ? "11434" : backend_name == "koboldcpp" ? "5001" : "1234") : cfg.backend_connection.port;
            cfg.command_mode = backend_name != "lm-studio"
                ? CommandMode::kCreateOllamaChat : CommandMode::kCreateLmStudioChat;
            return ParseResult::kSuccess;
        }
        else if (command == "native-generate")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || (backend_option->second.as<std::string>() != "ollama"
                    && backend_option->second.as<std::string>() != "koboldcpp"))
            {
                boost::nowide::cerr << "native-generate create は --backend ollama または koboldcpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "native-generate create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const std::string backend_name{ backend_option->second.as<std::string>() };
            const ParseResult model_result{ text_generation::ApplyNativeGenerationOptions(cfg, vm, "ollama") };
            if (model_result != ParseResult::kSuccess) return model_result;
            cfg.llm.backend_name = backend_name;
            cfg.backend_connection.port = vm.at("backend-port").defaulted()
                ? (backend_name == "ollama" ? "11434" : "5001") : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateOllamaGenerate;
            return ParseResult::kSuccess;
        }
        else if (command == "responses")
        {
            const auto backend_option{ vm.find("backend") };
            if (backend_option == vm.end()
                || (backend_option->second.as<std::string>() != "koboldcpp"
                    && backend_option->second.as<std::string>() != "lm-studio"
                    && backend_option->second.as<std::string>() != "llama-cpp"
                    && backend_option->second.as<std::string>() != "ollama"
                    && backend_option->second.as<std::string>() != "vllm"))
            {
                boost::nowide::cerr << "responses create には --backend koboldcpp、lm-studio、llama-cpp、vllm、または ollama が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const std::string backend_name{ backend_option->second.as<std::string>() };
            const bool create_response{ action == "create" };
            const bool compact_response{ action == "compact" && backend_name == "ollama" };
            const bool count_response_tokens{ action == "count-tokens" && backend_name == "llama-cpp" };
            const bool get_response{ action == "get" && backend_name == "vllm" };
            const bool cancel_response{ action == "cancel" && backend_name == "vllm" };
            if (!create_response && !compact_response && !count_response_tokens && !get_response && !cancel_response)
            {
                boost::nowide::cerr << "responses create は koboldcpp、lm-studio、llama-cpp、vllm、ollama に、compact は ollama に、count-tokens は llama-cpp に、get/cancel は vllm に対応します。\n";
                return ParseResult::kProgramOptionsError;
            }
            const bool valid_api_path{ cfg.llm.api_path == "/"
                || (compact_response && cfg.llm.api_path == "/v1/responses/compact")
                || (create_response && backend_name == "vllm" && cfg.llm.api_path == "/v1/responses")
                || ((backend_name == "llama-cpp" || backend_name == "koboldcpp") && create_response
                    ? cfg.llm.api_path == "/v1/responses" || cfg.llm.api_path == "/responses"
                    : backend_name == "llama-cpp" && (cfg.llm.api_path == "/v1/responses/input_tokens"
                        || cfg.llm.api_path == "/responses/input_tokens")) };
            if (!valid_api_path)
            {
                boost::nowide::cerr << "responses create の --http-path は /v1/responses または対応する /responses alias です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "responses 操作には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (create_response)
            {
                const ParseResult result{ text_generation::ApplyResponsesGenerationOptions(backend_name, cfg, vm) };
                if (result != ParseResult::kSuccess) return result;
            }
            cfg.llm.backend_name = backend_name;
            const bool is_ollama{ cfg.llm.backend_name == "ollama" };
            const bool is_llama_cpp{ cfg.llm.backend_name == "llama-cpp" };
            const std::string default_port{ is_ollama ? "11434" : is_llama_cpp ? "9931"
                : backend_name == "koboldcpp" ? "5001" : backend_name == "vllm" ? "8000" : "1234" };
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? default_port : cfg.backend_connection.port;
            cfg.command_mode = compact_response ? CommandMode::kCompactOllamaResponse
                : count_response_tokens ? CommandMode::kCountOpenAiResponseInputTokens
                : get_response ? CommandMode::kGetVllmResponse : cancel_response ? CommandMode::kCancelVllmResponse
                : is_ollama ? CommandMode::kCreateOllamaResponse : CommandMode::kCreateOpenAiResponse;
            return ParseResult::kSuccess;
        }
        else if (command == "completions")
        {
            const auto backend_option{ vm.find("backend") };
            if (backend_option == vm.end())
            {
                boost::nowide::cerr << "completions create には --backend が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const std::string backend_name{ backend_option->second.as<std::string>() };
            if (action != "create" || !text_generation::IsOpenAiCompatibleTextBackend(backend_name))
            {
                boost::nowide::cerr << "completions create は text-generation-webui、koboldcpp、lm-studio、llama-cpp、vllm、ollama に対応します。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "completions create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult result{ text_generation::ConfigureOpenAiCompatibleTextCreate(command, backend_name, cfg, vm) };
            if (result != ParseResult::kSuccess) return result;
            return ParseResult::kSuccess;
        }
        else if (command == "chat-completions")
        {
            const auto backend_option{ vm.find("backend") };
            if (backend_option == vm.end())
            {
                boost::nowide::cerr << "chat-completions 操作には --backend が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const std::string backend_name{ backend_option->second.as<std::string>() };
            const bool create_chat_completion{ action == "create" && text_generation::IsOpenAiCompatibleTextBackend(backend_name) };
            const bool count_chat_completion_tokens{ action == "count-tokens" && backend_name == "llama-cpp" };
            if (!create_chat_completion && !count_chat_completion_tokens)
            {
                boost::nowide::cerr << "chat-completions create は text-generation-webui、koboldcpp、lm-studio、llama-cpp、vllm、ollama に対応し、count-tokens は llama-cpp に対応します。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "chat-completions 操作には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (create_chat_completion)
            {
                const ParseResult result{ text_generation::ConfigureOpenAiCompatibleTextCreate(command, backend_name, cfg, vm) };
                if (result != ParseResult::kSuccess) return result;
            }
            else
            {
                if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/chat/completions/input_tokens"
                    && cfg.llm.api_path != "/chat/completions/input_tokens")
                {
                    boost::nowide::cerr << "chat-completions count-tokens の --http-path は /v1/chat/completions/input_tokens または /chat/completions/input_tokens です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_name;
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCountOpenAiChatCompletionInputTokens;
            }
            return ParseResult::kSuccess;
        }
        else if (command == "decisions")
        {
            const auto backend_option{ vm.find("backend") };
            const std::string backend_name{ backend_option == vm.end() ? "" : backend_option->second.as<std::string>() };
            if (action != "create" || (backend_name != "lm-studio" && backend_name != "vllm"))
            {
                boost::nowide::cerr << "decisions create は --backend lm-studio または vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "decisions create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, "decisions") };
            if (model_result != ParseResult::kSuccess) return model_result;
            cfg.llm.backend_name = backend_name;
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? (backend_name == "vllm" ? "8000" : "1234") : cfg.backend_connection.port;
            cfg.command_mode = backend_name == "vllm" ? CommandMode::kCreateVllmDecision : CommandMode::kCreateLmStudioDecision;
            return ParseResult::kSuccess;
        }
        else if (command == "messages")
        {
            const auto backend_option{ vm.find("backend") };
            if (backend_option == vm.end())
            {
                boost::nowide::cerr << "messages 操作には --backend が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const std::string backend_name{ backend_option->second.as<std::string>() };
            const bool create_messages{ action == "create"
                && (backend_name == "lm-studio" || backend_name == "text-generation-webui" || backend_name == "koboldcpp" || backend_name == "vllm"
                    || backend_name == "llama-cpp" || backend_name == "ollama") };
            const bool count_message_tokens{ action == "count-tokens" && (backend_name == "vllm" || backend_name == "llama-cpp") };
            if (!create_messages && !count_message_tokens)
            {
                boost::nowide::cerr << "messages create は text-generation-webui、koboldcpp、lm-studio、vllm、llama-cpp、ollama に対応し、count-tokens は vllm と llama-cpp に対応します。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "messages 操作には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (create_messages)
            {
                const ParseResult result{ text_generation::ApplyAnthropicMessagesOptions(cfg, vm) };
                if (result != ParseResult::kSuccess) return result;
            }
            cfg.llm.backend_name = backend_name;
            cfg.backend_connection.port = vm.at("backend-port").defaulted()
                ? (backend_name == "text-generation-webui" ? "5000" : backend_name == "koboldcpp" ? "5001" : backend_name == "lm-studio" ? "1234"
                    : backend_name == "llama-cpp" ? "9931" : backend_name == "ollama" ? "11434" : "8000") : cfg.backend_connection.port;
            cfg.command_mode = count_message_tokens
                ? CommandMode::kCountAnthropicMessageTokens : CommandMode::kCreateAnthropicMessages;
            return ParseResult::kSuccess;
        }
        else if (command == "systemone")
        {
            const auto backend_option{ vm.find("backend") };
            const std::string backend_name{ backend_option == vm.end() ? "" : backend_option->second.as<std::string>() };
            if (action != "create" || (backend_name != "lm-studio" && backend_name != "vllm" && backend_name != "ollama"))
            {
                boost::nowide::cerr << "systemone create は --backend lm-studio、vllm、ollama のいずれかが必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "systemone create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, "systemone") };
            if (model_result != ParseResult::kSuccess) return model_result;
            cfg.llm.backend_name = backend_name;
            cfg.backend_connection.port = vm.at("backend-port").defaulted()
                ? (backend_name == "vllm" ? "8000" : backend_name == "ollama" ? "11434" : "1234") : cfg.backend_connection.port;
            cfg.command_mode = backend_name == "vllm" ? CommandMode::kCreateVllmSystemOne
                : backend_name == "ollama" ? CommandMode::kCreateOllamaSystemOne : CommandMode::kCreateLmStudioSystemone;
            return ParseResult::kSuccess;
        }
        else if (command == "completion")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "llama-cpp")
            {
                boost::nowide::cerr << "completion create は --backend llama-cpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "completion create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/completion" && cfg.llm.api_path != "/completions")
            {
                boost::nowide::cerr << "completion create の --http-path は /completion または /completions です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateLlamaCppCompletion;
            return ParseResult::kSuccess;
        }
        else if (command == "slot-cache")
        {
            const auto backend_option{ vm.find("backend") };
            if ((action != "save" && action != "restore" && action != "erase") || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "llama-cpp")
            {
                boost::nowide::cerr << "slot-cache <save|restore|erase> は --backend llama-cpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llama_cpp.slot_id < 0)
            {
                boost::nowide::cerr << "slot-cache には --llama-cpp-slot-id が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if ((action == "save" || action == "restore") && cfg.llama_cpp.slot_cache_file.empty())
            {
                boost::nowide::cerr << "slot-cache save|restore には --llama-cpp-slot-cache-file が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "llama-cpp";
            cfg.llm.model_action = action;
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kManageLlamaCppSlot;
            return ParseResult::kSuccess;
        }
        else if (command == "infill")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "complete" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "llama-cpp")
            {
                boost::nowide::cerr << "infill complete は --backend llama-cpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "infill complete には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateLlamaCppInfill;
            return ParseResult::kSuccess;
        }
        return std::nullopt;
    }
}
