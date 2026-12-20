#ifndef HERMIT_JSON_OBJECT_KEYS_INTERNAL_HPP
#define HERMIT_JSON_OBJECT_KEYS_INTERNAL_HPP

#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace hermit::internal
{
    nlohmann::json ParseJsonWithUniqueKeys(std::string_view text);
    nlohmann::ordered_json ParseOrderedJsonWithUniqueKeys(std::string_view text);
}

#endif
