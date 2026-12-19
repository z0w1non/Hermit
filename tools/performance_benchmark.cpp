#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "string_utils.hpp"

namespace
{
    std::string ReferenceEscape(std::string_view input)
    {
        std::string result;
        result.reserve(input.size() + input.size() / 8);
        for (unsigned char c : input)
        {
            switch (c)
            {
            case '"': result.push_back('\\'); result.push_back('"'); break;
            case '\\': result += "\\\\"; break;
            case '\b': result += "\\b"; break;
            case '\f': result += "\\f"; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default:
                if (c < 32)
                {
                    char buffer[7];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned int>(c));
                    result.append(buffer, 6);
                }
                else result.push_back(static_cast<char>(c));
            }
        }
        return result;
    }
}

int main()
{
    for (const std::string input : { std::string(65536, 'a'), std::string(65536, '"') })
    {
        if (ReferenceEscape(input) != hermit::string_utils::JsonEscapeString(input)) return 1;
        for (bool optimized : { false, true })
        {
            std::vector<double> times;
            std::size_t checksum{};
            for (int round = 0; round < 12; ++round)
            {
                const auto start = std::chrono::steady_clock::now();
                for (int i = 0; i < 256; ++i)
                    checksum += (optimized ? hermit::string_utils::JsonEscapeString(input) : ReferenceEscape(input)).size();
                const auto end = std::chrono::steady_clock::now();
                if (round >= 2) times.push_back(std::chrono::duration<double, std::milli>(end - start).count());
            }
            std::sort(times.begin(), times.end());
            std::cout << (input.front() == 'a' ? "plain" : "escaped") << (optimized ? " current " : " baseline ")
                << "median_ms=" << (times[4] + times[5]) / 2 << " range=" << times.front() << ".." << times.back()
                << " checksum=" << checksum << '\n';
        }
    }
}
