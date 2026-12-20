#include "json_object_keys_internal.hpp"

#include <cstddef>
#include <set>
#include <stdexcept>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace hermit::internal
{
    template <typename Json>
    static Json ParseJsonWithUniqueKeysImpl(std::string_view text)
    {
        if (text.empty()) text = "";
        std::vector<std::set<std::string>> keys;
        const auto callback = [&keys](int depth, typename Json::parse_event_t event, Json& value)
        {
            using Event = typename Json::parse_event_t;
            if (depth > 128) throw std::invalid_argument{ "JSON nesting exceeds 128 levels" };
            const auto index{ static_cast<std::size_t>(depth) };
            if (event == Event::object_start)
            {
                if (keys.size() <= index + 1) keys.resize(index + 2);
                keys[index + 1].clear();
            }
            else if (event == Event::key && !keys.at(index).insert(value.template get_ref<const std::string&>()).second)
            {
                throw std::invalid_argument{ "Duplicate JSON object key" };
            }
            return true;
        };
        return Json::parse(text.begin(), text.end(), callback);
    }

    nlohmann::json ParseJsonWithUniqueKeys(std::string_view text)
    {
        return ParseJsonWithUniqueKeysImpl<nlohmann::json>(text);
    }

    nlohmann::ordered_json ParseOrderedJsonWithUniqueKeys(std::string_view text)
    {
        return ParseJsonWithUniqueKeysImpl<nlohmann::ordered_json>(text);
    }
}
