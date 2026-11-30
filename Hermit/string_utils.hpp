#ifndef HERMIT_STRING_UTILS_HPP
#define HERMIT_STRING_UTILS_HPP

#include <string>
#include <string_view>
#include <vector>
#include <functional>
#include <boost/archive/iterators/base64_from_binary.hpp>
#include <boost/archive/iterators/binary_from_base64.hpp>
#include <boost/archive/iterators/transform_width.hpp>
#include "nlohmann/json.hpp"
#include "context.hpp"

namespace hermit
{
    struct Config;
    namespace string_utils
    {
    std::string UnescapeString(std::string_view str);
    template<typename T>
    T UnescapeStrings(const T& strings)
    {
        T temp{ strings };
        for (auto& str : temp)
        {
            str = UnescapeString(str);
        }
        return temp;
    }
    std::string JsonEscapeString(std::string_view str);
    std::string TruncatePromptByConfig(std::string_view prompt, const Config& cfg);
    std::string TruncatePromptByConfig(std::string_view prompt, const Config& cfg,
        const std::function<int(std::string_view)>& token_counter);
    std::string Base64Encode(std::string_view encoded_string);
    std::string Base64Decode(std::string_view encoded_string);
    bool IsBase64(std::string_view str, std::size_t threshold);
    bool HasBase64(const nlohmann::json& json, std::size_t threshold);
    std::string ConsoleStringToU8String(std::string_view input);
    TokenCountString TruncateByTokens(std::string_view string, int max_tokens, const Config& cfg, bool reverse);
    TokenCountString TruncateByTokens(std::string_view string, int max_tokens, const Config& cfg, bool reverse,
        const std::function<int(std::string_view)>& token_counter);
    void TruncatePrompt(std::string_view string, const Config& cfg, bool reverse, std::string& result, int& remaining_tokens);
    }
}

#endif
