#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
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
#include <boost/tokenizer.hpp>
#include <nlohmann/json.hpp>

#include "command_line.hpp"
#include "cli/command_line_models_internal.hpp"
#include "cli/command_line_ollama_service_internal.hpp"
#include "cli/command_line_sb_editor_internal.hpp"
#include "cli/command_line_server_internal.hpp"
#include "cli/command_line_stable_diffusion_api_internal.hpp"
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

        namespace
        {
            bool IsOpenAiCompatibleTextBackend(std::string_view backend_name)
            {
                return backend_name == "text-generation-webui" || backend_name == "koboldcpp" || backend_name == "lm-studio"
                    || backend_name == "llama-cpp" || backend_name == "vllm" || backend_name == "ollama";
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

            std::string GetOpenAiCompatibleTextPort(std::string_view backend_name)
            {
                return backend_name == "text-generation-webui" ? "5000"
                    : backend_name == "koboldcpp" ? "5001" : backend_name == "lm-studio" ? "1234"
                    : backend_name == "llama-cpp" ? "9931" : backend_name == "vllm" ? "8000" : "11434";
            }

            bool IsOpenAiCompatibleTextRoute(std::string_view command, std::string_view backend_name, std::string_view path)
            {
                const std::string versioned_path{ command == "completions" ? "/v1/completions" : "/v1/chat/completions" };
                if (path == versioned_path) return true;
                if (backend_name == "llama-cpp"
                    && path == (command == "completions" ? "/completions" : "/chat/completions")) return true;
                if (command == "chat-completions" && backend_name == "koboldcpp" && path == "/chat/completions") return true;
                return backend_name == "lm-studio"
                    && path == (command == "completions" ? "/api/v0/completions" : "/api/v0/chat/completions");
            }

            ParseResult ApplyModelOption(
                Config& cfg, const boost::program_options::variables_map& vm, std::string_view command_name)
            {
                const auto option{ vm.find("model") };
                if (option == vm.end() || option->second.defaulted()) return ParseResult::kSuccess;

                std::optional<nlohmann::json> parsed_body;
                try { parsed_body.emplace(nlohmann::json::parse(cfg.llm.api_options)); }
                catch (const nlohmann::json::exception&)
                {
                    boost::nowide::cerr << command_name << " create の --request-json は JSON object で指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!parsed_body->is_object())
                {
                    boost::nowide::cerr << command_name << " create の --request-json は JSON object で指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                nlohmann::json body = std::move(*parsed_body);
                body["model"] = cfg.llm.model;
                cfg.llm.api_options = body.dump();
                return ParseResult::kSuccess;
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
                try { body = Json::parse(cfg.llm.api_options); }
                catch (const Json::exception&)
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
                try { body = nlohmann::json::parse(cfg.llm.api_options); }
                catch (const nlohmann::json::exception&)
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
                try { body = nlohmann::json::parse(cfg.llm.api_options); }
                catch (const nlohmann::json::exception&)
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
                try { body = nlohmann::json::parse(cfg.llm.api_options); }
                catch (const nlohmann::json::exception&)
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
        } // namespace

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
                options_description = std::make_unique<boost::program_options::options_description>(
                    MakeOptionsDescription(cfg, command, action, backend));
                vm.clear();
                ParseCommandLine(*options_description, argc, argv, vm);
                if (!config_file.empty())
                {
                    std::ifstream config_stream{ filesystem::StringToPathByBasePath(config_file, base_path) };
                    if (config_stream.is_open())
                    {
                        ParseConfigStream(*options_description, config_stream, vm);
                    }
                }

                boost::program_options::notify(vm);
                const bool llm_api_backend{ backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                    || backend == "llama-cpp" || backend == "vllm" || backend == "ollama" || backend == "style-bert-vits2" };
                if (llm_api_backend)
                {
                    // Preserve the internal defaults without exposing transport overrides to fixed-route operations.
                    if (cfg.llm.api_method.empty()) cfg.llm.api_method = "GET";
                    if (cfg.llm.api_path.empty()) cfg.llm.api_path = "/";
                }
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
                    << "  Hermit generate --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama|stable-diffusion-webui|style-bert-vits2|comfyui> [--seed <n>] [options]\n"
                    << "  Hermit server <start|stop> [options]\n"
                    << "  Hermit server shutdown --backend koboldcpp [options]\n"
                    << "  Hermit server slots --backend llama-cpp [--llama-cpp-fail-on-no-slot] [options]\n"
                    << "  Hermit slot-cache <save|restore|erase> --backend llama-cpp --llama-cpp-slot-id <id> [--llama-cpp-slot-cache-file <name>] [options]\n"
                    << "  Hermit server metrics --backend llama-cpp [--model <model-id>] [options]\n"
                    << "  Hermit server properties --backend llama-cpp [--model <model-id>] [options]\n"
                    << "  Hermit server properties --backend koboldcpp [options]\n"
                    << "  Hermit models list --backend <lm-studio|llama-cpp|vllm|ollama|text-generation-webui|koboldcpp> [options]\n"
                    << "  Hermit models <load|unload> --backend llama-cpp --model <model> [options]\n"
                    << "  Hermit models download --backend llama-cpp --model-action-json <json> [options]\n"
                    << "  Hermit models delete --backend llama-cpp --model <model> [--model-action-json <json>] [options]\n"
                    << "  Hermit models openai-list --backend <text-generation-webui|koboldcpp|lm-studio|ollama> [options]\n"
                    << "  Hermit models openai-show --backend <text-generation-webui|ollama> --model <model> [options]\n"
                    << "  Hermit models show --backend <lm-studio|ollama|koboldcpp> --model <model> [options]\n"
                    << "  Hermit models running --backend <ollama|koboldcpp> [options]\n"
                    << "  Hermit models version --backend ollama [options]\n"
                    << "  Hermit models ollama-version --backend koboldcpp [options]\n"
                    << "  Hermit models admin-list --backend koboldcpp --api-key <admin-password> [options]\n"
                    << "  Hermit admin-state <check|clear> --backend koboldcpp --api-key <admin-password> [options]\n"
                    << "  Hermit admin-state <save|load> --backend koboldcpp --api-key <admin-password> --request-json '{\"slot\":0}' [options]\n"
                    << "  Hermit shared-story get --backend koboldcpp [options]\n"
                    << "  Hermit shared-story status --backend koboldcpp [--request-json <JSON>] [options]\n"
                    << "  Hermit shared-story set --backend koboldcpp --request-json <JSON> [options]\n"
                    << "  Hermit server-saves list --backend koboldcpp [options]\n"
                    << "  Hermit server-saves <load|save> --backend koboldcpp --request-json <JSON> [options]\n"
                    << "  Hermit models recommendations --backend ollama [options]\n"
                    << "  Hermit usage show --backend text-generation-webui [--text-generation-webui-usage-start-date <YYYY-MM-DD>] [--text-generation-webui-usage-end-date <YYYY-MM-DD>] [options]\n"
                    << "  Hermit usage show --backend ollama [--ollama-usage-range <24h|7d|30d>] [--ollama-usage-scope <self|team>] [--ollama-usage-group-by model] [options]\n"
                    << "  Hermit balance show --backend ollama [options]\n"
                    << "  Hermit cloud status --backend ollama [options]\n"
                    << "  Hermit account <show|signout|disconnect> --backend ollama [options]\n"
                    << "  Hermit blobs <exists|create> --backend ollama --ollama-blob-digest sha256:<64-lowercase-hex> [--request-body-file <file>] [options]\n"
                    << "  Hermit web search --backend ollama --query <query> [--ollama-web-target <hosted|local>] [--ollama-web-max-results <1-10>] [options]\n"
                    << "  Hermit web search --backend koboldcpp --query <query> [options]\n"
                    << "  Hermit web fetch --backend ollama --ollama-web-url <url> [--ollama-web-target <hosted|local>] [options]\n"
                    << "  Hermit models <load|unload|download|download-status> --backend lm-studio --model-action-json <json> [options]\n"
                    << "  Hermit responses create --backend <koboldcpp|lm-studio|llama-cpp|ollama> --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [options]\n"
                    << "  Hermit responses compact --backend ollama --request-json <json> [options]\n"
                    << "  Hermit responses count-tokens --backend llama-cpp --request-json <json> [options]\n"
                    << "  Hermit completions create --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama> --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--seed <n>] [--stop-sequence <text>...] [--http-path <route>] [options]\n"
                    << "  Hermit chat-completions create --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama> --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--seed <n>] [--stop-sequence <text>...] [--http-path <route>] [options]\n"
                    << "  Hermit chat-completions count-tokens --backend llama-cpp --request-json <json> [options]\n"
                    << "  Hermit native-chat create --backend lm-studio --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [options]\n"
                    << "  Hermit native-chat create --backend ollama --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [options]\n"
                    << "  Hermit native-generate create --backend ollama --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [options]\n"

                    << "  Hermit decisions create --backend <lm-studio|vllm> --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit messages create --backend <text-generation-webui|koboldcpp|lm-studio|vllm|llama-cpp|ollama> --request-json <json> [--model <id>] [--max-tokens <n>] [--stop-sequence <text>...] [options]\n"
                    << "  Hermit messages count-tokens --backend <vllm|llama-cpp> --request-json <json> [options]\n"
                    << "  Hermit systemone create --backend <lm-studio|ollama|vllm> --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit completion create --backend llama-cpp --request-json <json> [--http-path </completion|/completions>] [options]\n"
                    << "  Hermit infill complete --backend llama-cpp --request-json <json> [options]\n"
                    << "  Hermit speech create --backend llama-cpp --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit speech create --backend llama-cpp [--http-path /tts] --request-body-file <multipart-body> --request-content-type <type> [options]\n"
                    << "  Hermit speech create --backend ollama|vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit audio generate --backend vllm --request-json <json> [--model <id>] [--output-file <path>] [options]\n"
                    << "  Hermit speech batch --backend vllm --request-json <json> [--model <id>] [--output-file <path>] [options]\n"
                    << "  Hermit speech create --backend koboldcpp --request-json <json> [options]\n"
                    << "  Hermit speech stream --backend vllm (--prompt <text>|--prompt-file <file>) [--model <id>] [options]\n"
                    << "  Hermit speech speakers --backend koboldcpp [options]\n"
                    << "  Hermit voices list --backend vllm [options]\n"
                    << "  Hermit voices upload --backend vllm --input-audio <file> --voice-name <name> --consent-record-id <id> [--voice-reference-text <text>] [--voice-description <text>] [--replace-voice] [options]\n"
                    << "  Hermit voices delete --backend vllm --voice-name <name> [options]\n"
                    << "  Hermit music prepare --backend koboldcpp --request-json <json> [options]\n"
                    << "  Hermit music generate --backend koboldcpp (--request-json <json>|--request-body-file <plan.json>) [options]\n"
                    << "  Hermit music transcribe --backend koboldcpp [--input-audio <audio-file>] [--request-json <json>] [options]\n"
                    << "  Hermit speech transcribe --backend koboldcpp [--input-audio <wav|mp3|flac>] [--request-json <json>] [options]\n"
                    << "  Hermit speech transcribe --backend llama-cpp --request-body-file <multipart-body> --request-content-type <multipart-content-type> [options]\n"
                    << "  Hermit speech transcribe --backend text-generation-webui --input-audio <audio-file> [--model <whisper-model>] [--request-json <json>] [options]\n"
                    << "  Hermit speech transcribe --backend vllm --input-audio <audio-file> --model <model> [--request-json <json>] [options]\n"
                    << "  Hermit speech translate --backend vllm --input-audio <audio-file> --model <model> [--request-json <json>] [options]\n"
                    << "  Hermit speech transcribe|translate --backend ollama --input-audio <audio-file> --model <model> [--request-json <json>] [options]\n"
                    << "  Hermit speech realtime-transcribe --backend llama-cpp --input-audio <pcm16-mono> [--llama-cpp-realtime-sample-rate <rate>] [options]\n"
                    << "  Hermit speech realtime-transcribe --backend vllm --input-audio <pcm16-mono> --model <id> [options]\n"
                    << "  Hermit speech duplex --backend vllm --model <id> --request-json <session-config> --websocket-send <JSON event>... [options]\n"
                    << "  Hermit robot-policy session --backend vllm --request-json <session-script> [options]\n"
                    << "  Hermit chat-control reasoning-end --backend llama-cpp --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit stream-session <resume|lookup|cancel> --backend llama-cpp [options]\n"
                    << "  Hermit apply-template create --backend llama-cpp --request-json <json> [options]\n"
                    << "  Hermit vertex-ai predict --backend llama-cpp --request-json <json> [--http-path /predict] [options]\n"
                    << "  Hermit batch-chat create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit rerank create --backend <vllm|llama-cpp> --request-json <json> [--model <id>] [--http-path <path>] [options]\n"
                    << "  Hermit pooling create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit classify create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit score create --backend vllm --request-json <json> [--model <id>] [--http-path /score|/v1/score] [options]\n"
                    << "  Hermit generative-score create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit token-generation create --backend vllm --request-json <json> [options]\n"
                    << "  Hermit render create --backend vllm --http-path </v1/completions/render|/v1/chat/completions/render|/v1/messages/render|/v1/responses/render|/cohere/v2/chat/render> --request-json <json> [options]\n"
                    << "  Hermit derender create --backend vllm --http-path </v1/completions/derender|/v1/chat/completions/derender> --request-json <json> [options]\n"
                    << "  Hermit cohere-embed create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit cohere-chat create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit cohere-chat stream --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit moderations create --backend text-generation-webui --request-json <json> [options]\n"
                    << "  Hermit images generate --backend <text-generation-webui|koboldcpp|vllm> --request-json <json> [options]\n"
                << "  Hermit images edit --backend koboldcpp --input-image <file> --request-json <json> [--input-images <files...>] [--input-mask <file>] [--output-file <file>] [options]\n"
                    << "  Hermit images edit --backend vllm --request-json <json> [--input-image <file>] [--input-images <files...>] [--input-mask <file>] [--output-file <file>] [options]\n"
                << "  Hermit images segment --backend vllm --input-image <file> [--request-json <json>] [options]\n"
                    << "  Hermit videos create --backend vllm --request-json <json> [--video-upload <field=path> ...] [options]\n"
                    << "  Hermit videos create-sync --backend vllm --request-json <json> --output-file <file> [--video-upload <field=path> ...] [options]\n"
                    << "  Hermit videos stream --backend vllm --video-stream-events-file <json> [--request-json <session-config>] [--model <id>] [options]\n"
                    << "  Hermit videos stream-output --backend vllm --request-json <session-start> --output-file <file> [--model <id>] [options]\n"
                    << "  Hermit videos segment --backend vllm --input-video <file> [--request-json <json>] [--model <id>] [options]\n"
                    << "  Hermit videos depth --backend vllm --input-video <file> [--request-json <json>] [--model <id>] [--output-file <base>] [options]\n"
                    << "  Hermit videos bodies --backend vllm --input-video <file> [--request-json <json>] [--video-frames-file <json>] [--video-intrinsics-file <json>] [--model <id>] [--output-file <base>] [options]\n"
                    << "  Hermit videos list --backend vllm [options]\n"
                    << "  Hermit videos show --backend vllm --video-id <id> [options]\n"
                    << "  Hermit videos content --backend vllm --video-id <id> [--video-variant <video|lidar>] --output-file <file> [options]\n"
                    << "  Hermit videos delete --backend vllm --video-id <id> [options]\n"
                    << "  Hermit images interrogate --backend koboldcpp --input-image <file> [--request-json <json>] [options]\n"
                    << "  Hermit images progress --backend koboldcpp [--request-json <json>] [options]\n"
                    << "  Hermit images cached-result --backend koboldcpp --request-json <json> [options]\n"
                    << "  Hermit images samplers --backend koboldcpp [options]\n"
                    << "  Hermit images models --backend koboldcpp [options]\n"
                    << "  Hermit images options --backend koboldcpp [options]\n"
                    << "  Hermit images latent-upscale-modes --backend koboldcpp [options]\n"
                    << "  Hermit images schedulers --backend koboldcpp [options]\n"
                    << "  Hermit images upscalers --backend koboldcpp [options]\n"
                    << "  Hermit images upscale --backend koboldcpp --input-image <file> [--request-json <json>] [--output-file <file>] [options]\n"
                    << "  Hermit images upscale-batch --backend koboldcpp [--input-image <file>] --input-images <files...> [--request-json <json>] [--output-file <prefix>] [options]\n"
                    << "  Hermit health check --backend text-generation-webui [options]\n"
                    << "  Hermit health check --backend llama-cpp [options]\n"
                    << "  Hermit health check --backend ollama [options]\n"
                    << "  Hermit health <check|ready> --backend vllm [--vllm-server-health-timeout-seconds <seconds>] [options]\n"
                    << "  Hermit server <version|load|metrics|tokenizer-info|info|ping|invocations|scale-elastic-ep|is-scaling-elastic-ep|fault-tolerance-apply|fault-tolerance-status|pause|resume|is-paused|weight-info|world-size|is-sleeping|sleep|wake-up|omni-sleep|omni-wake-up|release-kv-cache|reset-prefix-cache|reset-mm-cache|reset-encoder-cache|checkpoint-prepare|checkpoint-status|checkpoint-restore|start-profile|stop-profile|init-weight-transfer|start-weight-update|update-weights|finish-weight-update|set-weight-version|shutdown-weight-transfer|abort-requests|abort-token-requests|collective-rpc> --backend vllm [options]\n"
                    << "  Hermit generation stop --backend text-generation-webui [options]\n"
                    << "  Hermit generation stream --backend koboldcpp --request-json <json> [options]\n"
                    << "  Hermit generation <check|abort|logprobs> --backend koboldcpp [--request-json '{\"genkey\":\"...\"}'] [options]\n"
                    << "  Hermit logits get --backend text-generation-webui --request-json <json> [options]\n"
                    << "  Hermit chat-prompt create --backend text-generation-webui --request-json <json> [options]\n"
                    << "  Hermit loras list --backend text-generation-webui [options]\n"
                    << "  Hermit loras <load|unload> --backend text-generation-webui [--model-action-json <json>] [options]\n"
                    << "  Hermit loras <list|load|unload|sagemaker-load|sagemaker-unload> --backend vllm [--model-action-json <json>] [options]\n"
                    << "  Hermit loras list --backend llama-cpp [options]\n"
                    << "  Hermit loras list --backend koboldcpp [options]\n"
                    << "  Hermit loras set --backend llama-cpp --request-json <json-array> [options]\n"
                    << "  Hermit backend-api request --backend <text-generation-webui|koboldcpp|style-bert-vits2|lm-studio|llama-cpp|vllm|ollama> --http-path <path> [options]\n"
                    << "  Hermit backend-api mcp --backend koboldcpp --request-json <JSON-RPC request> [options]\n"
                    << "  Hermit backend-api stream --backend <text-generation-webui|koboldcpp|style-bert-vits2|lm-studio|llama-cpp|vllm|ollama> --http-path <path> [options]\n"
                    << "  Hermit backend-api handshake --backend <text-generation-webui|koboldcpp|style-bert-vits2|lm-studio|llama-cpp|vllm|ollama> --http-path <path> [options]\n"
                    << "  Hermit backend-api websocket --backend <text-generation-webui|koboldcpp|style-bert-vits2|lm-studio|llama-cpp|vllm|ollama> --http-path <path> --websocket-receive-count <n> [--websocket-send <JSON event> ...] [--websocket-send-binary-file <file> ...]\n"
                    << "  Hermit comfyui websocket --comfyui-api-path <path> --comfyui-api-websocket-receive-count <n> [--comfyui-api-websocket-send <JSON frame> ...] [--comfyui-api-websocket-send-binary-file <file> ...] [options]\n"
                    << "  Hermit comfyui <queue|queue-update|history|history-item|history-update|interrupt|free|events|object-info|models|models-folder|models-experimental|models-experimental-folder|model-preview|embeddings|extensions|features|upload-image|upload-mask|asset-upload|asset-create-from-hash|asset-list|asset-get|asset-content|asset-update|asset-delete|asset-hash-exists|asset-tags|asset-tags-refine|asset-tags-add|asset-tags-remove|asset-seed|asset-seed-status|asset-seed-cancel|asset-prune|asset-export|asset-export-status|asset-export-url|asset-export-download|view|view-metadata|system-stats|default-workflow|users|user-create|userdata-list|userdata-list-v2|userdata-get|userdata-put|userdata-delete|userdata-move|settings-get|settings-set|subgraphs|subgraph|node-replacements|jobs|job|job-cancel|jobs-cancel> [options]\n"
                    << "  Hermit stable-diffusion-api <request|stream|websocket|gradio|gradio-call|routes|pending-tasks|internal-progress|quicksettings-hint|ping|profile-startup|sysinfo|sysinfo-download|progress|interrogate|interrupt|skip|extra-single-image|extra-batch-images|png-info|options|options-set|create-embedding|create-hypernetwork|train-embedding|train-hypernetwork|cmd-flags|samplers|schedulers|upscalers|latent-upscale-modes|stable-diffusion-webui-models|stable-diffusion-webui-vae|hypernetworks|face-restorers|realesrgan-models|prompt-styles|embeddings|memory|scripts|script-info|extensions|refresh-embeddings|refresh-checkpoints|refresh-vae|unload-checkpoint|reload-checkpoint|server-kill|server-restart|server-stop> [options]\n"
                    << "  Hermit models <create|copy|delete|pull|push> --backend ollama --model-action-json <json> [options]\n"
                    << "  Hermit models info --backend text-generation-webui [options]\n"
                    << "  Hermit models editor-list --backend style-bert-vits2 [options]\n"
                    << "  Hermit editor version --backend style-bert-vits2 [options]\n"
                    << "  Hermit editor <g2p|normalize> --backend style-bert-vits2 --prompt <text> [options]\n"
                    << "  Hermit editor <synthesis|multi-synthesis> --backend style-bert-vits2 --request-json <json> --style-bert-vits2-output-file <file> [options]\n"
                    << "  Hermit editor <dictionary-list|dictionary-add|dictionary-update|dictionary-delete> --backend style-bert-vits2 [options]\n"
                    << "  Hermit models <info|model|max-length|max-context-length|soft-prompt|soft-prompts-list|version|true-max-context-length|performance|preloadstory> --backend koboldcpp [options]\n"
                    << "  Hermit models reload-config --backend koboldcpp --koboldcpp-config-filename <filename> [--model-action-json <json>] [options]\n"
                    << "  Hermit models <load|unload> --backend text-generation-webui [--model-action-json <json>] [options]\n"
                    << "  Hermit embeddings create --backend text-generation-webui [options]\n"
                    << "  Hermit embeddings create --backend <koboldcpp|lm-studio|llama-cpp|vllm|ollama> --model <model> [options]\n"
                    << "  Hermit tokenize encode --backend <llama-cpp|text-generation-webui|koboldcpp|vllm> [options]\n"
                    << "  Hermit tokenize decode --backend <llama-cpp|text-generation-webui|koboldcpp|vllm> --token-ids <id...> [options]\n"
                    << "  Hermit grammar convert --backend koboldcpp --koboldcpp-json-to-grammar <json> [options]\n"
                    << "  Hermit png extract [options]\n\n"
                    << "設定ファイルの値よりコマンドラインの値が優先されます。\n\n"
                    << *options_description << '\n';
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
                const auto backend_iterator{ vm.find("backend") };
                if (action_iterator != vm.end() || backend_iterator == vm.end() || backend_iterator->second.as<std::string>().empty())
                {
                    boost::nowide::cerr << "generate には --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama|stable-diffusion-webui|style-bert-vits2|comfyui> が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string backend{ backend_iterator->second.as<std::string>() };
                if (backend != "text-generation-webui" && backend != "koboldcpp" && backend != "lm-studio" && backend != "llama-cpp"
                    && backend != "vllm" && backend != "ollama" && backend != "stable-diffusion-webui" && backend != "style-bert-vits2" && backend != "comfyui")
                {
                    boost::nowide::cerr << "未対応の生成バックエンドです: " << backend << '\n';
                    return ParseResult::kProgramOptionsError;
                }
                const auto is_explicit_option = [&vm](const char* option_name)
                {
                    const auto option{ vm.find(option_name) };
                    return option != vm.end() && !option->second.defaulted();
                };
                if (cfg.llm.mode == LlmMode::kChatCompletions
                    && (is_explicit_option("generation-prefix") || is_explicit_option("generation-suffix")))
                {
                    boost::nowide::cerr << "--generation-prefix と --generation-suffix は --generation-mode completions でのみ使えます。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.mode == LlmMode::kCompletions && is_explicit_option("chat-file"))
                {
                    boost::nowide::cerr << "--chat-file は --generation-mode chat-completions でのみ使えます。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (backend == "koboldcpp")
                {
                    if (cfg.kc.common.max_context_length < 1)
                    {
                        boost::nowide::cerr << "--koboldcpp-max-context-length は1以上で指定してください。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!std::isfinite(cfg.kc.common.dynatemp_range) || cfg.kc.common.dynatemp_range < -5.0
                        || cfg.kc.common.dynatemp_range > 5.0)
                    {
                        boost::nowide::cerr << "--koboldcpp-dynamic-temperature-range は有限値で -5 から 5 の範囲で指定してください。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.kc.common.dry_penalty_last_n < 0)
                    {
                        boost::nowide::cerr << "--koboldcpp-dry-penalty-last-n は0以上で指定してください。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    const auto& sampler_order{ cfg.kc.common.sampler_order };
                    if (!sampler_order.empty())
                    {
                        std::vector<bool> seen(sampler_order.size());
                        if (sampler_order.size() < 6
                            || std::any_of(sampler_order.begin(), sampler_order.end(), [&seen](int sampler)
                                {
                                    if (sampler < 0 || static_cast<std::size_t>(sampler) >= seen.size()
                                        || seen[static_cast<std::size_t>(sampler)])
                                    {
                                        return true;
                                    }
                                    seen[static_cast<std::size_t>(sampler)] = true;
                                    return false;
                                }))
                        {
                            boost::nowide::cerr << "--koboldcpp-sampler-order は6個以上の要素からなる0始まりの連続整数の順列で指定してください。\n";
                            return ParseResult::kProgramOptionsError;
                        }
                    }
                    if (cfg.llm.mode == LlmMode::kChatCompletions)
                    {
                        if (is_explicit_option("koboldcpp-memory") || is_explicit_option("koboldcpp-replace-instruct-placeholders"))
                        {
                            boost::nowide::cerr << "--koboldcpp-memory と --koboldcpp-replace-instruct-placeholders は KoboldCpp の --generation-mode completions でのみ使えます。\n";
                            return ParseResult::kProgramOptionsError;
                        }
                    }
                    else if (is_explicit_option("koboldcpp-images"))
                    {
                        boost::nowide::cerr << "--koboldcpp-images は KoboldCpp の --generation-mode chat-completions でのみ使えます。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                else if (backend == "text-generation-webui")
                {
                    if (cfg.llm.mode == LlmMode::kChatCompletions)
                    {
                        if (is_explicit_option("text-generation-webui-echo")
                            || is_explicit_option("text-generation-webui-logprobs")
                            || is_explicit_option("text-generation-webui-response-count")
                            || is_explicit_option("text-generation-webui-suffix"))
                        {
                            boost::nowide::cerr << "Text Generation Web UI の --text-generation-webui-echo、--text-generation-webui-logprobs、--text-generation-webui-response-count、--text-generation-webui-suffix は --generation-mode completions でのみ使えます。\n";
                            return ParseResult::kProgramOptionsError;
                        }
                        if (is_explicit_option("text-generation-webui-stream"))
                        {
                            boost::nowide::cerr << "--text-generation-webui-stream は Text Generation Web UI の --generation-mode completions でのみ使えます。\n";
                            return ParseResult::kProgramOptionsError;
                        }
                    }
                    else if (is_explicit_option("text-generation-webui-negative-prompt"))
                    {
                        boost::nowide::cerr << "--text-generation-webui-negative-prompt は Text Generation Web UI の --generation-mode chat-completions でのみ使えます。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.tg.common.stream && is_explicit_option("text-generation-webui-response-count"))
                    {
                        boost::nowide::cerr << "--text-generation-webui-response-count は Text Generation Web UI streaming と併用できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                else if (backend == "stable-diffusion-webui")
                {
                    static constexpr std::array txt2img_only_options{
                        "stable-diffusion-webui-txt2img-target",
                        "stable-diffusion-webui-enable-high-resolution",
                        "stable-diffusion-webui-first-pass-image",
                        "stable-diffusion-webui-first-phase-width",
                        "stable-diffusion-webui-first-phase-height",
                        "stable-diffusion-webui-high-resolution-scale",
                        "stable-diffusion-webui-high-resolution-upscaler",
                        "stable-diffusion-webui-high-resolution-second-pass-steps",
                        "stable-diffusion-webui-high-resolution-resize-width",
                        "stable-diffusion-webui-high-resolution-resize-height",
                        "stable-diffusion-webui-high-resolution-checkpoint-name"
                    };
                    static constexpr std::array img2img_only_options{
                        "stable-diffusion-webui-img2img-target",
                        "stable-diffusion-webui-initial-images",
                        "stable-diffusion-webui-img2img-seed-resize-from-height",
                        "stable-diffusion-webui-img2img-seed-resize-from-width",
                        "stable-diffusion-webui-resize-mode",
                        "stable-diffusion-webui-image-guidance-scale",
                        "stable-diffusion-webui-mask",
                        "stable-diffusion-webui-mask-blur-x",
                        "stable-diffusion-webui-mask-blur-y",
                        "stable-diffusion-webui-mask-blur",
                        "stable-diffusion-webui-mask-round",
                        "stable-diffusion-webui-inpainting-fill",
                        "stable-diffusion-webui-inpaint-full-resolution",
                        "stable-diffusion-webui-inpaint-full-resolution-padding",
                        "stable-diffusion-webui-inpainting-mask-invert",
                        "stable-diffusion-webui-initial-noise-multiplier",
                        "stable-diffusion-webui-latent-mask"
                    };
                    std::string_view unsupported_option;
                    if (cfg.stable_diffusion.mode == StableDiffusionMode::kTxt2img)
                    {
                        for (const char* option : img2img_only_options)
                        {
                            if (is_explicit_option(option)) { unsupported_option = option; break; }
                        }
                    }
                    else
                    {
                        for (const char* option : txt2img_only_options)
                        {
                            if (is_explicit_option(option)) { unsupported_option = option; break; }
                        }
                    }
                    if (!unsupported_option.empty())
                    {
                        boost::nowide::cerr << "--" << unsupported_option << " は Stable Diffusion WebUI の --stable-diffusion-webui-mode "
                            << (cfg.stable_diffusion.mode == StableDiffusionMode::kTxt2img ? "img2img" : "txt2img") << " でのみ使用できます。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                const bool supports_text_generation{ backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                    || backend == "llama-cpp" || backend == "vllm" || backend == "ollama" };
                const bool has_media_input{ !cfg.llm.image_file.empty() || !cfg.llm.audio_file.empty() || !cfg.llm.video_file.empty() };
                if (has_media_input && cfg.llm.mode != LlmMode::kChatCompletions)
                {
                    boost::nowide::cerr << "generate の --input-image、--input-audio、--input-video には --generation-mode chat-completions が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.audio_file.empty()
                    && backend != "koboldcpp" && backend != "llama-cpp" && backend != "ollama" && backend != "vllm")
                {
                    boost::nowide::cerr << "generate の --input-audio は koboldcpp、llama-cpp、ollama、または vllm backend でのみ使えます。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.video_file.empty() && backend != "llama-cpp" && backend != "vllm")
                {
                    boost::nowide::cerr << "generate の --input-video は llama-cpp または vllm backend でのみ使えます。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (has_generation_options && !supports_text_generation)
                {
                    boost::nowide::cerr << "--max-tokens、--temperature、--top-p はテキスト生成 backend にのみ適用できます。\n";
                    return ParseResult::kProgramOptionsError;
                }
                try
                {
                    cfg.llm.backend_name = backend;
                    cfg.command_mode = StringToCommandMode(backend);
                    cfg.tg.openai_compatible = backend == "lm-studio" || backend == "llama-cpp" || backend == "vllm";
                    cfg.kc.ollama_compatible = backend == "ollama";
                    const auto stop_sequence_option{ vm.find("stop-sequence") };
                    if (command == "generate" && backend == "text-generation-webui" && stop_sequence_option == vm.end())
                    {
                        cfg.tg.common.stop = { "\n\n", ":", "***" };
                    }
                    if (!cfg.llm.model.empty())
                    {
                        cfg.tg.common.model = cfg.llm.model;
                        cfg.kc.model = cfg.llm.model;
                    }
                    if (cfg.tg.openai_compatible && (stop_sequence_option == vm.end() || stop_sequence_option->second.defaulted()))
                    {
                        cfg.tg.common.stop.clear();
                    }

                    if (backend == "text-generation-webui" || backend == "lm-studio" || backend == "llama-cpp" || backend == "vllm")
                    {
                        cfg.llm.backend = &cfg.tg;
                        if (cfg.llm.completions_target.empty()) cfg.llm.completions_target = "/v1/completions";
                        if (cfg.llm.chat_completions_target.empty()) cfg.llm.chat_completions_target = "/v1/chat/completions";
                        if (cfg.llm.token_count_target.empty()) cfg.llm.token_count_target = backend == "text-generation-webui"
                            ? "/v1/internal/token-count" : "/v1/completions";
                        if (backend == "lm-studio" && vm.at("backend-port").defaulted()) cfg.backend_connection.port = "1234";
                        if (backend == "llama-cpp" && vm.at("backend-port").defaulted()) cfg.backend_connection.port = "9931";
                        if (backend == "vllm" && vm.at("backend-port").defaulted()) cfg.backend_connection.port = "8000";
                    }
                    else if (backend == "koboldcpp" || backend == "ollama")
                    {
                        cfg.llm.backend = &cfg.kc;
                        if (backend == "koboldcpp")
                        {
                            if (cfg.llm.completions_target.empty()) cfg.llm.completions_target = "/api/v1/generate";
                            if (cfg.llm.token_count_target.empty()) cfg.llm.token_count_target = "/api/extra/tokencount";
                            if (cfg.llm.chat_completions_target.empty()) cfg.llm.chat_completions_target = "/v1/chat/completions";
                        }
                        else
                        {
                            if (!cfg.llm.audio_file.empty() && !cfg.llm.chat_completions_target.empty()
                                && cfg.llm.chat_completions_target != "/v1/chat/completions")
                            {
                                boost::nowide::cerr << "Ollama の --input-audio は OpenAI-compatible /v1/chat/completions を使うため、別の --chat-completions-target と併用できません。\n";
                                return ParseResult::kProgramOptionsError;
                            }
                            const bool openai_completions{ cfg.llm.completions_target == "/v1/completions" };
                            const bool openai_chat_completions{ cfg.llm.chat_completions_target == "/v1/chat/completions"
                                || !cfg.llm.audio_file.empty() };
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
                            if (vm.at("backend-port").defaulted()) cfg.backend_connection.port = "11434";
                            if (!cfg.llm.api_options.empty())
                            {
                                const std::string_view expected_target{ cfg.llm.mode == LlmMode::kChatCompletions
                                    ? "/v1/chat/completions" : "/v1/completions" };
                                const std::string_view selected_target{ cfg.llm.mode == LlmMode::kChatCompletions
                                    ? cfg.llm.chat_completions_target : cfg.llm.completions_target };
                                if (!cfg.tg.openai_compatible || selected_target != expected_target)
                                {
                                    boost::nowide::cerr << "generate の --request-json は Ollama の選択中 OpenAI-compatible completions/chat-completions target でのみ使えます。\n";
                                    return ParseResult::kProgramOptionsError;
                                }
                            }
                        }
                    }

                    if (cfg.llm.backend == &cfg.tg)
                    {
                        if (cfg.text_generation.max_tokens) cfg.tg.common.max_tokens = *cfg.text_generation.max_tokens;
                        if (cfg.text_generation.temperature) cfg.tg.common.temperature = *cfg.text_generation.temperature;
                        if (cfg.text_generation.top_p) cfg.tg.common.top_p = *cfg.text_generation.top_p;
                        if (cfg.text_generation.seed) cfg.tg.common.seed = *cfg.text_generation.seed;
                        if (cfg.text_generation.frequency_penalty) cfg.tg.common.frequency_penalty = *cfg.text_generation.frequency_penalty;
                        if (cfg.text_generation.presence_penalty) cfg.tg.common.presence_penalty = *cfg.text_generation.presence_penalty;

                    }
                    else if (cfg.llm.backend == &cfg.kc)
                    {
                        if (cfg.text_generation.max_tokens) cfg.kc.common.max_length = *cfg.text_generation.max_tokens;
                        if (cfg.text_generation.temperature) cfg.kc.common.temperature = *cfg.text_generation.temperature;
                        if (cfg.text_generation.top_p) cfg.kc.common.top_p = *cfg.text_generation.top_p;
                        if (cfg.text_generation.seed) cfg.kc.common.sampler_seed = *cfg.text_generation.seed;
                        if (cfg.text_generation.frequency_penalty) cfg.kc.common.frequency_penalty = *cfg.text_generation.frequency_penalty;
                        if (cfg.text_generation.presence_penalty) cfg.kc.common.presence_penalty = *cfg.text_generation.presence_penalty;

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
                    if ((!cfg.tg.billing_start_date.empty() && !IsIsoCalendarDate(cfg.tg.billing_start_date))
                        || (!cfg.tg.billing_end_date.empty() && !IsIsoCalendarDate(cfg.tg.billing_end_date)))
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
            else if (command == "native-chat" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || (backend_option->second.as<std::string>() != "lm-studio"
                        && backend_option->second.as<std::string>() != "ollama"))
                {
                    boost::nowide::cerr << "native-chat create は --backend lm-studio または ollama が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "native-chat create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyNativeGenerationOptions(cfg, vm, backend_option->second.as<std::string>()) };
                if (model_result != ParseResult::kSuccess) return model_result;
                const std::string backend_name{ backend_option->second.as<std::string>() };
                cfg.llm.backend_name = backend_name;
                cfg.backend_connection.port = vm.at("backend-port").defaulted()
                    ? (backend_name == "ollama" ? "11434" : "1234") : cfg.backend_connection.port;
                cfg.command_mode = backend_name == "ollama"
                    ? CommandMode::kCreateOllamaChat : CommandMode::kCreateLmStudioChat;
            }
            else if (command == "native-generate" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "ollama")
                {
                    boost::nowide::cerr << "native-generate create は --backend ollama が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "native-generate create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyNativeGenerationOptions(cfg, vm, "ollama") };
                if (model_result != ParseResult::kSuccess) return model_result;
                cfg.llm.backend_name = "ollama";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "11434" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCreateOllamaGenerate;
            }
            else if (command == "responses" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end()
                    || (backend_option->second.as<std::string>() != "koboldcpp"
                        && backend_option->second.as<std::string>() != "lm-studio"
                        && backend_option->second.as<std::string>() != "llama-cpp"
                        && backend_option->second.as<std::string>() != "ollama"))
                {
                    boost::nowide::cerr << "responses create には --backend koboldcpp、lm-studio、llama-cpp、または ollama が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string backend_name{ backend_option->second.as<std::string>() };
                const bool create_response{ action == "create" };
                const bool compact_response{ action == "compact" && backend_name == "ollama" };
                const bool count_response_tokens{ action == "count-tokens" && backend_name == "llama-cpp" };
                if (!create_response && !compact_response && !count_response_tokens)
                {
                    boost::nowide::cerr << "responses create は koboldcpp、lm-studio、llama-cpp、ollama に、compact は ollama に、count-tokens は llama-cpp に対応します。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const bool valid_api_path{ cfg.llm.api_path == "/"
                    || (compact_response && cfg.llm.api_path == "/v1/responses/compact")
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
                    const ParseResult result{ ApplyResponsesGenerationOptions(backend_name, cfg, vm) };
                    if (result != ParseResult::kSuccess) return result;
                }
                cfg.llm.backend_name = backend_name;
                const bool is_ollama{ cfg.llm.backend_name == "ollama" };
                const bool is_llama_cpp{ cfg.llm.backend_name == "llama-cpp" };
                const std::string default_port{ is_ollama ? "11434" : is_llama_cpp ? "9931"
                    : backend_name == "koboldcpp" ? "5001" : "1234" };
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? default_port : cfg.backend_connection.port;
                cfg.command_mode = compact_response ? CommandMode::kCompactOllamaResponse
                    : count_response_tokens ? CommandMode::kCountOpenAiResponseInputTokens
                    : is_ollama ? CommandMode::kCreateOllamaResponse : CommandMode::kCreateOpenAiResponse;
            }
            else if (command == "completions" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end())
                {
                    boost::nowide::cerr << "completions create には --backend が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string backend_name{ backend_option->second.as<std::string>() };
                if (action != "create" || !IsOpenAiCompatibleTextBackend(backend_name))
                {
                    boost::nowide::cerr << "completions create は text-generation-webui、koboldcpp、lm-studio、llama-cpp、vllm、ollama に対応します。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "completions create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult result{ ConfigureOpenAiCompatibleTextCreate(command, backend_name, cfg, vm) };
                if (result != ParseResult::kSuccess) return result;
            }
            else if (command == "chat-completions" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end())
                {
                    boost::nowide::cerr << "chat-completions 操作には --backend が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string backend_name{ backend_option->second.as<std::string>() };
                const bool create_chat_completion{ action == "create" && IsOpenAiCompatibleTextBackend(backend_name) };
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
                    const ParseResult result{ ConfigureOpenAiCompatibleTextCreate(command, backend_name, cfg, vm) };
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
            }
            else if (command == "decisions" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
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
                    const ParseResult result{ ApplyAnthropicMessagesOptions(cfg, vm) };
                    if (result != ParseResult::kSuccess) return result;
                }
                cfg.llm.backend_name = backend_name;
                cfg.backend_connection.port = vm.at("backend-port").defaulted()
                    ? (backend_name == "text-generation-webui" ? "5000" : backend_name == "koboldcpp" ? "5001" : backend_name == "lm-studio" ? "1234"
                        : backend_name == "llama-cpp" ? "9931" : backend_name == "ollama" ? "11434" : "8000") : cfg.backend_connection.port;
                cfg.command_mode = count_message_tokens
                    ? CommandMode::kCountAnthropicMessageTokens : CommandMode::kCreateAnthropicMessages;
            }
            else if (command == "systemone" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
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
                    boost::nowide::cerr << "infill complete には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCreateLlamaCppInfill;
            }
            else if (command == "music" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end() || backend_option->second.as<std::string>() != "koboldcpp"
                    || (action != "prepare" && action != "generate" && action != "transcribe"))
                {
                    boost::nowide::cerr << "music <prepare|generate|transcribe> には --backend koboldcpp が必要です。\n";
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
                bool has_native_json_audio{};
                if (action == "transcribe" && !cfg.llm.api_options.empty())
                {
                    try
                    {
                        const nlohmann::json request = nlohmann::json::parse(cfg.llm.api_options);
                        has_native_json_audio = request.is_object() && request.contains("audio_data")
                            && request.at("audio_data").is_string() && !request.at("audio_data").get_ref<const std::string&>().empty();
                    }
                    catch (const nlohmann::json::exception&)
                    {
                        has_native_json_audio = false;
                    }
                }
                const bool has_invalid_action_input{ action == "prepare"
                    ? cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.audio_file.empty()
                    : action == "generate"
                        ? has_invalid_generate_input
                        : (cfg.llm.audio_file.empty() != has_native_json_audio) || !cfg.llm.api_body_file.empty() };
                if (has_invalid_route || has_invalid_body || has_invalid_action_input)
                {
                    boost::nowide::cerr << "music は action に対応する JSON options または audio file が必要で、固定 endpoint 以外を指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = action == "prepare" ? CommandMode::kPrepareKcMusic
                    : action == "generate" ? CommandMode::kGenerateKcMusic : CommandMode::kTranscribeKcMusic;
            }
            else if (command == "voices" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end() || backend_option->second.as<std::string>() != "vllm"
                    || (action != "list" && action != "upload" && action != "delete"))
                {
                    boost::nowide::cerr << "voices <list|upload|delete> は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const bool no_voice_fields{ cfg.vllm_omni_voice.name.empty() && cfg.vllm_omni_voice.consent_record_id.empty()
                    && cfg.vllm_omni_voice.reference_text.empty() && cfg.vllm_omni_voice.description.empty()
                    && !cfg.vllm_omni_voice.replace_existing };
                const bool common_invalid{ !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty()
                    || !cfg.llm.api_content_type.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty()
                    || cfg.llm.api_path != "/" };
                const bool valid_action_input{ action == "list" ? cfg.llm.audio_file.empty() && no_voice_fields
                    : action == "upload" ? !cfg.llm.audio_file.empty() && !cfg.vllm_omni_voice.name.empty()
                        && !cfg.vllm_omni_voice.consent_record_id.empty()
                    : cfg.llm.audio_file.empty() && !cfg.vllm_omni_voice.name.empty() && cfg.vllm_omni_voice.consent_record_id.empty()
                        && cfg.vllm_omni_voice.reference_text.empty() && cfg.vllm_omni_voice.description.empty()
                        && !cfg.vllm_omni_voice.replace_existing };
                if (common_invalid || !valid_action_input)
                {
                    boost::nowide::cerr << "voices list は追加入力なし、upload は --input-audio --voice-name --consent-record-id、delete は --voice-name が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = action == "list" ? CommandMode::kListVllmOmniVoices
                    : action == "upload" ? CommandMode::kUploadVllmOmniVoice : CommandMode::kDeleteVllmOmniVoice;
            }
            else if (command == "audio" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "generate" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "vllm")
                {
                    boost::nowide::cerr << "audio generate は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty())
                {
                    boost::nowide::cerr << "audio generate には --request-json が必要で、raw body と media file は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "audio") };
                if (model_result != ParseResult::kSuccess) return model_result;
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kGenerateVllmOmniAudio;
            }
            else if (command == "speech" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                const std::string backend_name{ backend_option == vm.end()
                    ? std::string{} : backend_option->second.as<std::string>() };
                const bool llama_cpp_backend{ backend_name == "llama-cpp" };
                const bool kc_backend{ backend_name == "koboldcpp" };
                const bool tg_backend{ backend_name == "text-generation-webui" };
                const bool vllm_backend{ backend_name == "vllm" };
                const bool ollama_backend{ backend_name == "ollama" };
                if ((action != "create" && action != "batch" && action != "stream" && action != "speakers" && action != "transcribe" && action != "translate" && action != "realtime-transcribe" && action != "duplex")
                    || backend_option == vm.end()
                    || (action == "create" && !llama_cpp_backend && !kc_backend && !ollama_backend && !vllm_backend)
                    || (action == "batch" && !vllm_backend)
                    || (action == "stream" && !vllm_backend)
                    || (action == "speakers" && !kc_backend)
                    || (action == "transcribe" && !llama_cpp_backend && !kc_backend && !tg_backend && !vllm_backend && !ollama_backend)
                    || (action == "translate" && !vllm_backend && !ollama_backend)
                    || (action == "realtime-transcribe" && !llama_cpp_backend && !vllm_backend)
                    || (action == "duplex" && !vllm_backend))
                {
                    boost::nowide::cerr << "speech create は --backend llama-cpp|koboldcpp|ollama|vllm、batch|stream|duplex は vllm、speakers は koboldcpp、transcribe は llama-cpp|koboldcpp|vllm|ollama、translate は vllm|ollama、realtime-transcribe は llama-cpp|vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "duplex")
                {
                    const auto timeout_option{ vm.find("network-request-timeout") };
                    const auto session_id_option{ vm.find("vllm-omni-duplex-session-id") };
                    const auto resume_token_option{ vm.find("vllm-omni-duplex-resume-token") };
                    const auto last_event_sequence_option{ vm.find("vllm-omni-duplex-last-server-event-seq") };
                    const bool has_resume_option{ session_id_option != vm.end() || resume_token_option != vm.end()
                        || last_event_sequence_option != vm.end() };
                    const bool resume_mode{ session_id_option != vm.end() && resume_token_option != vm.end()
                        && last_event_sequence_option != vm.end() };
                    bool valid_session_config{};
                    if (!cfg.llm.api_options.empty())
                    {
                        try
                        {
                            valid_session_config = nlohmann::json::parse(cfg.llm.api_options).is_object();
                        }
                        catch (const nlohmann::json::parse_error&)
                        {
                        }
                    }
                    bool valid_events{ resume_mode || !cfg.llm.api_websocket_messages.empty() };
                    for (const std::string& message : cfg.llm.api_websocket_messages)
                    {
                        try
                        {
                            const nlohmann::json event = nlohmann::json::parse(message);
                            valid_events = valid_events && event.is_object() && event.contains("type")
                                && event.at("type").is_string() && !event.at("type").get_ref<const std::string&>().empty();
                        }
                        catch (const nlohmann::json::parse_error&)
                        {
                            valid_events = false;
                        }
                    }
                    const bool valid_new_session{ !resume_mode && !has_resume_option && !cfg.llm.model.empty()
                        && !cfg.llm.api_options.empty() && valid_session_config && !cfg.llm.api_websocket_messages.empty() };
                    const bool valid_resume_session{ resume_mode && cfg.llm.model.empty() && cfg.llm.api_options.empty()
                        && cfg.llm.api_websocket_messages.empty() && !cfg.vllm_omni_duplex.resume_session_id.empty()
                        && !cfg.vllm_omni_duplex.resume_token.empty() };
                    if ((!valid_new_session && !valid_resume_session) || !valid_events
                        || !cfg.llm.api_websocket_binary_files.empty() || cfg.vllm_omni_duplex.response_count <= 0
                        || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty())
                    {
                        boost::nowide::cerr << "speech duplex は新規 session の --model、object の --request-json、1つ以上の --websocket-send、または再接続の --vllm-omni-duplex-session-id、--vllm-omni-duplex-resume-token、--vllm-omni-duplex-last-server-event-seq が必要です。binary/media/body-file input は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.vllm_omni_duplex.resume_mode = resume_mode;
                    cfg.llm.backend_name = "vllm";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                    if (timeout_option != vm.end() && timeout_option->second.defaulted()) cfg.timeout_request = 600;
                    cfg.command_mode = CommandMode::kCreateVllmOmniDuplexSession;
                }
                if (action == "stream")
                {
                    const auto prompt_file_option{ vm.find("prompt-file") };
                    const bool prompt_file_supplied{ prompt_file_option != vm.end() && !prompt_file_option->second.defaulted() };
                    if ((cfg.llm.prompt.empty() && !prompt_file_supplied) || (!cfg.llm.prompt.empty() && prompt_file_supplied)
                        || cfg.llm.api_path != "/"
                        || cfg.llm.api_method != "GET" || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty())
                    {
                        boost::nowide::cerr << "speech stream には --prompt または明示的な --prompt-file が必要です。request body、media file、HTTP route/method override は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "vllm";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kCreateVllmOmniSpeechStream;
                }
                if (action == "create" && cfg.llm.api_options.empty() && cfg.llm.api_body_file.empty())
                {
                    boost::nowide::cerr << "speech create には --request-json または llama.cpp native /tts 用の --request-body-file が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "batch" && (!vllm_backend || cfg.llm.api_options.empty()
                    || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || cfg.llm.api_path != "/" || !cfg.llm.audio_file.empty()
                    || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty()))
                {
                    boost::nowide::cerr << "speech batch は vLLM の --request-json を使い、media/body/path override は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "create" && cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/audio/speech"
                    && (cfg.llm.api_path != "/audio/speech" || (!llama_cpp_backend && !kc_backend))
                    && (cfg.llm.api_path != "/tts" || !llama_cpp_backend)
                    && (cfg.llm.api_path != "/api/extra/tts" || !kc_backend)
                    && (cfg.llm.api_path != "/tts_to_audio" || !kc_backend))
                {
                    boost::nowide::cerr << "speech create の --http-path は backend が対応する speech endpoint でなければなりません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const auto api_key_option{ vm.find("api-key") };
                if (action == "create" && kc_backend && cfg.llm.api_path == "/tts_to_audio"
                    && api_key_option != vm.end() && !api_key_option->second.defaulted())
                {
                    boost::nowide::cerr << "KoboldCpp XTTS /tts_to_audio は API password を使いません。reverse proxy 認証には --http-headers を指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "create" && vllm_backend && (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()))
                {
                    boost::nowide::cerr << "vLLM speech create は --request-json を使用し、--http-path は /v1/audio/speech 固定です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "create" && llama_cpp_backend && !cfg.llm.api_body_file.empty() && !cfg.llm.model.empty())
                {
                    boost::nowide::cerr << "llama.cpp speech create の --model は JSON request body に適用され、--request-body-file と併用できません。\n";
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
                    boost::nowide::cerr << "speech transcribe には --request-body-file と --request-content-type が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "transcribe" && llama_cpp_backend && cfg.llm.api_path != "/"
                    && cfg.llm.api_path != "/v1/audio/transcriptions" && cfg.llm.api_path != "/audio/transcriptions")
                {
                    boost::nowide::cerr << "speech transcribe の --http-path は /v1/audio/transcriptions または /audio/transcriptions です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const auto http_path_option{ vm.find("http-path") };
                if (action == "transcribe" && (tg_backend || vllm_backend || ollama_backend)
                    && http_path_option != vm.end() && !http_path_option->second.defaulted())
                {
                    boost::nowide::cerr << "この backend の speech transcribe は固定 route を使うため --http-path を指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (vllm_backend && (action == "transcribe" || action == "translate"))
                {
                    const std::string_view expected_path{ action == "translate"
                        ? "/v1/audio/translations" : "/v1/audio/transcriptions" };
                    if (cfg.llm.audio_file.empty() || cfg.llm.model.empty()
                        || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                    {
                        boost::nowide::cerr << "vLLM speech transcribe|translate には --input-audio と --model が必要です。multipart body と route は command が選択します。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                if (tg_backend && action == "transcribe"
                    && (cfg.llm.audio_file.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()))
                {
                    boost::nowide::cerr << "Text Generation Web UI speech transcribe には --input-audio が必要です。multipart body と route は command が選択します。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (kc_backend && action == "transcribe")
                {
                    const bool openai_compatible{ cfg.llm.api_path == "/v1/audio/transcriptions"
                        || cfg.llm.api_path == "/audio/transcriptions" };
                    bool has_native_json_audio{};
                    bool contains_json_audio{};
                    if (!cfg.llm.api_options.empty())
                    {
                        try
                        {
                            const nlohmann::json request = nlohmann::json::parse(cfg.llm.api_options);
                            contains_json_audio = request.is_object() && request.contains("audio_data");
                            has_native_json_audio = contains_json_audio && request.at("audio_data").is_string()
                                && !request.at("audio_data").get_ref<const std::string&>().empty();
                        }
                        catch (const nlohmann::json::exception&)
                        {
                            has_native_json_audio = false;
                        }
                    }
                    const bool input_valid{ cfg.llm.audio_file.empty() ? has_native_json_audio
                        : !contains_json_audio };
                    if (!input_valid || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || (cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/extra/transcribe"
                            && cfg.llm.api_path != "/v1/audio/transcriptions" && cfg.llm.api_path != "/audio/transcriptions")
                        || (openai_compatible && cfg.llm.audio_file.empty()))
                    {
                        boost::nowide::cerr << "KoboldCpp speech transcribe は native endpoint では --input-audio または --request-json の audio_data の一方を指定し、OpenAI 互換 endpoint では --input-audio を指定してください。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                if (ollama_backend && (action == "transcribe" || action == "translate"))
                {
                    if (cfg.llm.audio_file.empty() || cfg.llm.model.empty()
                        || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                    {
                        boost::nowide::cerr << "Ollama speech transcribe|translate には --input-audio と --model が必要です。multipart body と route は command が選択します。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                if (action == "realtime-transcribe" && (cfg.llm.audio_file.empty()
                    || (llama_cpp_backend && (cfg.llama_cpp.realtime_sample_rate < 8000
                        || cfg.llama_cpp.realtime_sample_rate > 192000))
                    || (vllm_backend && ((cfg.llama_cpp.realtime_sample_rate != 0
                        && cfg.llama_cpp.realtime_sample_rate != 16000) || cfg.llm.model.empty()))
                    || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || !cfg.llm.video_file.empty() || !cfg.llm.image_file.empty()
                    || (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/realtime")))
                {
                    boost::nowide::cerr << "speech realtime-transcribe には PCM16 mono の --input-audio が必要です。llama-cpp は 8000〜192000 Hz、vllm はモデル名必須で 16000 Hz 固定です。HTTP body/options、image/video file は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "speakers" && (!cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty()
                    || !cfg.llm.api_content_type.empty() || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty()
                    || !cfg.llm.video_file.empty() || (cfg.llm.api_path != "/"
                        && cfg.llm.api_path != "/api/extra/speakers_list"
                        && cfg.llm.api_path != "/v1/audio/voices" && cfg.llm.api_path != "/audio/voices"
                        && cfg.llm.api_path != "/speakers_list" && cfg.llm.api_path != "/speakers")))
                {
                    boost::nowide::cerr << "speech speakers は KoboldCpp または vLLM-Omni の voice-list endpoint のみを使い、request body は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_name;
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? tg_backend ? "5000" : kc_backend ? "5001" : vllm_backend ? "8000" : ollama_backend ? "11434" : "9931" : cfg.backend_connection.port;
                cfg.command_mode = action == "duplex" ? CommandMode::kCreateVllmOmniDuplexSession
                    : action == "batch" ? CommandMode::kCreateVllmOmniSpeechBatch
                    : action == "stream" ? CommandMode::kCreateVllmOmniSpeechStream
                    : action == "speakers" ? CommandMode::kListKcSpeakers
                    : action == "create" && vllm_backend ? CommandMode::kCreateVllmOmniSpeech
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
                    boost::nowide::cerr << "chat-control reasoning-end には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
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
                if ((action == "lookup" && (cfg.llm.api_options.empty() || !cfg.llama_cpp.conversation_id.empty()))
                    || (action != "lookup" && (cfg.llama_cpp.conversation_id.empty() || !cfg.llm.api_options.empty()))
                    || (action != "resume" && cfg.llama_cpp.stream_offset != 0))
                {
                    boost::nowide::cerr << "stream-session lookup は --request-json、resume/cancel は --llama-cpp-conversation-id が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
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
                    boost::nowide::cerr << "apply-template create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "llama-cpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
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
                    boost::nowide::cerr << "batch-chat create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "batch-chat") };
                if (model_result != ParseResult::kSuccess) return model_result;
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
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
                    boost::nowide::cerr << "rerank create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "rerank") };
                if (model_result != ParseResult::kSuccess) return model_result;
                const std::string default_path{ llama_cpp_backend ? "/reranking" : "/v1/rerank" };
                if (vm.at("http-path").defaulted()) cfg.llm.api_path = default_path;
                const bool valid_path{ llama_cpp_backend
                    ? cfg.llm.api_path == "/reranking" || cfg.llm.api_path == "/rerank"
                        || cfg.llm.api_path == "/v1/rerank" || cfg.llm.api_path == "/v1/reranking"
                    : cfg.llm.api_path == "/rerank" || cfg.llm.api_path == "/v1/rerank" || cfg.llm.api_path == "/v2/rerank" };
                if (!valid_path)
                {
                    boost::nowide::cerr << (llama_cpp_backend
                        ? "llama.cpp rerank create の --http-path は /reranking、/rerank、/v1/rerank、/v1/reranking のいずれかです。\n"
                        : "vLLM rerank create の --http-path は /rerank、/v1/rerank、/v2/rerank のいずれかです。\n");
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend;
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? (llama_cpp_backend ? "9931" : "8000") : cfg.backend_connection.port;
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
                    boost::nowide::cerr << command << " create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, command) };
                if (model_result != ParseResult::kSuccess) return model_result;
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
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
                    boost::nowide::cerr << "score create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "score") };
                if (model_result != ParseResult::kSuccess) return model_result;
                if (vm.at("http-path").defaulted()) cfg.llm.api_path = "/score";
                if (cfg.llm.api_path != "/score" && cfg.llm.api_path != "/v1/score")
                {
                    boost::nowide::cerr << "score create の --http-path は /score または /v1/score です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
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
                    boost::nowide::cerr << "generative-score create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "generative-score") };
                if (model_result != ParseResult::kSuccess) return model_result;
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCreateVllmGenerativeScore;
            }
            else if (command == "token-generation" && action_iterator != vm.end())
            {
                const auto backend_option{ vm.find("backend") };
                if (action_iterator->second.as<std::string>() != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "vllm" || cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "token-generation create は --backend vllm と --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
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
                    boost::nowide::cerr << command << " create には --http-path と --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const bool valid_render_path{ cfg.llm.api_path == "/v1/completions/render"
                    || cfg.llm.api_path == "/v1/chat/completions/render" || cfg.llm.api_path == "/v1/messages/render"
                    || cfg.llm.api_path == "/v1/responses/render" || cfg.llm.api_path == "/cohere/v2/chat/render" };
                const bool valid_derender_path{ cfg.llm.api_path == "/v1/completions/derender"
                    || cfg.llm.api_path == "/v1/chat/completions/derender" };
                if ((command == "render" && !valid_render_path) || (command == "derender" && !valid_derender_path))
                {
                    boost::nowide::cerr << command << " create の --http-path がサポート対象外です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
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
                    boost::nowide::cerr << "cohere-embed create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "cohere-embed") };
                if (model_result != ParseResult::kSuccess) return model_result;
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCreateVllmCohereEmbed;
            }
            else if (command == "cohere-chat" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if ((action != "create" && action != "stream") || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "vllm")
                {
                    boost::nowide::cerr << "cohere-chat create|stream は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "cohere-chat create|stream には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "cohere-chat") };
                if (model_result != ParseResult::kSuccess) return model_result;
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = action == "stream" ? CommandMode::kStreamVllmCohereChat : CommandMode::kCreateVllmCohereChat;
            }
            else if (command == "moderations" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (action != "create" || backend_option == vm.end()
                    || backend_option->second.as<std::string>() != "text-generation-webui")
                {
                    boost::nowide::cerr << "moderations create は --backend text-generation-webui が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "moderations create には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "text-generation-webui";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCreateTgModerations;
            }
            else if (command == "robot-policy" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                const auto timeout_option{ vm.find("network-request-timeout") };
                if (action != "session" || backend_option == vm.end() || backend_option->second.as<std::string>() != "vllm")
                {
                    boost::nowide::cerr << "robot-policy session は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                bool valid_script{};
                if (!cfg.llm.api_options.empty())
                {
                    try
                    {
                        const nlohmann::json script = nlohmann::json::parse(cfg.llm.api_options);
                        valid_script = script.is_object() && script.contains("requests") && script.at("requests").is_array()
                            && !script.at("requests").empty();
                        if (valid_script)
                        {
                            for (const nlohmann::json& request : script.at("requests"))
                                valid_script = valid_script && request.is_object();
                        }
                    }
                    catch (const nlohmann::json::parse_error&)
                    {
                    }
                }
                if (!valid_script || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty())
                {
                    boost::nowide::cerr << "robot-policy session には non-empty requests 配列を含む object の --request-json が必要です。raw body/media input は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.llm.api_method = "GET";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                if (timeout_option != vm.end() && timeout_option->second.defaulted()) cfg.timeout_request = 600;
                cfg.command_mode = CommandMode::kRunVllmOmniOpenPiSession;
            }
            else if (command == "images" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if ((action != "generate" && action != "edit" && action != "segment" && action != "interrogate" && action != "progress" && action != "cached-result"
                    && action != "options" && action != "latent-upscale-modes"
                    && action != "models" && action != "samplers" && action != "schedulers" && action != "upscalers" && action != "upscale" && action != "upscale-batch")
                    || backend_option == vm.end())
                {
                    boost::nowide::cerr << "images <generate|edit|segment|interrogate|progress|cached-result|options|latent-upscale-modes|models|samplers|schedulers|upscalers|upscale|upscale-batch> は対応する --backend が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "generate" || action == "edit") && cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "images には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const std::string backend{ backend_option->second.as<std::string>() };
                if (action == "generate" && backend == "text-generation-webui")
                {
                    cfg.llm.backend_name = "text-generation-webui";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kCreateTgImageGeneration;
                }
                else if (action == "generate" && backend == "koboldcpp")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/generations"
                        && cfg.llm.api_path != "/images/generations" && cfg.llm.api_path != "/sdapi/v1/txt2img")
                    {
                        boost::nowide::cerr << "images generate --backend koboldcpp の --http-path は /v1/images/generations、/images/generations、または /sdapi/v1/txt2img です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "koboldcpp";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kCreateKcImageGeneration;
                }
                else if (action == "generate" && backend == "vllm")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/generations")
                    {
                        boost::nowide::cerr << "images generate --backend vllm の endpoint は /v1/images/generations 固定です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty())
                    {
                        boost::nowide::cerr << "images generate --backend vllm は --request-json を使い、raw body と media input は受け付けません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    const ParseResult model_result{ ApplyModelOption(cfg, vm, "images") };
                    if (model_result != ParseResult::kSuccess) return model_result;
                    cfg.llm.backend_name = "vllm";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kCreateVllmOmniImageGeneration;
                }
                else if (action == "segment" && backend == "vllm")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/segmentations")
                    {
                        boost::nowide::cerr << "images segment --backend vllm の endpoint は /v1/images/segmentations 固定です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty()
                        || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || !cfg.llm.audio_file.empty() || !cfg.llm.video_file.empty())
                    {
                        boost::nowide::cerr << "images segment --backend vllm は単一の --input-image を使う multipart request です。raw body や他の media input は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    const ParseResult model_result{ ApplyModelOption(cfg, vm, "images") };
                    if (model_result != ParseResult::kSuccess) return model_result;
                    cfg.llm.backend_name = "vllm";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kSegmentVllmOmniImage;
                }
                else if (action == "edit" && backend == "vllm")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/edits")
                    {
                        boost::nowide::cerr << "images edit --backend vllm の endpoint は /v1/images/edits 固定です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                        || !cfg.llm.audio_file.empty() || !cfg.llm.video_file.empty())
                    {
                        boost::nowide::cerr << "images edit --backend vllm は multipart request を内部生成します。raw body や他の media input は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    const ParseResult model_result{ ApplyModelOption(cfg, vm, "images") };
                    if (model_result != ParseResult::kSuccess) return model_result;
                    cfg.llm.backend_name = "vllm";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kEditVllmOmniImage;
                }
                else if (action == "edit" && backend == "koboldcpp")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/edits"
                        && cfg.llm.api_path != "/images/edits" && cfg.llm.api_path != "/sdapi/v1/img2img")
                    {
                        boost::nowide::cerr << "images edit --backend koboldcpp の --http-path は /v1/images/edits、/images/edits、または /sdapi/v1/img2img です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.llm.image_file.empty() && cfg.llm.image_files.empty())
                    {
                        boost::nowide::cerr << "images edit には --input-image または --input-images が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                    {
                        boost::nowide::cerr << "images edit は POST multipart request を内部生成します。--http-method、--request-body-file、--request-content-type は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "koboldcpp";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kEditKcImage;
                }
                else if (action == "interrogate" && backend == "koboldcpp")
                {
                    if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
                    {
                        boost::nowide::cerr << "images interrogate には --input-image を1つ指定してください。追加画像と mask は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                    {
                        boost::nowide::cerr << "images interrogate は POST JSON request を内部生成します。--http-method、--request-body-file、--request-content-type は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "koboldcpp";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kInterrogateKcImage;
                }
                else if (action == "progress" && backend == "koboldcpp")
                {
                    if (!cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
                    {
                        boost::nowide::cerr << "images progress は画像ファイルを受け取りません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                    {
                        boost::nowide::cerr << "images progress は GET 専用で body/method/content-type の override はできません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "koboldcpp";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kGetKcImageProgress;
                }
                else if (action == "cached-result" && backend == "koboldcpp")
                {
                    bool valid_cached_result_request{};
                    if (!cfg.llm.api_options.empty())
                    {
                        try
                        {
                            const nlohmann::json request = nlohmann::json::parse(cfg.llm.api_options);
                            valid_cached_result_request = request.is_object() && request.size() == 1U
                                && request.contains("genkey") && request.at("genkey").is_string()
                                && !request.at("genkey").get_ref<const std::string&>().empty();
                        }
                        catch (const nlohmann::json::exception&)
                        {
                            valid_cached_result_request = false;
                        }
                    }
                    if (!valid_cached_result_request || !cfg.llm.image_file.empty() || !cfg.llm.image_files.empty()
                        || !cfg.llm.image_mask_file.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                    {
                        boost::nowide::cerr << "images cached-result には --request-json {\"genkey\":\"...\"}（genkey のみを含む object、空でない string）が必要です。image input と HTTP body override は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "koboldcpp";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kGetKcImageResult;
                }
                else if (action == "upscale" && backend == "koboldcpp")
                {
                    if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/sdapi/v1/upscale"
                        && cfg.llm.api_path != "/sdapi/v1/extra-single-image")
                    {
                        boost::nowide::cerr << "images upscale --backend koboldcpp の --http-path は /sdapi/v1/upscale または /sdapi/v1/extra-single-image です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
                    {
                        boost::nowide::cerr << "images upscale には --input-image を1つ指定してください。追加画像と mask は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                    {
                        boost::nowide::cerr << "images upscale は POST JSON request を内部生成します。--http-method、--request-body-file、--request-content-type は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "koboldcpp";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kUpscaleKcImage;
                }
                else if (action == "upscale-batch" && backend == "koboldcpp")
                {
                    if ((cfg.llm.image_file.empty() && cfg.llm.image_files.size() < 2U)
                        || (!cfg.llm.image_file.empty() && cfg.llm.image_files.empty()) || !cfg.llm.image_mask_file.empty())
                    {
                        boost::nowide::cerr << "images upscale-batch には --input-image と1件以上の --input-images、または2件以上の --input-images が必要です。mask は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                    {
                        boost::nowide::cerr << "images upscale-batch は POST JSON request を内部生成します。--http-method、--request-body-file、--request-content-type は指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "koboldcpp";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                    cfg.command_mode = CommandMode::kUpscaleKcImagesBatch;
                }
                else if ((action == "models" || action == "options" || action == "latent-upscale-modes" || action == "samplers"
                    || action == "schedulers" || action == "upscalers") && backend == "koboldcpp")
                {
                    if (!cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty()
                        || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                    {
                        boost::nowide::cerr << "images " << action << " は body/options/image input を受け取りません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "koboldcpp";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                    cfg.command_mode = action == "models" ? CommandMode::kListKcImageModels
                        : action == "options" ? CommandMode::kGetKcImageOptions
                        : action == "latent-upscale-modes" ? CommandMode::kListKcImageLatentUpscaleModes
                        : action == "samplers" ? CommandMode::kListKcImageSamplers
                        : action == "schedulers" ? CommandMode::kListKcImageSchedulers : CommandMode::kListKcImageUpscalers;
                }
                else
                {
                    boost::nowide::cerr << "images generate は --backend text-generation-webui|koboldcpp|vllm、その他の images operation は --backend koboldcpp に対応します。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (command == "videos" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option == vm.end() || backend_option->second.as<std::string>() != "vllm"
                    || (action != "create" && action != "create-sync" && action != "segment" && action != "depth" && action != "bodies" && action != "stream" && action != "stream-output" && action != "list"
                        && action != "show" && action != "content" && action != "delete"))
                {
                    boost::nowide::cerr << "videos <create|create-sync|stream|stream-output|segment|depth|bodies|list|show|content|delete> は --backend vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const bool create_action{ action == "create" || action == "create-sync" };
                const bool video_input_action{ action == "segment" || action == "depth" || action == "bodies" };
                const bool stream_action{ action == "stream" };
                const bool stream_output_action{ action == "stream-output" };
                if (create_action)
                {
                    if (cfg.llm.api_options.empty())
                    {
                        boost::nowide::cerr << "videos create|create-sync には --request-json が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.video_file.empty())
                    {
                        boost::nowide::cerr << "videos create|create-sync は --input-video を受け取りません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                else if (video_input_action)
                {
                    if (cfg.llm.video_file.empty())
                    {
                        boost::nowide::cerr << "videos segment|depth|bodies には --input-video が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                else if (stream_action)
                {
                    if (cfg.vllm_omni_video.stream_events_file.empty())
                    {
                        boost::nowide::cerr << "videos stream には --video-stream-events-file が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.video_file.empty() || !cfg.vllm_omni_video.upload_files.empty())
                    {
                        boost::nowide::cerr << "videos stream は --input-video と --video-upload を受け取りません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                else if (stream_output_action)
                {
                    if (cfg.llm.api_options.empty())
                    {
                        boost::nowide::cerr << "videos stream-output には --request-json が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.llm.video_file.empty() || !cfg.vllm_omni_video.upload_files.empty())
                    {
                        boost::nowide::cerr << "videos stream-output は --input-video と --video-upload を受け取りません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                else if (!cfg.llm.api_options.empty() || !cfg.vllm_omni_video.upload_files.empty() || !cfg.llm.video_file.empty())
                {
                    boost::nowide::cerr << "videos list/show/content/delete は request body や video input を受け取りません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (create_action || stream_action || stream_output_action || (video_input_action && action != "bodies"))
                {
                    const ParseResult model_result{ ApplyModelOption(cfg, vm, "videos") };
                    if (model_result != ParseResult::kSuccess) return model_result;
                }
                if ((action == "show" || action == "content" || action == "delete")
                    && cfg.vllm_omni_video.video_id.empty())
                {
                    boost::nowide::cerr << "videos show/content/delete には --video-id が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "content" && cfg.vllm_omni_video.content_variant != "video"
                    && cfg.vllm_omni_video.content_variant != "lidar")
                {
                    boost::nowide::cerr << "--video-variant は video または lidar です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = action == "create" ? CommandMode::kCreateVllmOmniVideo
                    : action == "create-sync" ? CommandMode::kCreateSyncVllmOmniVideo
                    : action == "stream" ? CommandMode::kStreamVllmOmniVideo
                    : action == "stream-output" ? CommandMode::kStreamVllmOmniVideoOutput
                    : action == "segment" ? CommandMode::kSegmentVllmOmniVideo
                    : action == "depth" ? CommandMode::kEstimateVllmOmniVideoDepth
                    : action == "bodies" ? CommandMode::kEstimateVllmOmniVideoBodies
                    : action == "list" ? CommandMode::kListVllmOmniVideos
                    : action == "show" ? CommandMode::kGetVllmOmniVideo
                    : action == "content" ? CommandMode::kDownloadVllmOmniVideo : CommandMode::kDeleteVllmOmniVideo;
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
                else
                {
                    if (action != "check" || backend_option == vm.end()
                        || backend_option->second.as<std::string>() != "text-generation-webui")
                    {
                        boost::nowide::cerr << "health check --backend text-generation-webui|llama-cpp|ollama または health <check|ready> --backend vllm が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    cfg.llm.backend_name = "text-generation-webui";
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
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
                const std::string action{ action_iterator->second.as<std::string>() };
                const auto backend_option{ vm.find("backend") };
                if (backend_option != vm.end()) cfg.llm.backend_name = backend_option->second.as<std::string>();
                if ((action != "request" && action != "stream" && action != "handshake" && action != "websocket" && action != "mcp") || (cfg.llm.backend_name != "text-generation-webui" && cfg.llm.backend_name != "koboldcpp"
                    && cfg.llm.backend_name != "style-bert-vits2"
                    && cfg.llm.backend_name != "lm-studio" && cfg.llm.backend_name != "llama-cpp"
                    && cfg.llm.backend_name != "vllm" && cfg.llm.backend_name != "ollama"))
                {
                    boost::nowide::cerr << "backend-api <request|stream|handshake|websocket|mcp> は text-generation-webui/koboldcpp/style-bert-vits2/lm-studio/llama-cpp/vllm/ollama に対応します。mcp は koboldcpp 専用です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "mcp")
                {
                    if (cfg.llm.backend_name != "koboldcpp" || cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty())
                    {
                        boost::nowide::cerr << "backend-api mcp は --backend koboldcpp と JSON の --request-json が必要です。method/path は POST /mcp 固定です。\n";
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
                    boost::nowide::cerr << "backend-api request の --http-method は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS のいずれかです。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.api_path.empty() || cfg.llm.api_path.front() != '/')
                {
                    boost::nowide::cerr << "backend-api request には '/' から始まる --http-path が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.api_options.empty() && !cfg.llm.api_body_file.empty())
                {
                    boost::nowide::cerr << "--request-json と --request-body-file は併用できません。\n";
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
                    boost::nowide::cerr << "backend-api websocket には正の --websocket-receive-count が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.backend_name == "style-bert-vits2")
                {
                    if (vm.at("backend-host").defaulted()) cfg.backend_connection.host = cfg.sb.host;
                    if (vm.at("backend-port").defaulted()) cfg.backend_connection.port = cfg.sb.port;
                }
                else if (cfg.llm.backend_name == "lm-studio") cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "1234" : cfg.backend_connection.port;
                else if (cfg.llm.backend_name == "llama-cpp") cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
                else if (cfg.llm.backend_name == "vllm") cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                else if (cfg.llm.backend_name == "ollama") cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "11434" : cfg.backend_connection.port;
                else if (cfg.llm.backend_name == "koboldcpp") cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = action == "mcp" ? CommandMode::kCallKcMcp
                    : action == "stream" ? CommandMode::kStreamLlmApi
                    : action == "handshake" ? CommandMode::kLlmApiWebSocketHandshake
                    : action == "websocket" ? CommandMode::kLlmApiWebSocket : CommandMode::kRequestLlmApi;
            }
            else if (command == "comfyui" && action_iterator != vm.end())
            {
                const std::string action{ action_iterator->second.as<std::string>() };
                if (cfg.cu.api_prefix != "legacy" && cfg.cu.api_prefix != "api")
                {
                    boost::nowide::cerr << "--comfyui-api-prefix は legacy または api を指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action != "request" && action != "queue" && action != "queue-update" && action != "history" && action != "history-item"
                    && action != "history-update" && action != "interrupt" && action != "free" && action != "events"
                    && action != "object-info" && action != "models" && action != "models-folder"
                    && action != "models-experimental" && action != "models-experimental-folder" && action != "model-preview"
                    && action != "embeddings" && action != "extensions" && action != "features"
                    && action != "upload-image" && action != "upload-mask" && action != "asset-upload" && action != "asset-create-from-hash" && action != "asset-list"
                    && action != "asset-get" && action != "asset-content" && action != "asset-update" && action != "asset-delete"
                    && action != "asset-hash-exists" && action != "asset-tags" && action != "asset-tags-refine"
                    && action != "asset-tags-add" && action != "asset-tags-remove" && action != "view" && action != "view-metadata"
                    && action != "asset-seed" && action != "asset-seed-status" && action != "asset-seed-cancel" && action != "asset-prune"
                    && action != "asset-export" && action != "asset-export-status" && action != "asset-export-url" && action != "asset-export-download"
                    && action != "system-stats" && action != "default-workflow"
                    && action != "prompt-status"
                    && action != "workflow-templates" && action != "i18n" && action != "web-ui"
                    && action != "template-file"
                    && action != "users" && action != "user-create"
                    && action != "userdata-list" && action != "userdata-list-v2" && action != "userdata-get"
                    && action != "userdata-put" && action != "userdata-delete" && action != "userdata-move"
                    && action != "settings-get" && action != "settings-set"
                    && action != "subgraphs" && action != "subgraph" && action != "node-replacements"
                    && action != "jobs" && action != "job" && action != "job-cancel" && action != "jobs-cancel"
                    && action != "websocket")
                {
                    boost::nowide::cerr << "未対応の ComfyUI API 操作です: " << action << '\n';
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "request" || action == "websocket")
                {
                    if (cfg.cu.api_method.empty()) cfg.cu.api_method = "GET";
                    const std::string& method{ cfg.cu.api_method };
                    if (action == "request" && method != "GET" && method != "POST" && method != "PUT" && method != "PATCH"
                        && method != "DELETE" && method != "HEAD" && method != "OPTIONS")
                    {
                        boost::nowide::cerr << "comfyui request の --comfyui-api-method は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS のいずれかです。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.cu.api_path.empty() || cfg.cu.api_path.front() != '/')
                    {
                        boost::nowide::cerr << "comfyui " << action << " には '/' から始まる --comfyui-api-path が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (!cfg.cu.api_body_file.empty() && !cfg.cu.api_options.empty())
                    {
                        boost::nowide::cerr << "--comfyui-api-options と --comfyui-api-body-file は併用できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (action == "request" && !cfg.http_headers.empty() && !cfg.http_headers.starts_with("{"))
                    {
                        boost::nowide::cerr << "--http-headers には JSON object を指定してください。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (action == "websocket" && (method != "GET" || !cfg.cu.api_options.empty()
                        || !cfg.cu.api_body_file.empty() || !cfg.cu.api_content_type.empty() || cfg.cu.api_raw_response))
                    {
                        boost::nowide::cerr << "comfyui websocket は GET handshake 専用で HTTP body/Content-Type/raw-response を指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (action == "websocket" && cfg.cu.api_websocket_receive_count <= 0)
                    {
                        boost::nowide::cerr << "comfyui websocket には正の --comfyui-api-websocket-receive-count が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                if (action == "queue-update" && cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfyui queue-update には --comfyui-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "history-update" && cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfyui history-update には --comfyui-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "history-item" && cfg.cu.api_prompt_id.empty())
                {
                    boost::nowide::cerr << "comfyui history-item には --comfyui-prompt-id が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "asset-get" || action == "asset-content" || action == "asset-update" || action == "asset-delete"
                    || action == "asset-tags-add" || action == "asset-tags-remove") && cfg.cu.api_asset_id.empty())
                {
                    boost::nowide::cerr << "comfyui " << action << " には --comfyui-asset-id が必要です。" << std::endl;
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "asset-hash-exists" && cfg.cu.api_asset_hash.empty())
                {
                    boost::nowide::cerr << "comfyui asset-hash-exists には --comfyui-asset-hash が必要です。" << std::endl;
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "asset-export" && cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfyui asset-export には --comfyui-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "asset-export-status" && cfg.cu.api_task_id.empty())
                {
                    boost::nowide::cerr << "comfyui asset-export-status には --comfyui-task-id が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "asset-export-url" || action == "asset-export-download") && cfg.cu.api_export_name.empty())
                {
                    boost::nowide::cerr << "comfyui " << action << " には --comfyui-export-name が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action.starts_with("asset-export") && !cfg.http_headers.empty() && !cfg.http_headers.starts_with("{"))
                {
                    boost::nowide::cerr << "--http-headers には JSON object を指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "job" || action == "job-cancel") && cfg.cu.api_prompt_id.empty())
                {
                    boost::nowide::cerr << "comfyui " << action << " には --comfyui-prompt-id が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "userdata-list" && cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfyui userdata-list には --comfyui-api-options dir が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "models-folder" || action == "models-experimental-folder" || action == "model-preview")
                    && cfg.cu.api_model_folder.empty())
                {
                    boost::nowide::cerr << "comfyui " << action << " には --comfyui-model-folder が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "model-preview" && (cfg.cu.api_model_file.empty() || cfg.cu.api_model_path_index.empty()
                    || !std::all_of(cfg.cu.api_model_path_index.begin(), cfg.cu.api_model_path_index.end(), [](unsigned char c) { return c >= '0' && c <= '9'; })))
                {
                    boost::nowide::cerr << "comfyui model-preview には非負の --comfyui-model-path-index と --comfyui-model-file が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "settings-get" && !cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfyui settings-get は --comfyui-api-options を受け取りません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "settings-set" && cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfyui settings-set には --comfyui-api-options が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "settings-set")
                {
                    try
                    {
                        const nlohmann::json settings_value = nlohmann::json::parse(cfg.cu.api_options);
                        if (cfg.cu.api_setting_id.empty() && !settings_value.is_object())
                        {
                            boost::nowide::cerr << "comfyui settings-set は ID なしの場合 JSON object が必要です。\n";
                            return ParseResult::kProgramOptionsError;
                        }
                    }
                    catch (const nlohmann::json::exception&)
                    {
                        boost::nowide::cerr << "comfyui settings-set の --comfyui-api-options は有効な JSON が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                if (action != "settings-get" && action != "settings-set" && !cfg.cu.api_setting_id.empty())
                {
                    boost::nowide::cerr << "--comfyui-setting-id は settings-get/settings-set 専用です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "subgraph" && cfg.cu.api_subgraph_id.empty())
                {
                    boost::nowide::cerr << "comfyui subgraph には --comfyui-subgraph-id が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action != "subgraph" && !cfg.cu.api_subgraph_id.empty())
                {
                    boost::nowide::cerr << "--comfyui-subgraph-id は subgraph 専用です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "userdata-get" || action == "userdata-put" || action == "userdata-delete" || action == "userdata-move")
                    && cfg.cu.userdata_path.empty())
                {
                    boost::nowide::cerr << "comfyui " << action << " には --comfyui-userdata-path が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "userdata-put" && cfg.cu.upload_file.empty())
                {
                    boost::nowide::cerr << "comfyui userdata-put には --comfyui-upload-file が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "userdata-move" && cfg.cu.userdata_destination.empty())
                {
                    boost::nowide::cerr << "comfyui userdata-move には --comfyui-userdata-destination が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "events" && cfg.cu.event_count < 0)
                {
                    boost::nowide::cerr << "comfyui events の --comfyui-event-count は 0 以上で指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((action == "upload-image" || action == "upload-mask") && cfg.cu.upload_file.empty())
                {
                    boost::nowide::cerr << "comfyui " << action << " には --comfyui-upload-file が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "asset-upload" && cfg.cu.upload_file.empty() && cfg.cu.api_options.empty())
                {
                    boost::nowide::cerr << "comfyui asset-upload には --comfyui-upload-file または --comfyui-api-options hash が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "asset-upload" && cfg.cu.upload_file.empty())
                {
                    bool has_hash{};
                    try
                    {
                        const nlohmann::json asset_options = nlohmann::json::parse(cfg.cu.api_options);
                        has_hash = asset_options.is_object() && asset_options.contains("hash")
                            && asset_options.at("hash").is_string() && !asset_options.at("hash").get<std::string>().empty();
                    }
                    catch (const nlohmann::json::exception&)
                    {
                    }
                    if (!has_hash)
                    {
                        boost::nowide::cerr << "file なしの comfyui asset-upload には --comfyui-api-options hash が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                }
                if (action == "view-metadata" && cfg.cu.api_metadata_folder.empty())
                {
                    boost::nowide::cerr << "comfyui view-metadata には --comfyui-metadata-folder が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (action == "template-file" && cfg.cu.api_template_path.empty())
                {
                    boost::nowide::cerr << "comfyui template-file には --comfyui-template-path が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.cu.api_action = action;
                cfg.command_mode = CommandMode::kManageComfyuiApi;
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
                if (cfg.llm.backend_name == "lm-studio")
                {
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "1234" : cfg.backend_connection.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/v1/embeddings";
                }
                else if (cfg.llm.backend_name == "text-generation-webui")
                {
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/v1/embeddings";
                }
                else if (cfg.llm.backend_name == "llama-cpp")
                {
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "9931" : cfg.backend_connection.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/v1/embeddings";
                }
                else if (cfg.llm.backend_name == "vllm")
                {
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/v1/embeddings";
                }
                else if (cfg.llm.backend_name == "ollama")
                {
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "11434" : cfg.backend_connection.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/api/embed";
                }
                else if (cfg.llm.backend_name == "koboldcpp")
                {
                    cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                    if (cfg.llm.embedding_target.empty()) cfg.llm.embedding_target = "/api/embed";
                }
                else
                {
                    boost::nowide::cerr << "embeddings create はこの backend に対応していません: " << cfg.llm.backend_name << '\n';
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kCreateEmbeddings;
            }
            else if (command == "tokenize" && action_iterator != vm.end())
            {
                const auto backend_iterator{ vm.find("backend") };
                const std::string action{ action_iterator->second.as<std::string>() };
                if (backend_iterator == vm.end() || (backend_iterator->second.as<std::string>() != "llama-cpp"
                    && backend_iterator->second.as<std::string>() != "text-generation-webui" && backend_iterator->second.as<std::string>() != "koboldcpp"
                    && backend_iterator->second.as<std::string>() != "vllm"))
                {
                    boost::nowide::cerr << "tokenize には --backend llama-cpp、text-generation-webui、koboldcpp、または vllm が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = backend_iterator->second.as<std::string>();
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? (cfg.llm.backend_name == "text-generation-webui" ? "5000"
                    : cfg.llm.backend_name == "koboldcpp" ? "5001" : cfg.llm.backend_name == "vllm" ? "8000" : "9931") : cfg.backend_connection.port;
                if (action == "encode")
                {
                    if (cfg.llm.backend_name == "llama-cpp" && cfg.llm.tokenize_target.empty()) cfg.llm.tokenize_target = "/tokenize";
                    if (cfg.llm.backend_name == "koboldcpp" && cfg.llm.tokenize_target.empty()) cfg.llm.tokenize_target = "/api/extra/tokencount";
                    if (cfg.llm.backend_name == "vllm" && cfg.llm.tokenize_target.empty()) cfg.llm.tokenize_target = "/tokenize";
                    cfg.command_mode = CommandMode::kTokenize;
                }
                else if (action == "decode")
                {
                    if (cfg.llm.token_ids.empty())
                    {
                        boost::nowide::cerr << "tokenize decode には --token-ids が必要です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.llm.backend_name == "llama-cpp" && cfg.llm.detokenize_target.empty()) cfg.llm.detokenize_target = "/detokenize";
                    if (cfg.llm.backend_name == "koboldcpp" && cfg.llm.detokenize_target.empty()) cfg.llm.detokenize_target = "/api/extra/detokenize";
                    if (cfg.llm.backend_name == "vllm" && cfg.llm.detokenize_target.empty()) cfg.llm.detokenize_target = "/detokenize";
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
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kConvertKcJsonToGrammar;
            }
            else if (command == "png" && action_iterator != vm.end()
                && action_iterator->second.as<std::string>() == "extract")
            {
                const auto backend_option{ vm.find("backend") };
                if (backend_option != vm.end() && !backend_option->second.defaulted())
                {
                    boost::nowide::cerr << "png extract は --backend を受け付けません。\n";
                    return ParseResult::kProgramOptionsError;
                }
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


