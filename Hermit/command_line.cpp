#include <exception>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>
#include <boost/tokenizer.hpp>

#include "command_line.hpp"
#include "config.hpp"
#include "filesystem.hpp"
#include "log.hpp"
#include "string_utils.hpp"

namespace hermit
{
    namespace command_line
    {
        void ParseUserDefinedVariables(const std::vector<std::string>& user_defined_variables, Context& ctx)
        {
            for (const std::string& key_value_pair : user_defined_variables)
            {
                const std::size_t separator_position{ key_value_pair.find('=') };
                if (separator_position != std::string::npos)
                {
                    const std::string key{ key_value_pair.substr(0, separator_position) };
                    const std::string value{ key_value_pair.substr(separator_position + 1) };
                    if (!key.empty())
                    {
                        ctx.set(key, value);
                        HERMIT_LOG(info) << "Variable set " << key << " = " << value;
                    }
                }
                else
                {
                    HERMIT_LOG(warning) << "Invalid define format: " << key_value_pair << ". Expected key=value";
                }
            }
        }

        std::vector<std::string> SplitCommandLineArgs(std::string_view args)
        {
            using Separator = boost::escaped_list_separator<char>;
            using Tokenizer = boost::tokenizer<Separator, std::string_view::const_iterator, std::string>;

            const Separator separator{ '\0', ' ', '"' };
            const Tokenizer tokenizer{ args, separator };

            std::vector<std::string> result;
            for (const std::string& token : tokenizer)
            {
                if (!token.empty())
                {
                    result.push_back(token);
                }
            }
            return result;
        }

        void ParseCommandLine(const boost::program_options::options_description& options_description, int argc, char** argv, boost::program_options::variables_map& vm)
        {
            namespace po = boost::program_options;

            po::options_description hidden_options{ "" };
            hidden_options.add_options()
                ("command", po::value<std::string>())
                ("action", po::value<std::string>());

            po::options_description all_options{ "Hermit command line" };
            all_options.add(options_description).add(hidden_options);

            po::positional_options_description positional_options;
            positional_options.add("command", 1).add("action", 1);

            po::store(po::command_line_parser(argc, argv)
                .options(all_options)
                .positional(positional_options)
                .run(), vm);
        }

        void ParseConfigStream(const boost::program_options::options_description& options_description, std::istream& config_stream, boost::program_options::variables_map& vm)
        {
            boost::program_options::store(boost::program_options::parse_config_file(config_stream, options_description), vm);
        }

        ParseResult Parse(int argc, char** argv, Config& cfg)
        {
            const boost::program_options::options_description options_description{ MakeOptionsDescription(cfg) };
            boost::program_options::variables_map vm;

            try
            {
                ParseCommandLine(options_description, argc, argv, vm);

                const auto config_file_iter{ vm.find("config") };
                const auto base_path_iter{ vm.find("path-base") };
                if (config_file_iter != vm.end() && base_path_iter != vm.end())
                {
                    const std::string config_file{ config_file_iter->second.as<std::string>() };
                    const std::string base_path{ base_path_iter->second.as<std::string>() };
                    if (!config_file.empty())
                    {
                        std::ifstream config_stream{ filesystem::StringToPathByBasePath(config_file, base_path) };
                        if (config_stream.is_open())
                        {
                            ParseConfigStream(options_description, config_stream, vm);
                        }
                    }
                }

                boost::program_options::notify(vm);
            }
            catch (boost::program_options::error& error)
            {
                boost::nowide::cerr << error.what() << '\n';
                return ParseResult::kProgramOptionsError;
            }

            if (vm.find("help") != vm.end())
            {
                boost::nowide::cout
                    << "使い方:\n"
                    << "  Hermit generate --backend <tg|kc|lmstudio|llama-cpp|vllm|ollama|sd|sb|cu> [options]\n"
                    << "  Hermit server <start|stop> [options]\n"
                    << "  Hermit models list --backend <lmstudio|llama-cpp|vllm|ollama|tg> [options]\n"
                    << "  Hermit models openai-list --backend <tg|lmstudio> [options]\n"
                    << "  Hermit models show --backend <lmstudio|ollama> --llm-model <model> [options]\n"
                    << "  Hermit models running --backend ollama [options]\n"
                    << "  Hermit models version --backend ollama [options]\n"
                    << "  Hermit models <load|unload|download|download-status> --backend lmstudio --llm-model-action-options <json> [options]\n"
                    << "  Hermit responses create --backend lmstudio --llm-api-options <json> [options]\n"
                    << "  Hermit lmstudio-chat create --backend lmstudio --llm-api-options <json> [options]\n"
                    << "  Hermit decisions create --backend lmstudio --llm-api-options <json> [options]\n"
                    << "  Hermit messages create --backend <tg|lmstudio> --llm-api-options <json> [options]\n"
                    << "  Hermit systemone create --backend lmstudio --llm-api-options <json> [options]\n"
                    << "  Hermit batch-chat create --backend vllm --llm-api-options <json> [options]\n"
                    << "  Hermit moderations create --backend tg --llm-api-options <json> [options]\n"
                    << "  Hermit images generate --backend tg --llm-api-options <json> [options]\n"
                    << "  Hermit health check --backend tg [options]\n"
                    << "  Hermit generation stop --backend tg [options]\n"
                    << "  Hermit generation stream --backend kc --llm-api-options <json> [options]\n"
                    << "  Hermit generation <check|abort|logprobs> --backend kc [--llm-api-options '{\"genkey\":\"...\"}'] [options]\n"
                    << "  Hermit logits get --backend tg --llm-api-options <json> [options]\n"
                    << "  Hermit chat-prompt create --backend tg --llm-api-options <json> [options]\n"
                    << "  Hermit loras list --backend tg [options]\n"
                    << "  Hermit loras <load|unload> --backend tg [--llm-model-action-options <json>] [options]\n"
                    << "  Hermit backend-api request --backend <tg|kc|lmstudio|llama-cpp|vllm|ollama> --llm-api-path <path> [options]\n"
                    << "  Hermit backend-api stream --backend <tg|kc|lmstudio|llama-cpp|vllm|ollama> --llm-api-path <path> [options]\n"
                    << "  Hermit backend-api handshake --backend <tg|kc|lmstudio|llama-cpp|vllm|ollama> --llm-api-path <path> [options]\n"
                    << "  Hermit comfy <queue|queue-update|history|history-item|history-update|interrupt|free|events|object-info|models|models-folder|embeddings|extensions|features|upload-image|upload-mask|view|view-metadata|system-stats|default-workflow|users|user-create|userdata-list|userdata-list-v2|userdata-get|userdata-put|userdata-delete|userdata-move|jobs|job|job-cancel|jobs-cancel> [options]\n"
                    << "  Hermit sd-api <request|stream|routes|pending-tasks|internal-progress|quicksettings-hint|ping|profile-startup|sysinfo|sysinfo-download|progress|interrogate|interrupt|skip|extra-single-image|extra-batch-images|png-info|options|options-set|create-embedding|create-hypernetwork|train-embedding|train-hypernetwork|cmd-flags|samplers|schedulers|upscalers|latent-upscale-modes|sd-models|sd-vae|hypernetworks|face-restorers|realesrgan-models|prompt-styles|embeddings|memory|scripts|script-info|extensions|refresh-embeddings|refresh-checkpoints|refresh-vae|unload-checkpoint|reload-checkpoint|server-kill|server-restart|server-stop> [options]\n"
                    << "  Hermit models <create|copy|delete|pull|push> --backend ollama --llm-model-action-options <json> [options]\n"
                    << "  Hermit models info --backend tg [options]\n"
                    << "  Hermit models <info|model|max-length|max-context-length|soft-prompt|soft-prompts-list|version|true-max-context-length|performance|preloadstory> --backend kc [options]\n"
                    << "  Hermit models <load|unload> --backend tg [--llm-model-action-options <json>] [options]\n"
                    << "  Hermit embeddings create --backend <tg|lmstudio|llama-cpp|vllm|ollama> --llm-model <model> [options]\n"
                    << "  Hermit Tokenize encode --backend <llama-cpp|tg|kc> [options]\n"
                    << "  Hermit Tokenize decode --backend <llama-cpp|tg|kc> --llm-token-ids <id...> [options]\n"
                    << "  Hermit grammar convert --backend kc --llm-json-to-grammar-options <json> [options]\n"
                    << "  Hermit png extract [options]\n\n"
                    << "設定ファイルの値よりコマンドラインの値が優先されます。\n\n"
                    << options_description << '\n';
                return ParseResult::kHelp;
            }

            const auto command_iterator{ vm.find("command") };
            const auto action_iterator{ vm.find("action") };
            if (command_iterator == vm.end())
            {
                boost::nowide::cerr << "コマンドを指定してください。詳しくは --help を参照してください。\n";
                return ParseResult::kProgramOptionsError;
            }

            const std::string command{ command_iterator->second.as<std::string>() };
            if (command == "generate")
            {
                const auto backend_iterator{ vm.find("backend") };
                if (action_iterator != vm.end() || backend_iterator == vm.end() || backend_iterator->second.as<std::string>().empty())
                {
                    boost::nowide::cerr << "generate には --backend <tg|kc|lmstudio|llama-cpp|vllm|ollama|sd|sb|cu> が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string backend{ backend_iterator->second.as<std::string>() };
                if (backend != "tg" && backend != "kc" && backend != "lmstudio" && backend != "llama-cpp"
                    && backend != "vllm" && backend != "ollama" && backend != "sd" && backend != "sb" && backend != "cu")
                {
                    boost::nowide::cerr << "未対応の生成バックエンドです: " << backend << '\n';
                    return ParseResult::kProgramOptionsError;
                }
                try
                {
                    cfg.llm.backend_name = backend;
                    cfg.command_mode = StringToCommandMode(backend);
                    cfg.tg.openai_compatible = backend == "lmstudio" || backend == "llama-cpp" || backend == "vllm";
                    cfg.kc.ollama_compatible = backend == "ollama";
                    if (!cfg.llm.model.empty())
                    {
                        cfg.tg.common.model = cfg.llm.model;
                        cfg.kc.model = cfg.llm.model;
                    }
                    if (cfg.tg.openai_compatible && vm.at("tg-stop").defaulted())
                    {
                        cfg.tg.common.stop.clear();
                    }

                    if (backend == "tg" || backend == "lmstudio" || backend == "llama-cpp" || backend == "vllm")
                    {
                        cfg.llm.backend = &cfg.tg;
                        if (cfg.llm.completions_target.empty()) cfg.llm.completions_target = "/v1/completions";
                        if (cfg.llm.chat_completions_target.empty()) cfg.llm.chat_completions_target = "/v1/chat/completions";
                        if (cfg.llm.token_count_target.empty()) cfg.llm.token_count_target = backend == "tg"
                            ? "/v1/internal/token-count" : "/v1/completions";
                        if (backend == "lmstudio" && vm.at("llm-port").defaulted()) cfg.llm.port = "1234";
                        if (backend == "llama-cpp" && vm.at("llm-port").defaulted()) cfg.llm.port = "8080";
                        if (backend == "vllm" && vm.at("llm-port").defaulted()) cfg.llm.port = "8000";
                    }
                    else if (backend == "kc" || backend == "ollama")
                    {
                        cfg.llm.backend = &cfg.kc;
                        if (backend == "kc")
                        {
                            if (cfg.llm.completions_target.empty()) cfg.llm.completions_target = "/api/v1/generate";
                            if (cfg.llm.token_count_target.empty()) cfg.llm.token_count_target = "/api/extra/tokencount";
                            if (cfg.llm.chat_completions_target.empty()) cfg.llm.chat_completions_target = "/v1/chat/completions";
                        }
                        else
                        {
                            if (cfg.llm.completions_target.empty()) cfg.llm.completions_target = "/api/generate";
                            if (cfg.llm.token_count_target.empty()) cfg.llm.token_count_target = "/api/generate";
                            if (cfg.llm.chat_completions_target.empty()) cfg.llm.chat_completions_target = "/api/chat";
                            if (vm.at("llm-port").defaulted()) cfg.llm.port = "11434";
                        }
                    }
                }
                catch (const std::exception& error)
                {
                    boost::nowide::cerr << error.what() << '\n';
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (command == "server" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                if (action == "start") cfg.command_mode = CommandMode::kCreateProcess;
                else if (action == "stop") cfg.command_mode = CommandMode::kTerminateProcess;
                else
                {
                    boost::nowide::cerr << "server の操作は start または stop です。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (command == "models" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_iterator{ vm.find("backend") };
                if (backend_iterator == vm.end())
                {
                    boost::nowide::cerr << "models 操作には --backend が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_iterator->second.as<std::string>();
                if ((action == "info" || action == "model" || action == "max-length"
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
                else if (action == "openai-list" && (cfg.llm.backend_name == "tg" || cfg.llm.backend_name == "lmstudio"))
                {
                    const std::string default_port{ cfg.llm.backend_name == "tg" ? "5000" : "1234" };
                    cfg.llm.port = vm.at("llm-port").defaulted() ? default_port : cfg.llm.port;
                    cfg.command_mode = CommandMode::kListOpenAiModels;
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
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "8080" : cfg.llm.port;
                    if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/v1/models";
                    cfg.command_mode = CommandMode::kListModels;
                }
                else if (action == "list" && cfg.llm.backend_name == "vllm")
                {
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                    if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/v1/models";
                    cfg.command_mode = CommandMode::kListModels;
                }
                else if (cfg.llm.backend_name == "ollama" && action == "list")
                {
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
                    if (cfg.llm.models_target.empty()) cfg.llm.models_target = "/api/tags";
                    cfg.command_mode = CommandMode::kListModels;
                }
                else if (cfg.llm.backend_name == "ollama" && action == "show")
                {
                    if (cfg.llm.model.empty())
                    {
                        boost::nowide::cerr << "models show には --llm-model が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
                    if (cfg.llm.model_info_target.empty()) cfg.llm.model_info_target = "/api/show";
                    cfg.command_mode = CommandMode::kShowModel;
                }
                else if (cfg.llm.backend_name == "ollama" && action == "running")
                {
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
                    if (cfg.llm.running_models_target.empty()) cfg.llm.running_models_target = "/api/ps";
                    cfg.command_mode = CommandMode::kListRunningModels;
                }
                else if (cfg.llm.backend_name == "ollama" && action == "version")
                {
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kGetOllamaVersion;
                }
                else if (cfg.llm.backend_name == "ollama" && (action == "create" || action == "copy" || action == "delete"
                    || action == "pull" || action == "push"))
                {
                    if (cfg.llm.model_action_options.empty())
                    {
                        boost::nowide::cerr << "models " << action << " には --llm-model-action-options が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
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
            }
            else if (command == "lmstudio-chat" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "lmstudio")
                {
                    boost::nowide::cerr << "lmstudio-chat create は --backend lmstudio が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "lmstudio-chat create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "lmstudio";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "1234" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateLmStudioChat;
            }
            else if (command == "responses" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "lmstudio")
                {
                    boost::nowide::cerr << "responses create は --backend lmstudio が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "responses create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "lmstudio";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "1234" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateLmStudioResponse;
            }
            else if (command == "decisions" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "lmstudio")
                {
                    boost::nowide::cerr << "decisions create は --backend lmstudio が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "decisions create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "lmstudio";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "1234" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateLmStudioDecision;
            }
            else if (command == "messages" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || (backend_option->second.as<std::string>() != "lmstudio" && backend_option->second.as<std::string>() != "tg"))
                {
                    boost::nowide::cerr << "messages create は --backend tg または lmstudio が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "messages create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_option->second.as<std::string>();
                cfg.llm.port = vm.at("llm-port").defaulted() ? (cfg.llm.backend_name == "tg" ? "5000" : "1234") : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateLmStudioMessages;
            }
            else if (command == "systemone" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "lmstudio")
                {
                    boost::nowide::cerr << "systemone create は --backend lmstudio が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "systemone create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "lmstudio";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "1234" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateLmStudioSystemone;
            }
            else if (command == "batch-chat" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "vllm")
                {
                    boost::nowide::cerr << "batch-chat create は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "batch-chat create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateVllmBatchChat;
            }
            else if (command == "moderations" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "tg")
                {
                    boost::nowide::cerr << "moderations create は --backend tg が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "moderations create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "tg";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateTgModerations;
            }
            else if (command == "images" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "generate" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "tg")
                {
                    boost::nowide::cerr << "images generate は --backend tg が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "images generate には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "tg";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateTgImageGeneration;
            }
            else if (command == "health" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "check" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "tg")
                {
                    boost::nowide::cerr << "health check は --backend tg が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "tg";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCheckTgHealth;
            }
            else if (command == "loras" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end() || backend_option->second.as<std::string>() != "tg"
                    || (action != "list" && action != "load" && action != "unload"))
                {
                    boost::nowide::cerr << "loras <list|load|unload> は --backend tg が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "load" && cfg.llm.model_action_options.empty())
                    || (action != "load" && !cfg.llm.model_action_options.empty()))
                {
                    boost::nowide::cerr << (action == "load" ? "loras load には --llm-model-action-options が必要です。\n"
                        : "loras list/unload では --llm-model-action-options を指定できません。\n");
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "tg";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
                cfg.llm.model_action = action;
                cfg.command_mode = action == "list" ? CommandMode::kListTgLoras : CommandMode::kManageTgLoras;
            }
            else if (command == "generation" && action_iterator != vm.end()
                && action_iterator->second.as<std::string>() != "stop")
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end() || backend_option->second.as<std::string>() != "kc"
                    || (action != "stream" && action != "check" && action != "abort" && action != "logprobs"))
                {
                    boost::nowide::cerr << "generation <stream|check|abort|logprobs> は --backend kc が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "stream" && cfg.llm.api_options.empty())
                    || ((action == "check" || action == "logprobs") && !cfg.llm.api_options.empty()
                        && cfg.llm.api_options.find("genkey") == std::string::npos))
                {
                    boost::nowide::cerr << "generation stream は --llm-api-options が必要で、check/logprobs の POST には genkey が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "kc";
                cfg.llm.kc_generation_action = action;
                cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                cfg.command_mode = action == "stream" ? CommandMode::kStreamKcGeneration
                    : action == "check" ? CommandMode::kCheckKcGeneration
                    : action == "abort" ? CommandMode::kAbortKcGeneration : CommandMode::kGetKcLogprobs;
            }
            else if ((command == "generation" && action_iterator != vm.end())
                || (command == "logits" && action_iterator != vm.end())
                || (command == "chat-prompt" && action_iterator != vm.end()))
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end() || backend_option->second.as<std::string>() != "tg"
                    || (command == "generation" && action != "stop")
                    || (command == "logits" && action != "get")
                    || (command == "chat-prompt" && action != "create"))
                {
                    boost::nowide::cerr << "generation stop / logits get / chat-prompt create は --backend tg が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (command != "generation" && cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << command << " には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "tg";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
                cfg.command_mode = command == "generation" ? CommandMode::kStopTgGeneration
                    : command == "logits" ? CommandMode::kGetTgLogits : CommandMode::kCreateTgChatPrompt;
            }
            else if (command == "backend-api" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option != vm.end()) cfg.llm.backend_name = backend_option->second.as<std::string>();
                if ((action != "request" && action != "stream" && action != "handshake") || (cfg.llm.backend_name != "tg" && cfg.llm.backend_name != "kc"
                    && cfg.llm.backend_name != "lmstudio" && cfg.llm.backend_name != "llama-cpp"
                    && cfg.llm.backend_name != "vllm" && cfg.llm.backend_name != "ollama"))
                {
                    boost::nowide::cerr << "backend-api <request|stream|handshake> は tg/kc/lmstudio/llama-cpp/vllm/ollama に対応します。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string& method{ cfg.llm.api_method };
                if (method != "GET" && method != "POST" && method != "PUT" && method != "PATCH"
                    && method != "DELETE" && method != "HEAD" && method != "OPTIONS")
                {
                    boost::nowide::cerr << "backend-api request の --llm-api-method は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS のいずれかです。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_path.empty() || cfg.llm.api_path.front() != '/')
                {
                    boost::nowide::cerr << "backend-api request には '/' から始まる --llm-api-path が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.api_options.empty() && !cfg.llm.api_body_file.empty())
                {
                    boost::nowide::cerr << "--llm-api-options と --llm-api-body-file は併用できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "handshake" && (method != "GET" || !cfg.llm.api_options.empty()
                    || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()))
                {
                    boost::nowide::cerr << "backend-api handshake は GET 専用で request body と Content-Type を指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.backend_name == "lmstudio") cfg.llm.port = vm.at("llm-port").defaulted() ? "1234" : cfg.llm.port;
                else if (cfg.llm.backend_name == "llama-cpp") cfg.llm.port = vm.at("llm-port").defaulted() ? "8080" : cfg.llm.port;
                else if (cfg.llm.backend_name == "vllm") cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                else if (cfg.llm.backend_name == "ollama") cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
                else if (cfg.llm.backend_name == "kc") cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                cfg.command_mode = action == "stream" ? CommandMode::kStreamLlmApi
                    : action == "handshake" ? CommandMode::kLlmApiWebSocketHandshake : CommandMode::kRequestLlmApi;
            }
            else if (command == "comfy" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                if (action != "queue" && action != "queue-update" && action != "history" && action != "history-item"
                    && action != "history-update" && action != "interrupt" && action != "free" && action != "events"
                    && action != "object-info" && action != "models" && action != "models-folder"
                    && action != "embeddings" && action != "extensions" && action != "features"
                    && action != "upload-image" && action != "upload-mask" && action != "view" && action != "view-metadata"
                    && action != "system-stats" && action != "default-workflow"
                    && action != "prompt-status"
                    && action != "workflow-templates" && action != "i18n" && action != "web-ui"
                    && action != "template-file"
                    && action != "users" && action != "user-create"
                    && action != "userdata-list" && action != "userdata-list-v2" && action != "userdata-get"
                    && action != "userdata-put" && action != "userdata-delete" && action != "userdata-move"
                    && action != "jobs" && action != "job" && action != "job-cancel" && action != "jobs-cancel")
                {
                    boost::nowide::cerr << "未対応の ComfyUI API 操作です: " << action << '\n';
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "queue-update" && cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfy queue-update には --cu-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "history-update" && cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfy history-update には --cu-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "history-item" && cfg.cu.api_prompt_id.empty())
                {
                    boost::nowide::cerr << "comfy history-item には --cu-prompt-id が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "job" || action == "job-cancel") && cfg.cu.api_prompt_id.empty())
                {
                    boost::nowide::cerr << "comfy " << action << " には --cu-prompt-id が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "userdata-list" && cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfy userdata-list には --cu-api-options dir が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "userdata-get" || action == "userdata-put" || action == "userdata-delete" || action == "userdata-move")
                    && cfg.cu.userdata_path.empty())
                {
                    boost::nowide::cerr << "comfy " << action << " には --cu-userdata-path が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "userdata-put" && cfg.cu.UploadFile.empty())
                {
                    boost::nowide::cerr << "comfy userdata-put には --cu-upload-file が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "userdata-move" && cfg.cu.userdata_destination.empty())
                {
                    boost::nowide::cerr << "comfy userdata-move には --cu-userdata-destination が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "events" && cfg.cu.event_count < 0)
                {
                    boost::nowide::cerr << "comfy events の --cu-event-count は 0 以上で指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "upload-image" || action == "upload-mask") && cfg.cu.UploadFile.empty())
                {
                    boost::nowide::cerr << "comfy " << action << " には --cu-upload-file が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "view-metadata" && cfg.cu.api_metadata_folder.empty())
                {
                    boost::nowide::cerr << "comfy view-metadata には --cu-metadata-folder が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "template-file" && cfg.cu.api_template_path.empty())
                {
                    boost::nowide::cerr << "comfy template-file には --cu-template-path が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.cu.api_action = action;
                cfg.command_mode = CommandMode::kManageComfyuiApi;
            }
            else if (command == "sd-api" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                if (action != "progress" && action != "routes" && action != "pending-tasks" && action != "internal-progress"
                    && action != "quicksettings-hint" && action != "ping" && action != "profile-startup" && action != "sysinfo" && action != "sysinfo-download"
                    && action != "request" && action != "stream" && action != "interrogate" && action != "interrupt" && action != "skip"
                    && action != "extra-single-image" && action != "extra-batch-images" && action != "png-info"
                    && action != "options" && action != "options-set" && action != "cmd-flags" && action != "samplers"
                    && action != "create-embedding" && action != "create-hypernetwork" && action != "train-embedding" && action != "train-hypernetwork"
                    && action != "memory" && action != "scripts" && action != "script-info" && action != "extensions"
                    && action != "schedulers" && action != "upscalers" && action != "latent-upscale-modes"
                    && action != "sd-models" && action != "sd-vae" && action != "hypernetworks"
                    && action != "face-restorers" && action != "realesrgan-models" && action != "prompt-styles" && action != "embeddings"
                    && action != "refresh-embeddings" && action != "refresh-checkpoints" && action != "refresh-vae"
                    && action != "unload-checkpoint" && action != "reload-checkpoint"
                    && action != "server-kill" && action != "server-restart" && action != "server-stop")
                {
                    boost::nowide::cerr << "未対応の Stable Diffusion API 操作です: " << action << '\n';
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "request" || action == "stream")
                {
                    const std::string& method{ cfg.sd.api_method };
                    if (method != "GET" && method != "POST" && method != "PUT" && method != "PATCH" && method != "DELETE" && method != "HEAD" && method != "OPTIONS")
                    {
                        boost::nowide::cerr << "sd-api request/stream の --sd-api-method は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS のいずれかです。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.sd.api_path.empty() || cfg.sd.api_path.front() != '/')
                    {
                        boost::nowide::cerr << "sd-api request/stream には '/' から始まる --sd-api-path が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.sd.api_body_file.empty() && !cfg.sd.api_options.empty())
                    {
                        boost::nowide::cerr << "sd-api request/stream では --sd-api-body-file と --sd-api-options を併用できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.command_mode = action == "stream" ? CommandMode::kStreamSdApi : CommandMode::kRequestSdApi;
                    return ParseResult::kSuccess;
                }
                if (!cfg.sd.api_body_file.empty() || !cfg.sd.api_content_type.empty() || !cfg.sd.api_headers.empty())
                {
                    boost::nowide::cerr << "--sd-api-body-file、--sd-api-content-type、--sd-api-headers は sd-api request 専用です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "internal-progress" && cfg.sd.api_options.empty())
                {
                    boost::nowide::cerr << "sd-api internal-progress には --sd-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "interrogate" || action == "extra-single-image" || action == "extra-batch-images"
                    || action == "png-info" || action == "options-set" || action == "create-embedding"
                    || action == "create-hypernetwork" || action == "train-embedding" || action == "train-hypernetwork")
                    && cfg.sd.api_options.empty())
                {
                    boost::nowide::cerr << "sd-api " << action << " には --sd-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "interrupt" || action == "skip" || action == "routes" || action == "pending-tasks"
                    || action == "quicksettings-hint" || action == "ping" || action == "profile-startup" || action == "sysinfo" || action == "sysinfo-download"
                    || action == "cmd-flags" || action == "samplers"
                    || action == "schedulers" || action == "upscalers" || action == "latent-upscale-modes"
                    || action == "sd-models" || action == "sd-vae" || action == "hypernetworks"
                    || action == "face-restorers" || action == "realesrgan-models" || action == "prompt-styles" || action == "embeddings"
                    || action == "memory" || action == "scripts" || action == "script-info" || action == "extensions"
                    || action == "refresh-embeddings" || action == "refresh-checkpoints" || action == "refresh-vae"
                    || action == "unload-checkpoint" || action == "reload-checkpoint"
                    || action == "server-kill" || action == "server-restart" || action == "server-stop")
                    && !cfg.sd.api_options.empty())
                {
                    boost::nowide::cerr << "sd-api " << action << " は --sd-api-options を受け取りません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "options" && !cfg.sd.api_options.empty())
                {
                    boost::nowide::cerr << "sd-api options は --sd-api-options を受け取りません。値の変更には options-set を使ってください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.sd.api_action = action;
                cfg.command_mode = CommandMode::kManageSdApi;
            }
            else if (command == "embeddings" && action_iterator != vm.end()
                && action_iterator->second.as<std::string>() == "create")
            {
                const auto backend_iterator{ vm.find("backend") };
                if (backend_iterator == vm.end())
                {
                    boost::nowide::cerr << "embeddings create には --backend <tg|lmstudio|llama-cpp|vllm|ollama> が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_iterator->second.as<std::string>();
                if (cfg.llm.model.empty() && cfg.llm.backend_name != "tg")
                {
                    boost::nowide::cerr << "embeddings create には --llm-model が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.backend_name == "lmstudio")
                {
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "1234" : cfg.llm.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/v1/embeddings";
                }
                else if (cfg.llm.backend_name == "tg")
                {
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/v1/embeddings";
                }
                else if (cfg.llm.backend_name == "llama-cpp")
                {
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "8080" : cfg.llm.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/v1/embeddings";
                }
                else if (cfg.llm.backend_name == "vllm")
                {
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/v1/embeddings";
                }
                else if (cfg.llm.backend_name == "ollama")
                {
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/api/embed";
                }
                else
                {
                    boost::nowide::cerr << "embeddings create はこの backend に対応していません: " << cfg.llm.backend_name << '\n';
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kCreateEmbeddings;
            }
            else if (command == "Tokenize" && action_iterator != vm.end())
            {
                const auto backend_iterator{ vm.find("backend") };
                const std::string action{ action_iterator->second.as<std::string>() };
                if (backend_iterator == vm.end() || (backend_iterator->second.as<std::string>() != "llama-cpp"
                    && backend_iterator->second.as<std::string>() != "tg" && backend_iterator->second.as<std::string>() != "kc"))
                {
                    boost::nowide::cerr << "Tokenize には --backend llama-cpp、tg、または kc が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_iterator->second.as<std::string>();
                cfg.llm.port = vm.at("llm-port").defaulted() ? (cfg.llm.backend_name == "tg" ? "5000"
                    : cfg.llm.backend_name == "kc" ? "5001" : "8080") : cfg.llm.port;
                if (action == "encode")
                {
                    if (cfg.llm.backend_name == "llama-cpp" && cfg.llm.tokenize_target.empty()) cfg.llm.tokenize_target = "/Tokenize";
                    if (cfg.llm.backend_name == "kc" && cfg.llm.tokenize_target.empty()) cfg.llm.tokenize_target = "/api/extra/Tokenize";
                    cfg.command_mode = CommandMode::kTokenize;
                }
                else if (action == "decode")
                {
                    if (cfg.llm.token_ids.empty())
                    {
                        boost::nowide::cerr << "Tokenize decode には --llm-token-ids が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.llm.backend_name == "llama-cpp" && cfg.llm.detokenize_target.empty()) cfg.llm.detokenize_target = "/Detokenize";
                    if (cfg.llm.backend_name == "kc" && cfg.llm.detokenize_target.empty()) cfg.llm.detokenize_target = "/api/extra/Detokenize";
                    cfg.command_mode = CommandMode::kDetokenize;
                }
                else
                {
                    boost::nowide::cerr << "Tokenize の操作は encode または decode です。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (command == "grammar" && action_iterator != vm.end()
                && action_iterator->second.as<std::string>() == "convert")
            {
                const auto backend_iterator{ vm.find("backend") };
                if (backend_iterator == vm.end() || backend_iterator->second.as<std::string>() != "kc"
                    || cfg.llm.json_to_grammar_options.empty())
                {
                    boost::nowide::cerr << "grammar convert は --backend kc と --llm-json-to-grammar-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "kc";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                cfg.command_mode = CommandMode::kConvertKcJsonToGrammar;
            }
            else if (command == "png" && action_iterator != vm.end()
                && action_iterator->second.as<std::string>() == "extract")
            {
                cfg.command_mode = CommandMode::kExtractPngParameters;
            }
            else
            {
                boost::nowide::cerr << "未対応のコマンドです: " << command << '\n';
                return ParseResult::kProgramOptionsError;
            }

            return ParseResult::kSuccess;
        }

        void AfterParse(Config& cfg)
        {
            std::optional<std::filesystem::path> log_file_path;
            if (!cfg.log_file.empty())
            {
                log_file_path = filesystem::StringToPathByConfig(filesystem::ComplementExtension(cfg.log_file, ".txt"), cfg);
            }
            log::InitLog(cfg.verbose, log_file_path, cfg.log_level);

            ParseUserDefinedVariables(cfg.user_defined_variables, cfg.ctx);
        }
    } // namespace command_line

} // namespace Hermit

