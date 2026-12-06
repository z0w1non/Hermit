#include "command_line_models_internal.hpp"

#include <string>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options/variables_map.hpp>

#include "config.hpp"

namespace hermit::command_line::internal
{
    ParseResult ConfigureKcServerFeatureCommand(std::string_view command, std::string_view action_value, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const auto backend_iterator{ vm.find("backend") };
        if (backend_iterator == vm.end() || backend_iterator->second.as<std::string>() != "koboldcpp")
        {
            boost::nowide::cerr << command << " 操作には --backend koboldcpp が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        const std::string action{ action_value };
        std::string path;
        bool requires_json{};
        if (command == "shared-story")
        {
            if (action == "status") path = "/api/extra/multiplayer/status";
            else if (action == "get") path = "/api/extra/multiplayer/getstory";
            else if (action == "set") { path = "/api/extra/multiplayer/setstory"; requires_json = true; }
            else
            {
                boost::nowide::cerr << "shared-story は status、get、set に対応します。\n";
                return ParseResult::kProgramOptionsError;
            }
        }
        else
        {
            if (action == "list") path = "/api/extra/data/list";
            else if (action == "load") { path = "/api/extra/data/load"; requires_json = true; }
            else if (action == "save") { path = "/api/extra/data/save"; requires_json = true; }
            else
            {
                boost::nowide::cerr << "server-saves は list、load、save に対応します。\n";
                return ParseResult::kProgramOptionsError;
            }
        }
        const bool allows_optional_json{ command == "shared-story" && action == "status" };
        if ((requires_json && cfg.llm.api_options.empty())
            || (!requires_json && !allows_optional_json && !cfg.llm.api_options.empty()) || !cfg.llm.api_body_file.empty()
            || !cfg.llm.api_content_type.empty() || !cfg.http_headers.empty())
        {
            boost::nowide::cerr << "この操作の --request-json の有無が正しくありません。または適用外の request option があります。\n";
            return ParseResult::kProgramOptionsError;
        }
        cfg.llm.backend_name = "koboldcpp";
        cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = path;
        cfg.llm.api_content_type = "application/json";
        cfg.llm.model_action = std::string{ command } + "-" + action;
        cfg.command_mode = CommandMode::kManageKcServerFeature;
        return ParseResult::kSuccess;
    }

    ParseResult ConfigureKcAdminStateCommand(std::string_view action_value, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const std::string action{ action_value };
        const auto backend_iterator{ vm.find("backend") };
        if (backend_iterator == vm.end() || backend_iterator->second.as<std::string>() != "koboldcpp")
        {
            boost::nowide::cerr << "admin-state 操作には --backend koboldcpp が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action != "check" && action != "save" && action != "load" && action != "clear")
        {
            boost::nowide::cerr << "admin-state は check、save、load、clear に対応します。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (cfg.backend_connection.api_key.empty())
        {
            boost::nowide::cerr << "admin-state には KoboldCpp Admin password を --api-key で指定してください。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
        {
            boost::nowide::cerr << "admin-state の HTTP method、path、Content-Type、request body file は固定です。\n";
            return ParseResult::kProgramOptionsError;
        }
        const bool requires_slot{ action == "save" || action == "load" };
        if (requires_slot == cfg.llm.api_options.empty())
        {
            boost::nowide::cerr << (requires_slot ? "admin-state save/load には --request-json '{\"slot\":0}' が必要です。\n"
                : "admin-state check/clear では --request-json を指定できません。\n");
            return ParseResult::kProgramOptionsError;
        }
        cfg.llm.backend_name = "koboldcpp";
        cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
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
        if (action == "list" && cfg.llm.backend_name == "koboldcpp")
        {
            const auto api_key_option{ vm.find("api-key") };
            const auto models_target_option{ vm.find("models-target") };
            const bool has_explicit_api_key{ api_key_option != vm.end() && !api_key_option->second.defaulted() };
            const std::string requested_target{ models_target_option == vm.end()
                ? std::string{} : models_target_option->second.as<std::string>() };
            if (has_explicit_api_key && (requested_target.empty() || requested_target == "/api/tags"
                || requested_target.starts_with("/api/tags?")))
            {
                boost::nowide::cerr << "KoboldCpp models list の公開 /api/tags では --api-key を使用できません。認証付きの独自 route を --models-target で指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
        }
        if (action == "admin-list" && cfg.llm.backend_name == "koboldcpp")
        {
            if (cfg.backend_connection.api_key.empty())
            {
                boost::nowide::cerr << "models admin-list には KoboldCpp Admin password を --api-key で指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kListKcAdminOptions;
        }
        else if (action == "reload-config" && cfg.llm.backend_name == "koboldcpp")
        {
            if (cfg.kc.config_filename.empty())
            {
                boost::nowide::cerr << "models reload-config には --koboldcpp-config-filename が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kReloadKcConfig;
        }
        else if (action == "editor-list" && cfg.llm.backend_name == "style-bert-vits2")
        {
            if ((cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/models_info")
                || cfg.llm.api_method != "GET" || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty())
            {
                boost::nowide::cerr << "models editor-list は GET /api/models_info 専用です。API method、path、request body は変更できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
            cfg.llm.api_method = "GET";
            cfg.llm.api_path = "/api/models_info";
            cfg.command_mode = CommandMode::kRequestLlmApi;
        }
        else if ((action == "info" || action == "model" || action == "max-length"
            || action == "max-context-length" || action == "soft-prompt" || action == "soft-prompts-list"
            || action == "version" || action == "true-max-context-length" || action == "performance" || action == "preloadstory")
            && cfg.llm.backend_name == "koboldcpp")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kGetKcInfo;
        }
        else if (action == "info" && cfg.llm.backend_name == "text-generation-webui")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kGetTgModelInfo;
        }
        else if (action == "list" && cfg.llm.backend_name == "text-generation-webui")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
            if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/v1/internal/model/list";
            cfg.command_mode = CommandMode::kListModels;
        }
        else if (action == "openai-list" && (cfg.llm.backend_name == "text-generation-webui" || cfg.llm.backend_name == "koboldcpp"
            || cfg.llm.backend_name == "lm-studio" || cfg.llm.backend_name == "ollama"))
        {
            const std::string default_port{ cfg.llm.backend_name == "text-generation-webui" ? "5000"
                : cfg.llm.backend_name == "koboldcpp" ? "5001"
                : cfg.llm.backend_name == "lm-studio" ? "1234" : "11434" };
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? default_port : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kListOpenAiModels;
        }
        else if (action == "openai-show" && (cfg.llm.backend_name == "text-generation-webui" || cfg.llm.backend_name == "ollama"))
        {
            if (cfg.llm.model.empty())
            {
                boost::nowide::cerr << "models openai-show には --model が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const std::string default_port{ cfg.llm.backend_name == "text-generation-webui" ? "5000" : "11434" };
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? default_port : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kGetOpenAiModel;
        }
        else if (action == "list" && cfg.llm.backend_name == "lm-studio")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "1234" : cfg.backend_connection.port;
            if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/api/v1/models";
            cfg.command_mode = CommandMode::kListModels;
        }
        else if (action == "show" && cfg.llm.backend_name == "lm-studio")
        {
            if (cfg.llm.model.empty())
            {
                boost::nowide::cerr << "models show には --model が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "1234" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kShowModel;
        }
        else if (action == "list" && cfg.llm.backend_name == "llama-cpp")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/v1/models";
            cfg.command_mode = CommandMode::kListModels;
        }
        else if (cfg.llm.backend_name == "llama-cpp" && (action == "load" || action == "unload"))
        {
            if (cfg.llm.model.empty() || !cfg.llm.model_action_options.empty())
            {
                boost::nowide::cerr << "llama.cpp router の models " << action
                    << " には --model が必要で、--model-action-json は使用できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kManageLlamaCppModel;
        }
        else if (cfg.llm.backend_name == "llama-cpp" && action == "download")
        {
            if (cfg.llm.model_action_options.empty() || !cfg.llm.model.empty())
            {
                boost::nowide::cerr << "llama.cpp models download には --model-action-json が必要で、--model は使用できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kDownloadLlamaCppModel;
        }
        else if (cfg.llm.backend_name == "llama-cpp" && action == "delete")
        {
            if (cfg.llm.model.empty())
            {
                boost::nowide::cerr << "llama.cpp models delete には --model が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kDeleteLlamaCppModel;
        }
        else if (action == "list" && cfg.llm.backend_name == "vllm")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
            if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/v1/models";
            cfg.command_mode = CommandMode::kListModels;
        }
        else if ((cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "koboldcpp") && action == "list")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? (cfg.llm.backend_name == "koboldcpp" ? "5001" : "11434") : cfg.backend_connection.port;
            if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/api/tags";
            cfg.command_mode = CommandMode::kListModels;
        }
        else if ((cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "koboldcpp") && action == "show")
        {
            if (cfg.llm.model.empty())
            {
                boost::nowide::cerr << "models show には --model が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? (cfg.llm.backend_name == "koboldcpp" ? "5001" : "11434") : cfg.backend_connection.port;
            if (cfg.ollama.model_info_target.empty()) cfg.ollama.model_info_target = "/api/show";
            cfg.command_mode = CommandMode::kShowModel;
        }
        else if ((cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "koboldcpp") && action == "running")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? (cfg.llm.backend_name == "koboldcpp" ? "5001" : "11434") : cfg.backend_connection.port;
            if (cfg.ollama.running_models_target.empty()) cfg.ollama.running_models_target = "/api/ps";
            cfg.command_mode = CommandMode::kListRunningModels;
        }
        else if (cfg.llm.backend_name == "ollama" && action == "version")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "11434" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kGetOllamaVersion;
        }
        else if (cfg.llm.backend_name == "koboldcpp" && action == "ollama-version")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kGetOllamaVersion;
        }
        else if (cfg.llm.backend_name == "ollama" && action == "recommendations")
        {
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "11434" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kListOllamaModelRecommendations;
        }
        else if (cfg.llm.backend_name == "ollama" && (action == "create" || action == "copy" || action == "delete"
            || action == "pull" || action == "push"))
        {
            if (cfg.llm.model_action_options.empty())
            {
                boost::nowide::cerr << "models " << action << " には --model-action-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? (cfg.llm.backend_name == "koboldcpp" ? "5001" : "11434") : cfg.backend_connection.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kManageOllamaModel;
        }
        else if (cfg.llm.backend_name == "text-generation-webui" && (action == "load" || action == "unload"))
        {
            if (action == "load" && cfg.llm.model_action_options.empty())
            {
                boost::nowide::cerr << "models load には --model-action-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "unload" && !cfg.llm.model_action_options.empty())
            {
                boost::nowide::cerr << "models unload では --model-action-json を指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
            cfg.llm.model_action = action;
            cfg.command_mode = CommandMode::kManageTgModel;
        }
        else if (cfg.llm.backend_name == "lm-studio" && (action == "load" || action == "unload"
            || action == "download" || action == "download-status"))
        {
            if (cfg.llm.model_action_options.empty())
            {
                boost::nowide::cerr << "models " << action << " には --model-action-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "1234" : cfg.backend_connection.port;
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
