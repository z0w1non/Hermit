#include <optional>
#include <string>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options/variables_map.hpp>

#include "command_line_backend_management_internal.hpp"
#include "config.hpp"

namespace hermit::command_line::internal
{
    std::optional<ParseResult> ConfigureBackendManagementCommand(const std::string& command,
        const std::string& action, Config& cfg, const boost::program_options::variables_map& vm)
    {
        if (command == "health")
        {
            const auto backend_option{ vm.find("backend") };
            if ((action == "check" || action == "ready") && backend_option != vm.end()
                && backend_option->second.as<std::string>() == "vllm")
            {
                cfg.llm.backend_name = "vllm";
                cfg.llm.model_action = action;
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCheckVllmHealth;
            }
            else if (action == "check" && backend_option != vm.end()
                && backend_option->second.as<std::string>() == "llama-cpp")
            {
                if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/health" && cfg.llm.api_path != "/v1/health")
                {
                    boost::nowide::cerr << "health check --backend llama-cpp の --http-path は /health または /v1/health です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                if (cfg.llm.api_path == "/") cfg.llm.api_path = "/health";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCheckLlamaCppHealth;
            }
            else if (action == "check" && backend_option != vm.end()
                && backend_option->second.as<std::string>() == "ollama")
            {
                if (cfg.llm.api_method != "GET" && cfg.llm.api_method != "HEAD")
                {
                    boost::nowide::cerr << "health check --backend ollama の --http-method は GET または HEAD です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "ollama";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "11434" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCheckOllamaHealth;
            }
            else if (action == "check" && backend_option != vm.end()
                && backend_option->second.as<std::string>() == "koboldcpp")
            {
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCheckKcHealth;
            }
            else
            {
                if (action != "check" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "text-generation-webui")
                {
                    boost::nowide::cerr << "health check --backend text-generation-webui|llama-cpp|ollama|koboldcpp または health <check|ready> --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "text-generation-webui";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCheckTgHealth;
            }
            return ParseResult::kSuccess;
        }
        else if (command == "loras")
        {
            const auto backend_option{ vm.find("backend") };
            if (backend_option == vm.end() || (action != "list" && action != "load" && action != "unload" && action != "set"
                && action != "sagemaker-load" && action != "sagemaker-unload"))
            {
                boost::nowide::cerr << "loras <list|load|unload|set|sagemaker-load|sagemaker-unload> には対応する --backend が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const std::string backend{ backend_option->second.as<std::string>() };
            if (backend != "text-generation-webui" && backend != "vllm" && backend != "llama-cpp" && backend != "koboldcpp")
            {
                boost::nowide::cerr << "loras は --backend text-generation-webui、vllm、または llama-cpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const bool supported_action{ backend == "llama-cpp" || backend == "koboldcpp" ? action == "list" || (backend == "llama-cpp" && action == "set")
                : backend == "vllm" ? action == "list" || action == "load" || action == "unload"
                    || action == "sagemaker-load" || action == "sagemaker-unload"
                : action == "list" || action == "load" || action == "unload" };
            if (!supported_action)
            {
                boost::nowide::cerr << (backend == "llama-cpp" ? "llama-cpp の loras は list または set です。\n"
                    : "この backend の loras 操作は list、load、unload です。\n");
                return ParseResult::kProgramOptionsError;
            }
            const bool requires_model_action_options{ backend == "text-generation-webui" ? action == "load"
                : backend == "vllm" && action != "list" };
            const bool requires_api_options{ backend == "llama-cpp" && action == "set" };
            if (requires_model_action_options != !cfg.llm.model_action_options.empty()
                || requires_api_options != !cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << (requires_model_action_options ? "loras のこの操作には --model-action-json が必要です。\n"
                    : requires_api_options ? "llama-cpp loras set には --request-json が必要です。\n"
                    : "loras のこの操作では JSON options を指定できません。\n");
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = backend;
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? (backend == "text-generation-webui" ? "5000" : backend == "vllm" ? "8000" : backend == "koboldcpp" ? "5001" : "9931") : cfg.backend_connection.port;
            cfg.llm.model_action = action;
            cfg.command_mode = backend == "text-generation-webui"
                ? action == "list" ? CommandMode::kListTgLoras : CommandMode::kManageTgLoras
                : backend == "vllm" ? action == "list" ? CommandMode::kListVllmLoras : CommandMode::kManageVllmLora
                : backend == "koboldcpp" ? CommandMode::kListKcImageLoras
                : action == "list" ? CommandMode::kListLlamaCppLoras : CommandMode::kSetLlamaCppLoras;
            return ParseResult::kSuccess;
        }

        return std::nullopt;
    }
}