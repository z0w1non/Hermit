#ifndef HERMIT_PATH_SEGMENT_INTERNAL_HPP
#define HERMIT_PATH_SEGMENT_INTERNAL_HPP

#include <algorithm>
#include <string_view>

namespace hermit::internal
{
    // IDs are passed to URL segment encoders as raw strings.
    inline bool IsSafeIdentifierSegment(std::string_view value)
    {
        if (value.empty() || std::any_of(value.begin(), value.end(), [](unsigned char character)
            { return character < 0x20 || character == 0x7f || character == '\\'; })) return false;
        while (!value.empty())
        {
            const auto separator{ value.find('/') };
            const auto component{ value.substr(0, separator) };
            if (component == "." || component == "..") return false;
            if (separator == std::string_view::npos) break;
            value.remove_prefix(separator + 1);
        }
        return true;
    }
}

#endif
