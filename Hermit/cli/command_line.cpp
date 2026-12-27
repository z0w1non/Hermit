#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>
#include <nlohmann/json.hpp>

#include "command_line.hpp"
#include "command_line_help_internal.hpp"
#include "cli/command_line_api_options_internal.hpp"
#include "cli/command_line_generation_internal.hpp"
#include "cli/command_line_backend_api_internal.hpp"
#include "cli/command_line_backend_management_internal.hpp"
#include "cli/command_line_comfyui_internal.hpp"
#include "cli/command_line_llm_task_internal.hpp"
#include "cli/command_line_media_internal.hpp"
#include "cli/command_line_models_internal.hpp"
#include "cli/command_line_ollama_service_internal.hpp"
#include "cli/command_line_sb_editor_internal.hpp"
#include "cli/command_line_server_internal.hpp"
#include "cli/command_line_stable_diffusion_api_internal.hpp"
#include "cli/command_line_text_api_internal.hpp"
#include "cli/command_line_text_generation_internal.hpp"
#include "cli/request_json_input_internal.hpp"
#include "config.hpp"
#include "filesystem.hpp"
#include "log.hpp"
#include "errors.hpp"
#include "string_utils.hpp"
#include "text_backend_catalog.hpp"

namespace hermit
{
    namespace command_line
    {
        static bool IsValidPort(std::string_view value)
        {
            unsigned int port{};
            const auto [end, error]{ std::from_chars(value.data(), value.data() + value.size(), port) };
            return error == std::errc{} && end == value.data() + value.size() && port >= 1 && port <= 65535;
        }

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
                        HERMIT_LOG(info) << "Variable configured";
                    }
                }
                else
                {
                    HERMIT_LOG(warning) << "Invalid variable definition; expected key=value";
                }
            }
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
                .style(po::command_line_style::default_style & ~po::command_line_style::allow_guessing)
                .run(), vm);
        }

        void ParseConfigStream(const boost::program_options::options_description& options_description, std::istream& config_stream, boost::program_options::variables_map& vm)
        {
            boost::program_options::store(boost::program_options::parse_config_file(config_stream, options_description), vm);
        }

        ParseResult Parse(int argc, char** argv, Config& cfg)
        {
            auto options_description{ std::make_unique<boost::program_options::options_description>(MakeOptionsDescription(cfg)) };
            std::unique_ptr<boost::program_options::options_description> all_options_description;
            boost::program_options::variables_map vm;

            try
            {
                ParseCommandLine(*options_description, argc, argv, vm);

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
                            ParseConfigStream(*options_description, config_stream, vm);
                        }
                    }
                }

                const auto value_or_empty = [&vm](const char* name)
                {
                    const auto iterator{ vm.find(name) };
                    return iterator == vm.end() ? std::string{} : iterator->second.as<std::string>();
                };
                const std::string command{ value_or_empty("command") };
                const std::string action{ value_or_empty("action") };
                const std::string backend{ value_or_empty("backend") };
                const std::string config_file{ value_or_empty("config") };
                const std::string base_path{ value_or_empty("path-base") };

                // Re-parse using only the options owned by this command/backend pair.
                // The first pass discovers selectors and config location; this strict pass
                // rejects options and INI keys that do not apply to the selected operation.
                all_options_description = std::move(options_description);
                options_description = std::make_unique<boost::program_options::options_description>(
                    MakeOptionsDescription(cfg, command, action, backend));
                vm.clear();
                ParseCommandLine(*options_description, argc, argv, vm);
                cfg.explicit_option_origins.clear();
                for (const auto& [name, value] : vm)
                    if (!value.defaulted()) cfg.explicit_option_origins.emplace_back(name, "cli");
                if (!config_file.empty())
                {
                    std::ifstream config_stream{ filesystem::StringToPathByBasePath(config_file, base_path) };
                    if (config_stream.is_open())
                    {
                        ParseConfigStream(*options_description, config_stream, vm);
                        for (const auto& [name, value] : vm)
                            if (!value.defaulted() && std::none_of(cfg.explicit_option_origins.begin(),
                                cfg.explicit_option_origins.end(), [&name](const auto& entry) { return entry.first == name; }))
                                cfg.explicit_option_origins.emplace_back(name, "ini");
                    }
                }

                boost::program_options::notify(vm);
                if (!detail::ValidateDedicatedJsonOptions(cfg)) return ParseResult::kProgramOptionsError;
                if (!detail::PrepareRequestJson(cfg, boost::nowide::cin)) return ParseResult::kProgramOptionsError;
                if (!cfg.llm.api_json_inspect.empty())
                {
                    const auto& mode{ cfg.llm.api_json_inspect };
                    if (((command == "tokenize" || command == "models") && mode != "wire")
                        || (mode == "sources" && command != "generate")
                        || (command == "generate" && backend != "ollama" && mode != "sources")
                        || (mode != "validate" && mode != "preview" && mode != "schema" && mode != "template" && mode != "wire" && mode != "sources"))
                    {
                        boost::nowide::cerr << "Invalid request-inspect mode.\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (mode != "wire" && mode != "sources" && vm.find("help") == vm.end()) return ParseResult::kSuccess;
                }
                const bool llm_api_backend{ backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                    || backend == "llama-cpp" || backend == "vllm" || backend == "ollama" || backend == "style-bert-vits2" };
                if (llm_api_backend)
                {
                    // Preserve the internal defaults without exposing transport overrides to fixed-route operations.
                    if (cfg.llm.api_method.empty()) cfg.llm.api_method = "GET";
                    if (cfg.llm.api_path.empty()) cfg.llm.api_path = "/";
                }
            }
            catch (const boost::program_options::unknown_option& error)
            {
                std::string name{ error.get_option_name() };
                name = name.substr(0, name.find('='));
                if (name.starts_with("--")) name.erase(0, 2);
                const auto* known{ all_options_description ? all_options_description->find_nothrow(name, false) : nullptr };
                boost::nowide::cerr << "unrecognised option";
                if (known) boost::nowide::cerr << " '--" << known->long_name() << "' は選択した操作では使えません";
                boost::nowide::cerr << "。command と backend を指定して --help を確認してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            catch (const boost::program_options::error&)
            {
                boost::nowide::cerr << "Invalid command-line or configuration value.\n";
                return ParseResult::kProgramOptionsError;
            }

            if (vm.find("help") != vm.end())
            {
                const auto selected_command{ vm.find("command") };
                const auto selected_backend{ vm.find("backend") };
                if (selected_command != vm.end())
                    detail::PrintScopedCommandLineHelp(*options_description,
                        selected_command->second.as<std::string>() == "generate",
                        selected_backend == vm.end() ? std::string{} : selected_backend->second.as<std::string>());
                else detail::PrintCommandLineHelp(*options_description);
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
            const bool has_generation_options{ cfg.text_generation.max_tokens.has_value()
                || cfg.text_generation.temperature.has_value()
                || cfg.text_generation.top_p.has_value()
                || cfg.text_generation.presence_penalty.has_value()
                || cfg.text_generation.frequency_penalty.has_value() };
            const bool openai_completion_command{ (command == "completions" || command == "chat-completions")
                && action_iterator != vm.end() && action_iterator->second.as<std::string>() == "create" };
            const bool responses_create_command{ command == "responses" && action_iterator != vm.end()
                && action_iterator->second.as<std::string>() == "create" };
            const bool messages_create_command{ command == "messages" && action_iterator != vm.end()
                && action_iterator->second.as<std::string>() == "create" };
            const bool native_generation_create_command{ (command == "native-chat" || command == "native-generate")
                && action_iterator != vm.end() && action_iterator->second.as<std::string>() == "create" };
            if (cfg.text_generation.seed && command != "generate" && !openai_completion_command)
            {
                boost::nowide::cerr << "--seed は generate と OpenAI-compatible completions/chat-completions create でのみ使えます。\n";
                return ParseResult::kProgramOptionsError;
            }
            const auto stop_sequence_option{ vm.find("stop-sequence") };
            const bool has_stop_sequences{ stop_sequence_option != vm.end() && !stop_sequence_option->second.defaulted() };
            if (has_stop_sequences)
            {
                const std::vector<std::string> stop_sequences{ stop_sequence_option->second.as<std::vector<std::string>>() };
                if (std::any_of(stop_sequences.begin(), stop_sequences.end(), [](const std::string& sequence) { return sequence.empty(); }))
                {
                    boost::nowide::cerr << "--stop-sequence は空でない文字列を指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            if (has_generation_options && command != "generate" && !openai_completion_command && !responses_create_command
                && !messages_create_command && !native_generation_create_command)
            {
                boost::nowide::cerr << "生成オプションは対応する text generation create 操作でのみ使用できます。\n";
                return ParseResult::kProgramOptionsError;
            }
            const auto seed_option{ vm.find("seed") };
            const auto iteration_seed_option{ vm.find("random-seed") };
            cfg.random_seed_explicit = iteration_seed_option != vm.end() && !iteration_seed_option->second.defaulted();
            if ((command == "generate" || openai_completion_command)
                && seed_option != vm.end() && !seed_option->second.defaulted()
                && iteration_seed_option != vm.end() && !iteration_seed_option->second.defaulted())
            {
                boost::nowide::cerr << "テキスト生成操作では --seed と --random-seed を同時に指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.text_generation.frequency_penalty
                && (!std::isfinite(*cfg.text_generation.frequency_penalty)
                    || *cfg.text_generation.frequency_penalty < -2.0 || *cfg.text_generation.frequency_penalty > 2.0))
            {
                boost::nowide::cerr << "--frequency-penalty は有限値 -2..2 で指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.text_generation.presence_penalty
                && (!std::isfinite(*cfg.text_generation.presence_penalty)
                    || *cfg.text_generation.presence_penalty < -2.0 || *cfg.text_generation.presence_penalty > 2.0))
            {
                boost::nowide::cerr << "--presence-penalty は有限値 -2..2 で指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.seed != -1 && (cfg.seed < 1 || cfg.seed > 999999))
            {
                boost::nowide::cerr << "--random-seed は -1 または1..999999で指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.number_iterations != -1 && cfg.number_iterations < 1)
            {
                boost::nowide::cerr << "--iteration-count は -1 または1以上で指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            if ((cfg.text_generation.max_tokens && *cfg.text_generation.max_tokens < 1)
                || (cfg.text_generation.temperature
                    && (!std::isfinite(*cfg.text_generation.temperature) || *cfg.text_generation.temperature < 0.0 || *cfg.text_generation.temperature > 1.0))
                || (cfg.text_generation.top_p
                    && (!std::isfinite(*cfg.text_generation.top_p)
                        || *cfg.text_generation.top_p < 0.0 || *cfg.text_generation.top_p > 1.0))
                || (cfg.text_generation.seed && (*cfg.text_generation.seed < 1 || *cfg.text_generation.seed > 999999)))
            {
                boost::nowide::cerr << "生成オプションの値が範囲外です: max-tokens は1以上、temperature/top-p は0..1、seed は1..999999です。\n";
                return ParseResult::kProgramOptionsError;
            }

            if (command == "generate")
            {
                const ParseResult result{ internal::ConfigureGenerationCommand(cfg, vm, has_generation_options) };
                if (result != ParseResult::kSuccess) return result;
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
            else if ((command == "shared-story" || command == "server-saves") && action_iterator != vm.end())
            {
                const ParseResult result{ internal::ConfigureKcServerFeatureCommand(command,
                    action_iterator->second.as<std::string>(), cfg, vm) };
                if (result != ParseResult::kSuccess) return result;
            }
            else if (action_iterator != vm.end() && (command == "usage" || command == "balance"
                || command == "cloud" || command == "account" || command == "blobs" || command == "web"))
            {
                ParseResult result{ ParseResult::kSuccess };
                const auto backend_iterator{ vm.find("backend") };
                if (command == "usage" && action_iterator->second.as<std::string>() == "show"
                    && backend_iterator != vm.end()
                    && backend_iterator->second.as<std::string>() == "text-generation-webui")
                {
                    cfg.llm.backend_name = "text-generation-webui";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
                    if ((!cfg.tg.billing_start_date.empty() && !text_generation::IsIsoCalendarDate(cfg.tg.billing_start_date))
                        || (!cfg.tg.billing_end_date.empty() && !text_generation::IsIsoCalendarDate(cfg.tg.billing_end_date)))
                    {
                        boost::nowide::cerr << "Text Generation Web UI billing dates must be valid calendar dates in YYYY-MM-DD format.\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.command_mode = CommandMode::kGetTgBillingUsage;
                }
                else
                {
                    result = internal::ConfigureOllamaServiceCommand(command,
                        action_iterator->second.as<std::string>(), cfg, vm);
                }
                if (result != ParseResult::kSuccess) return result;
            }
            else if (command == "editor" && action_iterator != vm.end())
            {
                const auto backend_iterator{ vm.find("backend") };
                if (backend_iterator == vm.end() || backend_iterator->second.as<std::string>() != "style-bert-vits2")
                {
                    boost::nowide::cerr << "editor <g2p|normalize> には --backend style-bert-vits2 が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "style-bert-vits2";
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
            else if (const std::optional<ParseResult> text_api_result{
                action_iterator == vm.end() ? std::nullopt : internal::ConfigureTextApiCommand(
                    command, action_iterator->second.as<std::string>(), cfg, vm) }; text_api_result.has_value())
            {
                if (*text_api_result != ParseResult::kSuccess) return *text_api_result;
            }
            else if (const std::optional<ParseResult> media_result{
                action_iterator == vm.end() ? std::nullopt : internal::ConfigureMediaCommand(
                    command, action_iterator->second.as<std::string>(), cfg, vm) }; media_result.has_value())
            {
                if (*media_result != ParseResult::kSuccess) return *media_result;
            }
            else if (const std::optional<ParseResult> llm_task_result{
                action_iterator == vm.end() ? std::nullopt : internal::ConfigureLlmTaskCommand(
                    command, action_iterator->second.as<std::string>(), cfg, vm) }; llm_task_result.has_value())
            {
                if (*llm_task_result != ParseResult::kSuccess) return *llm_task_result;
            }
            else if (command == "images" && action_iterator != vm.end())
            {
                return internal::ConfigureImageCommand(cfg, vm, action_iterator->second.as<std::string>());
            }
            else if (command == "videos" && action_iterator != vm.end())
            {
                return internal::ConfigureVideoCommand(cfg, vm, action_iterator->second.as<std::string>());
            }
            else if (const std::optional<ParseResult> backend_management_result{
                action_iterator == vm.end() ? std::nullopt : internal::ConfigureBackendManagementCommand(
                    command, action_iterator->second.as<std::string>(), cfg, vm) }; backend_management_result.has_value())
            {
                if (*backend_management_result != ParseResult::kSuccess) return *backend_management_result;
            }
            else if (command == "generation" && action_iterator != vm.end()
                && action_iterator->second.as<std::string>() != "stop")
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end() || backend_option->second.as<std::string>() != "koboldcpp"
                    || (action != "stream" && action != "check" && action != "abort" && action != "logprobs"))
                {
                    boost::nowide::cerr << "generation <stream|check|abort|logprobs> は --backend koboldcpp が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                bool valid_request_body{};
                if (!cfg.llm.api_options.empty())
                {
                    try
                    {
                        const nlohmann::json request = nlohmann::json::parse(cfg.llm.api_options);
                        if (action == "stream")
                        {
                            valid_request_body = request.is_object() && request.contains("prompt")
                                && request.at("prompt").is_string();
                        }
                        else if (action == "check" || action == "logprobs")
                        {
                            valid_request_body = request.is_object() && request.contains("genkey")
                                && request.at("genkey").is_string() && !request.at("genkey").get_ref<const std::string&>().empty();
                        }
                        else if (action == "abort")
                        {
                            valid_request_body = request.is_object() && (!request.contains("genkey")
                                || (request.at("genkey").is_string()
                                    && !request.at("genkey").get_ref<const std::string&>().empty()));
                        }
                    }
                    catch (const nlohmann::json::exception&)
                    {
                        valid_request_body = false;
                    }
                }
                if (((action == "stream" || action == "check" || action == "abort" || action == "logprobs")
                        && !cfg.llm.api_options.empty() && !valid_request_body)
                    || (action == "stream" && cfg.llm.api_options.empty()))
                {
                    boost::nowide::cerr << "generation stream には prompt を含む object の --request-json が必要です。check/logprobs には空でない string genkey、abort には省略可能な空でない string genkey を含む JSON object を指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.kc.generation_action = action;
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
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
                if (backend_option == vm.end() || backend_option->second.as<std::string>() != "text-generation-webui"
                    || (command == "generation" && action != "stop")
                    || (command == "logits" && action != "get")
                    || (command == "chat-prompt" && action != "create"))
                {
                    boost::nowide::cerr << "generation stop / logits get / chat-prompt create は --backend text-generation-webui が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (command != "generation" && cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << command << " には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "text-generation-webui";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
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
                    boost::nowide::cerr << "vertex-ai predict には --request-json が必要で、--request-body-file は使えません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                if (vm.at("http-path").defaulted()) cfg.llm.api_path = "/predict";
                if (cfg.llm.api_path.empty() || cfg.llm.api_path.front() != '/')
                {
                    boost::nowide::cerr << "vertex-ai predict の --http-path は '/' から始めてください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_content_type.empty()) cfg.llm.api_content_type = "application/json";
                cfg.llm.api_method = "POST";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kPredictLlamaCppVertexAi;
            }
            else if (command == "backend-api" && action_iterator != vm.end())
            {
                const auto backend_option{ vm.find("backend") };
                const std::string backend_name{ backend_option == vm.end()
                    ? cfg.llm.backend_name : backend_option->second.as<std::string>() };
                const auto backend_host_option{ vm.find("backend-host") };
                const auto backend_port_option{ vm.find("backend-port") };
                const bool backend_host_defaulted{ backend_name == "style-bert-vits2"
                    && (backend_host_option == vm.end() || backend_host_option->second.defaulted()) };
                const bool backend_port_defaulted{ backend_port_option == vm.end()
                    || backend_port_option->second.defaulted() };
                const ParseResult result{ internal::ConfigureBackendApiCommand(
                    action_iterator->second.as<std::string>(), cfg, backend_name,
                    backend_option != vm.end(), backend_host_defaulted, backend_port_defaulted) };
                if (result != ParseResult::kSuccess) return result;
            }
            else if (command == "comfyui" && action_iterator != vm.end())
            {
                const ParseResult result{ internal::ConfigureComfyuiCommand(
                    action_iterator->second.as<std::string>(), cfg) };
                if (result != ParseResult::kSuccess) return result;
            }
            else if (command == "stable-diffusion-api" && action_iterator != vm.end())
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
                    boost::nowide::cerr << "embeddings create には --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama> が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_iterator->second.as<std::string>();
                if (cfg.llm.model.empty() && cfg.llm.backend_name != "text-generation-webui")
                {
                    boost::nowide::cerr << "embeddings create には --model が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const auto* backend{ FindTextBackend(cfg.llm.backend_name) };
                if (!backend)
                {
                    boost::nowide::cerr << "embeddings create は指定 backend に対応していません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (vm.at("backend-port").defaulted()) cfg.backend_connection.port = backend->default_port;
                if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = backend->embedding_target;
                cfg.command_mode = CommandMode::kCreateEmbeddings;
            }
            else if (command == "tokenize" && action_iterator != vm.end())
            {
                const auto backend_iterator{ vm.find("backend") };
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto* backend{ backend_iterator == vm.end() ? nullptr
                    : FindTextBackend(backend_iterator->second.as<std::string>()) };
                if (!backend || backend->tokenize_target.empty())
                {
                    boost::nowide::cerr << "tokenize には --backend llama-cpp、text-generation-webui、koboldcpp、または vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_iterator->second.as<std::string>();
                if (vm.at("backend-port").defaulted())
                    cfg.backend_connection.port = backend->default_port;
                if (action == "encode")
                {
                    if (cfg.llm.backend_name != "text-generation-webui" && cfg.llm.tokenize_target.empty())
                        cfg.llm.tokenize_target = backend->tokenize_target;
                    cfg.command_mode = CommandMode::kTokenize;
                }
                else if (action == "decode")
                {
                    if (cfg.llm.token_ids.empty())
                    {
                        boost::nowide::cerr << "tokenize decode には --token-ids が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (std::any_of(cfg.llm.token_ids.begin(), cfg.llm.token_ids.end(), [](int token_id) { return token_id < 0; }))
                    {
                        boost::nowide::cerr << "--token-ids には0以上の整数を指定してください。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.llm.backend_name != "text-generation-webui" && cfg.llm.detokenize_target.empty())
                        cfg.llm.detokenize_target = backend->detokenize_target;
                    cfg.command_mode = CommandMode::kDetokenize;
                }
                else
                {
                    boost::nowide::cerr << "tokenize の操作は encode または decode です。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (command == "grammar" && action_iterator != vm.end()
                && action_iterator->second.as<std::string>() == "convert")
            {
                const auto backend_iterator{ vm.find("backend") };
                if (backend_iterator == vm.end() || backend_iterator->second.as<std::string>() != "koboldcpp"
                    || cfg.kc.json_to_grammar_options.empty())
                {
                    boost::nowide::cerr << "grammar convert は --backend koboldcpp と --koboldcpp-json-to-grammar が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kKc)->default_port : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kConvertKcJsonToGrammar;
            }
            else
            {
                boost::nowide::cerr << "未対応のコマンドです。\n";
                return ParseResult::kProgramOptionsError;
            }

            if (!IsValidPort(cfg.backend_connection.port))
            {
                boost::nowide::cerr << "--backend-port は10進数の1から65535で指定してください。\n";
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
            try
            {
                log::InitLog(cfg.verbose, log_file_path, cfg.log_level);
            }
            catch (const FileOpenException&)
            {
                log::InitLog(true, std::nullopt, cfg.log_level);
                boost::nowide::cerr << "Hermit: warning: file logging is unavailable; continuing with stderr logging.\n";
            }
            catch (const std::filesystem::filesystem_error&)
            {
                log::InitLog(true, std::nullopt, cfg.log_level);
                boost::nowide::cerr << "Hermit: warning: file logging is unavailable; continuing with stderr logging.\n";
            }
            catch (const std::ios_base::failure&)
            {
                log::InitLog(true, std::nullopt, cfg.log_level);
                boost::nowide::cerr << "Hermit: warning: file logging is unavailable; continuing with stderr logging.\n";
            }

            ParseUserDefinedVariables(cfg.user_defined_variables, cfg.ctx);
        }
    } // namespace command_line

} // namespace Hermit


