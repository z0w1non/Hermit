#pragma once

#include <string>

#include "nlohmann/json.hpp"

namespace hermit::llm::internal
{
    nlohmann::json ParseGenerationJson(const std::string& text);
    nlohmann::ordered_json ParseOrderedGenerationJson(const std::string& text);
    nlohmann::json ParseResponseJson(const std::string& text);
    nlohmann::json ParseStreamJson(const std::string& text);
}
