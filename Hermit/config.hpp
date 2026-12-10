#ifndef HERMIT_CONFIG_HPP
#define HERMIT_CONFIG_HPP

#include <optional>
#include <string>
#include <vector>

#include "context.hpp"
#include "lru.hpp"
#include "app_types.hpp"
#include "llm_config.hpp"
#include "tg_kc_config.hpp"
#include "stable_diffusion_config.hpp"
#include "media_config.hpp"
#include "aux_config.hpp"
#include "log_types.hpp"

namespace hermit
{
    struct Config;

    struct TextGenerationOptions
    {
        std::optional<int> max_tokens;
        std::optional<double> temperature;
        std::optional<double> top_p;
        std::optional<double> presence_penalty;
        std::optional<double> frequency_penalty;
        std::optional<int> seed;
    };

    struct BackendConnectionParameters
    {
        std::string host{ "localhost" };
        std::string port{ "5000" };
        std::string api_key;
    };

    LlmMode StringToLlmMode(std::string_view name);

    std::string LlmModeToTarget(LlmMode mode, const Config& cfg);

    struct Config
    {
        using Cache = LruCache<1000>;

        CommandMode command_mode;
        std::string base_path;
        log::SeverityLevel log_level{ log::SeverityLevel::kInfo };
        std::string log_file;
        std::string config_file;
        std::string http_headers;
        bool verbose{};
        bool allow_process_exec{};
        int number_iterations{ 1 };
        std::vector<std::string> user_defined_variables;
        std::vector<std::string> phases;

        int seed{ -1 };

        unsigned int timeout_connect{};
        unsigned int timeout_request{};

        TextGenerationOptions text_generation;
        BackendConnectionParameters backend_connection;
        LlmParameters llm;
        OllamaParameters ollama;
        VllmServerParameters vllm;
        VllmOmniVoiceParameters vllm_omni_voice;
        VllmOmniVideoParameters vllm_omni_video;
        VllmOmniDuplexParameters vllm_omni_duplex;
        LlamaCppParameters llama_cpp;
        TgParameters tg;
        KcParameters kc;
        StableDiffusionParameters stable_diffusion;
        SbParameters sb;
        CuParameters cu;
        PngParameters png;
        ProcessParameters proc;

        mutable Cache lru_cache{ MakeLruCacheCallback() };
        Context ctx;

        Cache::Callback MakeLruCacheCallback();
    };

}

#endif
