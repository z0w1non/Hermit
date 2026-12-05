#ifndef HERMIT_CORE_HPP
#define HERMIT_CORE_HPP

#include <string>
#include <string_view>

#include "config.hpp"
#include "app_types.hpp"
#include "context.hpp"
#include "stable_diffusion_config.hpp"
#include "llm_types.hpp"

namespace hermit
{
    std::string ValueToString(const Value& value);
    std::string ValueReferenceToString(const ValueReference& value_reference);
    CommandMode StringToCommandMode(std::string_view name);
    StableDiffusionMode StringToStableDiffusionMode(std::string_view name);
    std::string StableDiffusionModeToTarget(StableDiffusionMode mode, const Config& cfg);
    LlmMode StringToLlmMode(std::string_view name);
    std::string LlmModeToTarget(LlmMode mode, const Config& cfg);
}

#endif
