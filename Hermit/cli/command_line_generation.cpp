#include <array>
#include <cmath>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>

#include "command_line_generation_internal.hpp"
#include "config.hpp"
#include "string_utils.hpp"

namespace hermit::command_line::internal
{
    ParseResult ConfigureGenerationCommand(Config& cfg,
const boost::program_options::variables_map& vm, bool has_generation_options)
    {
        const auto backend_iterator{ vm.find("backend") };
        if (vm.find("action") != vm.end() || backend_iterator == vm.end() || backend_iterator->second.as<std::string>().empty())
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
            if (backend == "text-generation-webui" && stop_sequence_option == vm.end())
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
        return ParseResult::kSuccess;
    }
}
