#ifndef HERMIT_CONFIG_HPP
#define HERMIT_CONFIG_HPP

#include <string>
#include <vector>

#include "context.hpp"
#include "lru.hpp"
#include "app_types.hpp"
#include "llm_config.hpp"
#include "tg_kc_config.hpp"
#include "sd_config.hpp"
#include "media_config.hpp"
#include "aux_config.hpp"
#include "log_types.hpp"

namespace hermit
{
    struct Config;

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
        bool verbose{};
        bool allow_process_exec{};
        int number_iterations{};
        std::vector<std::string> user_defined_variables;
        std::vector<std::string> phases;

        int seed{};

        unsigned int timeout_connect{};
        unsigned int timeout_request{};

        LlmParameters llm;
        TgParameters tg;
        KcParameters kc;
        SdParameters sd;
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
