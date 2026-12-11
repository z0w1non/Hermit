#include <algorithm>
#include <array>
#include <charconv>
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
#include "command_line_help_internal.hpp"
#include "cli/command_line_api_options_internal.hpp"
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
#include "config.hpp"
#include "filesystem.hpp"
#include "log.hpp"
#include "string_utils.hpp"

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
                detail::PrintCommandLineHelp(*options_description);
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
                if (backend == "style-bert-vits2" && (cfg.sb.model_id < 0 || cfg.sb.speaker_id < 0))
                {
                    boost::nowide::cerr << "--style-bert-vits2-model-id と --style-bert-vits2-speaker-id は0以上で指定してください。\n";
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
                if (cfg.llm.mode == LlmMode::kChatCompletions
                    && (is_explicit_option("min-completion-tokens") || is_explicit_option("max-completion-iterations")))
                {
                    boost::nowide::cerr << "--min-completion-tokens と --max-completion-iterations は --generation-mode completions でのみ使えます。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if ((is_explicit_option("min-completion-tokens") && cfg.llm.min_completion_tokens < 0)
                    || (is_explicit_option("max-completion-iterations") && cfg.llm.max_completion_iterations < 0))
                {
                    boost::nowide::cerr << "--min-completion-tokens と --max-completion-iterations は0以上で指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.mode == LlmMode::kCompletions && is_explicit_option("chat-file"))
                {
                    boost::nowide::cerr << "--chat-file は --generation-mode chat-completions でのみ使えます。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (backend == "koboldcpp")
                {
                    cfg.kc.common.max_context_length_explicit = is_explicit_option("koboldcpp-max-context-length");
                    if (cfg.kc.common.max_context_length_explicit && cfg.kc.common.max_context_length < 1)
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
                    if (cfg.tg.common.mirostat_mode != 0 && cfg.tg.common.dynamic_temperature)
                    {
                        boost::nowide::cerr << "Text Generation Web UI では --mirostat-mode と --text-generation-webui-dynamic-temperature を併用できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (is_explicit_option("text-generation-webui-max-tokens-per-second")
                        && (cfg.llm.mode != LlmMode::kCompletions || !cfg.tg.common.stream))
                    {
                        boost::nowide::cerr << "--text-generation-webui-max-tokens-per-second は Text Generation Web UI の completions streaming でのみ有効です。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.tg.completions.n != 1)
                    {
                        boost::nowide::cerr << "Text Generation Web UI の複数候補は Hermit の単一テキスト出力契約では扱えないため --text-generation-webui-response-count は1にしてください。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    const int configured_generation_tokens{ cfg.text_generation.max_tokens.value_or(cfg.tg.common.max_tokens) };
                    if (!cfg.tg.common.auto_max_new_tokens && configured_generation_tokens <= 0)
                    {
                        boost::nowide::cerr << "Text Generation Web UI の生成 token 数は1以上で指定してください。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    const int minimum_generation_tokens{ cfg.tg.common.auto_max_new_tokens ? 1 : configured_generation_tokens };
                    if (cfg.tg.common.truncation_length <= minimum_generation_tokens)
                    {
                        boost::nowide::cerr << "--text-generation-webui-truncation-length は生成 token 数より大きくし、prompt 用 context を1 token 以上確保してください。\n";
                        return ParseResult::kProgramOptionsError;
                    }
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
                }
                else if (backend == "stable-diffusion-webui")
                {
                    if (!cfg.stable_diffusion.common.send_images)
                    {
                        boost::nowide::cerr << "Hermit の Stable Diffusion generate は画像を保存するため --stable-diffusion-webui-send-images=false を使用できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (cfg.stable_diffusion.img2img.mask_blur
                        && (cfg.stable_diffusion.img2img.mask_blur_x || cfg.stable_diffusion.img2img.mask_blur_y))
                    {
                        boost::nowide::cerr << "--stable-diffusion-webui-mask-blur は axis blur options と同時に指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    const bool sampler_name_explicit = is_explicit_option("stable-diffusion-webui-sampler-name");
                    const bool sampler_index_explicit = is_explicit_option("stable-diffusion-webui-sampler-index");
                    if (sampler_name_explicit && sampler_index_explicit)
                    {
                        boost::nowide::cerr << "--stable-diffusion-webui-sampler-name と --stable-diffusion-webui-sampler-index は同時に指定できません。\n";
                        return ParseResult::kProgramOptionsError;
                    }
                    if (sampler_index_explicit)
                    {
                        cfg.stable_diffusion.common.sampler_name.clear();
                    }
                    static constexpr std::array txt2img_only_options{
                        "stable-diffusion-webui-txt2img-target",
                        "stable-diffusion-webui-enable-high-resolution",
                        "stable-diffusion-webui-high-resolution-scale",
                        "stable-diffusion-webui-high-resolution-upscaler",
                        "stable-diffusion-webui-high-resolution-second-pass-steps",
                        "stable-diffusion-webui-high-resolution-resize-width",
                        "stable-diffusion-webui-high-resolution-resize-height",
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
                                cfg.tg.common.stop = cfg.kc.common.stop_sequence;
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
                            if (cfg.kc.ollama_generation.HasValues() && cfg.tg.openai_compatible)
                            {
                                boost::nowide::cerr << "Ollama native-only generation options require a native /api/generate or /api/chat target; they are not accepted by OpenAI-compatible routes.\n";
                                return ParseResult::kProgramOptionsError;
                            }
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
                    if (std::any_of(cfg.llm.token_ids.begin(), cfg.llm.token_ids.end(), [](int token_id) { return token_id < 0; }))
                    {
                        boost::nowide::cerr << "--token-ids には0以上の整数を指定してください。\n";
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
            log::InitLog(cfg.verbose, log_file_path, cfg.log_level);

            ParseUserDefinedVariables(cfg.user_defined_variables, cfg.ctx);
        }
    } // namespace command_line

} // namespace Hermit


