#ifndef HERMIT_UUID_INTERNAL_HPP
#define HERMIT_UUID_INTERNAL_HPP

#include <algorithm>
#include <stdexcept>
#include <string_view>

#include <boost/uuid/string_generator.hpp>

namespace hermit::internal
{
    inline bool IsCanonicalUuid(std::string_view value, bool lowercase_only = false)
    {
        if (value.size() != 36) return false;
        if (lowercase_only && std::any_of(value.begin(), value.end(), [](char character)
            { return character >= 'A' && character <= 'F'; })) return false;
        try
        {
            static_cast<void>(boost::uuids::string_generator{}(value.begin(), value.end()));
            return true;
        }
        catch (const std::runtime_error&)
        {
            return false;
        }
    }
}

#endif
