#include <charconv>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <boost/algorithm/string.hpp>
#include <boost/describe.hpp>
#include <boost/program_options.hpp>
#include "nlohmann/json.hpp"

#include "command_line.hpp"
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


            const std::vector<std::string> default_sampler_priority
            {
                "repetition_penalty",
                "presence_penalty",
                "frequency_penalty",
                "dry",
                "temperature",
                "dynamic_temperature",
                "quadratic_sampling",
                "top_n_sigma",
                "top_k",
                "top_p",
                "typical_p",
                "epsilon_cutoff",
                "eta_cutoff",
                "tfs",
                "top_a",
                "min_p",
                "mirostat",
                "xtc",
                "encoder_repetition_penalty",
                "no_repeat_ngram"
            };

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
                ("iteration-count", po::value(&cfg.number_iterations)->default_value(1), "処理の反復回数。-1 は無限反復、1以上を指定 (既定値: 1)")
                ("variable", po::value<std::vector<std::string>>()->multitoken()->notifier(make_unescape_strings_notifier(cfg.user_defined_variables)), "マクロ変数を key=value 形式で定義する。複数指定可")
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
                        if (!std::isfinite(value) || (backend == "koboldcpp" && value < 1.0))
                        {
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "repetition-penalty", std::to_string(value));
                        }
                        if (backend == "text-generation-webui") cfg.tg.common.repetition_penalty = value;
                        else if (backend == "koboldcpp") cfg.kc.common.rep_pen = value;
                    }),
                    "Multiplicative repetition penalty; KoboldCpp requires a value of at least 1")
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
                ("network-request-timeout", po::value(&cfg.timeout_request)->default_value(0), "HTTP/WebSocket 要求の timeout 秒数。0 は無制限 (既定値: 0、transport により timeout の適用単位が異なります)")

                ;

            po::options_description http_path_options("HTTP route override");
            http_path_options.add_options()
                ("http-path", po::value(&cfg.llm.api_path)->default_value("/"), "HTTP route override for operations that expose endpoint selection")
                ;

            po::options_description http_method_options("HTTP method override");
            http_method_options.add_options()
                ("http-method", po::value(&cfg.llm.api_method)->default_value("GET"), "HTTP method for raw requests, vLLM server ping, or Ollama health check")
                ;

            po::options_description request_json_options("JSON request body");
            request_json_options.add_options()
                ("request-json", po::value(&cfg.llm.api_options)->default_value(""), "Operation-specific JSON request body")
                ;

            po::options_description output_file_options("Generated output file");
            output_file_options.add_options()
                ("output-file", po::value(&cfg.llm.output_file)->default_value("output"), "Output destination for generated or downloaded text, image, audio, video, or music content")
                ;

            po::options_description prompt_options("Prompt text");
            prompt_options.add_options()
                ("prompt", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.llm.prompt)), "Prompt text for generation, embeddings, and tokenization")
                ;

            po::options_description prompt_file_options("Prompt file");
            prompt_file_options.add_options()
                ("prompt-file", po::value(&cfg.llm.prompt_file)->default_value("prompt"), "Prompt text file for generation or text processing")
                ;

            po::options_description generation_input_options("Text generation input");
            generation_input_options.add_options()
                ("chat-file", po::value(&cfg.llm.chat_file)->default_value(""), "Chat history input/output file for generation")
                ("generation-prefix", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.llm.generation_prefix)), "Text generation prefix")
                ("generation-suffix", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.llm.generation_suffix)), "Text generation suffix")
                ("paragraphs-file", po::value(&cfg.llm.paragraphs_file)->default_value(""), "Text generation paragraphs file")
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

            po::options_description video_id_options("vLLM-Omni video ID");
            video_id_options.add_options()
                ("video-id", po::value(&cfg.vllm_omni_video.video_id)->default_value(""), "vLLM-Omni video job ID")
                ;

            po::options_description video_variant_options("vLLM-Omni video content variant");
            video_variant_options.add_options()
                ("video-variant", po::value(&cfg.vllm_omni_video.content_variant)->default_value("video"), "Video content variant: video or lidar")
                ;

            po::options_description video_upload_options("vLLM-Omni video file upload");
            video_upload_options.add_options()
                ("video-upload", po::value<std::vector<std::string>>()->composing()->notifier([&cfg](const auto& files)
                    { cfg.vllm_omni_video.upload_files.insert(cfg.vllm_omni_video.upload_files.end(), files.begin(), files.end()); }),
                    "Multipart file as field=path; repeat for additional video API upload fields")
                ;

            po::options_description video_bodies_file_options("vLLM-Omni video bodies JSON file parts");
            video_bodies_file_options.add_options()
                ("video-frames-file", po::value(&cfg.vllm_omni_video.frames_file)->default_value(""),
                    "JSON file part for per-frame people and boxes (max 32 MiB)")
                ("video-intrinsics-file", po::value(&cfg.vllm_omni_video.intrinsics_file)->default_value(""),
                    "JSON file part for camera intrinsics")
                ;

            po::options_description video_stream_options("vLLM-Omni streaming video input");
            video_stream_options.add_options()
                ("video-stream-events-file", po::value(&cfg.vllm_omni_video.stream_events_file)->default_value(""),
                    "JSON array of video.frame, audio.chunk, and video.query events; frame/audio data is Base64")
                ;

            po::options_description video_output_controls_options("vLLM-Omni streaming video output controls");
            video_output_controls_options.add_options()
                ("video-output-controls-file", po::value(&cfg.vllm_omni_video.output_controls_file)->default_value(""),
                    "JSON array of timed session.playback, session.interaction, session.ping, and session.stop events")
                ;

            po::options_description llama_cpp_slot_id_options("llama.cpp slot cache selection");
            llama_cpp_slot_id_options.add_options()
                ("llama-cpp-slot-id", po::value(&cfg.llama_cpp.slot_id)->default_value(-1), "llama.cpp server slot ID for slot-cache operations")
                ;

            po::options_description llama_cpp_slot_file_options("llama.cpp slot cache file");
            llama_cpp_slot_file_options.add_options()
                ("llama-cpp-slot-cache-file", po::value(&cfg.llama_cpp.slot_cache_file)->default_value(""), "llama.cpp server-side slot-cache filename for save/restore")
                ;

            po::options_description llama_cpp_slot_status_options("llama.cpp slot availability");
            llama_cpp_slot_status_options.add_options()
                ("llama-cpp-fail-on-no-slot", po::bool_switch(&cfg.llama_cpp.fail_on_no_slot),
                    "Return HTTP 503 from GET /slots when no slot is available")
                ;

            po::options_description llama_cpp_stream_options("llama.cpp stream session");
            llama_cpp_stream_options.add_options()
                ("llama-cpp-conversation-id", po::value(&cfg.llama_cpp.conversation_id)->default_value(""), "llama.cpp resumable stream conversation ID")
                ;

            po::options_description llama_cpp_stream_offset_options("llama.cpp stream resume");
            llama_cpp_stream_offset_options.add_options()
                ("llama-cpp-stream-offset", po::value(&cfg.llama_cpp.stream_offset)->default_value(0), "llama.cpp resumable stream byte offset")
                ;

            po::options_description llama_cpp_realtime_options("llama.cpp realtime audio");
            llama_cpp_realtime_options.add_options()
                ("llama-cpp-realtime-sample-rate", po::value(&cfg.llama_cpp.realtime_sample_rate)->default_value(0), "Realtime PCM16 mono audio sample rate")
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
                ("websocket-receive-count", po::value(&cfg.llm.api_websocket_receive_count)->default_value(1), "backend-api WebSocket message count to receive")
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

            po::options_description request_body_file_options("Raw request body file");
            request_body_file_options.add_options()
                ("request-body-file", po::value(&cfg.llm.api_body_file)->default_value(""), "Raw or multipart request body file for operations that accept it")
                ;

            po::options_description ollama_blob_options("Ollama blobs");
            ollama_blob_options.add_options()
                ("ollama-blob-digest", po::value(&cfg.ollama.blob_digest)->default_value(""), "Ollama SHA-256 blob digest (sha256:<64 hex>)")
                ;

            po::options_description ollama_generation_options("Ollama native generation options");
            ollama_generation_options.add_options()
                ("ollama-num-ctx", po::value<int>()->notifier([&cfg](int value)
                    {
                        if (value < 1) throw po::validation_error(po::validation_error::invalid_option_value, "ollama-num-ctx", std::to_string(value));
                        cfg.kc.ollama_generation.num_ctx = value;
                    }), "Ollama native context window size (minimum: 1)")
                ("ollama-num-batch", po::value<int>()->notifier([&cfg](int value)
                    {
                        if (value < 1) throw po::validation_error(po::validation_error::invalid_option_value, "ollama-num-batch", std::to_string(value));
                        cfg.kc.ollama_generation.num_batch = value;
                    }), "Ollama native prompt processing batch size (minimum: 1)")
                ("ollama-num-gpu", po::value<int>()->notifier([&cfg](int value)
                    {
                        if (value < -1) throw po::validation_error(po::validation_error::invalid_option_value, "ollama-num-gpu", std::to_string(value));
                        cfg.kc.ollama_generation.num_gpu = value;
                    }), "Ollama native GPU layers: -1 automatic, 0 CPU, positive layer count")
                ("ollama-main-gpu", po::value<int>()->notifier([&cfg](int value)
                    {
                        if (value < 0) throw po::validation_error(po::validation_error::invalid_option_value, "ollama-main-gpu", std::to_string(value));
                        cfg.kc.ollama_generation.main_gpu = value;
                    }), "Ollama native primary GPU index (minimum: 0)")
                ("ollama-use-mmap", po::value<bool>()->implicit_value(true)->notifier([&cfg](bool value)
                    {
                        cfg.kc.ollama_generation.use_mmap = value;
                    }), "Ollama native memory-mapped model loading control")
                ("ollama-num-thread", po::value<int>()->notifier([&cfg](int value)
                    {
                        if (value < 0) throw po::validation_error(po::validation_error::invalid_option_value, "ollama-num-thread", std::to_string(value));
                        cfg.kc.ollama_generation.num_thread = value;
                    }), "Ollama native CPU thread count; 0 uses automatic selection")
                ("ollama-num-keep", po::value<int>()->notifier([&cfg](int value)
                    {
                        if (value < -1) throw po::validation_error(po::validation_error::invalid_option_value, "ollama-num-keep", std::to_string(value));
                        cfg.kc.ollama_generation.num_keep = value;
                    }), "Ollama native prompt tokens retained during context shift; -1 keeps all")
                ("ollama-draft-num-predict", po::value<int>()->notifier([&cfg](int value)
                    {
                        if (value < 0) throw po::validation_error(po::validation_error::invalid_option_value, "ollama-draft-num-predict", std::to_string(value));
                        cfg.kc.ollama_generation.draft_num_predict = value;
                    }), "Ollama native speculative draft tokens per step (minimum: 0)")
                ("ollama-repeat-last-n", po::value<int>()->notifier([&cfg](int value)
                    {
                        if (value < -1) throw po::validation_error(po::validation_error::invalid_option_value, "ollama-repeat-last-n", std::to_string(value));
                        cfg.kc.ollama_generation.repeat_last_n = value;
                    }), "Ollama native repetition lookback; -1 uses the context, 0 disables it")
                ("ollama-repeat-penalty", po::value<double>()->notifier([&cfg](double value)
                    {
                        if (!std::isfinite(value) || value <= 0.0)
                            throw po::validation_error(po::validation_error::invalid_option_value, "ollama-repeat-penalty", std::to_string(value));
                        cfg.kc.ollama_generation.repeat_penalty = value;
                    }), "Ollama native repetition penalty (positive finite value)")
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
                ("koboldcpp-config-filename", po::value(&cfg.kc.config_filename)->default_value(""), "Server-side configuration filename for models reload-config")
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
                ("request-content-type", po::value(&cfg.llm.api_content_type)->default_value(""), "Content-Type for raw requests or requests with an explicit body format")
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

            po::options_description vllm_pause_options("vLLM server pause");
            vllm_pause_options.add_options()
                ("vllm-server-pause-mode", po::value(&cfg.vllm.pause_mode)->default_value("abort"), "vLLM server pause handling for in-flight requests: abort, wait, or keep")
                ;
            po::options_description vllm_checkpoint_options("vLLM server checkpoint");
            vllm_checkpoint_options.add_options()
                ("vllm-server-checkpoint-mode", po::value(&cfg.vllm.checkpoint_mode)->default_value("wait"), "vLLM process checkpoint drain mode: abort, wait, or keep")
                ;
            po::options_description vllm_sleep_options("vLLM server sleep");
            vllm_sleep_options.add_options()
                ("vllm-server-sleep-level", po::value(&cfg.vllm.sleep_level)->default_value(1), "vLLM sleep level (0, 1, or 2)")
                ("vllm-server-sleep-mode", po::value(&cfg.vllm.sleep_mode)->default_value("abort"), "vLLM sleep handling for in-flight requests: abort, wait, or keep")
                ;
            po::options_description vllm_sleep_reset_connector_options("vLLM server sleep/cache connector");
            vllm_sleep_reset_connector_options.add_options()
                ("vllm-server-sleep-reset-connector", po::value(&cfg.vllm.sleep_reset_connector)->default_value(true), "Reset vLLM KV connector cache during sleep or cache release")
                ;
            po::options_description vllm_cache_options("vLLM server cache reset");
            vllm_cache_options.add_options()
                ("vllm-server-reset-running-requests", po::value(&cfg.vllm.reset_running_requests)->default_value(false)->implicit_value(true), "Reset running requests when resetting vLLM prefix cache")
                ("vllm-server-reset-external-cache", po::value(&cfg.vllm.reset_external_cache)->default_value(false)->implicit_value(true), "Reset vLLM external connector prefix cache")
                ;
            po::options_description vllm_profile_options("vLLM server profiling");
            vllm_profile_options.add_options()
                ("vllm-server-profile-options", po::value(&cfg.vllm.profile_options)->default_value(""), "Optional vLLM profiler request fields as a JSON object")
                ;
            po::options_description vllm_elastic_ep_options("vLLM server elastic EP");
            vllm_elastic_ep_options.add_options()
                ("vllm-server-elastic-ep-options", po::value(&cfg.vllm.elastic_ep_options)->default_value(""), "vLLM Elastic EP scaling request fields as a JSON object")
                ;
            po::options_description vllm_weight_transfer_options("vLLM server weight transfer");
            vllm_weight_transfer_options.add_options()
                ("vllm-server-weight-transfer-options", po::value(&cfg.vllm.weight_transfer_options)->default_value(""), "vLLM weight-transfer HTTP request body as a JSON object")
                ;
            po::options_description vllm_collective_rpc_options("vLLM server collective RPC");
            vllm_collective_rpc_options.add_options()
                ("vllm-server-collective-rpc-options", po::value(&cfg.vllm.collective_rpc_options)->default_value(""), "vLLM collective RPC request fields: method, string args/kwargs, and optional timeout")
                ;
            po::options_description vllm_weight_checker_options("vLLM server weight checker");
            vllm_weight_checker_options.add_options()
                ("vllm-server-weight-checker-options", po::value(&cfg.vllm.weight_checker_options)->default_value(""), "vLLM weight checker action and optional checksum baseline as a JSON object; reset zeroes model weights")
                ;
            po::options_description vllm_wake_up_options("vLLM server wake up");
            vllm_wake_up_options.add_options()
                ("vllm-server-wake-up-tags", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& tags) { cfg.vllm.wake_up_tags = tags; }), "vLLM memory tags to reallocate during wake-up: weights, kv_cache, scheduling")
                ;
            po::options_description vllm_abort_options("vLLM server abort requests");
            vllm_abort_options.add_options()
                ("vllm-server-abort-request-ids", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& request_ids) { cfg.vllm.abort_request_ids = request_ids; }), "vLLM request IDs to abort; omit to abort all in-flight requests")
                ;
            po::options_description vllm_world_size_options("vLLM server world size");
            vllm_world_size_options.add_options()
                ("vllm-server-world-size-include-data-parallelism", po::value(&cfg.vllm.world_size_include_dp)->default_value(true)->implicit_value(true), "Include data parallelism in vLLM server world size")
                ;

            po::options_description vllm_health_options("vLLM generation readiness");
            vllm_health_options.add_options()
                ("vllm-server-health-timeout-seconds", po::value<double>()->notifier([&cfg](double value)
                {
                    if (!std::isfinite(value) || value <= 0.0)
                        throw po::validation_error(po::validation_error::invalid_option_value,
                            "vllm-server-health-timeout-seconds", std::to_string(value));
                    cfg.vllm.health_timeout_s = value;
                }), "vLLM generation readiness probe timeout in seconds (>0; server default: 20)")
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

            po::options_description tg_options("Text Generation Web UI (text-generation-webui)");
            tg_options.add_options()
                ("text-generation-webui-echo", po::bool_switch(&cfg.tg.completions.echo)->default_value(false), "Text Generation Web UI echo")
                ("text-generation-webui-logprobs", po::value(&cfg.tg.completions.logprobs)->default_value(0.0), "Text Generation Web UI log probabilities")
                ("text-generation-webui-response-count", po::value(&cfg.tg.completions.n)->default_value(1), "Text Generation Web UI number of responses generated for the same prompt")

                ("text-generation-webui-stream", po::bool_switch(&cfg.tg.common.stream)->default_value(false), "Text Generation Web UI stream")
                ("text-generation-webui-suffix", po::value(&cfg.tg.completions.suffix)->default_value(""), "Text Generation Web UI suffix")
                ("text-generation-webui-dynamic-temperature-low", po::value(&cfg.tg.common.dynatemp_low)->default_value(0.75, "0.75"), "Lower bound of dynamic temperature")
                ("text-generation-webui-dynamic-temperature-high", po::value(&cfg.tg.common.dynatemp_high)->default_value(1.25, "1.25"), "Upper bound of dynamic temperature")
                ("text-generation-webui-smoothing-curve", po::value(&cfg.tg.common.smoothing_curve)->default_value(1.0), "Text Generation Web UI smoothing curve")
                ("text-generation-webui-epsilon-cutoff", po::value(&cfg.tg.common.epsilon_cutoff)->default_value(0), "Text Generation Web UI epsilon cutoff")
                ("text-generation-webui-eta-cutoff", po::value(&cfg.tg.common.eta_cutoff)->default_value(0), "Text Generation Web UI eta cutoff")
                ("text-generation-webui-encoder-repetition-penalty", po::value(&cfg.tg.common.encoder_repetition_penalty)->default_value(1.0), "Text Generation Web UI encoder repetition penalty")
                ("text-generation-webui-no-repeat-ngram-size", po::value(&cfg.tg.common.no_repeat_ngram_size)->default_value(0), "Text Generation Web UI no repeat ngram size")

                ("text-generation-webui-penalty-alpha", po::value(&cfg.tg.common.penalty_alpha)->default_value(0.9, "0.9"), "Text Generation Web UI penalty alpha")
                ("text-generation-webui-prompt-lookup-token-count", po::value(&cfg.tg.common.prompt_lookup_num_tokens)->default_value(0), "Text Generation Web UI prompt lookup token count")
                ("text-generation-webui-max-tokens-per-second", po::value(&cfg.tg.common.max_tokens_second)->default_value(0), "Maximum generated tokens per second")
                ("text-generation-webui-sampling-enabled", po::value<bool>(&cfg.tg.common.do_sample)->default_value(true)->implicit_value(true), "Enable sampling")
                ("text-generation-webui-dynamic-temperature", po::bool_switch(&cfg.tg.common.dynamic_temperature)->default_value(false), "Text Generation Web UI dynamic temperature")
                ("text-generation-webui-temperature-last", po::bool_switch(&cfg.tg.common.temperature_last)->default_value(false), "Text Generation Web UI temperature last")
                ("text-generation-webui-auto-max-new-tokens", po::bool_switch(&cfg.tg.common.auto_max_new_tokens)->default_value(false), "Text Generation Web UI auto max_new tokens")
                ("text-generation-webui-add-bos-token", po::value<bool>(&cfg.tg.common.add_bos_token)->default_value(true)->implicit_value(true), "Add a Beginning of Sequence (BOS) token")
                ("text-generation-webui-skip-special-tokens", po::value<bool>(&cfg.tg.common.skip_special_tokens)->default_value(true)->implicit_value(true), "Skip special tokens")
                ("text-generation-webui-static-cache", po::bool_switch(&cfg.tg.common.static_cache)->default_value(false), "Text Generation Web UI static cache")
                ("text-generation-webui-truncation-length", po::value(&cfg.tg.common.truncation_length)->default_value(4096), "Text Generation Web UI truncation length")
                ("text-generation-webui-sampler-priority", po::value(&cfg.tg.common.sampler_priority)->multitoken()->default_value(default_sampler_priority, boost::algorithm::join(default_sampler_priority, " ")), "Text Generation Web UI sampler priority")
                ("text-generation-webui-custom-token-bans", po::value(&cfg.tg.common.custom_token_bans)->default_value(""), "Text Generation Web UI custom token bans")
                ("text-generation-webui-negative-prompt", po::value(&cfg.tg.chat_completions.negative_prompt)->default_value(""), "Text Generation Web UI negative prompt")
                ("text-generation-webui-grammar-string", po::value(&cfg.tg.common.grammar_string)->default_value(""), "Text Generation Web UI grammar-string")

                ;

            po::options_description kc_options("KoboldCpp (koboldcpp)");
            kc_options.add_options()
                ("koboldcpp-max-context-length", po::value(&cfg.kc.common.max_context_length)->default_value(4096), "Maximum number of tokens to send to the model. (minimum: 1)")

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
                ("koboldcpp-logprobs", po::bool_switch(&cfg.kc.common.logprobs)->default_value(false), "If true, return up to 5 top logprobs for generated tokens. Incurs performance overhead.")
                ("koboldcpp-replace-instruct-placeholders", po::bool_switch(&cfg.kc.completions.replace_instruct_placeholders)->default_value(false), "If true, replaces instruct placeholders {{[INPUT]}} and {{[OUTPUT]}} with backend selected instruct tags.")

;

            po::options_description stable_diffusion_connection_options("Stable Diffusion connection");
            stable_diffusion_connection_options.add_options()
                ("stable-diffusion-webui-host", po::value(&cfg.stable_diffusion.host)->default_value("localhost"), "Stable Diffusion WebUI host")
                ("stable-diffusion-webui-port", po::value(&cfg.stable_diffusion.port)->default_value("7860"), "Stable Diffusion WebUI port")
                ;

            po::options_description stable_diffusion_api_json_options("Stable Diffusion API JSON");
            stable_diffusion_api_json_options.add_options()
                ("stable-diffusion-api-options", po::value(&cfg.stable_diffusion.api_options)->default_value(""), "Stable Diffusion API options as a JSON object, Gradio input array, or reset body")
                ;

            po::options_description stable_diffusion_api_method_options("Stable Diffusion API method");
            stable_diffusion_api_method_options.add_options()
                ("stable-diffusion-api-method", po::value(&cfg.stable_diffusion.api_method)->default_value("GET"), "HTTP method for stable-diffusion-api request: GET, POST, PUT, PATCH, DELETE, HEAD, OPTIONS")
                ;

            po::options_description stable_diffusion_api_path_options("Stable Diffusion API path");
            stable_diffusion_api_path_options.add_options()
                ("stable-diffusion-api-path", po::value(&cfg.stable_diffusion.api_path)->default_value("/openapi.json"), "Absolute local API path for stable-diffusion-api request")
                ;

            po::options_description stable_diffusion_api_body_options("Stable Diffusion API request body");
            stable_diffusion_api_body_options.add_options()
                ("stable-diffusion-api-body-file", po::value(&cfg.stable_diffusion.api_body_file)->default_value(""), "Binary request body file for stable-diffusion-api request")
                ("stable-diffusion-api-content-type", po::value(&cfg.stable_diffusion.api_content_type)->default_value(""), "Content-Type for stable-diffusion-api request body")
                ;

            po::options_description stable_diffusion_api_response_options("Stable Diffusion API response headers");
            stable_diffusion_api_response_options.add_options()
                ("stable-diffusion-api-show-response-headers", po::bool_switch(&cfg.stable_diffusion.api_show_response_headers)->default_value(false), "Print stable-diffusion-api response headers to stderr for request")
                ;

            po::options_description stable_diffusion_api_websocket_options("Stable Diffusion API WebSocket");
            stable_diffusion_api_websocket_options.add_options()
                ("stable-diffusion-api-websocket-send", po::value<std::vector<std::string>>()->multitoken()->notifier(make_unescape_strings_notifier(cfg.stable_diffusion.api_websocket_messages)), "JSON text messages to send over stable-diffusion-api websocket")
                ("stable-diffusion-api-websocket-send-binary-file", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& files)
                {
                    cfg.stable_diffusion.api_websocket_binary_files.insert(cfg.stable_diffusion.api_websocket_binary_files.end(), files.begin(), files.end());
                }), "Raw binary frame file(s) to send over stable-diffusion-api websocket after text messages")
                ("stable-diffusion-api-websocket-receive-count", po::value(&cfg.stable_diffusion.api_websocket_receive_count)->default_value(0), "Number of stable-diffusion-api websocket messages to receive")
                ;

            po::options_description stable_diffusion_api_gradio_options("Gradio invocation");
            stable_diffusion_api_gradio_options.add_options()
                ("stable-diffusion-api-gradio-function-index", po::value(&cfg.stable_diffusion.api_gradio_fn_index)->default_value(-1), "Gradio API dependency index to invoke")
                ;

            po::options_description stable_diffusion_api_gradio_files_options("Gradio file inputs");
            stable_diffusion_api_gradio_files_options.add_options()
                ("stable-diffusion-api-gradio-files", po::value(&cfg.stable_diffusion.api_gradio_files)->default_value(""),
                    "Gradio file inputs as a JSON object mapping data indexes to local file paths")
                ;

            po::options_description stable_diffusion_api_gradio_common_options("Gradio invocation");
            stable_diffusion_api_gradio_common_options.add_options()
                ("stable-diffusion-api-gradio-api-name", po::value(&cfg.stable_diffusion.api_gradio_api_name)->default_value(""), "Named Gradio API endpoint to invoke")
                ("stable-diffusion-api-gradio-session-hash", po::value(&cfg.stable_diffusion.api_gradio_session_hash)->default_value(""), "Optional Gradio state session identifier")
                ("stable-diffusion-api-gradio-output-dir", po::value(&cfg.stable_diffusion.api_gradio_output_dir)->default_value(""), "Directory for deserialized Gradio output files")
                ;

            po::options_description stable_diffusion_api_gradio_path_options("Gradio route");
            stable_diffusion_api_gradio_path_options.add_options()
                ("stable-diffusion-api-gradio-path-prefix", po::value(&cfg.stable_diffusion.api_gradio_path_prefix)->default_value(""), "Path prefix for mounted Gradio API routes, including API info, queue status, startup events, and reset")
                ;

            po::options_description stable_diffusion_generation_options("Stable Diffusion generation");
            stable_diffusion_generation_options.add_options()
                ("stable-diffusion-webui-generation-options", po::value(&cfg.stable_diffusion.generation_options)->default_value(""), "Additional A1111 txt2img/img2img request fields as a JSON object")
                ("stable-diffusion-webui-prompt-file", po::value(&cfg.stable_diffusion.prompt_file)->default_value("prompt"), "Stable Diffusion WebUI prompt file")
                ("stable-diffusion-webui-negative-prompt-file", po::value(&cfg.stable_diffusion.negative_prompt_file)->default_value("negative_prompt"), "Stable Diffusion WebUI negative prompt file")
                ("stable-diffusion-webui-output-file", po::value(&cfg.stable_diffusion.output_file)->default_value("{{datetime}}.png"), "Stable Diffusion WebUI output PNG file")
                ("stable-diffusion-webui-prompt", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.stable_diffusion.common.prompt)), "Stable Diffusion WebUI prompt")
                ("stable-diffusion-webui-negative-prompt", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.stable_diffusion.common.negative_prompt)), "Stable Diffusion WebUI negative prompt")
                ("stable-diffusion-webui-styles", po::value(&cfg.stable_diffusion.common.styles), "Stable Diffusion WebUI styles")
                ("stable-diffusion-webui-subseed", po::value(&cfg.stable_diffusion.common.subseed)->default_value(-1), "Stable Diffusion WebUI subseed")
                ("stable-diffusion-webui-subseed-strength", po::value(&cfg.stable_diffusion.common.subseed_strength)->default_value(0), "Stable Diffusion WebUI subseed strength")
                ("stable-diffusion-webui-seed-resize-from-height", po::value(&cfg.stable_diffusion.common.seed_resize_from_h)->default_value(-1), "Stable Diffusion WebUI seed resize from height")
                ("stable-diffusion-webui-seed-resize-from-width", po::value(&cfg.stable_diffusion.common.seed_resize_from_w)->default_value(-1), "Stable Diffusion WebUI seed resize from width")
                ("stable-diffusion-webui-sampler-name", po::value(&cfg.stable_diffusion.common.sampler_name)->default_value("Euler a"), "Stable Diffusion WebUI sampler name")
                ("stable-diffusion-webui-scheduler", po::value(&cfg.stable_diffusion.common.scheduler)->default_value("Automatic"), "Stable Diffusion WebUI scheduler")
                ("stable-diffusion-webui-batch-size", po::value(&cfg.stable_diffusion.common.batch_size)->default_value(1), "Stable Diffusion WebUI batch size")
                ("stable-diffusion-webui-iteration-count", po::value(&cfg.stable_diffusion.common.n_iter)->default_value(1), "Stable Diffusion WebUI iteration count")
                ("stable-diffusion-webui-steps", po::value(&cfg.stable_diffusion.common.steps)->default_value(30), "Stable Diffusion WebUI steps")
                ("stable-diffusion-webui-width", po::value(&cfg.stable_diffusion.common.width)->default_value(1024), "Stable Diffusion WebUI image width")
                ("stable-diffusion-webui-height", po::value(&cfg.stable_diffusion.common.height)->default_value(1024), "Stable Diffusion WebUI image height")
                ("stable-diffusion-webui-restore-faces", po::bool_switch(&cfg.stable_diffusion.common.restore_faces)->default_value(false), "Stable Diffusion WebUI restore faces")
                ("stable-diffusion-webui-tiling", po::bool_switch(&cfg.stable_diffusion.common.tiling)->default_value(false), "Stable Diffusion WebUI tiling")
                ("stable-diffusion-webui-do-not-save-samples", po::bool_switch(&cfg.stable_diffusion.common.do_not_save_samples)->default_value(false), "Stable Diffusion WebUI do not save samples")
                ("stable-diffusion-webui-do-not-save-grid", po::bool_switch(&cfg.stable_diffusion.common.do_not_save_grid)->default_value(false), "Stable Diffusion WebUI do not save grid")
                ("stable-diffusion-webui-eta", po::value(&cfg.stable_diffusion.common.eta)->default_value(0), "Stable Diffusion WebUI eta")
                ("stable-diffusion-webui-denoising-strength", po::value(&cfg.stable_diffusion.common.denoising_strength)->default_value(0.75, "0.75"), "Stable Diffusion WebUI denoising strength")
                ("stable-diffusion-webui-negative-guidance-minimum-sigma", po::value(&cfg.stable_diffusion.common.s_min_uncond)->default_value(0), "Minimum sigma for negative guidance")
                ("stable-diffusion-webui-sigma-churn", po::value(&cfg.stable_diffusion.common.s_churn)->default_value(0), "Sampler sigma churn")
                ("stable-diffusion-webui-sigma-maximum", po::value(&cfg.stable_diffusion.common.s_tmax)->default_value(0), "Maximum sigma for the sampler")
                ("stable-diffusion-webui-sigma-minimum", po::value(&cfg.stable_diffusion.common.s_tmin)->default_value(0), "Minimum sigma for the sampler")
                ("stable-diffusion-webui-sigma-noise", po::value(&cfg.stable_diffusion.common.s_noise)->default_value(1), "Sampler sigma noise")
                ("stable-diffusion-webui-override-settings", po::value<std::string>()->notifier(make_to_json_notifier(cfg.stable_diffusion.common.override_settings)), "Stable Diffusion WebUI override settings")
                ("stable-diffusion-webui-override-settings-restore-afterwards", po::value<bool>(&cfg.stable_diffusion.common.override_settings_restore_afterwards)->default_value(true)->implicit_value(true), "Restore overridden settings after generation")
                ("stable-diffusion-webui-refiner-checkpoint", po::value(&cfg.stable_diffusion.common.refiner_checkpoint)->default_value(""), "Stable Diffusion WebUI refiner checkpoint")
                ("stable-diffusion-webui-refiner-switch-fraction", po::value(&cfg.stable_diffusion.common.refiner_switch_at)->default_value(0.8, "0.8"), "Fraction of sampling steps at which to switch to the refiner")
                ("stable-diffusion-webui-disable-extra-networks", po::bool_switch(&cfg.stable_diffusion.common.disable_extra_networks)->default_value(false), "Stable Diffusion WebUI disable extra networks")
                ("stable-diffusion-webui-comments", po::value(&cfg.stable_diffusion.common.comments)->default_value(""), "Stable Diffusion WebUI comments")
                ("stable-diffusion-webui-force-task-id", po::value(&cfg.stable_diffusion.common.force_task_id)->default_value(""), "Stable Diffusion WebUI force task id")
                ("stable-diffusion-webui-sampler-index", po::value(&cfg.stable_diffusion.common.sampler_index)->default_value(""), "Stable Diffusion WebUI sampler index")
                ("stable-diffusion-webui-script-name", po::value(&cfg.stable_diffusion.common.script_name)->default_value(""), "Stable Diffusion WebUI script name")
                ("stable-diffusion-webui-script-args", po::value<std::string>()->notifier(make_to_json_notifier(cfg.stable_diffusion.common.script_args)), "Stable Diffusion WebUI script_args")
                ("stable-diffusion-webui-send-images", po::value<bool>(&cfg.stable_diffusion.common.send_images)->default_value(true)->implicit_value(true), "Include generated images in the response")
                ("stable-diffusion-webui-save-images", po::bool_switch(&cfg.stable_diffusion.common.save_images)->default_value(false), "Stable Diffusion WebUI save images")
                ("stable-diffusion-webui-adetailer-enable", po::bool_switch(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable)->default_value(false), "Stable Diffusion WebUI ADetailer enable")
                ("stable-diffusion-webui-adetailer-model", po::value(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_model)->default_value("face_yolov8n.pt"), "Stable Diffusion WebUI ADetailer model")
                ("stable-diffusion-webui-adetailer-prompt", po::value(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_prompt)->default_value(""), "Stable Diffusion WebUI ADetailer prompt")
                ("stable-diffusion-webui-adetailer-negative-prompt", po::value(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_negative_prompt)->default_value(""), "Stable Diffusion WebUI ADetailer negative prompt")
                ("stable-diffusion-webui-infotext", po::value(&cfg.stable_diffusion.common.infotext)->default_value(""), "Stable Diffusion WebUI infotext")
                ("stable-diffusion-webui-mode", po::value<std::string>()->default_value("txt2img")->notifier([&cfg](const std::string& value) { cfg.stable_diffusion.mode = StringToStableDiffusionMode(value); }), "Stable Diffusion WebUI mode (txt2img | img2img)")
                ("stable-diffusion-webui-txt2img-target", po::value(&cfg.stable_diffusion.txt2img.target)->default_value("/sdapi/v1/txt2img"), "Stable Diffusion WebUI txt2img target")
                ("stable-diffusion-webui-enable-high-resolution", po::bool_switch(&cfg.stable_diffusion.txt2img.enable_hr)->default_value(false), "Enable high-resolution generation")
                ("stable-diffusion-webui-first-pass-image", po::value(&cfg.stable_diffusion.txt2img.firstpass_image)->default_value(""), "Local image file used as the first-pass image")
                ("stable-diffusion-webui-first-phase-width", po::value(&cfg.stable_diffusion.txt2img.firstphase_width)->default_value(0), "Width of the first generation phase")
                ("stable-diffusion-webui-first-phase-height", po::value(&cfg.stable_diffusion.txt2img.firstphase_height)->default_value(0), "Height of the first generation phase")
                ("stable-diffusion-webui-high-resolution-scale", po::value(&cfg.stable_diffusion.txt2img.hr_scale)->default_value(0), "High-resolution scale factor")
                ("stable-diffusion-webui-high-resolution-upscaler", po::value(&cfg.stable_diffusion.txt2img.hr_upscaler)->default_value("SwinIR_4x"), "Upscaler for the high-resolution pass")
                ("stable-diffusion-webui-high-resolution-second-pass-steps", po::value(&cfg.stable_diffusion.txt2img.hr_second_pass_steps)->default_value(0), "Sampling steps for the high-resolution pass")
                ("stable-diffusion-webui-high-resolution-resize-width", po::value(&cfg.stable_diffusion.txt2img.hr_resize_x)->default_value(0), "Target width for high-resolution resizing")
                ("stable-diffusion-webui-high-resolution-resize-height", po::value(&cfg.stable_diffusion.txt2img.hr_resize_y)->default_value(0), "Target height for high-resolution resizing")
                ("stable-diffusion-webui-high-resolution-checkpoint-name", po::value(&cfg.stable_diffusion.txt2img.hr_checkpoint_name)->default_value(""), "Checkpoint for the high-resolution pass")
                ("stable-diffusion-webui-img2img-target", po::value(&cfg.stable_diffusion.img2img.target)->default_value("/sdapi/v1/img2img"), "Stable Diffusion WebUI img2img target")
                ("stable-diffusion-webui-initial-images", po::value(&cfg.stable_diffusion.img2img.init_images)->multitoken(), "Local input image file(s) for image-to-image generation")
                ("stable-diffusion-webui-img2img-seed-resize-from-height", po::value(&cfg.stable_diffusion.img2img.seed_resize_from_h)->default_value(-1), "img2img seed resize source height; -1 uses the shared seed resize height")
                ("stable-diffusion-webui-img2img-seed-resize-from-width", po::value(&cfg.stable_diffusion.img2img.seed_resize_from_w)->default_value(-1), "img2img seed resize source width; -1 uses the shared seed resize width")
                ("stable-diffusion-webui-resize-mode", po::value(&cfg.stable_diffusion.img2img.resize_mode)->default_value(0), "Stable Diffusion WebUI img2img resize_mode [0 - 3] (0: Just resize, 1: Crop and resize, 2: Resize and fill, 3: Just resize)")
                ("stable-diffusion-webui-image-guidance-scale", po::value(&cfg.stable_diffusion.img2img.image_cfg_scale)->default_value(1.0), "Stable Diffusion WebUI image-to-image classifier-free guidance scale")
                ("stable-diffusion-webui-mask", po::value(&cfg.stable_diffusion.img2img.mask)->default_value(""), "Local image file used as the Stable Diffusion WebUI img2img mask")
                ("stable-diffusion-webui-mask-blur-x", po::value(&cfg.stable_diffusion.img2img.mask_blur_x)->default_value(4), "Stable Diffusion WebUI img2img mask_blur_x")
                ("stable-diffusion-webui-mask-blur-y", po::value(&cfg.stable_diffusion.img2img.mask_blur_y)->default_value(4), "Stable Diffusion WebUI img2img mask_blur_y")
                ("stable-diffusion-webui-mask-blur", po::value(&cfg.stable_diffusion.img2img.mask_blur)->default_value(4), "Stable Diffusion WebUI img2img mask_blur")
                ("stable-diffusion-webui-mask-round", po::value<bool>(&cfg.stable_diffusion.img2img.mask_round)->default_value(true)->implicit_value(true), "Round the inpainting mask")
                ("stable-diffusion-webui-inpainting-fill", po::value(&cfg.stable_diffusion.img2img.inpainting_fill)->default_value(0), "Stable Diffusion WebUI img2img inpainting_fill")
                ("stable-diffusion-webui-inpaint-full-resolution", po::value<bool>(&cfg.stable_diffusion.img2img.inpaint_full_res)->default_value(true)->implicit_value(true), "Use full-resolution inpainting")
                ("stable-diffusion-webui-inpaint-full-resolution-padding", po::value(&cfg.stable_diffusion.img2img.inpaint_full_res_padding)->default_value(0), "Padding around the full-resolution inpainting area")
                ("stable-diffusion-webui-inpainting-mask-invert", po::value(&cfg.stable_diffusion.img2img.inpainting_mask_invert)->default_value(0), "Stable Diffusion WebUI img2img inpainting_mask_invert")
                ("stable-diffusion-webui-initial-noise-multiplier", po::value(&cfg.stable_diffusion.img2img.initial_noise_multiplier)->default_value(1.0), "Stable Diffusion WebUI img2img initial_noise_multiplier")
                ("stable-diffusion-webui-latent-mask", po::value(&cfg.stable_diffusion.img2img.latent_mask)->default_value(""), "Local image file used as the Stable Diffusion WebUI img2img latent mask")
                ("stable-diffusion-webui-abg-remover-enable", po::bool_switch(&cfg.stable_diffusion.abg_remover_enable)->default_value(false), "Stable Diffusion WebUI ABG Remover enable")
                ;

            po::options_description sb_generation_options("Style-Bert-VITS2 voice generation (style-bert-vits2)");
            sb_generation_options.add_options()
                ("style-bert-vits2-host", po::value(&cfg.sb.host)->default_value("localhost"), "Style-Bert-VITS2 host")
                ("style-bert-vits2-port", po::value(&cfg.sb.port)->default_value("5001"), "Style-Bert-VITS2 port")
                ("style-bert-vits2-target", po::value(&cfg.sb.target)->default_value("/voice"), "Style-Bert-VITS2 voice API endpoint path")
                ("style-bert-vits2-audio-target", po::value(&cfg.sb.audio_target)->default_value("/tools/get_audio"), "Style-Bert-VITS2 audio download API endpoint path")
                ("style-bert-vits2-audio-path", po::value(&cfg.sb.audio_path)->default_value(""), "Style-Bert-VITS2 server-side WAV path to retrieve instead of generating speech")
                ("style-bert-vits2-text-file", po::value(&cfg.sb.text_file)->default_value("text"), "Style-Bert-VITS2 text file")
                ("style-bert-vits2-text", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.sb.text)), "Style-Bert-VITS2 text")
                ("style-bert-vits2-encoding", po::value(&cfg.sb.encoding)->default_value(""), "Style-Bert-VITS2 text URL decoding encoding")
                ("style-bert-vits2-model-name", po::value(&cfg.sb.model_name)->default_value(""), "Style-Bert-VITS2 model name")
                ("style-bert-vits2-model-id", po::value(&cfg.sb.model_id)->default_value(0), "Style-Bert-VITS2 model id")
                ("style-bert-vits2-speaker-name", po::value(&cfg.sb.speaker_name)->default_value(""), "Style-Bert-VITS2 speaker name")
                ("style-bert-vits2-speaker-id", po::value(&cfg.sb.speaker_id)->default_value(0), "Style-Bert-VITS2 speaker id")
                ("style-bert-vits2-stochastic-duration-predictor-ratio", po::value(&cfg.sb.sdp_ratio)->default_value(0.2, "0.2"), "Style-Bert-VITS2 stochastic duration predictor ratio")
                ("style-bert-vits2-noise", po::value(&cfg.sb.noise)->default_value(0.6, "0.6"), "Style-Bert-VITS2 noise")
                ("style-bert-vits2-stochastic-duration-predictor-noise-scale", po::value(&cfg.sb.noisew)->default_value(0.8, "0.8"), "Style-Bert-VITS2 stochastic duration predictor noise scale")
                ("style-bert-vits2-length", po::value(&cfg.sb.length)->default_value(1), "Style-Bert-VITS2 length")
                ("style-bert-vits2-language", po::value(&cfg.sb.language)->default_value(""), "Style-Bert-VITS2 language")
                ("style-bert-vits2-auto-split", po::value<bool>(&cfg.sb.auto_split)->default_value(true)->implicit_value(true), "Automatically split text for synthesis")
                ("style-bert-vits2-split-interval", po::value(&cfg.sb.split_interval)->default_value(0.5, "0.5"), "Style-Bert-VITS2 split interval")
                ("style-bert-vits2-assist-text", po::value(&cfg.sb.assist_text)->default_value(""), "Style-Bert-VITS2 assist text")
                ("style-bert-vits2-assist-text-weight", po::value(&cfg.sb.assist_text_weight)->default_value(1), "Style-Bert-VITS2 assist text weight")
                ("style-bert-vits2-style", po::value(&cfg.sb.style)->default_value(""), "Style-Bert-VITS2 style")
                ("style-bert-vits2-style-weight", po::value(&cfg.sb.style_weight)->default_value(1), "Style-Bert-VITS2 style weight")
                ("style-bert-vits2-reference-audio-path", po::value(&cfg.sb.reference_audio_path)->default_value(""), "Style-Bert-VITS2 reference audio path")

                ;

            po::options_description sb_output_options("Style-Bert-VITS2 synthesis output");
            sb_output_options.add_options()
                ("style-bert-vits2-output-file", po::value(&cfg.sb.output_file)->default_value("{{datetime}}.wav"), "Style-Bert-VITS2 output WAV");

            po::options_description sb_editor_dictionary_options("Style-Bert-VITS2 Editor dictionary");
            sb_editor_dictionary_options.add_options()
                ("style-bert-vits2-editor-word-id", po::value(&cfg.sb.editor_word_id)->default_value(""), "Style-Bert-VITS2 Editor user dictionary word UUID");

            po::options_description cu_connection_options("ComfyUI connection");
            cu_connection_options.add_options()
                ("comfyui-host", po::value(&cfg.cu.host)->default_value("localhost"), "Comfy UI host")
                ("comfyui-port", po::value(&cfg.cu.port)->default_value("8188"), "Comfy UI port");

            po::options_description cu_generation_options("ComfyUI generation");
            cu_generation_options.add_options()
                ("comfyui-prompt-target", po::value(&cfg.cu.prompt_target)->default_value("/prompt"), "Comfy UI prompt target")
                ("comfyui-prompt", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.cu.prompt)), "Comfy UI prompt")
                ("comfyui-prompt-file", po::value(&cfg.cu.prompt_file)->default_value("prompt.json"), "Comfy UI prompt file")
                ("comfyui-output-directory", po::value(&cfg.cu.output_directory)->default_value("output"), "Comfy UI output directory")
                ("comfyui-upload-images", po::value(&cfg.cu.upload_images)->multitoken(), "Comfy UI upload images (macro_name=local_path)")
                ("comfyui-preserve-subdirectories", po::bool_switch(&cfg.cu.preserve_subdirectories)->default_value(false), "Comfy UI preserve server side sub-directories");

            po::options_description cu_image_upload_target_options("ComfyUI image upload route");
            cu_image_upload_target_options.add_options()
                ("comfyui-upload-image-target", po::value(&cfg.cu.upload_image_target)->default_value("/upload/image"), "Comfy UI upload image target");

            po::options_description cu_request_options("ComfyUI raw HTTP request");
            cu_request_options.add_options()
                ("comfyui-api-method", po::value(&cfg.cu.api_method)->default_value("GET"), "HTTP method for comfyui request: GET, POST, PUT, PATCH, DELETE, HEAD, OPTIONS")
                ("comfyui-api-body-file", po::value(&cfg.cu.api_body_file)->default_value(""), "Raw request body file for comfyui request")
                ("comfyui-api-content-type", po::value(&cfg.cu.api_content_type)->default_value(""), "Content-Type for comfyui request")
                ("comfyui-api-raw-response", po::bool_switch(&cfg.cu.api_raw_response)->default_value(false), "Write comfyui request response bytes without a trailing newline");

            po::options_description cu_asset_export_task_options("ComfyUI asset export task");
            cu_asset_export_task_options.add_options()
                ("comfyui-task-id", po::value(&cfg.cu.api_task_id)->default_value(""), "ComfyUI Asset Export task UUID");

            po::options_description cu_asset_export_name_options("ComfyUI asset export archive");
            cu_asset_export_name_options.add_options()
                ("comfyui-export-name", po::value(&cfg.cu.api_export_name)->default_value(""), "ComfyUI Asset Export ZIP filename");

            po::options_description cu_api_path_options("ComfyUI route selection");
            cu_api_path_options.add_options()
                ("comfyui-api-path", po::value(&cfg.cu.api_path)->default_value(""), "Absolute local route path for comfyui request or websocket");

            po::options_description cu_websocket_options("ComfyUI WebSocket");
            cu_websocket_options.add_options()
                ("comfyui-api-websocket-send", po::value<std::vector<std::string>>()->multitoken()->notifier(make_unescape_strings_notifier(cfg.cu.api_websocket_messages)), "Text JSON frame(s) for comfyui websocket")
                ("comfyui-api-websocket-send-binary-file", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& files)
                {
                    cfg.cu.api_websocket_binary_files.insert(cfg.cu.api_websocket_binary_files.end(), files.begin(), files.end());
                }), "Raw binary frame file(s) for comfyui websocket after text frames")
                ("comfyui-api-websocket-receive-count", po::value(&cfg.cu.api_websocket_receive_count)->default_value(0), "ComfyUI generic WebSocket frame count to receive")
                ("comfyui-api-websocket-token", po::value(&cfg.cu.api_websocket_token)->default_value(""), "Token query parameter for comfyui websocket routes that require it");

            po::options_description cu_prompt_id_options("ComfyUI prompt selection");
            cu_prompt_id_options.add_options()
                ("comfyui-prompt-id", po::value(&cfg.cu.api_prompt_id)->default_value(""), "ComfyUI prompt/job ID");

            po::options_description cu_asset_id_options("ComfyUI asset selection");
            cu_asset_id_options.add_options()
                ("comfyui-asset-id", po::value(&cfg.cu.api_asset_id)->default_value(""), "ComfyUI Asset UUID for asset read, update, delete, and tag operations");

            po::options_description cu_asset_hash_options("ComfyUI asset hash selection");
            cu_asset_hash_options.add_options()
                ("comfyui-asset-hash", po::value(&cfg.cu.api_asset_hash)->default_value(""), "ComfyUI BLAKE3 hash for asset-hash-exists");

            po::options_description cu_node_class_options("ComfyUI node selection");
            cu_node_class_options.add_options()
                ("comfyui-node-class", po::value(&cfg.cu.api_node_class)->default_value(""), "ComfyUI node class for object-info");

            po::options_description cu_model_folder_options("ComfyUI model folder selection");
            cu_model_folder_options.add_options()
                ("comfyui-model-folder", po::value(&cfg.cu.api_model_folder)->default_value(""), "ComfyUI model folder for model listing and preview");

            po::options_description cu_model_preview_options("ComfyUI experimental model preview");
            cu_model_preview_options.add_options()
                ("comfyui-model-file", po::value(&cfg.cu.api_model_file)->default_value(""), "Relative model file path for model-preview")
                ("comfyui-model-path-index", po::value(&cfg.cu.api_model_path_index)->default_value(""), "Non-negative model path index for model-preview");

            po::options_description cu_metadata_folder_options("ComfyUI metadata folder selection");
            cu_metadata_folder_options.add_options()
                ("comfyui-metadata-folder", po::value(&cfg.cu.api_metadata_folder)->default_value(""), "ComfyUI model folder for view-metadata");

            po::options_description cu_userdata_path_options("ComfyUI userdata path");
            cu_userdata_path_options.add_options()
                ("comfyui-userdata-path", po::value(&cfg.cu.userdata_path)->default_value(""), "Relative ComfyUI userdata path");

            po::options_description cu_userdata_destination_options("ComfyUI userdata move destination");
            cu_userdata_destination_options.add_options()
                ("comfyui-userdata-destination", po::value(&cfg.cu.userdata_destination)->default_value(""), "Destination path for comfyui userdata-move");

            po::options_description cu_template_path_options("ComfyUI workflow template path");
            cu_template_path_options.add_options()
                ("comfyui-template-path", po::value(&cfg.cu.api_template_path)->default_value(""), "ComfyUI custom-node workflow template path module/relative-file");

            po::options_description cu_upload_file_options("ComfyUI upload file");
            cu_upload_file_options.add_options()
                ("comfyui-upload-file", po::value(&cfg.cu.upload_file)->default_value(""), "Local file for comfyui image, asset, or userdata upload");

            po::options_description cu_event_count_options("ComfyUI event limit");
            cu_event_count_options.add_options()
                ("comfyui-event-count", po::value(&cfg.cu.event_count)->default_value(0), "ComfyUI WebSocket event limit (0 means no limit)");

            po::options_description cu_client_id_options("ComfyUI WebSocket client");
            cu_client_id_options.add_options()
                ("comfyui-client-id", po::value(&cfg.cu.client_id)->default_value(""), "ComfyUI WebSocket client ID");

            po::options_description cu_api_options("ComfyUI API (comfyui)");
            cu_api_options.add_options()
                ("comfyui-api-prefix", po::value(&cfg.cu.api_prefix)->default_value("legacy"), "ComfyUI API route prefix: legacy or api")
                ("comfyui-user-id", po::value(&cfg.cu.api_user_id)->default_value(""), "ComfyUI user ID sent in the comfy-user header")
                ;

            po::options_description cu_setting_id_options("ComfyUI user settings");
            cu_setting_id_options.add_options()
                ("comfyui-setting-id", po::value(&cfg.cu.api_setting_id)->default_value(""), "ComfyUI setting ID for settings-get or settings-set")
                ;

            po::options_description cu_subgraph_id_options("ComfyUI global subgraph");
            cu_subgraph_id_options.add_options()
                ("comfyui-subgraph-id", po::value(&cfg.cu.api_subgraph_id)->default_value(""), "ComfyUI global subgraph ID")
                ;

            po::options_description cu_json_options("ComfyUI API action fields");
            cu_json_options.add_options()
                ("comfyui-api-options", po::value(&cfg.cu.api_options)->default_value(""), "ComfyUI API action fields as JSON; raw body for comfyui request");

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
                if (command == "videos" && (action == "show" || action == "content" || action == "delete") && backend == "vllm")
                    options_description.add(video_id_options);
                if (command == "videos" && action == "content" && backend == "vllm")
                    options_description.add(video_variant_options);
                if (command == "videos" && (action == "create" || action == "create-sync") && backend == "vllm")
                    options_description.add(video_upload_options);
                if (command == "videos" && action == "bodies" && backend == "vllm")
                    options_description.add(video_bodies_file_options);
                if (command == "videos" && action == "stream" && backend == "vllm")
                    options_description.add(video_stream_options);
                if (command == "videos" && action == "stream-output" && backend == "vllm")
                    options_description.add(video_output_controls_options);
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
                    if (command == "generate") options_description.add(ollama_generation_options);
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
                if (backend == "llama-cpp")
                {
                    if (command == "completion" && action == "create")
                    {
                        options_description.add(llama_cpp_stream_options);
                    }
                    if (command == "slot-cache") options_description.add(llama_cpp_slot_id_options);
                    if (command == "server" && action == "slots") options_description.add(llama_cpp_slot_status_options);
                    if (command == "slot-cache" && (action == "save" || action == "restore"))
                    {
                        options_description.add(llama_cpp_slot_file_options);
                    }
                    if (command == "stream-session" && (action == "resume" || action == "cancel"))
                    {
                        options_description.add(llama_cpp_stream_options);
                    }
                    if (command == "stream-session" && action == "resume")
                    {
                        options_description.add(llama_cpp_stream_offset_options);
                    }
                    if (command == "speech" && action == "realtime-transcribe")
                    {
                        options_description.add(llama_cpp_realtime_options);
                    }
                }

            if (backend == "vllm" && command == "speech" && action == "realtime-transcribe")
            {
                options_description.add(llama_cpp_realtime_options);
            }

                if (backend == "vllm" && command == "server")
                {
                    if (action == "pause") options_description.add(vllm_pause_options);
                    if (action == "checkpoint-prepare") options_description.add(vllm_checkpoint_options);
                    if (action == "sleep")
                    {
                        options_description.add(vllm_sleep_options).add(vllm_sleep_reset_connector_options);
                    }
                    if (action == "release-kv-cache")
                    {
                        options_description.add(vllm_sleep_reset_connector_options);
                    }
                    if (action == "reset-prefix-cache") options_description.add(vllm_cache_options);
                    if (action == "start-profile") options_description.add(vllm_profile_options);
                    if (action == "scale-elastic-ep") options_description.add(vllm_elastic_ep_options);
                    if (action == "init-weight-transfer" || action == "start-weight-update"
                        || action == "start-draft-weight-update" || action == "update-weights"
                        || action == "finish-weight-update" || action == "set-weight-version"
                        || action == "shutdown-weight-transfer")
                    {
                        options_description.add(vllm_weight_transfer_options);
                    }
                    if (action == "collective-rpc") options_description.add(vllm_collective_rpc_options);
                    if (action == "weight-checker") options_description.add(vllm_weight_checker_options);
                    if (action == "wake-up") options_description.add(vllm_wake_up_options);
                    if (action == "abort-requests" || action == "abort-token-requests")
                        options_description.add(vllm_abort_options);
                    if (action == "world-size") options_description.add(vllm_world_size_options);
                }
                if (backend == "vllm" && command == "health" && action == "ready")
                    options_description.add(vllm_health_options);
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
                    .add(ollama_blob_options).add(ollama_generation_options).add(ollama_account_options).add(ollama_usage_options).add(ollama_web_options)
                    .add(ollama_web_search_options).add(web_search_options).add(ollama_web_fetch_options).add(ollama_running_models_options)
                    .add(ollama_model_info_options).add(ollama_model_action_options).add(model_action_options)
                    .add(llama_cpp_slot_id_options).add(llama_cpp_slot_file_options).add(llama_cpp_slot_status_options)
                    .add(llama_cpp_stream_options).add(llama_cpp_stream_offset_options)
                    .add(llama_cpp_realtime_options).add(vllm_pause_options).add(vllm_checkpoint_options)
                    .add(vllm_sleep_options).add(vllm_sleep_reset_connector_options).add(vllm_cache_options)
                    .add(vllm_profile_options).add(vllm_elastic_ep_options)
                    .add(vllm_weight_transfer_options).add(vllm_collective_rpc_options).add(vllm_weight_checker_options)
                    .add(vllm_wake_up_options).add(vllm_abort_options).add(vllm_world_size_options).add(vllm_health_options);
                options_description.add(tokenize_target_options).add(tokenize_json_options)
                    .add(detokenize_target_options).add(token_ids_options)
                    .add(grammar_options).add(tg_admin_options).add(textgen_billing_options);
                options_description.add(websocket_options).add(vllm_omni_duplex_options).add(embedding_options).add(embedding_token_id_options);
                options_description.add(http_headers_options);
                options_description.add(model_options).add(kc_config_filename_options).add(generation_behavior_options);
                options_description.add(image_input_options).add(image_files_options).add(image_mask_options)
                    .add(audio_input_options).add(video_input_options)
                    .add(voice_name_options).add(voice_upload_options)
                    .add(video_id_options).add(video_variant_options).add(video_upload_options).add(video_bodies_file_options)
                    .add(video_stream_options).add(video_output_controls_options);
            }
            if (command == "editor" && (action == "g2p" || action == "normalize"))
            {
                options_description.add(prompt_options).add(prompt_file_options);
            }
            if (all_options || (command == "generate" && backend == "text-generation-webui")) options_description.add(tg_options);
            if (all_options || (command == "generate" && backend == "koboldcpp")) options_description.add(kc_options);
            if (command == "grammar" && backend == "koboldcpp") options_description.add(grammar_options);
            if (backend == "text-generation-webui" && ((command == "models" || command == "loras")
                && (action == "list" || action == "load" || action == "unload")))
            {
                options_description.add(tg_admin_options);
            }
            if (backend == "text-generation-webui" && command == "usage" && action == "show")
                options_description.add(textgen_billing_options);
            if (all_options || command == "stable-diffusion-api" || (command == "generate" && backend == "stable-diffusion-webui")) options_description.add(stable_diffusion_connection_options);
            const bool stable_diffusion_api_command{ command == "stable-diffusion-api" };
            const bool stable_diffusion_api_path_command{ stable_diffusion_api_command && (action == "request" || action == "stream" || action == "websocket") };
            const bool stable_diffusion_api_method_command{ stable_diffusion_api_command && (action == "request" || action == "stream") };
            const bool stable_diffusion_api_body_command{ stable_diffusion_api_command && (action == "request" || action == "stream") };
            const bool stable_diffusion_api_gradio_command{ stable_diffusion_api_command && (action == "gradio" || action == "gradio-call" || action == "gradio-info"
                || action == "gradio-queue-status" || action == "gradio-startup-events" || action == "gradio-reset") };
            const bool stable_diffusion_api_json_command{ stable_diffusion_api_command && (action == "request" || action == "stream" || action == "gradio" || action == "gradio-call"
                || action == "gradio-info" || action == "gradio-reset" || action == "progress" || action == "internal-progress"
                || action == "interrogate" || action == "extra-single-image" || action == "extra-batch-images" || action == "png-info"
                || action == "options-set" || action == "create-embedding" || action == "create-hypernetwork"
                || action == "train-embedding" || action == "train-hypernetwork") };
            if (all_options || stable_diffusion_api_json_command) options_description.add(stable_diffusion_api_json_options);
            if (all_options || stable_diffusion_api_method_command) options_description.add(stable_diffusion_api_method_options);
            if (all_options || stable_diffusion_api_path_command) options_description.add(stable_diffusion_api_path_options);
            if (all_options || stable_diffusion_api_body_command) options_description.add(stable_diffusion_api_body_options);
            if (!all_options && stable_diffusion_api_command)
                options_description.add(http_headers_options);
            if (all_options || (stable_diffusion_api_command && action == "request")) options_description.add(stable_diffusion_api_response_options);
            if (all_options || (stable_diffusion_api_command && action == "websocket")) options_description.add(stable_diffusion_api_websocket_options);
            if (all_options || (stable_diffusion_api_command && action == "gradio")) options_description.add(stable_diffusion_api_gradio_options);
            if (all_options || (stable_diffusion_api_command && (action == "gradio" || action == "gradio-call")))
                options_description.add(stable_diffusion_api_gradio_files_options);
            if (all_options || (stable_diffusion_api_command && (action == "gradio" || action == "gradio-call"))) options_description.add(stable_diffusion_api_gradio_common_options);
            if (all_options || stable_diffusion_api_gradio_command) options_description.add(stable_diffusion_api_gradio_path_options);
            if (all_options || (command == "generate" && backend == "stable-diffusion-webui")) options_description.add(stable_diffusion_generation_options);
            if (all_options || (command == "generate" && backend == "style-bert-vits2")) options_description.add(sb_generation_options);
            if (all_options || (command == "generate" && backend == "style-bert-vits2")
                || (command == "editor" && (action == "synthesis" || action == "multi-synthesis"))) options_description.add(sb_output_options);
            if (all_options || (command == "editor" && (action == "dictionary-update" || action == "dictionary-delete"))) options_description.add(sb_editor_dictionary_options);
            if (all_options || command == "comfyui" || (command == "generate" && backend == "comfyui")) options_description.add(cu_connection_options);
            if (all_options || (command == "generate" && backend == "comfyui")) options_description.add(cu_generation_options);
            if (all_options || (command == "generate" && backend == "comfyui")
                || (command == "comfyui" && action == "upload-image")) options_description.add(cu_image_upload_target_options);
            if (all_options || command == "comfyui") options_description.add(cu_api_options);
            if (all_options || (command == "comfyui" && action == "request")) options_description.add(cu_request_options);
            if (all_options || (command == "comfyui" && (action == "settings-get" || action == "settings-set")))
                options_description.add(cu_setting_id_options);
            if (all_options || (command == "comfyui" && action == "subgraph")) options_description.add(cu_subgraph_id_options);
            if (all_options || (command == "comfyui" && (action == "request" || action == "websocket")))
                options_description.add(cu_api_path_options);
            if (all_options || (command == "comfyui" && action == "websocket")) options_description.add(cu_websocket_options);
            if (all_options || (command == "comfyui" && action == "asset-export-status"))
                options_description.add(cu_asset_export_task_options);
            if (all_options || (command == "comfyui" && (action == "asset-export-url" || action == "asset-export-download")))
                options_description.add(cu_asset_export_name_options);
            if (!all_options && command == "comfyui")
                options_description.add(http_headers_options);
            if (all_options || (command == "comfyui" && (action == "history-item" || action == "job" || action == "job-cancel")))
                options_description.add(cu_prompt_id_options);
            if (all_options || (command == "comfyui" && (action == "asset-get" || action == "asset-content"
                || action == "asset-update" || action == "asset-delete" || action == "asset-tags-add" || action == "asset-tags-remove")))
                options_description.add(cu_asset_id_options);
            if (all_options || (command == "comfyui" && action == "asset-hash-exists"))
                options_description.add(cu_asset_hash_options);
            if (all_options || (command == "comfyui" && action == "object-info")) options_description.add(cu_node_class_options);
            if (all_options || (command == "comfyui" && (action == "models-folder"
                || action == "models-experimental-folder" || action == "model-preview")))
                options_description.add(cu_model_folder_options);
            if (all_options || (command == "comfyui" && action == "model-preview")) options_description.add(cu_model_preview_options);
            if (all_options || (command == "comfyui" && action == "view-metadata")) options_description.add(cu_metadata_folder_options);
            if (all_options || (command == "comfyui" && (action == "userdata-get" || action == "userdata-put"
                || action == "userdata-delete" || action == "userdata-move"))) options_description.add(cu_userdata_path_options);
            if (all_options || (command == "comfyui" && action == "userdata-move")) options_description.add(cu_userdata_destination_options);
            if (all_options || (command == "comfyui" && action == "template-file")) options_description.add(cu_template_path_options);
            if (all_options || (command == "comfyui" && (action == "upload-image" || action == "upload-mask"
                || action == "asset-upload" || action == "userdata-put"))) options_description.add(cu_upload_file_options);
            if (all_options || (command == "comfyui" && action == "events"))
            {
                options_description.add(cu_event_count_options).add(cu_client_id_options);
            }
            if (all_options || (command == "comfyui" && (action == "request" || action == "user-create"
                || action == "userdata-list" || action == "userdata-list-v2" || action == "userdata-put"
                || action == "userdata-move" || action == "jobs" || action == "jobs-cancel"
                || action == "view" || action == "view-metadata" || action == "asset-upload" || action == "asset-create-from-hash"
                || action == "asset-list" || action == "asset-content" || action == "asset-update" || action == "asset-tags-add" || action == "asset-tags-remove"
                || action == "asset-tags" || action == "asset-tags-refine"
                || action == "asset-seed" || action == "asset-export"
                || action == "history" || action == "history-update" || action == "queue-update" || action == "interrupt" || action == "upload-mask"
                || action == "settings-set")))
            {
                options_description.add(cu_json_options);
            }
            return options_description;
        }
    } // namespace command_line
} // namespace hermit
