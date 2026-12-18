#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>

#include "http_target_internal.hpp"

namespace hermit::internal
{
    namespace
    {
        int HexDigit(char value)
        {
            if (value >= '0' && value <= '9') return value - '0';
            if (value >= 'a' && value <= 'f') return value - 'a' + 10;
            if (value >= 'A' && value <= 'F') return value - 'A' + 10;
            return -1;
        }

        bool DecodeNestedEscapes(const std::string& input, std::string& output)
        {
            bool changed{};
            output.clear();
            for (std::size_t index{}; index < input.size(); ++index)
            {
                if (input[index] == '%' && index + 2 < input.size())
                {
                    const int high{ HexDigit(input[index + 1]) };
                    const int low{ HexDigit(input[index + 2]) };
                    if (high >= 0 && low >= 0)
                    {
                        output.push_back(static_cast<char>(high * 16 + low));
                        index += 2;
                        changed = true;
                        continue;
                    }
                }
                output.push_back(input[index]);
            }
            return changed;
        }
    }

    bool IsSafeLocalHttpTarget(std::string_view target)
    {
        if (target.empty() || target.front() != '/' || target.starts_with("//") || target.find('#') != std::string_view::npos
            || target.find('\\') != std::string_view::npos
            || std::any_of(target.begin(), target.end(), [](unsigned char character)
                { return character <= 0x20 || character == 0x7f; })
            || !boost::urls::make_pct_string_view(target)) return false;

        const std::string_view path{ target.substr(0, target.find('?')) };
        std::string decoded{ boost::urls::pct_string_view{ path }.decode() };
        for (unsigned int depth{}; ; ++depth)
        {
            if (decoded.starts_with("//") || decoded.find('\\') != std::string::npos
                || std::any_of(decoded.begin(), decoded.end(), [](unsigned char character)
                    { return character < 0x20 || character == 0x7f; })) return false;
            std::size_t start{};
            while (start <= decoded.size())
            {
                const std::size_t end{ decoded.find('/', start) };
                const std::string_view segment{ decoded.data() + start,
                    (end == std::string::npos ? decoded.size() : end) - start };
                if (segment == "." || segment == "..") return false;
                if (end == std::string::npos) break;
                start = end + 1;
            }
            std::string next;
            if (!DecodeNestedEscapes(decoded, next)) break;
            if (depth >= 7) return false;
            decoded = std::move(next);
        }
        return true;
    }
}
