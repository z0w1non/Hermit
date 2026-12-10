#include <charconv>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <boost/describe.hpp>
#include <boost/program_options.hpp>
#include "nlohmann/json.hpp"

#include "command_line.hpp"
#include "command_line_legacy_generation_options_internal.hpp"
#include "command_line_generation_backend_options_internal.hpp"
#include "command_line_comfyui_options_internal.hpp"
#include "command_line_generation_backend_options_internal.hpp"
#include "command_line_llamacpp_session_options_internal.hpp"
#include "command_line_ollama_generation_options_internal.hpp"
#include "command_line_stable_diffusion_api_options_internal.hpp"
#include "command_line_vllm_server_options_internal.hpp"
#include "command_line_vllm_video_options_internal.hpp"
#include "config.hpp"
#include "log.hpp"
#include "string_utils.hpp"

namespace hermit
{
    namespace command_line
    {
        boost::program_options::options_description MakeOptionsDescription(
            Config& cfg,
            std::string_view command,
            std::string_view action,
            std::string_view backend)
        {
            namespace po = boost::program_options;


            const auto log_level_notifier
            {
                [&cfg](const std::string& log_level)
                {
                    cfg.log_level = log::StringToSeverityLevel(log_level);
                }
            };

            const auto make_to_json_notifier
            {
                [](auto& ref)
                {
                    return [&ref](const std::string& str)
                    {
                        ref = nlohmann::json::parse(str);
                    };
                }
            };

            const auto make_unescape_string_notifier
            {
                [](auto& ref)
                {
                    return [&ref](const auto& str)
                    {
                        ref = string_utils::UnescapeString(str);
                    };
                }
            };

            const auto make_unescape_strings_notifier
            {
                [](auto& ref)
                {
                    return [&ref](const auto& strings)
                    {
                        ref = string_utils::UnescapeStrings(strings);
                    };
                }
            };

            po::options_description general_options("一般設定");
            general_options.add_options()
                ("help,h", "ヘルプを表示して終了する")
                ("backend", po::value<std::string>()->default_value(""), "バックエンド ID: text-generation-webui, koboldcpp, stable-diffusion-webui, style-bert-vits2, comfyui, lm-studio, llama-cpp, vllm, ollama")
                ("path-base", po::value(&cfg.base_path)->default_value("."), "相対パスの基準ディレクトリ (既定値: .)")
                ("logging-level", po::value<std::string>()->default_value("info")->notifier(log_level_notifier), "記録する最低ログレベル: trace, debug, info, warning, error, fatal (既定値: info)")
                ("logging-file", po::value(&cfg.log_file)->default_value("log"), "ログファイルのパス。空文字列ならファイルへ記録しない (既定値: log)")
                ("config", po::value(&cfg.config_file)->default_value("config.ini"), "読み込む INI 設定ファイル (既定値: config.ini)")
                ("logging-console", po::bool_switch(&cfg.verbose)->default_value(false), "ログをコンソールにも出力する (既定値: false)")
                ("security-allow-process-exec", po::bool_switch(&cfg.allow_process_exec)->default_value(false), "exec マクロから子プロセスを起動することを許可する (既定値: false)")
                ("variable", po::value<std::vector<std::string>>()->multitoken()->notifier(make_unescape_strings_notifier(cfg.user_defined_variables)), "マクロ変数を key=value 形式で定義する。複数指定可")

                ;

            po::options_description iteration_options("反復処理設定");
            iteration_options.add_options()
                ("iteration-count", po::value(&cfg.number_iterations)->default_value(1), "処理の反復回数。-1 は無限反復、1以上を指定 (既定値: 1)")
                ("iteration-phases", po::value<std::vector<std::string>>()->multitoken()->default_value(std::vector<std::string>{ "" }, "")->notifier(make_unescape_strings_notifier(cfg.phases)), "反復ごとに処理する phase の値。複数指定可")
                ("random-seed", po::value(&cfg.seed)->default_value(-1), "反復 seed。-1 は反復ごとに1..999999から決定する (既定値: -1)")
                ;

            po::options_description max_tokens_options("Text generation request values");
            max_tokens_options.add_options()
                ("max-tokens", po::value<int>()->notifier([&cfg](int value) { cfg.text_generation.max_tokens = value; }), "Maximum output tokens; default for generate: 512; overrides matching request-json fields only when supplied")
                ;

            po::options_description stop_sequence_options("Text generation request values");
            stop_sequence_options.add_options()
                ("stop-sequence", po::value<std::vector<std::string>>()->multitoken()->composing()
                    ->notifier([&cfg, generation_command = command == "generate", selected_backend = std::string{ backend }]
                    (const std::vector<std::string>& sequences)
                    {
                        if (!generation_command) return;
                        const auto unescaped_sequences{ string_utils::UnescapeStrings(sequences) };
                        if (selected_backend == "text-generation-webui" || selected_backend == "lm-studio"
                            || selected_backend == "llama-cpp" || selected_backend == "vllm")
                        {
                            cfg.tg.common.stop = unescaped_sequences;
                        }
                        else if (selected_backend == "koboldcpp" || selected_backend == "ollama")
                        {
                            cfg.kc.common.stop_sequence = unescaped_sequences;
                        }
                    }),
                    "Text sequences that stop generation; overrides request-json when supplied")
                ;

            po::options_description generation_options("Text generation request values");
            generation_options.add(max_tokens_options).add_options()
                ("temperature", po::value<double>()->notifier([&cfg](double value) { cfg.text_generation.temperature = value; }), "Sampling temperature (0..1; default for generate: 1); overrides matching request-json fields only when supplied")
                ("top-p", po::value<double>()->notifier([&cfg](double value) { cfg.text_generation.top_p = value; }), "Nucleus sampling value (0..1; default for generate: 1); overrides matching request-json fields only when supplied")

                ;

            po::options_description presence_penalty_options("Presence penalty");
            presence_penalty_options.add_options()
                ("presence-penalty", po::value<double>()->notifier([&cfg](double value) { cfg.text_generation.presence_penalty = value; }),
                    "Presence penalty (-2..2); applies to supported text generate and create operations")
                ;

            po::options_description frequency_penalty_options("Frequency penalty");
            frequency_penalty_options.add_options()
                ("frequency-penalty", po::value<double>()->notifier([&cfg](double value) { cfg.text_generation.frequency_penalty = value; }),
                    "Frequency penalty (-2..2); available where the backend preserves frequency semantics")
                ;

            po::options_description generation_seed_options("Generation seed");
            generation_seed_options.add_options()
                ("seed", po::value<int>()->notifier([&cfg](int value) { cfg.text_generation.seed = value; }),
                    "Generation seed (1..999999); omitted uses per-iteration randomness")
                ;

            po::options_description shared_generation_behavior_options("Shared text generation behavior");
            const std::vector<std::string> default_dry_sequence_breakers{
                "\n", ":", "\"", "*"
            };
            shared_generation_behavior_options.add_options()
                ("tail-free-sampling", po::value<double>()->default_value(1.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0 || value > 1.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "tail-free-sampling", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.tfs = value;
                        else if (backend == "koboldcpp") cfg.kc.common.tfs = value;
                    }),
                    "Tail-free sampling threshold (0..1)")
                ("top-a", po::value<double>()->default_value(backend == "text-generation-webui" ? 0.0 : 1.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "top-a", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.top_a = value;
                        else if (backend == "koboldcpp") cfg.kc.common.top_a = value;
                    }),
                    "Top-A probability cutoff coefficient")
                ("top-n-sigma", po::value<double>()->default_value(0.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "top-n-sigma", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.top_n_sigma = value;
                        else if (backend == "koboldcpp") cfg.kc.common.nsigma = value;
                    }),
                    "Keep tokens within this many standard deviations; 0 disables filtering")
                ("repetition-penalty", po::value<double>()->default_value(1.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) ||
                            (backend == "text-generation-webui" && value <= 0.0) ||
                            (backend == "koboldcpp" && value < 1.0))
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "repetition-penalty", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.repetition_penalty = value;
                        else if (backend == "koboldcpp") cfg.kc.common.rep_pen = value;
                    }),
                    "Multiplicative repetition penalty; Text Generation Web UI requires a positive value and KoboldCpp requires at least 1")
                ("dynamic-temperature-exponent", po::value<double>()->default_value(1.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value))
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "dynamic-temperature-exponent", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.dynatemp_exponent = value;
                        else if (backend == "koboldcpp") cfg.kc.common.dynatemp_exponent = value;
                    }),
                    "Dynamic-temperature curve exponent; 1 uses the neutral curve")
                ("dry-sequence-breakers", po::value<std::vector<std::string>>()->multitoken()
                    ->default_value(backend == "text-generation-webui" ? default_dry_sequence_breakers : std::vector<std::string>{}, "")
                    ->notifier([&cfg, backend](const std::vector<std::string>& values)
                    {
                        const auto unescaped_values{ string_utils::UnescapeStrings(values) };
                        if (backend == "text-generation-webui")
                        {
                            cfg.tg.common.dry_sequence_breakers = nlohmann::json(unescaped_values).dump();
                        }
                        else if (backend == "koboldcpp")
                        {
                            cfg.kc.common.dry_sequence_breakers = unescaped_values;
                        }
                    }),
                    "Text sequences across which DRY matching stops; specify one or more values")
                ("smoothing-factor", po::value<double>()->default_value(0.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "smoothing-factor", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.smoothing_factor = value;
                        else if (backend == "koboldcpp") cfg.kc.common.smoothing_factor = value;
                    }),
                    "Smoothing factor for quadratic sampling; 0 disables it")
                ("xtc-threshold", po::value<double>()->default_value(0.1)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0 || value > 1.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "xtc-threshold", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.xtc_threshold = value;
                        else if (backend == "koboldcpp") cfg.kc.common.xtc_threshold = value;
                    }),
                    "Probability cutoff used to identify eligible tokens for Exclude Top Choices (XTC) sampling (0..1)")
                ("xtc-probability", po::value<double>()->default_value(0.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0 || value > 1.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "xtc-probability", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.xtc_probability = value;
                        else if (backend == "koboldcpp") cfg.kc.common.xtc_probability = value;
                    }),
                    "Chance that XTC removes the highest-probability eligible token (0..1)")
                ("dry-multiplier", po::value<double>()->default_value(0.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "dry-multiplier", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.dry_multiplier = value;
                        else if (backend == "koboldcpp") cfg.kc.common.dry_multiplier = value;
                    }),
                    "DRY repetition penalty multiplier; 0 disables it")
                ("dry-allowed-length", po::value<int>()->default_value(2)->notifier(
                    [&cfg, backend](int value)
                    {
                        if (value < 0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "dry-allowed-length", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.dry_allowed_length = value;
                        else if (backend == "koboldcpp") cfg.kc.common.dry_allowed_length = value;
                    }),
                    "Longest sequence allowed to repeat without DRY penalty")
                ("dry-base", po::value<double>()->default_value(1.75)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "dry-base", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.dry_base = value;
                        else if (backend == "koboldcpp") cfg.kc.common.dry_base = value;
                    }),
                    "DRY penalty growth base")
                ("mirostat-tau", po::value<double>()->default_value(backend == "text-generation-webui" ? 5.0 : 0.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "mirostat-tau", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.mirostat_tau = value;
                        else if (backend == "koboldcpp") cfg.kc.common.mirostat_tau = value;
                    }),
                    "Mirostat target perplexity (backend default retained)")
                ("mirostat-eta", po::value<double>()->default_value(backend == "text-generation-webui" ? 0.1 : 0.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "mirostat-eta", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.mirostat_eta = value;
                        else if (backend == "koboldcpp") cfg.kc.common.mirostat_eta = value;
                    }),
                    "Mirostat learning rate (backend default retained)")
                ("mirostat-mode", po::value<int>()->default_value(0)->notifier(
                    [&cfg, backend](int value)
                    {
                        if (value < 0 || value > 2)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "mirostat-mode", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.mirostat_mode = value;
                        else if (backend == "koboldcpp") cfg.kc.common.mirostat = value;
                    }),
                    "Mirostat mode: 0 disables it; 1 or 2 selects its version")
                ("ban-end-of-sequence-token", po::value<bool>()->implicit_value(true)->notifier(
                    [&cfg, backend](bool value)
                    {
                        if (backend == "text-generation-webui") cfg.tg.common.ban_eos_token = value;
                        else if (backend == "koboldcpp") cfg.kc.common.use_default_badwordsids = value;
                    }),
                    "Prevent generation of the model's end-of-sequence token")
                ("repetition-penalty-range", po::value<int>()->notifier(
                    [&cfg, backend](int value)
                    {
                        if (value < 0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "repetition-penalty-range", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.repetition_penalty_range = value;
                        else if (backend == "koboldcpp") cfg.kc.common.rep_pen_range = value;
                    }),
                    "Number of recent tokens considered by repetition penalty; 0 means all context")
                ;

            po::options_description top_k_options("Top-k sampling");
            top_k_options.add_options()
                ("top-k", po::value<int>()->notifier(
                    [&cfg, backend](int value)
                    {
                        if (value < 0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "top-k", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.top_k = value;
                        else if (backend == "koboldcpp") cfg.kc.common.top_k = static_cast<double>(value);
                        else if (backend == "ollama") cfg.kc.ollama_generation.top_k = value;
                    }),
                    "Number of highest-probability tokens to keep; 0 disables filtering for Text Generation Web UI/KoboldCpp; omission preserves backend default (Ollama: 40)")
                ;

            po::options_description min_p_options("Minimum probability cutoff");
            min_p_options.add_options()
                ("min-p", po::value<double>()->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0 || value > 1.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "min-p", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.min_p = value;
                        else if (backend == "koboldcpp") cfg.kc.common.min_p = value;
                        else if (backend == "ollama") cfg.kc.ollama_generation.min_p = value;
                    }),
                    "Minimum token probability relative to the most likely token (0..1)")
                ;

            po::options_description typical_p_options("Typical-P sampling");
            auto typical_p_value = po::value<double>();
            if (backend != "ollama") typical_p_value->default_value(1.0);
            typical_p_options.add_options()
                ("typical-p", typical_p_value->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value) || value < 0.0 || value > 1.0)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "typical-p", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.typical_p = value;
                        else if (backend == "koboldcpp") cfg.kc.common.typical = value;
                        else if (backend == "ollama") cfg.kc.ollama_generation.typical_p = value;
                    }),
                    "Typical sampling probability (0..1; Ollama marks typical_p deprecated)")
                ;

            po::options_description shared_guidance_options("Shared classifier-free guidance");
            shared_guidance_options.add_options()
                ("guidance-scale", po::value<double>()->default_value(backend == "stable-diffusion-webui" ? 7.0 : 1.0)->notifier(
                    [&cfg, backend](double value)
                    {
                        if (!std::isfinite(value))
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "guidance-scale", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.guidance_scale = value;
                        else if (backend == "stable-diffusion-webui") cfg.stable_diffusion.common.cfg_scale = value;
                    }),
                    "Classifier-free guidance scale; default is 1 for Text Generation Web UI and 7 for Stable Diffusion WebUI")
                ;

            po::options_description backend_connection_options("バックエンド接続");
            backend_connection_options.add_options()
                ("backend-host", po::value(&cfg.backend_connection.host)->default_value("localhost"), "Backend API host")
                ("backend-port", po::value(&cfg.backend_connection.port)->default_value("5000"), "Backend API port")
                ;

            po::options_description api_key_options("Backend API authentication");
            api_key_options.add_options()
                ("api-key", po::value(&cfg.backend_connection.api_key)->default_value(""), "API credential for operations that apply backend authentication")
                ;

            po::options_description png_options("PNG");
            png_options.add_options()
                ("png-file", po::value(&cfg.png.png_file), "png extract で読み込む PNG ファイル")

                ;

            po::options_description process_executable_options("Server process");
            process_executable_options.add_options()
                ("executable", po::value(&cfg.proc.server_executable_file)->default_value(""), "Executable file to start or stop")
                ;

            po::options_description process_start_options("Server startup readiness");
            process_start_options.add_options()
                ("arguments", po::value(&cfg.proc.server_arguments), "Arguments passed to the executable on start")
                ("ready-host", po::value(&cfg.proc.server_host)->default_value("localhost"), "Host to check after starting the server")
                ("ready-port", po::value(&cfg.proc.server_port)->default_value("5000"), "Port to check after starting the server")
                ("ready-retry-count", po::value(&cfg.proc.server_max_retries)->default_value(60), "Maximum readiness connection attempts after start")
                ("ready-retry-delay-ms", po::value(&cfg.proc.server_wait_ms)->default_value(1000), "Delay between readiness attempts in milliseconds")

                ;

            po::options_description network_options("ネットワーク");
            network_options.add_options()
                ("network-connect-timeout", po::value(&cfg.timeout_connect)->default_value(10)->notifier(
                    [&cfg](unsigned int value)
                    {
                        constexpr unsigned int max_timeout_seconds{ static_cast<unsigned int>(std::numeric_limits<int>::max() / 1000) };
                        if (value == 0 || value > max_timeout_seconds)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "network-connect-timeout", std::to_string(value));
                        }
                        cfg.timeout_connect = value;
                    }), "TCP 接続確立のタイムアウト秒数。1..2147483 (既定値: 10)")
                ("network-request-timeout", po::value(&cfg.timeout_request)->default_value(300)->notifier(
                    [&cfg](unsigned int value)
                    {
                        constexpr unsigned int max_timeout_seconds{ static_cast<unsigned int>(std::numeric_limits<int>::max() / 1000) };
                        if (value == 0 || value > max_timeout_seconds)
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "network-request-timeout", std::to_string(value));
                        }
                        cfg.timeout_request = value;
                    }), "HTTP/WebSocket 要求の timeout 秒数。1..2147483 (既定値: 300)")

                ;

            po::options_description http_path_options("HTTP route override");
            http_path_options.add_options()
                ("http-path", po::value(&cfg.llm.api_path)->default_value("/"), "HTTP route override for operations that expose endpoint selection")
                ;

            po::options_description http_method_options("HTTP method override");
            http_method_options.add_options()
                ("http-method", po::value(&cfg.llm.api_method)->default_value("GET"), "HTTP method (uppercase; operation-specific allowlist) for raw requests, vLLM server ping, or Ollama health check")
                ;

            po::options_description request_json_options("Operation-specific JSON input");
            request_json_options.add_options()
                ("request-json", po::value(&cfg.llm.api_options)->default_value(""), "Operation-specific JSON request or session input")
                ;

            po::options_description output_file_options("Generated output file");
            output_file_options.add_options()
                ("output-file", po::value(&cfg.llm.output_file)->default_value("output"), "Output destination for generated or downloaded text, image, audio, video, or music content")
                ;

            po::options_description prompt_options("Prompt text");
            prompt_options.add_options()
                ("prompt", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.llm.prompt)),
                    "Prompt text for generation, embeddings, tokenization, speech streaming, or editor text operations")
                ;

            po::options_description prompt_file_options("Prompt file");
            prompt_file_options.add_options()
                ("prompt-file", po::value(&cfg.llm.prompt_file)->default_value("prompt"),
                    "Prompt text file for generation, vLLM speech streaming, or editor text operations")
                ;

            po::options_description generation_input_options("Text generation input");
            generation_input_options.add_options()
                ("chat-file", po::value(&cfg.llm.chat_file)->default_value(""), "Chat history input/output file for generation")
                ("generation-prefix", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.llm.generation_prefix)),
                    "Text appended to the completions prompt before generation; runtime macros are expanded")
                ("generation-suffix", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.llm.generation_suffix)),
                    "Text appended to the generated output after completion")
                ("paragraphs-file", po::value(&cfg.llm.paragraphs_file)->default_value(""),
                    "Markdown list file that replaces the text generation phases")
                ;

            po::options_description image_input_options("Image task input");
            image_input_options.add_options()
                ("input-image", po::value(&cfg.llm.image_file)->default_value(""), "Image file for image-capable generation or image operations")
                ;

            po::options_description image_files_options("Additional image files");
            image_files_options.add_options()
                ("input-images", po::value<std::vector<std::string>>()->multitoken()->composing()
                    ->notifier([&cfg](const auto& paths) { cfg.llm.image_files = paths; }), "Additional image files for editing or batch upscaling")
                ;

            po::options_description image_mask_options("Image edit mask");
            image_mask_options.add_options()
                ("input-mask", po::value(&cfg.llm.image_mask_file)->default_value(""), "Image edit mask file")
                ;

            po::options_description audio_input_options("Audio task input");
            audio_input_options.add_options()
                ("input-audio", po::value(&cfg.llm.audio_file)->default_value(""),
                    "Audio file for multimodal generation, speech operations, KoboldCpp music transcription, or vLLM voice upload")
                ;

            po::options_description voice_name_options("vLLM-Omni voice registry name");
            voice_name_options.add_options()
                ("voice-name", po::value(&cfg.vllm_omni_voice.name)->default_value(""), "Voice registry name")
                ;

            po::options_description voice_upload_options("vLLM-Omni voice upload");
            voice_upload_options.add_options()
                ("consent-record-id", po::value(&cfg.vllm_omni_voice.consent_record_id)->default_value(""), "Consent recording ID required for voice upload")
                ("voice-reference-text", po::value(&cfg.vllm_omni_voice.reference_text)->default_value(""), "Transcript of the uploaded voice sample")
                ("voice-description", po::value(&cfg.vllm_omni_voice.description)->default_value(""), "Description stored with the uploaded voice")
                ("replace-voice", po::bool_switch(&cfg.vllm_omni_voice.replace_existing), "Allow replacing an existing uploaded voice with the same name")
                ;

            po::options_description video_input_options("Video task input");
            video_input_options.add_options()
                ("input-video", po::value(&cfg.llm.video_file)->default_value(""), "Video file for llama.cpp/vLLM chat generation")
                ;

            po::options_description tokenize_target_options("Tokenization API target");
            tokenize_target_options.add_options()
                ("tokenize-target", po::value(&cfg.llm.tokenize_target), "Tokenization API path override")
                ;

            po::options_description tokenize_json_options("Additional tokenization request fields");
            tokenize_json_options.add_options()
                ("tokenize-json", po::value(&cfg.llm.tokenize_options)->default_value(""), "Additional tokenization request fields as a JSON object; vLLM also accepts chat messages")
                ;

            po::options_description detokenize_target_options("Detokenization API target");
            detokenize_target_options.add_options()
                ("detokenize-target", po::value(&cfg.llm.detokenize_target), "Detokenize API path override")
                ;

            po::options_description token_ids_options("Detokenize token IDs");
            token_ids_options.add_options()
                ("token-ids", po::value<std::vector<int>>()->multitoken()->notifier([&cfg](const auto& ids) { cfg.llm.token_ids = ids; }), "Token IDs for Detokenize")
                ;

            po::options_description websocket_send_options("Backend WebSocket text events");
            websocket_send_options.add_options()
                ("websocket-send", po::value<std::vector<std::string>>()->multitoken()->notifier(make_unescape_strings_notifier(cfg.llm.api_websocket_messages)),
                    "JSON WebSocket event(s) for backend-api websocket or vLLM-Omni speech duplex")
                ;

            po::options_description websocket_options("Backend WebSocket");
            websocket_options.add(websocket_send_options).add_options()
                ("websocket-send-binary-file", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& files)
                {
                    cfg.llm.api_websocket_binary_files.insert(cfg.llm.api_websocket_binary_files.end(), files.begin(), files.end());
                }), "backend-api WebSocket binary frame file(s) to send after text events")
                ("websocket-receive-count", po::value(&cfg.llm.api_websocket_receive_count)->default_value(1), "backend-api WebSocket maximum message count to receive")
                ;

            po::options_description vllm_omni_duplex_options("vLLM-Omni full-duplex session");
            vllm_omni_duplex_options.add_options()
                ("vllm-omni-duplex-response-count", po::value(&cfg.vllm_omni_duplex.response_count)->default_value(1),
                    "Number of response.done events before Hermit closes the duplex session")
                ("vllm-omni-duplex-session-id", po::value(&cfg.vllm_omni_duplex.resume_session_id),
                    "Existing vLLM-Omni duplex session ID to resume")
                ("vllm-omni-duplex-resume-token", po::value(&cfg.vllm_omni_duplex.resume_token),
                    "Resume token from the latest session.created or session.resumed event")
                ("vllm-omni-duplex-last-server-event-seq", po::value<std::string>()->notifier(
                    [&cfg](const std::string& value)
                    {
                        std::uint64_t sequence{};
                        const auto [end, error]{ std::from_chars(value.data(), value.data() + value.size(), sequence) };
                        if (value.empty() || end != value.data() + value.size() || error != std::errc{})
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "vllm-omni-duplex-last-server-event-seq", value);
                        }
                        cfg.vllm_omni_duplex.last_received_server_event_seq = sequence;
                    }), "Last server_event_seq fully received before disconnect")
                ;

            po::options_description embedding_options("Embeddings");
            embedding_options.add_options()
                ("embedding-target", po::value(&cfg.llm.embedding_target), "Embeddings API path override")
                ("embedding-input", po::value<std::vector<std::string>>()->multitoken()->notifier(make_unescape_strings_notifier(cfg.llm.embedding_inputs)), "Embeddings input texts; multiple values create a batch")
                ("embedding-options", po::value(&cfg.llm.embedding_options)->default_value(""), "Additional embeddings request fields as JSON; Ollama native /api/embed also accepts text/image/audio input")
                ;

            po::options_description embedding_token_id_options("Embedding token IDs");
            embedding_token_id_options.add_options()
                ("embedding-token-ids", po::value(&cfg.llm.embedding_token_ids)->default_value(""),
                    "Embedding token IDs as a JSON array or batch of arrays (Text Generation Web UI or vLLM)")
                ;

            po::options_description grammar_options("Grammar conversion");
            grammar_options.add_options()
                ("koboldcpp-json-to-grammar", po::value(&cfg.kc.json_to_grammar_options)->default_value(""), "KoboldCpp JSON schema request as a JSON object")
                ;

            po::options_description tg_admin_options("Text Generation Web UI administration");
            tg_admin_options.add_options()
                ("text-generation-webui-admin-key", po::value(&cfg.tg.admin_api_key)->default_value(""), "Text Generation Web UI admin API key")
                ;

            po::options_description textgen_billing_options("Text Generation Web UI billing usage");
            textgen_billing_options.add_options()
                ("text-generation-webui-usage-start-date", po::value(&cfg.tg.billing_start_date)->default_value(""), "Billing usage start date (valid calendar date in YYYY-MM-DD format)")
                ("text-generation-webui-usage-end-date", po::value(&cfg.tg.billing_end_date)->default_value(""), "Billing usage end date (valid calendar date in YYYY-MM-DD format)")
                ;

            po::options_description request_body_file_options("Request body or JSON plan file");
            request_body_file_options.add_options()
                ("request-body-file", po::value(&cfg.llm.api_body_file)->default_value(""), "Request body or JSON plan file for operations that accept it")
                ;

            po::options_description ollama_blob_options("Ollama blobs");
            ollama_blob_options.add_options()
                ("ollama-blob-digest", po::value(&cfg.ollama.blob_digest)->default_value(""), "Ollama SHA-256 blob digest (sha256:<64 hex>)")
                ;

            po::options_description ollama_account_options("Ollama account");
            ollama_account_options.add_options()
                ("ollama-account-encoded-key", po::value(&cfg.ollama.account_encoded_key)->default_value(""), "Encoded local Ollama account key to disconnect")
                ;

            po::options_description model_options("Model selection");
            model_options.add_options()
                ("model", po::value(&cfg.llm.model)->default_value(""), "Model ID or name for operations that select a model")
                ;

            po::options_description kc_config_filename_options("KoboldCpp configuration reload");
            kc_config_filename_options.add_options()
                ("koboldcpp-config-filename", po::value(&cfg.kc.config_filename)->default_value(""), "Admin-directory model/config filename or a KoboldCpp special reload target")
                ;

            po::options_description http_headers_options("HTTP request headers");
            http_headers_options.add_options()
                ("http-headers", po::value(&cfg.http_headers)->default_value(""), "Additional headers for supported HTTP and WebSocket handshake operations as a JSON string map")
                ;

            po::options_description generation_endpoint_options("Generation endpoint targets");
            generation_endpoint_options.add_options()
                ("completions-target", po::value(&cfg.llm.completions_target), "Text generation Completions endpoint")
                ("token-count-target", po::value(&cfg.llm.token_count_target), "Text generation token-count endpoint")
                ("chat-completions-target", po::value(&cfg.llm.chat_completions_target), "Text generation chat Completions endpoint")
                ;

            po::options_description models_target_options("Model list endpoint");
            models_target_options.add_options()
                ("models-target", po::value(&cfg.llm.models_target), "Model list endpoint for models list")
                ;

            po::options_description request_content_type_options("Request content type");
            request_content_type_options.add_options()
                ("request-content-type", po::value(&cfg.llm.api_content_type)->default_value(""), "Content-Type for backend-api bodies, llama.cpp multipart speech, or Vertex AI JSON")
                ;

            po::options_description ollama_usage_options("Ollama cloud usage");
            ollama_usage_options.add_options()
                ("ollama-usage-range", po::value(&cfg.ollama.usage_range)->default_value("7d"), "Ollama cloud usage range: 24h, 7d, or 30d")
                ("ollama-usage-scope", po::value(&cfg.ollama.usage_scope)->default_value("self"), "Ollama cloud usage scope: self or team")
                ("ollama-usage-group-by", po::value(&cfg.ollama.usage_group_by)->default_value(""), "Group Ollama cloud usage by model")
                ;

            po::options_description ollama_web_options("Ollama web target");
            ollama_web_options.add_options()
                ("ollama-web-target", po::value(&cfg.ollama.web_target)->default_value("hosted"), "Ollama web API target: hosted or local server")
                ;

            po::options_description ollama_web_search_options("Ollama web search");
            ollama_web_search_options.add_options()
                ("ollama-web-max-results", po::value(&cfg.ollama.web_max_results)->default_value(5), "Ollama web search result count (1-10)")
                ;

            po::options_description web_search_options("Web search");
            web_search_options.add_options()
                ("query", po::value(&cfg.llm.web_query)->default_value(""), "Web search query")
                ;

            po::options_description ollama_web_fetch_options("Ollama web fetch");
            ollama_web_fetch_options.add_options()
                ("ollama-web-url", po::value(&cfg.ollama.web_url)->default_value(""), "Absolute HTTP or HTTPS URL to fetch")
                ;

            po::options_description ollama_running_models_options("Ollama running models");
            ollama_running_models_options.add_options()
                ("ollama-running-models-target", po::value(&cfg.ollama.running_models_target), "Ollama running-models API path")
                ;

            po::options_description ollama_model_info_options("Ollama model info");
            ollama_model_info_options.add_options()
                ("ollama-model-info-target", po::value(&cfg.ollama.model_info_target), "Ollama model-info API path")
                ("ollama-model-info-json", po::value(&cfg.ollama.model_info_options)->default_value(""), "Ollama model-info request fields as a JSON object")
                ;

            po::options_description ollama_model_action_options("Ollama model action");
            ollama_model_action_options.add_options()
                ("ollama-model-action-target", po::value(&cfg.ollama.model_action_target), "Override Ollama pull/push API path")
                ;

            po::options_description model_action_options("Model action request");
            model_action_options.add_options()
                ("model-action-json", po::value(&cfg.llm.model_action_options)->default_value(""), "Model action JSON body for supported Ollama, LM Studio, Text Generation Web UI, vLLM, llama.cpp, or KoboldCpp operations")
                ;

            po::options_description generation_behavior_options("Text generation behavior");
            generation_behavior_options.add_options()
                ("min-completion-tokens", po::value(&cfg.llm.min_completion_tokens)->default_value(256), "Minimum completion tokens before generation may stop")
                ("max-completion-iterations", po::value(&cfg.llm.max_completion_iterations)->default_value(5), "Maximum completion continuation iterations")
                ("reasoning-prefix", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.llm.reasoning_prefix)), "Reasoning block prefix to remove from generated text")
                ("reasoning-suffix", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.llm.reasoning_suffix)), "Reasoning block suffix to remove from generated text")
                ("code-block-extract", po::bool_switch(&cfg.llm.code_block_extract)->default_value(false), "Extract the named output code block")
                ("generation-mode", po::value<std::string>()->default_value("completions")->notifier([&cfg](const std::string& value) { cfg.llm.mode = StringToLlmMode(value); }), "Text generation API mode: completions or chat-completions")
                ;

            po::options_description options_description("Hermit CLI");
            const bool all_options{ command.empty() };
            const bool text_backend{ backend.empty() || backend == "text-generation-webui" || backend == "koboldcpp"
                || backend == "lm-studio" || backend == "llama-cpp" || backend == "vllm" || backend == "ollama" };
            const bool api_backend{ backend.empty() || backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                || backend == "llama-cpp" || backend == "vllm" || backend == "ollama" || backend == "style-bert-vits2" };
            const bool embedding_backend{ backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                || backend == "llama-cpp" || backend == "vllm" || backend == "ollama" };
            const bool model_action_json_command{
                (command == "models" && ((backend == "llama-cpp" && (action == "download" || action == "delete"))
                    || (backend == "ollama" && (action == "create" || action == "copy" || action == "delete"
                        || action == "pull" || action == "push"))
                    || (backend == "text-generation-webui" && action == "load")
                    || (backend == "lm-studio" && (action == "load" || action == "unload"
                        || action == "download" || action == "download-status"))))
                || (command == "models" && action == "reload-config" && backend == "koboldcpp")
                || (command == "loras" && ((backend == "text-generation-webui" && action == "load")
                    || (backend == "vllm" && (action == "load" || action == "unload"
                        || action == "sagemaker-load" || action == "sagemaker-unload")))) };
            const bool request_json_command{
                (command == "generate" && backend == "ollama")
                || (command == "server" && (action == "omni-sleep" || action == "omni-wake-up" || action == "run") && backend == "vllm")
                || (command == "speech" && action == "duplex" && backend == "vllm")
                || (command == "robot-policy" && action == "session" && backend == "vllm")
                || (command == "videos" && (action == "create" || action == "create-sync" || action == "segment" || action == "depth" || action == "bodies" || action == "stream" || action == "stream-output") && backend == "vllm")
                || (command == "admin-state" && (action == "save" || action == "load") && backend == "koboldcpp")
                || (command == "shared-story" && (action == "status" || action == "set") && backend == "koboldcpp")
                || (command == "server-saves" && (action == "load" || action == "save") && backend == "koboldcpp")
                || (command == "native-chat" && action == "create" && (backend == "lm-studio" || backend == "ollama" || backend == "koboldcpp"))
                || (command == "native-generate" && action == "create" && (backend == "ollama" || backend == "koboldcpp"))
                || (command == "completions" && action == "create" && (backend == "text-generation-webui" || backend == "koboldcpp"
                    || backend == "lm-studio" || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"))
                || (command == "responses" && ((action == "create" && (backend == "koboldcpp" || backend == "lm-studio"
                        || backend == "llama-cpp" || backend == "ollama"))
                    || (action == "compact" && backend == "ollama")
                    || (action == "count-tokens" && backend == "llama-cpp")))
                || (command == "chat-completions" && ((action == "create" && (backend == "text-generation-webui" || backend == "koboldcpp"
                        || backend == "lm-studio" || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"))
                    || (action == "count-tokens" && backend == "llama-cpp")))
                || (command == "decisions" && action == "create" && (backend == "lm-studio" || backend == "vllm"))
                || (command == "messages" && ((action == "create" && (backend == "lm-studio" || backend == "text-generation-webui" || backend == "koboldcpp"
                        || backend == "vllm" || backend == "llama-cpp" || backend == "ollama"))
                    || (action == "count-tokens" && (backend == "vllm" || backend == "llama-cpp"))))
                || (command == "systemone" && action == "create"
                    && (backend == "lm-studio" || backend == "vllm" || backend == "ollama"))
                || (command == "cohere-chat" && (action == "create" || action == "stream") && backend == "vllm")
                || (command == "completion" && action == "create" && backend == "llama-cpp")
                || (command == "infill" && action == "complete" && backend == "llama-cpp")
                || (command == "music" && backend == "koboldcpp"
                    && (action == "prepare" || action == "generate" || action == "transcribe"))
                || (command == "speech" && ((action == "create" && (backend == "llama-cpp" || backend == "koboldcpp" || backend == "ollama" || backend == "vllm"))
                    || (action == "batch" && backend == "vllm")
                    || (action == "stream" && backend == "vllm")
                    || ((action == "transcribe" || action == "translate")
                        && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "vllm" || backend == "ollama"))))
                || (command == "audio" && action == "generate" && backend == "vllm")
                || (command == "images" && (action == "generate" || action == "segment" || action == "edit") && backend == "vllm")
                || (command == "chat-control" && action == "reasoning-end" && backend == "llama-cpp")
                || (command == "stream-session" && action == "lookup" && backend == "llama-cpp")
                || (command == "apply-template" && action == "create" && backend == "llama-cpp")
                || (command == "batch-chat" && action == "create" && backend == "vllm")
                || (command == "rerank" && action == "create" && (backend == "vllm" || backend == "llama-cpp"))
                || ((command == "pooling" || command == "classify" || command == "score"
                    || command == "generative-score" || command == "token-generation" || command == "render"
                    || command == "derender" || command == "cohere-embed") && action == "create" && backend == "vllm")
                || (command == "moderations" && action == "create" && backend == "text-generation-webui")
                || (command == "images" && ((backend == "text-generation-webui" && action == "generate")
                    || (backend == "koboldcpp" && (action == "generate" || action == "edit" || action == "interrogate"
                        || action == "progress" || action == "cached-result" || action == "upscale" || action == "upscale-batch"))))
                || (command == "loras" && action == "set" && backend == "llama-cpp")
                || (command == "generation" && backend == "koboldcpp"
                    && (action == "stream" || action == "check" || action == "abort" || action == "logprobs"))
                || (command == "logits" && action == "get" && backend == "text-generation-webui")
                || (command == "chat-prompt" && action == "create" && backend == "text-generation-webui")
                || (command == "editor" && backend == "style-bert-vits2"
                    && (action == "synthesis" || action == "multi-synthesis" || action == "dictionary-add" || action == "dictionary-update"))
                || (command == "vertex-ai" && action == "predict" && backend == "llama-cpp")
                || (command == "backend-api" && (action == "mcp" || action == "request" || action == "stream"))
                || (command == "server" && backend == "vllm"
                    && (action == "invocations" || action == "fault-tolerance-apply")) };
            const bool http_path_command{
                (command == "backend-api" && (action == "request" || action == "stream"
                    || action == "handshake" || action == "websocket"))
                || (command == "responses" && ((action == "create" && (backend == "koboldcpp" || backend == "llama-cpp"))
                    || (action == "compact" && backend == "ollama") || (action == "count-tokens" && backend == "llama-cpp")))
                || (command == "chat-completions" && ((action == "create" && (backend == "text-generation-webui" || backend == "koboldcpp"
                        || backend == "lm-studio" || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"))
                    || (action == "count-tokens" && backend == "llama-cpp")))
                || (command == "completions" && action == "create" && (backend == "text-generation-webui" || backend == "koboldcpp"
                    || backend == "lm-studio" || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"))
                || (command == "completion" && action == "create" && backend == "llama-cpp")
                || (command == "speech" && ((action == "create" && (backend == "llama-cpp" || backend == "koboldcpp"))
                    || (action == "transcribe" && (backend == "llama-cpp" || backend == "koboldcpp"))
                    || (action == "speakers" && backend == "koboldcpp")))
                || (command == "rerank" && action == "create" && (backend == "vllm" || backend == "llama-cpp"))
                || (command == "score" && action == "create" && backend == "vllm")
                || ((command == "render" || command == "derender") && action == "create" && backend == "vllm")
                || (command == "images" && ((action == "generate" && backend == "koboldcpp")
                    || (backend == "koboldcpp" && (action == "edit" || action == "upscale"))))
                || (command == "health" && action == "check" && backend == "llama-cpp")
                || (command == "server" && action == "abort-token-requests" && backend == "vllm")
                || (command == "vertex-ai" && action == "predict" && backend == "llama-cpp")
                };
            const bool server_start_command{ command == "server" && action == "start" };
            const bool server_process_command{ server_start_command || (command == "server" && action == "stop") };

            options_description.add(general_options);
            if (all_options || command == "generate") options_description.add(iteration_options);
            const bool stable_diffusion_generation_headers_command{
                command == "generate" && backend == "stable-diffusion-webui" };
            const bool comfyui_generation_headers_command{ command == "generate" && backend == "comfyui" };
            const bool style_bert_vits2_http_headers_command{
                (command == "generate" || command == "editor" || (command == "models" && action == "editor-list"))
                    && backend == "style-bert-vits2" };
            if (all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp")))
            {
                options_description.add(shared_generation_behavior_options);
            }
            if (all_options || (command == "generate"
                && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "ollama")))
            {
                options_description.add(top_k_options);
            }
            if (all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "ollama")))
            {
                options_description.add(min_p_options);
            }
            if (all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "ollama")))
            {
                options_description.add(typical_p_options);
            }
            if (all_options || (command == "generate" && (backend == "text-generation-webui" || backend == "stable-diffusion-webui")))
            {
                options_description.add(shared_guidance_options);
            }
            if (all_options || (text_backend && (command == "generate"
                || ((command == "completions" || command == "chat-completions") && action == "create")))
                || (command == "native-chat" && action == "create" && (backend == "lm-studio" || backend == "ollama" || backend == "koboldcpp"))
                || (command == "native-generate" && action == "create" && (backend == "ollama" || backend == "koboldcpp"))
                || (command == "responses" && action == "create"
                    && (backend == "koboldcpp" || backend == "lm-studio" || backend == "llama-cpp" || backend == "ollama")))
            {
                options_description.add(generation_options);
            }
            if (all_options || ((text_backend && backend != "koboldcpp"
                && (command == "generate" || ((command == "completions" || command == "chat-completions") && action == "create")))
                || (command == "native-chat" && action == "create" && backend == "ollama")
                || (command == "native-generate" && action == "create" && backend == "ollama")))
            {
                options_description.add(frequency_penalty_options);
            }
            if (all_options || (command == "generate" && (text_backend || backend == "stable-diffusion-webui"))
                || (text_backend && (command == "completions" || command == "chat-completions") && action == "create"))
            {
                options_description.add(generation_seed_options);
            }
            if (!all_options && text_backend && command == "messages" && action == "create")
            {
                options_description.add(max_tokens_options);
            }
            if (all_options || (text_backend && (command == "generate"
                || ((command == "completions" || command == "chat-completions") && action == "create")))
                || (command == "native-chat" && action == "create" && (backend == "ollama" || backend == "koboldcpp"))
                || (command == "native-generate" && action == "create" && (backend == "ollama" || backend == "koboldcpp")))
            {
                options_description.add(presence_penalty_options);
            }
            if (all_options || (text_backend && (command == "generate" || (command == "messages" && action == "create")
                || ((command == "completions" || command == "chat-completions") && action == "create")))
                || (command == "native-chat" && action == "create" && (backend == "ollama" || backend == "koboldcpp"))
                || (command == "native-generate" && action == "create" && (backend == "ollama" || backend == "koboldcpp")))
            {
                options_description.add(stop_sequence_options);
            }
            if (command == "videos" && (action == "segment" || action == "depth" || action == "bodies") && backend == "vllm")
                options_description.add(video_input_options);
            const bool backend_connection_command{ api_backend && !backend.empty()
                && !(command == "server" && (action == "start" || action == "stop")) };
            const bool backend_host_port_command{ backend_connection_command
                && !(command == "generate" && backend == "style-bert-vits2") };
            if (all_options || backend_connection_command
                || (command == "robot-policy" && action == "session" && backend == "vllm"))
            {
                if (all_options || backend_host_port_command) options_description.add(backend_connection_options);
                options_description.add(network_options);
                const bool vllm_server_api_key_command{ command == "server" && backend == "vllm"
                    && (action == "run" || action == "fault-tolerance-apply" || action == "fault-tolerance-status"
                        || action == "omni-sleep" || action == "omni-wake-up" || action == "abort-token-requests") };
                const bool unauthenticated_vllm_server_command{ command == "server" && backend == "vllm"
                    && !vllm_server_api_key_command };
                const bool api_key_command{
                    !(backend == "style-bert-vits2" && command != "backend-api")
                    && !unauthenticated_vllm_server_command
                    && !(command == "health" && backend == "vllm" && (action == "check" || action == "ready"))
                    && !(command == "tokenize" && backend == "vllm" && (action == "encode" || action == "decode"))
                    && !(backend == "ollama" && (command == "account" || command == "cloud"))
                    && !(backend == "ollama" && command == "blobs")
                    && !(backend == "ollama" && command == "health" && action == "check")
                    && !(backend == "koboldcpp" && command == "health" && action == "check")
                    && !(backend == "koboldcpp" && command == "images")
                    && !(backend == "koboldcpp" && command == "loras" && action == "list")
                    && !(backend == "koboldcpp" && command == "speech" && action == "speakers")
                    && !(backend == "koboldcpp" && command == "server" && action == "properties")
                    && !(backend == "koboldcpp" && command == "server" && action == "shutdown")
                    && !(backend == "koboldcpp" && command == "models"
                        && (action == "openai-list" || action == "show" || action == "running" || action == "ollama-version"
                            || action == "info" || action == "max-length" || action == "max-context-length"
                            || action == "soft-prompt" || action == "soft-prompts-list" || action == "version"
                            || action == "true-max-context-length" || action == "performance" || action == "preloadstory"))
                    };
                if (api_key_command) options_description.add(api_key_options);
                const bool model_option_command{
                    (command == "generate" && text_backend)
                    || (command == "embeddings" && action == "create"
                        && (backend == "koboldcpp" || backend == "lm-studio" || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"))
                    || (command == "tokenize" && (action == "encode" || action == "decode") && backend == "vllm")
                    || (command == "speech" && ((action == "create" && (backend == "llama-cpp" || backend == "ollama" || backend == "vllm"))
                        || (action == "batch" && backend == "vllm")
                        || (action == "stream" && backend == "vllm")
                        || (action == "transcribe" && (backend == "text-generation-webui" || backend == "vllm" || backend == "ollama"))
                        || (action == "translate" && (backend == "vllm" || backend == "ollama"))
                        || (action == "realtime-transcribe" && backend == "llama-cpp")
                        || (action == "realtime-transcribe" && backend == "vllm")
                        || (action == "duplex" && backend == "vllm")))
                    || (command == "audio" && action == "generate" && backend == "vllm")
                    || (command == "images" && (action == "generate" || action == "segment" || action == "edit") && backend == "vllm")
                    || (command == "videos" && (action == "create" || action == "create-sync" || action == "segment" || action == "depth" || action == "bodies" || action == "stream" || action == "stream-output") && backend == "vllm")
                    || (command == "models" && ((action == "openai-show" && (backend == "text-generation-webui" || backend == "ollama"))
                        || (action == "show" && (backend == "lm-studio" || backend == "koboldcpp" || backend == "ollama"))
                        || (backend == "llama-cpp" && (action == "load" || action == "unload" || action == "delete"))))
                    || (command == "responses" && action == "create"
                        && (backend == "koboldcpp" || backend == "lm-studio" || backend == "llama-cpp" || backend == "ollama"))
                    || ((command == "completions" || command == "chat-completions") && action == "create"
                        && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                            || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"))
                    || (command == "messages" && action == "create"
                        && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                            || backend == "vllm" || backend == "llama-cpp" || backend == "ollama"))
                    || (command == "native-chat" && action == "create" && (backend == "lm-studio" || backend == "ollama" || backend == "koboldcpp"))
                    || (command == "native-generate" && action == "create" && (backend == "ollama" || backend == "koboldcpp"))
                    || (command == "cohere-chat" && (action == "create" || action == "stream") && backend == "vllm")
                    || (command == "render" && action == "create" && backend == "vllm")
                    || (command == "decisions" && action == "create" && (backend == "lm-studio" || backend == "vllm"))
                    || (command == "systemone" && action == "create" && (backend == "lm-studio" || backend == "vllm" || backend == "ollama"))
                    || (command == "chat-control" && action == "reasoning-end" && backend == "llama-cpp")
                    || (command == "batch-chat" && action == "create" && backend == "vllm")
                    || (command == "rerank" && action == "create" && (backend == "vllm" || backend == "llama-cpp"))
                    || ((command == "pooling" || command == "classify" || command == "score" || command == "generative-score"
                        || command == "cohere-chat" || command == "cohere-embed") && action == "create" && backend == "vllm")
                    || (command == "slot-cache" && backend == "llama-cpp")
                    || (command == "loras" && action == "list" && backend == "llama-cpp")
                    || (command == "server" && (action == "metrics" || action == "properties") && backend == "llama-cpp")
                    };
                if (model_option_command) options_description.add(model_options);
                if (command == "models" && action == "reload-config" && backend == "koboldcpp")
                    options_description.add(kc_config_filename_options);
                if (command == "generate" && text_backend) options_description.add(generation_behavior_options);
                const bool http_headers_command{
                    (command == "backend-api" && (action == "request" || action == "stream" || action == "handshake" || action == "websocket"
                        || (action == "mcp" && backend == "koboldcpp")))
                    || (command == "health" && action == "check" && backend == "koboldcpp")
                    || (command == "blobs" && backend == "ollama" && (action == "exists" || action == "create"))
                    || (command == "responses" && action == "create"
                        && (backend == "koboldcpp" || backend == "lm-studio" || backend == "llama-cpp" || backend == "ollama"))
                    || (command == "responses" && action == "count-tokens" && backend == "llama-cpp")
                    || (command == "chat-completions" && action == "count-tokens" && backend == "llama-cpp")
                    || (command == "responses" && action == "compact" && backend == "ollama")
                    || (command == "decisions" && action == "create" && (backend == "lm-studio" || backend == "vllm"))
                    || (command == "systemone" && action == "create"
                        && (backend == "lm-studio" || backend == "ollama" || backend == "vllm"))
                    || (command == "embeddings" && action == "create" && embedding_backend)
                    || (command == "native-chat" && action == "create" && (backend == "lm-studio" || backend == "ollama" || backend == "koboldcpp"))
                    || (command == "native-generate" && action == "create" && (backend == "ollama" || backend == "koboldcpp"))
                    || (command == "vertex-ai" && action == "predict" && backend == "llama-cpp")
                    || (command == "tokenize" && (action == "encode" || action == "decode")
                        && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"))
                    || (command == "models" && backend == "koboldcpp"
                        && (action == "info" || action == "model" || action == "max-length" || action == "max-context-length"
                            || action == "soft-prompt" || action == "soft-prompts-list" || action == "version" || action == "admin-list"
                            || action == "reload-config" || action == "show" || action == "running" || action == "ollama-version"
                            || action == "true-max-context-length" || action == "performance" || action == "preloadstory"))
                    || (command == "models" && backend == "ollama"
                        && (action == "show" || action == "running" || action == "version" || action == "ollama-version"
                            || action == "create" || action == "copy" || action == "delete" || action == "pull" || action == "push"
                            || action == "recommendations"))
                    || (command == "cloud" && action == "status" && backend == "ollama")
                    || (command == "models" && backend == "lm-studio"
                        && (action == "show" || action == "load" || action == "unload" || action == "download" || action == "download-status"))
                    || (command == "admin-state" && backend == "koboldcpp")
                    || (command == "models" && backend == "llama-cpp"
                        && (action == "load" || action == "unload" || action == "download" || action == "delete"))
                    || (command == "models" && ((action == "list"
                        && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                            || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"))
                        || (action == "openai-list"
                            && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio" || backend == "ollama"))
                        || (action == "openai-show" && (backend == "text-generation-webui" || backend == "ollama"))))
                    || (command == "generate" && (text_backend || backend == "comfyui"))
                    || (command == "completion" && action == "create" && backend == "llama-cpp")
                    || (command == "infill" && action == "complete" && backend == "llama-cpp")
                    || (command == "chat-control" && action == "reasoning-end" && backend == "llama-cpp")
                    || (command == "stream-session" && (action == "resume" || action == "lookup" || action == "cancel")
                        && backend == "llama-cpp")
                    || (command == "generation" && backend == "koboldcpp"
                        && (action == "stream" || action == "check" || action == "abort" || action == "logprobs"))
                    || (command == "web" && backend == "ollama" && (action == "search" || action == "fetch"))
                    || (command == "web" && backend == "koboldcpp" && action == "search")
                    || ((command == "usage" || command == "balance") && action == "show" && backend == "ollama")
                    || (command == "usage" && action == "show" && backend == "text-generation-webui")
                    || (command == "moderations" && action == "create" && backend == "text-generation-webui")
                    || (command == "images" && action == "generate" && backend == "text-generation-webui")
                    || (command == "models" && backend == "text-generation-webui"
                        && (action == "info" || action == "load" || action == "unload"))
                    || (command == "generation" && action == "stop" && backend == "text-generation-webui")
                    || (command == "logits" && action == "get" && backend == "text-generation-webui")
                    || (command == "chat-prompt" && action == "create" && backend == "text-generation-webui")
                    || (command == "loras" && backend == "text-generation-webui"
                        && (action == "list" || action == "load" || action == "unload"))
                    || (command == "speech" && action == "transcribe"
                        && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp"
                            || backend == "vllm" || backend == "ollama"))
                    || (command == "speech" && action == "create"
                        && (backend == "koboldcpp" || backend == "llama-cpp" || backend == "ollama" || backend == "vllm"))
                    || (command == "speech" && action == "speakers" && backend == "koboldcpp")
                    || (command == "voices" && (action == "list" || action == "upload" || action == "delete") && backend == "vllm")
                    || (command == "speech" && action == "batch" && backend == "vllm")
                    || (command == "audio" && action == "generate" && backend == "vllm")
                    || (command == "speech" && action == "translate" && (backend == "vllm" || backend == "ollama"))
                    || (command == "music" && backend == "koboldcpp"
                        && (action == "prepare" || action == "generate" || action == "transcribe"))
                    || (command == "speech" && action == "stream" && backend == "vllm")
                    || (command == "batch-chat" && action == "create" && backend == "vllm")
                    || (command == "rerank" && action == "create" && (backend == "vllm" || backend == "llama-cpp"))
                    || ((command == "pooling" || command == "classify" || command == "score"
                        || command == "generative-score" || command == "token-generation" || command == "render"
                        || command == "derender" || command == "cohere-embed") && action == "create" && backend == "vllm")
                    || (command == "speech" && action == "realtime-transcribe" && (backend == "llama-cpp" || backend == "vllm"))
                    || (command == "speech" && action == "duplex" && backend == "vllm")
                    || (command == "robot-policy" && action == "session" && backend == "vllm")
                    || (command == "server" && action == "properties" && backend == "koboldcpp")
                    || (command == "server" && (action == "slots" || action == "metrics" || action == "properties") && backend == "llama-cpp")
                    || (command == "slot-cache" && backend == "llama-cpp")
                    || (command == "apply-template" && action == "create" && backend == "llama-cpp")
                    || (command == "server" && backend == "vllm" && action != "start" && action != "stop")
                    || (command == "health" && (action == "check" || action == "ready") && backend == "vllm")
                    || (command == "health" && action == "check"
                        && (backend == "text-generation-webui" || backend == "llama-cpp" || backend == "ollama"))
                    || (command == "completions" && action == "create"
                        && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                            || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"))
                    || (command == "chat-completions" && action == "create"
                        && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                            || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"))
                    || (command == "messages" && action == "create"
                        && (backend == "lm-studio" || backend == "text-generation-webui" || backend == "koboldcpp" || backend == "vllm"
                            || backend == "llama-cpp" || backend == "ollama"))
                    || (command == "messages" && action == "count-tokens" && (backend == "vllm" || backend == "llama-cpp"))
                    || (command == "grammar" && action == "convert" && backend == "koboldcpp")
                    || (command == "cohere-chat" && (action == "create" || action == "stream") && backend == "vllm")
                    || (command == "images" && backend == "vllm"
                        && (action == "generate" || action == "segment" || action == "edit"))
                    || (command == "videos" && backend == "vllm"
                        && (action == "create" || action == "create-sync" || action == "list" || action == "show" || action == "stream" || action == "stream-output"
                            || action == "content" || action == "delete" || action == "segment" || action == "depth" || action == "bodies"))
                    || (command == "images" && backend == "koboldcpp"
                        && (action == "generate" || action == "edit" || action == "interrogate" || action == "options" || action == "latent-upscale-modes" || action == "progress"
                            || action == "models" || action == "samplers" || action == "schedulers"
                            || action == "cached-result" || action == "upscalers" || action == "upscale" || action == "upscale-batch"))
                    || (command == "loras" && action == "list" && backend == "koboldcpp")
                    || (command == "loras" && backend == "vllm"
                        && (action == "list" || action == "load" || action == "unload"
                            || action == "sagemaker-load" || action == "sagemaker-unload"))
                    || (command == "loras" && backend == "llama-cpp" && (action == "list" || action == "set"))
                    };
                if (http_headers_command) options_description.add(http_headers_options);
                if (http_path_command) options_description.add(http_path_options);
                if ((command == "backend-api" && (action == "request" || action == "stream"))
                    || (command == "server" && action == "ping" && backend == "vllm")
                    || (command == "health" && action == "check" && backend == "ollama"))
                {
                    options_description.add(http_method_options);
                }
                if (request_json_command) options_description.add(request_json_options);
                const bool generation_input{ command == "generate" && text_backend };
                const bool audio_generation{ generation_input
                    && (backend == "koboldcpp" || backend == "llama-cpp" || backend == "ollama" || backend == "vllm") };
                const bool video_generation{ generation_input && (backend == "llama-cpp" || backend == "vllm") };
                const bool llm_output_file_command{ generation_input
                    || (command == "videos" && (action == "create-sync" || action == "stream-output" || action == "content" || action == "depth" || action == "bodies") && backend == "vllm")
                    || (command == "images" && ((action == "generate" && (backend == "koboldcpp" || backend == "vllm"))
                        || (action == "edit" && backend == "vllm")
                        || (backend == "koboldcpp" && (action == "edit" || action == "upscale" || action == "upscale-batch"))))
                    || (command == "speech" && ((action == "create"
                        && (backend == "llama-cpp" || backend == "koboldcpp" || backend == "ollama" || backend == "vllm"))
                        || (action == "batch" && backend == "vllm")
                        || (action == "stream" && backend == "vllm")))
                    || (command == "audio" && action == "generate" && backend == "vllm")
                    || (command == "music" && action == "generate" && backend == "koboldcpp") };
                if (llm_output_file_command) options_description.add(output_file_options);
                detail::AddVllmVideoOptions(cfg, command, action, backend, false, options_description);
                if (generation_input || (command == "speech" && action == "stream" && backend == "vllm"))
                {
                    options_description.add(prompt_options).add(prompt_file_options);
                    if (generation_input) options_description.add(generation_input_options).add(generation_endpoint_options);
                }
                if (command == "models" && action == "list"
                    && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "lm-studio"
                        || backend == "llama-cpp" || backend == "vllm" || backend == "ollama"))
                {
                    options_description.add(models_target_options);
                }
                if (command == "embeddings" && action == "create" && embedding_backend)
                {
                    options_description.add(prompt_options);
                }
                if (command == "tokenize" && action == "encode"
                    && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"))
                {
                    options_description.add(prompt_options);
                }
                const bool raw_request_body_command{
                    (command == "blobs" && action == "create" && backend == "ollama")
                    || (command == "music" && action == "generate" && backend == "koboldcpp")
                    || (command == "speech" && backend == "llama-cpp"
                        && (action == "create" || action == "transcribe"))
                    || (command == "backend-api" && (action == "request" || action == "stream")) };
                const bool explicit_content_type_command{
                    (command == "speech" && backend == "llama-cpp"
                        && (action == "create" || action == "transcribe"))
                || (command == "vertex-ai" && action == "predict" && backend == "llama-cpp")
                    || (command == "backend-api" && (action == "request" || action == "stream")) };
                if (raw_request_body_command) options_description.add(request_body_file_options);
                if (explicit_content_type_command) options_description.add(request_content_type_options);
                const bool image_operation{ command == "images" && ((backend == "koboldcpp"
                    && (action == "edit" || action == "interrogate" || action == "upscale" || action == "upscale-batch"))
                    || (backend == "vllm" && (action == "segment" || action == "edit"))) };
                if (generation_input || image_operation)
                {
                    options_description.add(image_input_options);
                }
                if (command == "images" && action == "edit" && (backend == "koboldcpp" || backend == "vllm"))
                {
                    options_description.add(image_files_options).add(image_mask_options);
                }
                if (command == "images" && action == "upscale-batch" && backend == "koboldcpp")
                    options_description.add(image_files_options);
                if (audio_generation || (command == "voices" && action == "upload" && backend == "vllm")
                    || (command == "music" && action == "transcribe" && backend == "koboldcpp")
                    || (command == "speech" && action == "transcribe"
                        && (backend == "text-generation-webui" || backend == "koboldcpp"
                            || backend == "vllm" || backend == "ollama"))
                    || (command == "speech" && action == "translate" && (backend == "vllm" || backend == "ollama"))
                    || (command == "speech" && action == "realtime-transcribe" && (backend == "llama-cpp" || backend == "vllm")))
                {
                    options_description.add(audio_input_options);
                }
                if (command == "voices" && backend == "vllm" && action == "upload")
                {
                    options_description.add(voice_name_options).add(voice_upload_options);
                }
                if (command == "voices" && backend == "vllm" && action == "delete")
                    options_description.add(voice_name_options);
                if (video_generation)
                    options_description.add(video_input_options);
                if (command == "tokenize" && action == "encode"
                    && (backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"))
                {
                    options_description.add(tokenize_target_options).add(tokenize_json_options);
                }
                if (command == "tokenize" && action == "decode"
                    && (backend == "text-generation-webui" || backend == "koboldcpp" || backend == "llama-cpp" || backend == "vllm"))
                {
                    options_description.add(token_ids_options);
                    if (backend != "text-generation-webui") options_description.add(detokenize_target_options);
                }
                if (command == "embeddings" && action == "create" && embedding_backend)
                {
                    options_description.add(embedding_options);
                    if (backend == "text-generation-webui" || backend == "vllm") options_description.add(embedding_token_id_options);
                }
                if (command == "backend-api" && action == "websocket") options_description.add(websocket_options);
                if (command == "speech" && action == "duplex" && backend == "vllm")
                    options_description.add(websocket_send_options).add(vllm_omni_duplex_options);
                if (model_action_json_command) options_description.add(model_action_options);

                if (backend == "ollama")
                {
                    if (command == "generate") detail::AddOllamaGenerationOptions(cfg, options_description);
                    if (command == "account" && action == "disconnect") options_description.add(ollama_account_options);
                    if (command == "blobs" && (action == "exists" || action == "create"))
                    {
                        options_description.add(ollama_blob_options);
                    }
                    if (command == "usage" && action == "show") options_description.add(ollama_usage_options);
                    if (command == "web" && (action == "search" || action == "fetch"))
                    {
                        options_description.add(ollama_web_options);
                        if (action == "search") options_description.add(web_search_options).add(ollama_web_search_options);
                        if (action == "fetch") options_description.add(ollama_web_fetch_options);
                    }
                    if (command == "models" && action == "running")
                    {
                        options_description.add(ollama_running_models_options);
                    }
                    if (command == "models" && action == "show")
                    {
                        options_description.add(ollama_model_info_options);
                    }
                    if (command == "models" && (action == "pull" || action == "push"))
                    {
                        options_description.add(ollama_model_action_options);
                    }
                }
                if (backend == "koboldcpp" && command == "web" && action == "search")
                {
                    options_description.add(web_search_options);
                }
                detail::AddLlamaCppSessionOptions(cfg, command, action, backend, false, options_description);

                if (backend == "vllm" && (command == "server" || (command == "health" && action == "ready")))
                    detail::AddVllmServerOptions(cfg, command, action, false, options_description);
            }
            if (stable_diffusion_generation_headers_command) options_description.add(http_headers_options);
            if (comfyui_generation_headers_command) options_description.add(http_headers_options);
            if (style_bert_vits2_http_headers_command) options_description.add(http_headers_options);
            if (all_options || server_process_command)
            {
                options_description.add(process_executable_options);
            }
            if (all_options || server_start_command) options_description.add(process_start_options);
            if (all_options || command == "png")
            {
                options_description.add(png_options);
            }
            if (all_options)
            {
                options_description.add(output_file_options);
                options_description.add(http_method_options);
                options_description.add(http_path_options);
                options_description.add(prompt_options).add(prompt_file_options).add(generation_input_options)
                    .add(generation_endpoint_options).add(models_target_options);
                options_description.add(request_json_options).add(request_body_file_options).add(request_content_type_options)
                    .add(ollama_blob_options);
                detail::AddOllamaGenerationOptions(cfg, options_description);
                options_description.add(ollama_account_options).add(ollama_usage_options).add(ollama_web_options)
                    .add(ollama_web_search_options).add(web_search_options).add(ollama_web_fetch_options).add(ollama_running_models_options)
                    .add(ollama_model_info_options).add(ollama_model_action_options).add(model_action_options);
                detail::AddLlamaCppSessionOptions(cfg, {}, {}, {}, true, options_description);
                detail::AddVllmServerOptions(cfg, {}, {}, true, options_description);
                options_description.add(tokenize_target_options).add(tokenize_json_options)
                    .add(detokenize_target_options).add(token_ids_options)
                    .add(grammar_options).add(tg_admin_options).add(textgen_billing_options);
                options_description.add(websocket_options).add(vllm_omni_duplex_options).add(embedding_options).add(embedding_token_id_options);
                options_description.add(http_headers_options);
                options_description.add(model_options).add(kc_config_filename_options).add(generation_behavior_options);
                options_description.add(image_input_options).add(image_files_options).add(image_mask_options)
                    .add(audio_input_options).add(video_input_options)
                    .add(voice_name_options).add(voice_upload_options);
                detail::AddVllmVideoOptions(cfg, command, action, backend, true, options_description);
            }
            if (command == "editor" && (action == "g2p" || action == "normalize"))
            {
                options_description.add(prompt_options).add(prompt_file_options);
            }
            detail::AddLegacyGenerationBackendOptions(cfg, command, backend, all_options, options_description);
            if (command == "grammar" && backend == "koboldcpp") options_description.add(grammar_options);
            if (backend == "text-generation-webui" && ((command == "models" || command == "loras")
                && (action == "list" || action == "load" || action == "unload")))
            {
                options_description.add(tg_admin_options);
            }
            if (backend == "text-generation-webui" && command == "usage" && action == "show")
                options_description.add(textgen_billing_options);
            detail::AddStableDiffusionApiOptions(cfg, command, action, backend, all_options, options_description, http_headers_options);
            detail::AddGenerationBackendOptions(cfg, command, action, backend, all_options, options_description);
            detail::AddComfyUiOptions(cfg, command, action, backend, all_options, http_headers_options, options_description);
            return options_description;
        }
    } // namespace command_line
} // namespace hermit
