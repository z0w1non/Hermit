#ifndef HERMIT_CORE_HPP
#define HERMIT_CORE_HPP

#include <string>
#include <string_view>

#include "config.hpp"
#include "app_types.hpp"
#include "context.hpp"
#include "sd_config.hpp"
#include "llm_types.hpp"

namespace hermit
{
    std::string ValueToString(const Value& value);
    std::string ValueReferenceToString(const ValueReference& value_reference);
    CommandMode StringToCommandMode(std::string_view name);
    SdMode StringToSdMode(std::string_view name);
    std::string SdModeToTarget(SdMode mode, const Config& cfg);
    LlmMode StringToLlmMode(std::string_view name);
    std::string LlmModeToTarget(LlmMode mode, const Config& cfg);
}

#endif
