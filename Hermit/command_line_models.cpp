#include "command_line_models_internal.hpp"

#include <string>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options/variables_map.hpp>

#include "config.hpp"

namespace hermit::command_line::internal
{
    ParseResult ConfigureKcAdminStateCommand(std::string_view action_value, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const std::string action{ action_value };
        const auto backend_iterator{ vm.find("backend") };
        if (backend_iterator == vm.end() || backend_iterator->second.as<std::string>() != "kc")
        {
            boost::nowide::cerr << "admin-state 操作には --backend kc が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action != "check" && action != "save" && action != "load" && action != "clear")
        {
            boost::nowide::cerr << "admin-state は check、save、load、clear に対応します。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (cfg.llm.api_key.empty())
        {
            boost::nowide::cerr << "admin-state には KoboldCpp Admin password を --llm-api-key で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (!vm.at("llm-api-method").defaulted() || !vm.at("llm-api-path").defaulted()
            || !cfg.llm.api_body_file.empty() || !vm.at("llm-api-content-type").defaulted())
        {
            boost::nowide::cerr << "admin-state の HTTP method、path、Content-Type、request body file は固定です。\n";
            return ParseResult::kProgramOptionsError;
        }
        const bool requires_slot{ action == "save" || action == "load" };
        if (requires_slot == cfg.llm.api_options.empty())
        {
            boost::nowide::cerr << (requires_slot ? "admin-state save/load には --llm-api-options '{\"slot\":0}' が必要です。\n"
                : "admin-state check/clear では --llm-api-options を指定できません。\n");
            return ParseResult::kProgramOptionsError;
        }
        cfg.llm.backend_name = "kc";
        cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
        cfg.llm.model_action = action;
        cfg.command_mode = CommandMode::kManageKcAdminState;
        return ParseResult::kSuccess;
    }

    ParseResult ConfigureModelsCommand(std::string_view action_value, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const std::string action{ action_value };
        const auto backend_iterator{ vm.find("backend") };
        if (backend_iterator == vm.end())
        {
            boost::nowide::cerr << "models 操作には --backend が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        cfg.llm.backend_name = backend_iterator->second.as<std::string>();
        if (action == "admin-list" && cfg.llm.backend_name == "kc")
        {
            if (cfg.llm.api_key.empty())
            {
                boost::nowide::cerr << "models admin-list には KoboldCpp Admin password を --llm-api-key で指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
            cfg.command_mode = CommandMode::kListKcAdminOptions;
        }
        else if (action == "reload-config" && cfg.llm.backend_name == "kc")
        {
            if (cfg.llm.model.empty())
            {
                boost::nowide::cerr << "models reload-config には --llm-model が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
            cfg.command_mode = CommandMode::kReloadKcConfig;
        }
        else if (action == "editor-list" && cfg.llm.backend_name == "sb")
        {
            if ((cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/models_info")
                || cfg.llm.api_method != "GET" || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty())
            {
                boost::nowide::cerr << "models editor-list は GET /api/models_info 専用です。API method、path、request body は変更できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
            cfg.llm.api_method = "GET";
            cfg.llm.api_path = "/api/models_info";
            cfg.command_mode = CommandMode::kRequestLlmApi;
        }
        else if ((action == "info" || action == "model" || action == "max-length"
            || action == "max-context-length" || action == "soft-prompt" || action == "soft-prompts-list"
            || action == "version" || action == "true-max-context-length" || action == "performance" || action == "preloadstory")
            && cfg.llm.backend_name == "kc")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kGetKcInfo;
        }
        else if (action == "info" && cfg.llm.backend_name == "tg")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
            cfg.command_mode = CommandMode::kGetTgModelInfo;
        }
        else if (action == "list" && cfg.llm.backend_name == "tg")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
            if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/v1/internal/model/list";
            cfg.command_mode = CommandMode::kListModels;
        }
        else if (action == "openai-list" && (cfg.llm.backend_name == "tg" || cfg.llm.backend_name == "kc"
            || cfg.llm.backend_name == "lmstudio" || cfg.llm.backend_name == "ollama"))
        {
            const std::string default_port{ cfg.llm.backend_name == "tg" ? "5000"
                : cfg.llm.backend_name == "kc" ? "5001"
                : cfg.llm.backend_name == "lmstudio" ? "1234" : "11434" };
            cfg.llm.port = vm.at("llm-port").defaulted() ? default_port : cfg.llm.port;
            cfg.command_mode = CommandMode::kListOpenAiModels;
        }
        else if (action == "openai-show" && (cfg.llm.backend_name == "tg" || cfg.llm.backend_name == "ollama"))
        {
            if (cfg.llm.model.empty())
            {
                boost::nowide::cerr << "models openai-show には --llm-model が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const std::string default_port{ cfg.llm.backend_name == "tg" ? "5000" : "11434" };
            cfg.llm.port = vm.at("llm-port").defaulted() ? default_port : cfg.llm.port;
            cfg.command_mode = CommandMode::kGetOpenAiModel;
        }
        else if (action == "list" && cfg.llm.backend_name == "lmstudio")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? "1234" : cfg.llm.port;
            if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/api/v1/models";
            cfg.command_mode = CommandMode::kListModels;
        }
        else if (action == "show" && cfg.llm.backend_name == "lmstudio")
        {
            if (cfg.llm.model.empty())
            {
                boost::nowide::cerr << "models show には --llm-model が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? "1234" : cfg.llm.port;
            cfg.command_mode = CommandMode::kShowModel;
        }
        else if (action == "list" && cfg.llm.backend_name == "llama-cpp")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
            if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/v1/models";
            cfg.command_mode = CommandMode::kListModels;
        }
        else if (cfg.llm.backend_name == "llama-cpp" && (action == "load" || action == "unload"))
        {
            if (cfg.llm.model.empty() || !cfg.llm.model_action_options.empty())
            {
                boost::nowide::cerr << "llama.cpp router の models " << action
                    << " には --llm-model が必要で、--llm-model-action-options は使用できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kManageLlamaCppModel;
        }
        else if (cfg.llm.backend_name == "llama-cpp" && action == "download")
        {
            if (cfg.llm.model_action_options.empty() || !cfg.llm.model.empty())
            {
                boost::nowide::cerr << "llama.cpp models download には --llm-model-action-options が必要で、--llm-model は使用できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kDownloadLlamaCppModel;
        }
        else if (cfg.llm.backend_name == "llama-cpp" && action == "delete")
        {
            if (cfg.llm.model.empty())
            {
                boost::nowide::cerr << "llama.cpp models delete には --llm-model が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kDeleteLlamaCppModel;
        }
        else if (action == "list" && cfg.llm.backend_name == "vllm")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
            if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/v1/models";
            cfg.command_mode = CommandMode::kListModels;
        }
        else if ((cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "kc") && action == "list")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? (cfg.llm.backend_name == "kc" ? "5001" : "11434") : cfg.llm.port;
            if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/api/tags";
            cfg.command_mode = CommandMode::kListModels;
        }
        else if ((cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "kc") && action == "show")
        {
            if (cfg.llm.model.empty())
            {
                boost::nowide::cerr << "models show には --llm-model が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? (cfg.llm.backend_name == "kc" ? "5001" : "11434") : cfg.llm.port;
            if (cfg.llm.model_info_target.empty()) cfg.llm.model_info_target = "/api/show";
            cfg.command_mode = CommandMode::kShowModel;
        }
        else if ((cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "kc") && action == "running")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? (cfg.llm.backend_name == "kc" ? "5001" : "11434") : cfg.llm.port;
            if (cfg.llm.running_models_target.empty()) cfg.llm.running_models_target = "/api/ps";
            cfg.command_mode = CommandMode::kListRunningModels;
        }
        else if (cfg.llm.backend_name == "ollama" && action == "version")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
            cfg.command_mode = CommandMode::kGetOllamaVersion;
        }
        else if (cfg.llm.backend_name == "kc" && action == "ollama-version")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
            cfg.command_mode = CommandMode::kGetOllamaVersion;
        }
        else if (cfg.llm.backend_name == "ollama" && action == "recommendations")
        {
            cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
            cfg.command_mode = CommandMode::kListOllamaModelRecommendations;
        }
        else if (cfg.llm.backend_name == "ollama" && (action == "create" || action == "copy" || action == "delete"
            || action == "pull" || action == "push"))
        {
            if (cfg.llm.model_action_options.empty())
            {
                boost::nowide::cerr << "models " << action << " には --llm-model-action-options が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? (cfg.llm.backend_name == "kc" ? "5001" : "11434") : cfg.llm.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kManageOllamaModel;
        }
        else if (cfg.llm.backend_name == "tg" && (action == "load" || action == "unload"))
        {
            if (action == "load" && cfg.llm.model_action_options.empty())
            {
                boost::nowide::cerr << "models load には --llm-model-action-options が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "unload" && !cfg.llm.model_action_options.empty())
            {
                boost::nowide::cerr << "models unload では --llm-model-action-options を指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kManageTgModel;
        }
        else if (cfg.llm.backend_name == "lmstudio" && (action == "load" || action == "unload"
            || action == "download" || action == "download-status"))
        {
            if (cfg.llm.model_action_options.empty())
            {
                boost::nowide::cerr << "models " << action << " には --llm-model-action-options が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? "1234" : cfg.llm.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kManageLmStudioModel;
        }
        else
        {
            boost::nowide::cerr << "models " << action << " はこの backend に対応していません: " << cfg.llm.backend_name << '\n';
            return ParseResult::kProgramOptionsError;
        }

        return ParseResult::kSuccess;
    }
}
