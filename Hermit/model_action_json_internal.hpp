#ifndef HERMIT_MODEL_ACTION_JSON_INTERNAL_HPP
#define HERMIT_MODEL_ACTION_JSON_INTERNAL_HPP

#include <string>

#include <nlohmann/json.hpp>

namespace hermit::llm::internal
{
    nlohmann::json ParseModelActionJson(const std::string& text);
}

#endif
