#include <string>
#include <string_view>
#include <vector>

#include <boost/program_options.hpp>
#include <boost/algorithm/string.hpp>

#include "command_line_legacy_generation_options_internal.hpp"
#include "config.hpp"
#include "string_utils.hpp"

namespace hermit
{
    namespace command_line
    {
        namespace detail
        {
            void AddLegacyGenerationBackendOptions(Config& cfg, std::string_view command, std::string_view backend,
                bool all_options, boost::program_options::options_description& target)
            {
                namespace po = boost::program_options;
                const std::vector<std::string> default_sampler_priority
                {
                    "repetition_penalty", "presence_penalty", "frequency_penalty", "dry", "top_n_sigma",
                    "temperature", "dynamic_temperature", "quadratic_sampling", "top_k", "top_p", "typical_p",
                    "epsilon_cutoff", "eta_cutoff", "tfs", "top_a", "min_p", "adaptive_p", "mirostat", "xtc",
                    "encoder_repetition_penalty", "no_repeat_ngram"
                };
                const auto make_unescape_strings_notifier = [](auto& ref)
                {
                    return [&ref](const auto& values) { ref = string_utils::UnescapeStrings(values); };
                };
            po::options_description tg_options("Text Generation Web UI (text-generation-webui)");
            tg_options.add_options()
                ("text-generation-webui-echo", po::bool_switch(&cfg.tg.completions.echo)->default_value(false), "Text Generation Web UI echo")
                ("text-generation-webui-logprobs", po::value(&cfg.tg.completions.logprobs)->default_value(0), "Text Generation Web UI log probabilities count (integer)")
                ("text-generation-webui-response-count", po::value(&cfg.tg.completions.n)->default_value(1), "Text Generation Web UI number of responses generated for the same prompt")

                ("text-generation-webui-stream", po::bool_switch(&cfg.tg.common.stream)->default_value(false), "Text Generation Web UI stream")
                ("text-generation-webui-suffix", po::value(&cfg.tg.completions.suffix)->default_value(""), "Text Generation Web UI suffix")
                ("text-generation-webui-dynamic-temperature-low", po::value(&cfg.tg.common.dynatemp_low)->default_value(0.75, "0.75"), "Lower bound of dynamic temperature")
                ("text-generation-webui-dynamic-temperature-high", po::value(&cfg.tg.common.dynatemp_high)->default_value(1.25, "1.25"), "Upper bound of dynamic temperature")
                ("text-generation-webui-smoothing-curve", po::value(&cfg.tg.common.smoothing_curve)->default_value(1.0), "Text Generation Web UI smoothing curve")
                ("text-generation-webui-epsilon-cutoff", po::value(&cfg.tg.common.epsilon_cutoff)->default_value(0.0, "0"), "Epsilon cutoff in units of 1e-4 (typical: 3; use with top-p, top-k, and eta-cutoff set to 0)")
                ("text-generation-webui-eta-cutoff", po::value(&cfg.tg.common.eta_cutoff)->default_value(0.0, "0"), "Eta cutoff in units of 1e-4 (typical: 3; use with top-p, top-k, and epsilon-cutoff set to 0)")
                ("text-generation-webui-encoder-repetition-penalty", po::value(&cfg.tg.common.encoder_repetition_penalty)->default_value(1.0), "Encoder repetition penalty: 1 is neutral; values above 1 promote prompt tokens")
                ("text-generation-webui-no-repeat-ngram-size", po::value(&cfg.tg.common.no_repeat_ngram_size)->default_value(0), "No-repeat token n-gram size; 0 disables blocking repeated n-grams")

                ("text-generation-webui-penalty-alpha", po::value(&cfg.tg.common.penalty_alpha)->default_value(0.9, "0.9"), "Contrastive Search alpha; requires sampling disabled and low top-k")
                ("text-generation-webui-prompt-lookup-token-count", po::value(&cfg.tg.common.prompt_lookup_num_tokens)->default_value(0), "Prompt Lookup Decoding token count; 0 disables it; supported by the Transformers loader")
                ("text-generation-webui-max-tokens-per-second", po::value(&cfg.tg.common.max_tokens_second)->default_value(0), "Pace streamed completion output; only effective when completions streaming is enabled")
                ("text-generation-webui-sampling-enabled", po::value<bool>(&cfg.tg.common.do_sample)->default_value(true)->implicit_value(true), "Enable sampling; disable for greedy decoding or Contrastive Search")
                ("text-generation-webui-dynamic-temperature", po::bool_switch(&cfg.tg.common.dynamic_temperature)->default_value(false), "Enable entropy-based temperature between dynatemp-low/high; mutually exclusive with Mirostat")
                ("text-generation-webui-temperature-last", po::bool_switch(&cfg.tg.common.temperature_last)->default_value(false), "Move temperature samplers to the end; takes precedence over sampler-priority")
                ("text-generation-webui-auto-max-new-tokens", po::bool_switch(&cfg.tg.common.auto_max_new_tokens)->default_value(false), "Expand generation limit to available context length")
                ("text-generation-webui-add-bos-token", po::value<bool>(&cfg.tg.common.add_bos_token)->default_value(true)->implicit_value(true), "Add a BOS token to the prompt when supported by the loader")
                ("text-generation-webui-skip-special-tokens", po::value<bool>(&cfg.tg.common.skip_special_tokens)->default_value(true)->implicit_value(true), "Omit special tokens when decoding generated output")
                ("text-generation-webui-static-cache", po::bool_switch(&cfg.tg.common.static_cache)->default_value(false), "Use a fixed-size Transformers KV cache when supported")
                ("text-generation-webui-truncation-length", po::value(&cfg.tg.common.truncation_length)->default_value(0), "Maximum prompt plus generation context length; 0 preserves the server default")
                ("text-generation-webui-sampler-priority", po::value(&cfg.tg.common.sampler_priority)->multitoken()->default_value(default_sampler_priority, boost::algorithm::join(default_sampler_priority, " ")), "Sampler order from first applied to last")
                ("text-generation-webui-custom-token-bans", po::value(&cfg.tg.common.custom_token_bans)->default_value(""), "Comma-separated tokenizer token IDs to suppress during generation")
                ("text-generation-webui-negative-prompt", po::value(&cfg.tg.chat_completions.negative_prompt)->default_value(""), "Negative prompt for classifier-free guidance (requires guidance-scale != 1)")
                ("text-generation-webui-grammar-string", po::value(&cfg.tg.common.grammar_string)->default_value(""), "GBNF grammar text that constrains generated output")

                ;

            po::options_description kc_options("KoboldCpp (koboldcpp)");
            kc_options.add_options()
                ("koboldcpp-max-context-length", po::value(&cfg.kc.common.max_context_length), "KoboldCpp context length sent with generation requests and used for local prompt truncation. (minimum: 1; default: server configuration)")

                ("koboldcpp-sampler-order", po::value<std::vector<int>>(&cfg.kc.common.sampler_order)->multitoken(), "Sampler order to be used. If N is the length of this array, then N must be greater than or equal to 6 and the array must be a permutation of the first N non-negative integers.")

                ("koboldcpp-dynamic-temperature-range", po::value(&cfg.kc.common.dynatemp_range)->default_value(0.0), "Dynamic temperature range around the configured temperature; 0 disables dynamic temperature. (minimum: -5.0, maximum: 5.0)")
                ("koboldcpp-genkey", po::value(&cfg.kc.common.genkey)->default_value(""), "KoboldCpp ONLY. A unique genkey set by the user. When checking a polled-streaming request, use this key to be able to fetch pending text even if multiuser is enabled.")
                ("koboldcpp-grammar", po::value(&cfg.kc.common.grammar)->default_value(""), "KoboldCpp ONLY. A string containing the GBNF grammar to use.")
                ("koboldcpp-grammar-retain-state", po::bool_switch(&cfg.kc.common.grammar_retain_state)->default_value(false), "KoboldCpp ONLY. If true, retains the previous generation's grammar state, otherwise it is reset on new generation.")
                ("koboldcpp-memory", po::value(&cfg.kc.completions.memory)->default_value(""), "KoboldCpp ONLY. If set, forcefully appends this string to the beginning of any submitted prompt text. If resulting context exceeds the limit, forcefully overwrites text from the beginning of the main prompt until it can fit. Useful to guarantee full memory insertion even when you cannot determine exact token count.")
                ("koboldcpp-images", po::value(&cfg.kc.chat_completions.images)->multitoken(), "KoboldCpp ONLY. If set, takes an array of base64 encoded strings, each one representing an image to be processed.")
                ("koboldcpp-trim-stop", po::value<bool>(&cfg.kc.common.trim_stop)->default_value(true)->implicit_value(true), "Trim detected stop sequences from generated output")
                ("koboldcpp-render-special", po::bool_switch(&cfg.kc.common.render_special)->default_value(false), "KoboldCpp ONLY. If true, prints special tokens as text for GGUF models")
                ("koboldcpp-bypass-eos", po::bool_switch(&cfg.kc.common.bypass_eos)->default_value(false), "KoboldCpp ONLY. If true, allows EOS token to be generated, but does not stop generation. Not recommended unless you know what you are doing.")
                ("koboldcpp-banned-tokens", po::value<std::vector<std::string>>()->multitoken()->notifier(make_unescape_strings_notifier(cfg.kc.common.banned_tokens)), "An array of string sequences, each entry represents a word or phrase prevented from being generated, either modifying model vocab or by backtracking and regenerating when they appear.")
                ("koboldcpp-dry-penalty-last-n", po::value(&cfg.kc.common.dry_penalty_last_n)->default_value(0), "KoboldCpp ONLY. DRY last n tokens penalized value. (minimum: 0)")
                ("koboldcpp-logprobs", po::bool_switch(&cfg.kc.common.logprobs)->default_value(false), "Request token log probabilities (up to 10 alternatives per token); generate output stays text-only, retrieve the JSON separately with 'generation logprobs'. Incurs performance overhead.")
                ("koboldcpp-replace-instruct-placeholders", po::bool_switch(&cfg.kc.completions.replace_instruct_placeholders)->default_value(false), "If true, replaces instruct placeholders {{[INPUT]}} and {{[OUTPUT]}} with backend selected instruct tags.")

;

                if (all_options || (command == "generate" && backend == "text-generation-webui")) target.add(tg_options);
                if (all_options || (command == "generate" && backend == "koboldcpp")) target.add(kc_options);
            }
        }
    }
}
