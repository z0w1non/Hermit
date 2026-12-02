#include <algorithm>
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
#include <nlohmann/json.hpp>

#include "command_line.hpp"
#include "command_line_models_internal.hpp"
#include "command_line_ollama_service_internal.hpp"
#include "command_line_sb_editor_internal.hpp"
#include "command_line_server_internal.hpp"
#include "command_line_sd_api_internal.hpp"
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
                    << "  Hermit server slots --backend llama-cpp [options]\n"
                    << "  Hermit slot-cache <save|restore|erase> --backend llama-cpp --llm-slot-id <id> [--llm-slot-cache-file <name>] [options]\n"
                    << "  Hermit server metrics --backend llama-cpp [--llm-model <model-id>] [options]\n"
                    << "  Hermit server properties --backend llama-cpp [--llm-model <model-id>] [options]\n"
                    << "  Hermit models list --backend <lmstudio|llama-cpp|vllm|ollama|tg|kc> [options]\n"
                    << "  Hermit models <load|unload> --backend llama-cpp --llm-model <model> [options]\n"
                    << "  Hermit models download --backend llama-cpp --llm-model-action-options <json> [options]\n"
                    << "  Hermit models delete --backend llama-cpp --llm-model <model> [--llm-model-action-options <json>] [options]\n"
                    << "  Hermit models openai-list --backend <tg|kc|lmstudio|ollama> [options]\n"
                    << "  Hermit models openai-show --backend <tg|ollama> --llm-model <model> [options]\n"
                    << "  Hermit models show --backend <lmstudio|ollama|kc> --llm-model <model> [options]\n"
                    << "  Hermit models running --backend <ollama|kc> [options]\n"
                    << "  Hermit models version --backend ollama [options]\n"
                    << "  Hermit models ollama-version --backend kc [options]\n"
                    << "  Hermit models admin-list --backend kc --llm-api-key <admin-password> [options]\n"
                    << "  Hermit admin-state <check|save|load|clear> --backend kc --llm-api-key <admin-password> [--llm-api-options '{\"slot\":0}'] [options]\n"
                    << "  Hermit models recommendations --backend ollama [options]\n"
                    << "  Hermit usage show --backend ollama [--ollama-usage-range <24h|7d|30d>] [--ollama-usage-scope <self|team>] [--ollama-usage-group-by model] [options]\n"
                    << "  Hermit balance show --backend ollama [options]\n"
                    << "  Hermit cloud status --backend ollama [options]\n"
                    << "  Hermit account <show|signout> --backend ollama [options]\n"
                    << "  Hermit blobs <exists|create> --backend ollama --ollama-blob-digest sha256:<64-lowercase-hex> [--llm-api-body-file <file>] [options]\n"
                    << "  Hermit web search --backend ollama --ollama-web-query <query> [--ollama-web-target <hosted|local>] [--ollama-web-max-results <1-10>] [options]\n"
                    << "  Hermit web fetch --backend ollama --ollama-web-url <url> [--ollama-web-target <hosted|local>] [options]\n"
                    << "  Hermit models <load|unload|download|download-status> --backend lmstudio --llm-model-action-options <json> [options]\n"
                    << "  Hermit responses <create|compact|count-tokens> --backend <kc|lmstudio|llama-cpp|ollama> --llm-api-options <json> [options]\n"
                    << "  Hermit chat-completions count-tokens --backend llama-cpp --llm-api-options <json> [options]\n"
                    << "  Hermit lmstudio-chat create --backend lmstudio --llm-api-options <json> [options]\n"
                    << "  Hermit ollama-chat create --backend ollama --llm-api-options <json> [options]\n"
                    << "  Hermit ollama-generate create --backend ollama --llm-api-options <json> [options]\n"
                    << "  Hermit decisions create --backend <lmstudio|vllm> --llm-api-options <json> [options]\n"
                    << "  Hermit messages <create|count-tokens> --backend <tg|lmstudio|vllm|llama-cpp|ollama> --llm-api-options <json> [options]\n"
                    << "  Hermit systemone create --backend <lmstudio|ollama|vllm> --llm-api-options <json> [options]\n"
                    << "  Hermit completion create --backend llama-cpp --llm-api-options <json> [--llm-api-path </completion|/completions>] [options]\n"
                    << "  Hermit infill complete --backend llama-cpp --llm-api-options <json> [options]\n"
                    << "  Hermit speech create --backend llama-cpp|ollama --llm-api-options <json> [options]\n"
                    << "  Hermit speech create --backend kc --llm-api-options <json> [options]\n"
                    << "  Hermit speech speakers --backend kc [options]\n"
                    << "  Hermit music prepare --backend kc --llm-api-options <json> [options]\n"
                    << "  Hermit music generate --backend kc (--llm-api-options <json>|--llm-api-body-file <plan.json>) [options]\n"
                    << "  Hermit music transcribe --backend kc --llm-audio-file <audio-file> [--llm-api-options <json>] [options]\n"
                    << "  Hermit speech transcribe --backend kc --llm-audio-file <wav|mp3|flac> [--llm-api-options <json>] [options]\n"
                    << "  Hermit speech transcribe --backend llama-cpp --llm-api-body-file <multipart-body> --llm-api-content-type <multipart-content-type> [options]\n"
                    << "  Hermit speech transcribe --backend tg --llm-audio-file <audio-file> [--llm-model <whisper-model>] [--llm-api-options <json>] [options]\n"
                    << "  Hermit speech transcribe --backend vllm --llm-audio-file <audio-file> --llm-model <model> [--llm-api-options <json>] [options]\n"
                    << "  Hermit speech translate --backend vllm --llm-audio-file <audio-file> --llm-model <model> [--llm-api-options <json>] [options]\n"
                    << "  Hermit speech transcribe|translate --backend ollama --llm-audio-file <audio-file> --llm-model <model> [--llm-api-options <json>] [options]\n"
                    << "  Hermit speech realtime-transcribe --backend <llama-cpp|vllm> --llm-audio-file <pcm16-mono> [--llm-realtime-sample-rate <rate>] [options]\n"
                    << "  Hermit chat-control reasoning-end --backend llama-cpp --llm-api-options <json> [options]\n"
                    << "  Hermit stream-session <resume|lookup|cancel> --backend llama-cpp [options]\n"
                    << "  Hermit apply-template create --backend llama-cpp --llm-api-options <json> [options]\n"
                    << "  Hermit vertex-ai predict --backend llama-cpp --llm-api-options <json> [--llm-api-path /predict] [options]\n"
                    << "  Hermit batch-chat create --backend vllm --llm-api-options <json> [options]\n"
                    << "  Hermit rerank create --backend <vllm|llama-cpp> --llm-api-options <json> [--llm-api-path <path>] [options]\n"
                    << "  Hermit pooling create --backend vllm --llm-api-options <json> [options]\n"
                    << "  Hermit classify create --backend vllm --llm-api-options <json> [options]\n"
                    << "  Hermit score create --backend vllm --llm-api-options <json> [--llm-api-path /score|/v1/score] [options]\n"
                    << "  Hermit generative-score create --backend vllm --llm-api-options <json> [options]\n"
                    << "  Hermit token-generation create --backend vllm --llm-api-options <json> [options]\n"
                    << "  Hermit render create --backend vllm --llm-api-path </v1/completions/render|/v1/chat/completions/render|/v1/messages/render|/v1/responses/render> --llm-api-options <json> [options]\n"
                    << "  Hermit derender create --backend vllm --llm-api-path </v1/completions/derender|/v1/chat/completions/derender> --llm-api-options <json> [options]\n"
                    << "  Hermit cohere-embed create --backend vllm --llm-api-options <json> [options]\n"
                    << "  Hermit moderations create --backend tg --llm-api-options <json> [options]\n"
                    << "  Hermit images generate --backend <tg|kc> --llm-api-options <json> [options]\n"
                    << "  Hermit images edit --backend kc --llm-image-file <file> --llm-api-options <json> [--llm-image-files <files...>] [--llm-image-mask-file <file>] [--llm-output-file <file>] [options]\n"
                    << "  Hermit images interrogate --backend kc --llm-image-file <file> [--llm-api-options <json>] [options]\n"
                    << "  Hermit images progress --backend kc [--llm-api-options <json>] [options]\n"
                    << "  Hermit images upscalers --backend kc [options]\n"
                    << "  Hermit images upscale --backend kc --llm-image-file <file> [--llm-api-options <json>] [--llm-output-file <file>] [options]\n"
                    << "  Hermit images upscale-batch --backend kc [--llm-image-file <file>] --llm-image-files <files...> [--llm-api-options <json>] [--llm-output-file <prefix>] [options]\n"
                    << "  Hermit health check --backend tg [options]\n"
                    << "  Hermit health check --backend llama-cpp [options]\n"
                    << "  Hermit health check --backend ollama [options]\n"
                    << "  Hermit health <check|ready> --backend vllm [options]\n"
                    << "  Hermit server <version|load|metrics|tokenizer-info|info|ping|invocations|scale-elastic-ep|is-scaling-elastic-ep|fault-tolerance-apply|fault-tolerance-status|pause|resume|is-paused|weight-info|world-size|is-sleeping|sleep|wake-up|release-kv-cache|reset-prefix-cache|reset-mm-cache|reset-encoder-cache|checkpoint-prepare|checkpoint-status|checkpoint-restore|start-profile|stop-profile|init-weight-transfer|start-weight-update|update-weights|finish-weight-update|set-weight-version|shutdown-weight-transfer|abort-requests|abort-token-requests|collective-rpc> --backend vllm [options]\n"
                    << "  Hermit generation stop --backend tg [options]\n"
                    << "  Hermit generation stream --backend kc --llm-api-options <json> [options]\n"
                    << "  Hermit generation <check|abort|logprobs> --backend kc [--llm-api-options '{\"genkey\":\"...\"}'] [options]\n"
                    << "  Hermit logits get --backend tg --llm-api-options <json> [options]\n"
                    << "  Hermit chat-prompt create --backend tg --llm-api-options <json> [options]\n"
                    << "  Hermit loras list --backend tg [options]\n"
                    << "  Hermit loras <load|unload> --backend tg [--llm-model-action-options <json>] [options]\n"
                    << "  Hermit loras <list|load|unload|sagemaker-load|sagemaker-unload> --backend vllm [--llm-model-action-options <json>] [options]\n"
                    << "  Hermit loras list --backend llama-cpp [options]\n"
                    << "  Hermit loras set --backend llama-cpp --llm-api-options <json-array> [options]\n"
                    << "  Hermit backend-api request --backend <tg|kc|sb|lmstudio|llama-cpp|vllm|ollama> --llm-api-path <path> [options]\n"
                    << "  Hermit backend-api mcp --backend kc --llm-api-options <JSON-RPC request> [options]\n"
                    << "  Hermit backend-api stream --backend <tg|kc|sb|lmstudio|llama-cpp|vllm|ollama> --llm-api-path <path> [options]\n"
                    << "  Hermit backend-api handshake --backend <tg|kc|sb|lmstudio|llama-cpp|vllm|ollama> --llm-api-path <path> [options]\n"
                    << "  Hermit backend-api websocket --backend <tg|kc|sb|lmstudio|llama-cpp|vllm|ollama> --llm-api-path <path> --llm-api-ws-receive-count <n> [--llm-api-ws-send <JSON event> ...]\n"
                    << "  Hermit comfy websocket --cu-api-path <path> --cu-api-ws-receive-count <n> [--cu-api-ws-send <JSON frame> ...] [options]\n"
                    << "  Hermit comfy <queue|queue-update|history|history-item|history-update|interrupt|free|events|object-info|models|models-folder|embeddings|extensions|features|upload-image|upload-mask|asset-upload|asset-list|asset-get|view|view-metadata|system-stats|default-workflow|users|user-create|userdata-list|userdata-list-v2|userdata-get|userdata-put|userdata-delete|userdata-move|jobs|job|job-cancel|jobs-cancel> [options]\n"
                    << "  Hermit sd-api <request|stream|websocket|gradio|routes|pending-tasks|internal-progress|quicksettings-hint|ping|profile-startup|sysinfo|sysinfo-download|progress|interrogate|interrupt|skip|extra-single-image|extra-batch-images|png-info|options|options-set|create-embedding|create-hypernetwork|train-embedding|train-hypernetwork|cmd-flags|samplers|schedulers|upscalers|latent-upscale-modes|sd-models|sd-vae|hypernetworks|face-restorers|realesrgan-models|prompt-styles|embeddings|memory|scripts|script-info|extensions|refresh-embeddings|refresh-checkpoints|refresh-vae|unload-checkpoint|reload-checkpoint|server-kill|server-restart|server-stop> [options]\n"
                    << "  Hermit models <create|copy|delete|pull|push> --backend ollama --llm-model-action-options <json> [options]\n"
                    << "  Hermit models info --backend tg [options]\n"
                    << "  Hermit models editor-list --backend sb [options]\n"
                    << "  Hermit editor version --backend sb [options]\n"
                    << "  Hermit editor <g2p|normalize> --backend sb --llm-prompt <text> [options]\n"
                    << "  Hermit editor <synthesis|multi-synthesis> --backend sb --llm-api-options <json> --sb-output-file <file> [options]\n"
                    << "  Hermit editor <dictionary-list|dictionary-add|dictionary-update|dictionary-delete> --backend sb [options]\n"
                    << "  Hermit models <info|model|max-length|max-context-length|soft-prompt|soft-prompts-list|version|true-max-context-length|performance|preloadstory> --backend kc [options]\n"
                    << "  Hermit models reload-config --backend kc --llm-model <filename> [--llm-model-action-options <json>] [options]\n"
                    << "  Hermit models <load|unload> --backend tg [--llm-model-action-options <json>] [options]\n"
                    << "  Hermit embeddings create --backend <tg|kc|lmstudio|llama-cpp|vllm|ollama> --llm-model <model> [options]\n"
                    << "  Hermit Tokenize encode --backend <llama-cpp|tg|kc|vllm> [options]\n"
                    << "  Hermit Tokenize decode --backend <llama-cpp|tg|kc|vllm> --llm-token-ids <id...> [options]\n"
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
                        if (backend == "llama-cpp" && vm.at("llm-port").defaulted()) cfg.llm.port = "9931";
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
                            const bool openai_completions{ cfg.llm.completions_target == "/v1/completions" };
                            const bool openai_chat_completions{ cfg.llm.chat_completions_target == "/v1/chat/completions" };
                            if (openai_completions || openai_chat_completions)
                            {
                                cfg.tg.openai_compatible = true;
                                cfg.tg.common.model = cfg.llm.model;
                                cfg.llm.backend = &cfg.tg;
                                if (cfg.llm.completions_target.empty()) cfg.llm.completions_target = "/v1/completions";
                                if (cfg.llm.chat_completions_target.empty()) cfg.llm.chat_completions_target = "/v1/chat/completions";
                            }
                            else
                            {
                                if (cfg.llm.completions_target.empty()) cfg.llm.completions_target = "/api/generate";
                                if (cfg.llm.chat_completions_target.empty()) cfg.llm.chat_completions_target = "/api/chat";
                            }
                            if (cfg.llm.token_count_target.empty()) cfg.llm.token_count_target = cfg.llm.completions_target;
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
                const ParseResult result{ internal::ConfigureServerCommand(
                    action_iterator->second.as<std::string>(), cfg, vm) };
                if (result != ParseResult::kSuccess) return result;
            }
            else if (command == "admin-state" && action_iterator != vm.end())
            {
                const ParseResult result{ internal::ConfigureKcAdminStateCommand(
                    action_iterator->second.as<std::string>(), cfg, vm) };
                if (result != ParseResult::kSuccess) return result;
            }
            else if (action_iterator != vm.end() && (command == "usage" || command == "balance"
                || command == "cloud" || command == "account" || command == "blobs" || command == "web"))
            {
                const ParseResult result{ internal::ConfigureOllamaServiceCommand(command,
                    action_iterator->second.as<std::string>(), cfg, vm) };
                if (result != ParseResult::kSuccess) return result;
            }
            else if (command == "editor" && action_iterator != vm.end())
            {
                const auto backend_iterator{ vm.find("backend") };
                if (backend_iterator == vm.end() || backend_iterator->second.as<std::string>() != "sb")
                {
                    boost::nowide::cerr << "editor <g2p|normalize> には --backend sb が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "sb";
                const std::string action{ action_iterator->second.as<std::string>() };
                const bool configured{ action == "version"
                    ? internal::ConfigureStyleBertVits2EditorVersion(cfg, vm)
                    : action == "g2p" || action == "normalize"
                        ? internal::ConfigureStyleBertVits2EditorTextOperation(action, cfg, vm)
                        : action == "synthesis" || action == "multi-synthesis"
                            ? internal::ConfigureStyleBertVits2EditorSynthesis(action, cfg, vm)
                            : internal::ConfigureStyleBertVits2EditorDictionary(action, cfg, vm) };
                if (!configured)
                {
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (command == "models" && action_iterator != vm.end())
            {
                const ParseResult result{ internal::ConfigureModelsCommand(
                    action_iterator->second.as<std::string>(), cfg, vm) };
                if (result != ParseResult::kSuccess) return result;
            }
            else if (command == "lmstudio-chat" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end()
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
            else if (command == "ollama-chat" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end() || backend_option->second.as<std::string>() != "ollama")
                {
                    boost::nowide::cerr << "ollama-chat create は --backend ollama が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "ollama-chat create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "ollama";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateOllamaChat;
            }
            else if (command == "ollama-generate" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end() || backend_option->second.as<std::string>() != "ollama")
                {
                    boost::nowide::cerr << "ollama-generate create は --backend ollama が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "ollama-generate create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "ollama";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateOllamaGenerate;
            }
            else if (command == "responses" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end()
                    || (backend_option->second.as<std::string>() != "kc"
                        && backend_option->second.as<std::string>() != "lmstudio"
                        && backend_option->second.as<std::string>() != "llama-cpp"
                        && backend_option->second.as<std::string>() != "ollama"))
                {
                    boost::nowide::cerr << "responses create には --backend kc、lmstudio、llama-cpp、または ollama が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string backend_name{ backend_option->second.as<std::string>() };
                const bool create_response{ action == "create" };
                const bool compact_response{ action == "compact" && backend_name == "ollama" };
                const bool count_response_tokens{ action == "count-tokens" && backend_name == "llama-cpp" };
                if (!create_response && !compact_response && !count_response_tokens)
                {
                    boost::nowide::cerr << "responses create は kc、lmstudio、llama-cpp、ollama に、compact は ollama に、count-tokens は llama-cpp に対応します。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const bool valid_api_path{ cfg.llm.api_path == "/"
                    || (compact_response && cfg.llm.api_path == "/v1/responses/compact")
                    || ((backend_name == "llama-cpp" || backend_name == "kc") && create_response
                        ? cfg.llm.api_path == "/v1/responses" || cfg.llm.api_path == "/responses"
                        : backend_name == "llama-cpp" && (cfg.llm.api_path == "/v1/responses/input_tokens"
                            || cfg.llm.api_path == "/responses/input_tokens")) };
                if (!valid_api_path)
                {
                    boost::nowide::cerr << "responses create の --llm-api-path は /v1/responses または対応する /responses alias です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "responses 操作には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_name;
                const bool is_ollama{ cfg.llm.backend_name == "ollama" };
                const bool is_llama_cpp{ cfg.llm.backend_name == "llama-cpp" };
                const std::string default_port{ is_ollama ? "11434" : is_llama_cpp ? "9931"
                    : backend_name == "kc" ? "5001" : "1234" };
                cfg.llm.port = vm.at("llm-port").defaulted() ? default_port : cfg.llm.port;
                cfg.command_mode = compact_response ? CommandMode::kCompactOllamaResponse
                    : count_response_tokens ? CommandMode::kCountOpenAiResponseInputTokens
                    : is_ollama ? CommandMode::kCreateOllamaResponse : CommandMode::kCreateOpenAiResponse;
            }
            else if (command == "chat-completions" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "count-tokens" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "llama-cpp")
                {
                    boost::nowide::cerr << "chat-completions count-tokens は --backend llama-cpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "chat-completions count-tokens には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/chat/completions/input_tokens"
                    && cfg.llm.api_path != "/chat/completions/input_tokens")
                {
                    boost::nowide::cerr << "chat-completions count-tokens の --llm-api-path は /v1/chat/completions/input_tokens または /chat/completions/input_tokens です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCountOpenAiChatCompletionInputTokens;
            }
            else if (command == "decisions" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                const std::string backend_name{ backend_option == vm.end() ? "" : backend_option->second.as<std::string>() };
                if (action != "create" || (backend_name != "lmstudio" && backend_name != "vllm"))
                {
                    boost::nowide::cerr << "decisions create は --backend lmstudio または vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "decisions create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_name;
                cfg.llm.port = vm.at("llm-port").defaulted() ? (backend_name == "vllm" ? "8000" : "1234") : cfg.llm.port;
                cfg.command_mode = backend_name == "vllm" ? CommandMode::kCreateVllmDecision : CommandMode::kCreateLmStudioDecision;
            }
            else if (command == "messages" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end())
                {
                    boost::nowide::cerr << "messages 操作には --backend が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string backend_name{ backend_option->second.as<std::string>() };
                const bool create_messages{ action == "create"
                    && (backend_name == "lmstudio" || backend_name == "tg" || backend_name == "vllm"
                        || backend_name == "llama-cpp" || backend_name == "ollama") };
                const bool count_message_tokens{ action == "count-tokens" && (backend_name == "vllm" || backend_name == "llama-cpp") };
                if (!create_messages && !count_message_tokens)
                {
                    boost::nowide::cerr << "messages create は tg、lmstudio、vllm、llama-cpp、ollama に対応し、count-tokens は vllm と llama-cpp に対応します。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "messages 操作には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_name;
                cfg.llm.port = vm.at("llm-port").defaulted()
                    ? (backend_name == "tg" ? "5000" : backend_name == "lmstudio" ? "1234"
                        : backend_name == "llama-cpp" ? "9931" : backend_name == "ollama" ? "11434" : "8000") : cfg.llm.port;
                cfg.command_mode = count_message_tokens
                    ? CommandMode::kCountAnthropicMessageTokens : CommandMode::kCreateAnthropicMessages;
            }
            else if (command == "systemone" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                const std::string backend_name{ backend_option == vm.end() ? "" : backend_option->second.as<std::string>() };
                if (action != "create" || (backend_name != "lmstudio" && backend_name != "vllm" && backend_name != "ollama"))
                {
                    boost::nowide::cerr << "systemone create は --backend lmstudio、vllm、ollama のいずれかが必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "systemone create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_name;
                cfg.llm.port = vm.at("llm-port").defaulted()
                    ? (backend_name == "vllm" ? "8000" : backend_name == "ollama" ? "11434" : "1234") : cfg.llm.port;
                cfg.command_mode = backend_name == "vllm" ? CommandMode::kCreateVllmSystemOne
                    : backend_name == "ollama" ? CommandMode::kCreateOllamaSystemOne : CommandMode::kCreateLmStudioSystemone;
            }
            else if (command == "completion" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "llama-cpp")
                {
                    boost::nowide::cerr << "completion create は --backend llama-cpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "completion create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/completion" && cfg.llm.api_path != "/completions")
                {
                    boost::nowide::cerr << "completion create の --llm-api-path は /completion または /completions です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateLlamaCppCompletion;
            }
            else if (command == "slot-cache" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if ((action != "save" && action != "restore" && action != "erase") || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "llama-cpp")
                {
                    boost::nowide::cerr << "slot-cache <save|restore|erase> は --backend llama-cpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.llama_cpp_slot_id < 0)
                {
                    boost::nowide::cerr << "slot-cache には --llm-slot-id が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "save" || action == "restore") && cfg.llm.llama_cpp_slot_cache_file.empty())
                {
                    boost::nowide::cerr << "slot-cache save|restore には --llm-slot-cache-file が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.llm.model_action = action;
                cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
                cfg.command_mode = CommandMode::kManageLlamaCppSlot;
            }
            else if (command == "infill" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "complete" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "llama-cpp")
                {
                    boost::nowide::cerr << "infill complete は --backend llama-cpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "infill complete には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateLlamaCppInfill;
            }
            else if (command == "music" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end() || backend_option->second.as<std::string>() != "kc"
                    || (action != "prepare" && action != "generate" && action != "transcribe"))
                {
                    boost::nowide::cerr << "music <prepare|generate|transcribe> には --backend kc が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const bool has_invalid_route{ action == "prepare"
                    ? cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/extra/music/prepare"
                    : action == "generate"
                        ? cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/extra/music/generate"
                        : cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/extra/music/transcribe" };
                const bool has_invalid_body{ !cfg.llm.api_content_type.empty()
                    || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty() };
                const bool has_invalid_generate_input{ (cfg.llm.api_options.empty() && cfg.llm.api_body_file.empty())
                    || (!cfg.llm.api_options.empty() && !cfg.llm.api_body_file.empty()) || !cfg.llm.audio_file.empty() };
                const bool has_invalid_action_input{ action == "prepare"
                    ? cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.audio_file.empty()
                    : action == "generate"
                        ? has_invalid_generate_input
                        : cfg.llm.audio_file.empty() || !cfg.llm.api_body_file.empty() };
                if (has_invalid_route || has_invalid_body || has_invalid_action_input)
                {
                    boost::nowide::cerr << "music は action に対応する JSON options または audio file が必要で、固定 endpoint 以外を指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "kc";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                cfg.command_mode = action == "prepare" ? CommandMode::kPrepareKcMusic
                    : action == "generate" ? CommandMode::kGenerateKcMusic : CommandMode::kTranscribeKcMusic;
            }
            else if (command == "speech" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                const std::string backend_name{ backend_option == vm.end()
                    ? std::string{} : backend_option->second.as<std::string>() };
                const bool llama_cpp_backend{ backend_name == "llama-cpp" };
                const bool kc_backend{ backend_name == "kc" };
                const bool tg_backend{ backend_name == "tg" };
                const bool vllm_backend{ backend_name == "vllm" };
                const bool ollama_backend{ backend_name == "ollama" };
                if ((action != "create" && action != "speakers" && action != "transcribe" && action != "translate" && action != "realtime-transcribe")
                    || backend_option == vm.end()
                    || (action == "create" && !llama_cpp_backend && !kc_backend && !ollama_backend)
                    || (action == "speakers" && !kc_backend)
                    || (action == "transcribe" && !llama_cpp_backend && !kc_backend && !tg_backend && !vllm_backend && !ollama_backend)
                    || (action == "translate" && !vllm_backend && !ollama_backend)
                    || (action == "realtime-transcribe" && !llama_cpp_backend && !vllm_backend))
                {
                    boost::nowide::cerr << "speech create は --backend llama-cpp|kc|ollama、speakers は kc、transcribe は llama-cpp|kc|vllm|ollama、translate は vllm|ollama、realtime-transcribe は llama-cpp|vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "create" && cfg.llm.api_options.empty() && cfg.llm.api_body_file.empty())
                {
                    boost::nowide::cerr << "speech create には --llm-api-options または llama.cpp native /tts 用の --llm-api-body-file が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "create" && cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/audio/speech"
                    && (cfg.llm.api_path != "/audio/speech" || !llama_cpp_backend)
                    && (cfg.llm.api_path != "/tts" || !llama_cpp_backend)
                    && (cfg.llm.api_path != "/api/extra/tts" || !kc_backend)
                    && (cfg.llm.api_path != "/tts_to_audio" || !kc_backend))
                {
                    boost::nowide::cerr << "speech create の --llm-api-path は backend が対応する speech endpoint でなければなりません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "create" && ((!cfg.llm.api_options.empty() && !cfg.llm.api_body_file.empty())
                    || (!cfg.llm.api_body_file.empty() && (cfg.llm.api_path != "/tts" || cfg.llm.api_content_type.empty()))
                    || (kc_backend && (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()))
                    || (ollama_backend && (!cfg.llm.api_body_file.empty() || cfg.llm.api_path == "/tts"))
                    || (!cfg.llm.api_content_type.empty() && cfg.llm.api_body_file.empty())))
                {
                    boost::nowide::cerr << "speech create は JSON options または /tts multipart body のどちらか一方を指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "transcribe" && llama_cpp_backend
                    && (cfg.llm.api_body_file.empty() || cfg.llm.api_content_type.empty()))
                {
                    boost::nowide::cerr << "speech transcribe には --llm-api-body-file と --llm-api-content-type が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "transcribe" && llama_cpp_backend && cfg.llm.api_path != "/"
                    && cfg.llm.api_path != "/v1/audio/transcriptions" && cfg.llm.api_path != "/audio/transcriptions")
                {
                    boost::nowide::cerr << "speech transcribe の --llm-api-path は /v1/audio/transcriptions または /audio/transcriptions です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (vllm_backend && (action == "transcribe" || action == "translate"))
                {
                    const std::string_view expected_path{ action == "translate"
                        ? "/v1/audio/translations" : "/v1/audio/transcriptions" };
                    if (cfg.llm.audio_file.empty() || cfg.llm.model.empty()
                        || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || (cfg.llm.api_path != "/" && cfg.llm.api_path != expected_path))
                    {
                        boost::nowide::cerr << "vLLM speech transcribe|translate には --llm-audio-file と --llm-model が必要です。multipart body は自動生成し、--llm-api-path は対象 route のみ指定できます。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                if (tg_backend && action == "transcribe"
                    && (cfg.llm.audio_file.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/audio/transcriptions")))
                {
                    boost::nowide::cerr << "TG speech transcribe には --llm-audio-file が必要です。multipart body は自動生成し、--llm-api-path は /v1/audio/transcriptions のみ指定できます。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (kc_backend && action == "transcribe"
                    && (cfg.llm.audio_file.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || (cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/extra/transcribe")))
                {
                    boost::nowide::cerr << "KoboldCpp speech transcribe には --llm-audio-file が必要です。multipart body は自動生成し、--llm-api-path は /api/extra/transcribe のみ指定できます。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (ollama_backend && (action == "transcribe" || action == "translate"))
                {
                    const std::string_view expected_path{ action == "translate"
                        ? "/v1/audio/translations" : "/v1/audio/transcriptions" };
                    if (cfg.llm.audio_file.empty() || cfg.llm.model.empty()
                        || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || (cfg.llm.api_path != "/" && cfg.llm.api_path != expected_path))
                    {
                        boost::nowide::cerr << "Ollama speech transcribe|translate には --llm-audio-file と --llm-model が必要です。multipart body は自動生成し、--llm-api-path は対象 route のみ指定できます。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                if (action == "realtime-transcribe" && (cfg.llm.audio_file.empty()
                    || (llama_cpp_backend && (cfg.llm.llama_cpp_realtime_sample_rate < 8000
                        || cfg.llm.llama_cpp_realtime_sample_rate > 192000))
                    || (vllm_backend && ((cfg.llm.llama_cpp_realtime_sample_rate != 0
                        && cfg.llm.llama_cpp_realtime_sample_rate != 16000) || cfg.llm.model.empty()))
                    || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || !cfg.llm.video_file.empty() || !cfg.llm.image_file.empty()
                    || (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/realtime")))
                {
                    boost::nowide::cerr << "speech realtime-transcribe には PCM16 mono の --llm-audio-file が必要です。llama-cpp は 8000〜192000 Hz、vllm はモデル名必須で 16000 Hz 固定です。HTTP body/options、image/video file は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "speakers" && (!cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty()
                    || !cfg.llm.api_content_type.empty() || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty()
                    || !cfg.llm.video_file.empty() || (cfg.llm.api_path != "/"
                        && cfg.llm.api_path != "/api/extra/speakers_list"
                        && cfg.llm.api_path != "/v1/audio/voices" && cfg.llm.api_path != "/audio/voices"
                        && cfg.llm.api_path != "/speakers_list" && cfg.llm.api_path != "/speakers")))
                {
                    boost::nowide::cerr << "speech speakers は KoboldCpp の speaker-list endpoint のみを使い、request body は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_name;
                cfg.llm.port = vm.at("llm-port").defaulted() ? tg_backend ? "5000" : kc_backend ? "5001" : vllm_backend ? "8000" : ollama_backend ? "11434" : "9931" : cfg.llm.port;
                cfg.command_mode = action == "speakers" ? CommandMode::kListKcSpeakers
                    : action == "create" && ollama_backend ? CommandMode::kCreateOllamaSpeech
                    : action == "create" && kc_backend ? CommandMode::kCreateKcTts
                    : action == "create" ? CommandMode::kCreateLlamaCppSpeech
                    : action == "transcribe" && llama_cpp_backend ? CommandMode::kCreateLlamaCppTranscription
                    : action == "transcribe" && tg_backend ? CommandMode::kTranscribeTgAudio
                    : action == "transcribe" && kc_backend ? CommandMode::kTranscribeKcAudio
                    : action == "transcribe" && ollama_backend ? CommandMode::kTranscribeOllamaAudio
                    : action == "transcribe" ? CommandMode::kTranscribeVllmAudio
                    : action == "translate" && ollama_backend ? CommandMode::kTranslateOllamaAudio
                    : action == "translate" ? CommandMode::kTranslateVllmAudio
                    : vllm_backend ? CommandMode::kTranscribeVllmRealtime : CommandMode::kTranscribeLlamaCppRealtime;
            }
            else if (command == "chat-control" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "reasoning-end" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "llama-cpp")
                {
                    boost::nowide::cerr << "chat-control reasoning-end は --backend llama-cpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "chat-control reasoning-end には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateLlamaCppChatControl;
            }
            else if (command == "stream-session" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if ((action != "resume" && action != "lookup" && action != "cancel") || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "llama-cpp")
                {
                    boost::nowide::cerr << "stream-session <resume|lookup|cancel> は --backend llama-cpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "lookup" && (cfg.llm.api_options.empty() || !cfg.llm.llama_cpp_conversation_id.empty()))
                    || (action != "lookup" && (cfg.llm.llama_cpp_conversation_id.empty() || !cfg.llm.api_options.empty()))
                    || (action != "resume" && cfg.llm.llama_cpp_stream_offset != 0))
                {
                    boost::nowide::cerr << "stream-session lookup は --llm-api-options、resume/cancel は --llm-conversation-id が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
                cfg.command_mode = action == "resume" ? CommandMode::kResumeLlamaCppStream
                    : action == "lookup" ? CommandMode::kLookupLlamaCppStreams : CommandMode::kCancelLlamaCppStream;
            }
            else if (command == "apply-template" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "llama-cpp")
                {
                    boost::nowide::cerr << "apply-template create は --backend llama-cpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "apply-template create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateLlamaCppApplyTemplate;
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
            else if (command == "rerank" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                const std::string backend{ backend_option == vm.end() ? "" : backend_option->second.as<std::string>() };
                const bool vllm_backend{ backend == "vllm" };
                const bool llama_cpp_backend{ backend == "llama-cpp" };
                if (action != "create" || (!vllm_backend && !llama_cpp_backend))
                {
                    boost::nowide::cerr << "rerank create は --backend vllm または llama-cpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "rerank create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string default_path{ llama_cpp_backend ? "/reranking" : "/v1/rerank" };
                if (vm.at("llm-api-path").defaulted()) cfg.llm.api_path = default_path;
                const bool valid_path{ llama_cpp_backend
                    ? cfg.llm.api_path == "/reranking" || cfg.llm.api_path == "/rerank"
                        || cfg.llm.api_path == "/v1/rerank" || cfg.llm.api_path == "/v1/reranking"
                    : cfg.llm.api_path == "/rerank" || cfg.llm.api_path == "/v1/rerank" || cfg.llm.api_path == "/v2/rerank" };
                if (!valid_path)
                {
                    boost::nowide::cerr << (llama_cpp_backend
                        ? "llama.cpp rerank create の --llm-api-path は /reranking、/rerank、/v1/rerank、/v1/reranking のいずれかです。\n"
                        : "vLLM rerank create の --llm-api-path は /rerank、/v1/rerank、/v2/rerank のいずれかです。\n");
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend;
                cfg.llm.port = vm.at("llm-port").defaulted() ? (llama_cpp_backend ? "9931" : "8000") : cfg.llm.port;
                cfg.command_mode = llama_cpp_backend ? CommandMode::kCreateLlamaCppRerank : CommandMode::kCreateVllmRerank;
            }
            else if ((command == "pooling" || command == "classify") && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "vllm")
                {
                    boost::nowide::cerr << command << " create は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << command << " create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                cfg.command_mode = command == "pooling" ? CommandMode::kCreateVllmPooling : CommandMode::kCreateVllmClassify;
            }
            else if (command == "score" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "vllm")
                {
                    boost::nowide::cerr << "score create は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "score create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (vm.at("llm-api-path").defaulted()) cfg.llm.api_path = "/score";
                if (cfg.llm.api_path != "/score" && cfg.llm.api_path != "/v1/score")
                {
                    boost::nowide::cerr << "score create の --llm-api-path は /score または /v1/score です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateVllmScore;
            }
            else if (command == "generative-score" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "vllm")
                {
                    boost::nowide::cerr << "generative-score create は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "generative-score create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateVllmGenerativeScore;
            }
            else if (command == "token-generation" && action_iterator != vm.end())
            {
                const auto backend_option{ vm.find("backend") };
                if (action_iterator->second.as<std::string>() != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "vllm" || cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "token-generation create は --backend vllm と --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateVllmTokenGeneration;
            }
            else if ((command == "render" || command == "derender") && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "vllm")
                {
                    boost::nowide::cerr << command << " create は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty() || cfg.llm.api_path.empty())
                {
                    boost::nowide::cerr << command << " create には --llm-api-path と --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const bool valid_render_path{ cfg.llm.api_path == "/v1/completions/render"
                    || cfg.llm.api_path == "/v1/chat/completions/render" || cfg.llm.api_path == "/v1/responses/render" };
                const bool valid_derender_path{ cfg.llm.api_path == "/v1/completions/derender"
                    || cfg.llm.api_path == "/v1/chat/completions/derender" };
                if ((command == "render" && !valid_render_path) || (command == "derender" && !valid_derender_path))
                {
                    boost::nowide::cerr << command << " create の --llm-api-path がサポート対象外です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                cfg.command_mode = command == "render" ? CommandMode::kCreateVllmRender : CommandMode::kCreateVllmDerender;
            }
            else if (command == "cohere-embed" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "vllm")
                {
                    boost::nowide::cerr << "cohere-embed create は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "cohere-embed create には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                cfg.command_mode = CommandMode::kCreateVllmCohereEmbed;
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
                if ((action != "generate" && action != "edit" && action != "interrogate" && action != "progress"
                    && action != "upscalers" && action != "upscale" && action != "upscale-batch")
                    || backend_option == vm.end())
                {
                    boost::nowide::cerr << "images <generate|edit|interrogate|progress|upscalers|upscale|upscale-batch> は対応する --backend が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "generate" || action == "edit") && cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "images には --llm-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string backend{ backend_option->second.as<std::string>() };
                if (action == "generate" && backend == "tg")
                {
                    cfg.llm.backend_name = "tg";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kCreateTgImageGeneration;
                }
                else if (action == "generate" && backend == "kc")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/generations"
                        && cfg.llm.api_path != "/images/generations")
                    {
                        boost::nowide::cerr << "images generate --backend kc の --llm-api-path は /v1/images/generations または /images/generations です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "kc";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kCreateKcImageGeneration;
                }
                else if (action == "edit" && backend == "kc")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/edits"
                        && cfg.llm.api_path != "/images/edits")
                    {
                        boost::nowide::cerr << "images edit --backend kc の --llm-api-path は /v1/images/edits または /images/edits です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.llm.image_file.empty() && cfg.llm.image_files.empty())
                    {
                        boost::nowide::cerr << "images edit には --llm-image-file または --llm-image-files が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || !vm.at("llm-api-body-file").defaulted() || !vm.at("llm-api-content-type").defaulted()
                        || !vm.at("llm-api-method").defaulted())
                    {
                        boost::nowide::cerr << "images edit は POST multipart request を内部生成します。--llm-api-method、--llm-api-body-file、--llm-api-content-type は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "kc";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kEditKcImage;
                }
                else if (action == "interrogate" && backend == "kc")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/sdapi/v1/interrogate")
                    {
                        boost::nowide::cerr << "images interrogate --backend kc の --llm-api-path は /sdapi/v1/interrogate のみです。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
                    {
                        boost::nowide::cerr << "images interrogate には --llm-image-file を1つ指定してください。追加画像と mask は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || !vm.at("llm-api-body-file").defaulted() || !vm.at("llm-api-content-type").defaulted()
                        || !vm.at("llm-api-method").defaulted())
                    {
                        boost::nowide::cerr << "images interrogate は POST JSON request を内部生成します。--llm-api-method、--llm-api-body-file、--llm-api-content-type は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "kc";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kInterrogateKcImage;
                }
                else if (action == "progress" && backend == "kc")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/sdapi/v1/progress")
                    {
                        boost::nowide::cerr << "images progress --backend kc の --llm-api-path は /sdapi/v1/progress のみです。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
                    {
                        boost::nowide::cerr << "images progress は画像ファイルを受け取りません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || !vm.at("llm-api-body-file").defaulted() || !vm.at("llm-api-content-type").defaulted()
                        || !vm.at("llm-api-method").defaulted())
                    {
                        boost::nowide::cerr << "images progress は GET 専用で body/method/content-type の override はできません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "kc";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kGetKcImageProgress;
                }
                else if (action == "upscale" && backend == "kc")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/sdapi/v1/upscale"
                        && cfg.llm.api_path != "/sdapi/v1/extra-single-image")
                    {
                        boost::nowide::cerr << "images upscale --backend kc の --llm-api-path は /sdapi/v1/upscale または /sdapi/v1/extra-single-image です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
                    {
                        boost::nowide::cerr << "images upscale には --llm-image-file を1つ指定してください。追加画像と mask は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || !vm.at("llm-api-body-file").defaulted() || !vm.at("llm-api-content-type").defaulted()
                        || !vm.at("llm-api-method").defaulted())
                    {
                        boost::nowide::cerr << "images upscale は POST JSON request を内部生成します。--llm-api-method、--llm-api-body-file、--llm-api-content-type は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "kc";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kUpscaleKcImage;
                }
                else if (action == "upscale-batch" && backend == "kc")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/sdapi/v1/extra-batch-images")
                    {
                        boost::nowide::cerr << "images upscale-batch --backend kc の --llm-api-path は /sdapi/v1/extra-batch-images のみです。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if ((cfg.llm.image_file.empty() && cfg.llm.image_files.size() < 2U)
                        || (!cfg.llm.image_file.empty() && cfg.llm.image_files.empty()) || !cfg.llm.image_mask_file.empty())
                    {
                        boost::nowide::cerr << "images upscale-batch には --llm-image-file と1件以上の --llm-image-files、または2件以上の --llm-image-files が必要です。mask は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || !vm.at("llm-api-body-file").defaulted() || !vm.at("llm-api-content-type").defaulted()
                        || !vm.at("llm-api-method").defaulted())
                    {
                        boost::nowide::cerr << "images upscale-batch は POST JSON request を内部生成します。--llm-api-method、--llm-api-body-file、--llm-api-content-type は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "kc";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kUpscaleKcImagesBatch;
                }
                else if (action == "upscalers" && backend == "kc")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/sdapi/v1/upscalers")
                    {
                        boost::nowide::cerr << "images upscalers --backend kc の --llm-api-path は /sdapi/v1/upscalers のみです。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty()
                        || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                    {
                        boost::nowide::cerr << "images upscalers は body/options/image input を受け取りません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!vm.at("llm-api-options").defaulted() || !vm.at("llm-api-body-file").defaulted()
                        || !vm.at("llm-api-content-type").defaulted() || !vm.at("llm-api-method").defaulted())
                    {
                        boost::nowide::cerr << "images upscalers は GET 専用で body/method/content-type override はできません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "kc";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kListKcImageUpscalers;
                }
                else
                {
                    boost::nowide::cerr << "images generate は --backend tg|kc、images edit|interrogate|progress|upscalers|upscale|upscale-batch は --backend kc に対応します。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (command == "health" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if ((action == "check" || action == "ready") && backend_option != vm.end()
                    && backend_option->second.as<std::string>() == "vllm")
                {
                    cfg.llm.backend_name = "vllm";
                    cfg.llm.model_action = action;
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kCheckVllmHealth;
                }
                else if (action == "check" && backend_option != vm.end()
                    && backend_option->second.as<std::string>() == "llama-cpp")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/health" && cfg.llm.api_path != "/v1/health")
                    {
                        boost::nowide::cerr << "health check --backend llama-cpp の --llm-api-path は /health または /v1/health です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "llama-cpp";
                    if (cfg.llm.api_path == "/") cfg.llm.api_path = "/health";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kCheckLlamaCppHealth;
                }
                else if (action == "check" && backend_option != vm.end()
                    && backend_option->second.as<std::string>() == "ollama")
                {
                    cfg.llm.backend_name = "ollama";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kCheckOllamaHealth;
                }
                else
                {
                    if (action != "check" || backend_option == vm.end()
                        || backend_option->second.as<std::string>() != "tg")
                    {
                        boost::nowide::cerr << "health check --backend tg|llama-cpp|ollama または health <check|ready> --backend vllm が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "tg";
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5000" : cfg.llm.port;
                    cfg.command_mode = CommandMode::kCheckTgHealth;
                }
            }
            else if (command == "loras" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end() || (action != "list" && action != "load" && action != "unload" && action != "set"
                    && action != "sagemaker-load" && action != "sagemaker-unload"))
                {
                    boost::nowide::cerr << "loras <list|load|unload|set|sagemaker-load|sagemaker-unload> には対応する --backend が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string backend{ backend_option->second.as<std::string>() };
                if (backend != "tg" && backend != "vllm" && backend != "llama-cpp")
                {
                    boost::nowide::cerr << "loras は --backend tg、vllm、または llama-cpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const bool supported_action{ backend == "llama-cpp" ? action == "list" || action == "set"
                    : backend == "vllm" ? action == "list" || action == "load" || action == "unload"
                        || action == "sagemaker-load" || action == "sagemaker-unload"
                    : action == "list" || action == "load" || action == "unload" };
                if (!supported_action)
                {
                    boost::nowide::cerr << (backend == "llama-cpp" ? "llama-cpp の loras は list または set です。\n"
                        : "この backend の loras 操作は list、load、unload です。\n");
                    return ParseResult::kProgramOptionsError;
                }
                const bool requires_model_action_options{ backend == "tg" ? action == "load"
                    : backend == "vllm" && action != "list" };
                const bool requires_api_options{ backend == "llama-cpp" && action == "set" };
                if (requires_model_action_options != !cfg.llm.model_action_options.empty()
                    || requires_api_options != !cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << (requires_model_action_options ? "loras のこの操作には --llm-model-action-options が必要です。\n"
                        : requires_api_options ? "llama-cpp loras set には --llm-api-options が必要です。\n"
                        : "loras のこの操作では JSON options を指定できません。\n");
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend;
                cfg.llm.port = vm.at("llm-port").defaulted() ? (backend == "tg" ? "5000" : backend == "vllm" ? "8000" : "9931") : cfg.llm.port;
                cfg.llm.model_action = action;
                cfg.command_mode = backend == "tg"
                    ? action == "list" ? CommandMode::kListTgLoras : CommandMode::kManageTgLoras
                    : backend == "vllm" ? action == "list" ? CommandMode::kListVllmLoras : CommandMode::kManageVllmLora
                    : action == "list" ? CommandMode::kListLlamaCppLoras : CommandMode::kSetLlamaCppLoras;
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
            else if (command == "vertex-ai" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "predict" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "llama-cpp")
                {
                    boost::nowide::cerr << "vertex-ai predict は --backend llama-cpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty())
                {
                    boost::nowide::cerr << "vertex-ai predict には --llm-api-options が必要で、--llm-api-body-file は使えません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!vm.at("llm-api-method").defaulted() && cfg.llm.api_method != "POST")
                {
                    boost::nowide::cerr << "vertex-ai predict は POST 専用です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                if (vm.at("llm-api-path").defaulted()) cfg.llm.api_path = "/predict";
                if (cfg.llm.api_path.empty() || cfg.llm.api_path.front() != '/')
                {
                    boost::nowide::cerr << "vertex-ai predict の --llm-api-path は '/' から始めてください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_content_type.empty()) cfg.llm.api_content_type = "application/json";
                cfg.llm.api_method = "POST";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
                cfg.command_mode = CommandMode::kPredictLlamaCppVertexAi;
            }
            else if (command == "backend-api" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option != vm.end()) cfg.llm.backend_name = backend_option->second.as<std::string>();
                if ((action != "request" && action != "stream" && action != "handshake" && action != "websocket" && action != "mcp") || (cfg.llm.backend_name != "tg" && cfg.llm.backend_name != "kc"
                    && cfg.llm.backend_name != "sb"
                    && cfg.llm.backend_name != "lmstudio" && cfg.llm.backend_name != "llama-cpp"
                    && cfg.llm.backend_name != "vllm" && cfg.llm.backend_name != "ollama"))
                {
                    boost::nowide::cerr << "backend-api <request|stream|handshake|websocket|mcp> は tg/kc/sb/lmstudio/llama-cpp/vllm/ollama に対応します。mcp は kc 専用です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "mcp")
                {
                    if (cfg.llm.backend_name != "kc" || cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty()
                        || (!vm.at("llm-api-method").defaulted() && cfg.llm.api_method != "POST")
                        || (!vm.at("llm-api-path").defaulted() && cfg.llm.api_path != "/mcp")
                        || (!cfg.llm.api_content_type.empty() && cfg.llm.api_content_type.rfind("application/json", 0) != 0))
                    {
                        boost::nowide::cerr << "backend-api mcp は --backend kc と JSON の --llm-api-options が必要です。method/path は POST /mcp 固定です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.api_method = "POST";
                    cfg.llm.api_path = "/mcp";
                    cfg.llm.api_content_type = "application/json";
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
                if (action == "websocket" && (method != "GET" || !cfg.llm.api_options.empty()
                    || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()))
                {
                    boost::nowide::cerr << "backend-api websocket は GET 専用で HTTP request body と Content-Type を指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "websocket" && cfg.llm.api_websocket_receive_count <= 0)
                {
                    boost::nowide::cerr << "backend-api websocket には正の --llm-api-ws-receive-count が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.backend_name == "sb")
                {
                    if (vm.at("llm-host").defaulted()) cfg.llm.host = cfg.sb.host;
                    if (vm.at("llm-port").defaulted()) cfg.llm.port = cfg.sb.port;
                }
                else if (cfg.llm.backend_name == "lmstudio") cfg.llm.port = vm.at("llm-port").defaulted() ? "1234" : cfg.llm.port;
                else if (cfg.llm.backend_name == "llama-cpp") cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
                else if (cfg.llm.backend_name == "vllm") cfg.llm.port = vm.at("llm-port").defaulted() ? "8000" : cfg.llm.port;
                else if (cfg.llm.backend_name == "ollama") cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
                else if (cfg.llm.backend_name == "kc") cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
                cfg.command_mode = action == "mcp" ? CommandMode::kCallKcMcp
                    : action == "stream" ? CommandMode::kStreamLlmApi
                    : action == "handshake" ? CommandMode::kLlmApiWebSocketHandshake
                    : action == "websocket" ? CommandMode::kLlmApiWebSocket : CommandMode::kRequestLlmApi;
            }
            else if (command == "comfy" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                if (cfg.cu.api_prefix != "legacy" && cfg.cu.api_prefix != "api")
                {
                    boost::nowide::cerr << "--cu-api-prefix は legacy または api を指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action != "request" && action != "queue" && action != "queue-update" && action != "history" && action != "history-item"
                    && action != "history-update" && action != "interrupt" && action != "free" && action != "events"
                    && action != "object-info" && action != "models" && action != "models-folder"
                    && action != "embeddings" && action != "extensions" && action != "features"
                    && action != "upload-image" && action != "upload-mask" && action != "asset-upload" && action != "asset-list" && action != "asset-get" && action != "view" && action != "view-metadata"
                    && action != "system-stats" && action != "default-workflow"
                    && action != "prompt-status"
                    && action != "workflow-templates" && action != "i18n" && action != "web-ui"
                    && action != "template-file"
                    && action != "users" && action != "user-create"
                    && action != "userdata-list" && action != "userdata-list-v2" && action != "userdata-get"
                    && action != "userdata-put" && action != "userdata-delete" && action != "userdata-move"
                    && action != "jobs" && action != "job" && action != "job-cancel" && action != "jobs-cancel"
                    && action != "websocket")
                {
                    boost::nowide::cerr << "未対応の ComfyUI API 操作です: " << action << '\n';
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "request" || action == "websocket")
                {
                    const std::string& method{ cfg.cu.api_method };
                    if (action == "request" && method != "GET" && method != "POST" && method != "PUT" && method != "PATCH"
                        && method != "DELETE" && method != "HEAD" && method != "OPTIONS")
                    {
                        boost::nowide::cerr << "comfy request の --cu-api-method は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS のいずれかです。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.cu.api_path.empty() || cfg.cu.api_path.front() != '/')
                    {
                        boost::nowide::cerr << "comfy " << action << " には '/' から始まる --cu-api-path が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.cu.api_body_file.empty() && !cfg.cu.api_options.empty())
                    {
                        boost::nowide::cerr << "--cu-api-options と --cu-api-body-file は併用できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.cu.api_headers.empty() && !cfg.cu.api_headers.starts_with("{"))
                    {
                        boost::nowide::cerr << "--cu-api-headers には JSON object を指定してください。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (action == "websocket" && (method != "GET" || !cfg.cu.api_options.empty()
                        || !cfg.cu.api_body_file.empty() || !cfg.cu.api_content_type.empty() || cfg.cu.api_raw_response))
                    {
                        boost::nowide::cerr << "comfy websocket は GET handshake 専用で HTTP body/Content-Type/raw-response を指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (action == "websocket" && cfg.cu.api_websocket_receive_count <= 0)
                    {
                        boost::nowide::cerr << "comfy websocket には正の --cu-api-ws-receive-count が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (action != "websocket" && !cfg.cu.api_websocket_messages.empty())
                    {
                        boost::nowide::cerr << "--cu-api-ws-send は comfy websocket 専用です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (action != "websocket" && !vm.at("cu-api-ws-receive-count").defaulted())
                    {
                        boost::nowide::cerr << "--cu-api-ws-receive-count は comfy websocket 専用です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (action != "websocket" && !cfg.cu.api_websocket_token.empty())
                    {
                        boost::nowide::cerr << "--cu-api-ws-token は comfy websocket 専用です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                else if (!vm.at("cu-api-method").defaulted() || !cfg.cu.api_path.empty()
                    || !cfg.cu.api_body_file.empty() || !cfg.cu.api_content_type.empty()
                    || !cfg.cu.api_headers.empty() || cfg.cu.api_raw_response
                    || !cfg.cu.api_websocket_messages.empty() || !vm.at("cu-api-ws-receive-count").defaulted()
                    || !cfg.cu.api_websocket_token.empty())
                {
                    boost::nowide::cerr << "--cu-api-method/path/body-file/content-type/headers/raw-response は comfy request 専用です。\n";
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
                if (action == "asset-get" && cfg.cu.api_asset_id.empty())
                {
                    boost::nowide::cerr << "comfy asset-get には --cu-asset-id が必要です。" << std::endl;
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
                if (action == "userdata-put" && cfg.cu.upload_file.empty())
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
                if ((action == "upload-image" || action == "upload-mask") && cfg.cu.upload_file.empty())
                {
                    boost::nowide::cerr << "comfy " << action << " には --cu-upload-file が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "asset-upload" && cfg.cu.upload_file.empty() && cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfy asset-upload には --cu-upload-file または --cu-api-options hash が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "asset-upload" && cfg.cu.upload_file.empty())
                {
                    bool has_hash{};
                    try
                    {
                        const nlohmann::json asset_options{ nlohmann::json::parse(cfg.cu.api_options) };
                        has_hash = asset_options.is_object() && asset_options.contains("hash")
                            && asset_options.at("hash").is_string() && !asset_options.at("hash").get<std::string>().empty();
                    }
                    catch (const nlohmann::json::exception&)
                    {
                    }
                    if (!has_hash)
                    {
                        boost::nowide::cerr << "file なしの comfy asset-upload には --cu-api-options hash が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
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
                const ParseResult result{ internal::ConfigureStableDiffusionApiCommand(
                    action_iterator->second.as<std::string>(), cfg, vm) };
                if (result != ParseResult::kSuccess) return result;
            }
            else if (command == "embeddings" && action_iterator != vm.end()
                && action_iterator->second.as<std::string>() == "create")
            {
                const auto backend_iterator{ vm.find("backend") };
                if (backend_iterator == vm.end())
                {
                    boost::nowide::cerr << "embeddings create には --backend <tg|kc|lmstudio|llama-cpp|vllm|ollama> が必要です。\n";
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
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "9931" : cfg.llm.port;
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
                else if (cfg.llm.backend_name == "kc")
                {
                    cfg.llm.port = vm.at("llm-port").defaulted() ? "5001" : cfg.llm.port;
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
                    && backend_iterator->second.as<std::string>() != "tg" && backend_iterator->second.as<std::string>() != "kc"
                    && backend_iterator->second.as<std::string>() != "vllm"))
                {
                    boost::nowide::cerr << "Tokenize には --backend llama-cpp、tg、kc、または vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_iterator->second.as<std::string>();
                cfg.llm.port = vm.at("llm-port").defaulted() ? (cfg.llm.backend_name == "tg" ? "5000"
                    : cfg.llm.backend_name == "kc" ? "5001" : cfg.llm.backend_name == "vllm" ? "8000" : "9931") : cfg.llm.port;
                if (action == "encode")
                {
                    if (cfg.llm.backend_name == "llama-cpp" && cfg.llm.tokenize_target.empty()) cfg.llm.tokenize_target = "/tokenize";
                    if (cfg.llm.backend_name == "kc" && cfg.llm.tokenize_target.empty()) cfg.llm.tokenize_target = "/api/extra/Tokenize";
                    if (cfg.llm.backend_name == "vllm" && cfg.llm.tokenize_target.empty()) cfg.llm.tokenize_target = "/tokenize";
                    cfg.command_mode = CommandMode::kTokenize;
                }
                else if (action == "decode")
                {
                    if (cfg.llm.token_ids.empty())
                    {
                        boost::nowide::cerr << "Tokenize decode には --llm-token-ids が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.llm.backend_name == "llama-cpp" && cfg.llm.detokenize_target.empty()) cfg.llm.detokenize_target = "/detokenize";
                    if (cfg.llm.backend_name == "kc" && cfg.llm.detokenize_target.empty()) cfg.llm.detokenize_target = "/api/extra/Detokenize";
                    if (cfg.llm.backend_name == "vllm" && cfg.llm.detokenize_target.empty()) cfg.llm.detokenize_target = "/detokenize";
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

