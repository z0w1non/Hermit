#include <cmath>
#include <string>

#include <boost/program_options.hpp>

#include "config.hpp"
#include "command_line_ollama_generation_options_internal.hpp"

namespace hermit
{
    namespace command_line
    {
        namespace detail
        {
            void AddOllamaGenerationOptions(Config& cfg, boost::program_options::options_description& options_description)
            {
                namespace po = boost::program_options;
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
    
                    options_description.add(ollama_generation_options);
            }
        }
    }
}