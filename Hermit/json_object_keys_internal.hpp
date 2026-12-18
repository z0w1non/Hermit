#ifndef HERMIT_JSON_OBJECT_KEYS_INTERNAL_HPP
#define HERMIT_JSON_OBJECT_KEYS_INTERNAL_HPP

#include <string>

#include <nlohmann/json.hpp>

namespace hermit::internal
{
    nlohmann::json ParseJsonWithUniqueKeys(const std::string& text);
    nlohmann::ordered_json ParseOrderedJsonWithUniqueKeys(const std::string& text);
}

#endif
