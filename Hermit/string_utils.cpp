#include "string_utils.hpp"
#include "config.hpp"
#include "platform.hpp"
#if BOOST_OS_WINDOWS
#include "platform/windows/windows_api.hpp"
#endif

#include <boost/algorithm/string.hpp>

namespace hermit
{
    namespace string_utils
    {
        std::string UnescapeString(std::string_view str)
        {
            std::string result;
            result.reserve(str.size());

            bool in_escape{};

            for (const char c : str)
            {
                if (in_escape)
                {
                    switch (c)
                    {
                    case '\"': result += '\"'; break;
                    case '\'': result += '\''; break;
                    case '\\': result += '\\'; break;
                    case 'a':  result += '\a'; break;
                    case 'b':  result += '\b'; break;
                    case 'f':  result += '\f'; break;
                    case 'n':  result += '\n'; break;
                    case 'r':  result += '\r'; break;
                    case 't':  result += '\t'; break;
                    default:
                        result += '\\';
                        result += c;
                        break;
                    }
                    in_escape = false;
                }
                else
                {
                    if (c == '\\')
                    {
                        in_escape = true;
                    }
                    else
                    {
                        result += c;
                    }
                }
            }

            if (in_escape)
            {
                result += '\\';
            }

            return result;
        }

        std::string JsonEscapeString(std::string_view str)
        {
            constexpr std::size_t kEscapeOverheadDenominator{ 8 };
            std::string result;
            result.reserve(str.size() + str.size() / kEscapeOverheadDenominator);

            for (const char c : str)
            {
                switch (c)
                {
                case '"':   result += "\\\""; break;
                case '\\':  result += "\\\\"; break;
                case '\b':  result += "\\b"; break;
                case '\f':  result += "\\f"; break;
                case '\n':  result += "\\n"; break;
                case '\r':  result += "\\r"; break;
                case '\t':  result += "\\t"; break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20)
                    {
                        char buf[7];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                        result.append(buf, std::size(buf) - 1);
                    }
                    else
                    {
                        result.push_back(c);
                    }
                    break;
                }
            }

            return result;
        }

        std::string TruncatePromptByConfig(std::string_view prompt, const Config& cfg)
        {
            const int truncation_length{ cfg.llm.backend->GetTruncationLength() };
            if (truncation_length <= 0)
            {
                return std::string{ prompt };
            }

            std::string result;
            int remaining_tokens{ truncation_length - cfg.llm.backend->GetMaxTokens() };
            TruncatePrompt(prompt, cfg, false, result, remaining_tokens);
            return result;
        }

        std::string TruncatePromptByConfig(std::string_view prompt, const Config& cfg,
            const std::function<int(std::string_view)>& token_counter)
        {
            const int truncation_length{ cfg.llm.backend->GetTruncationLength() };
            if (truncation_length <= 0)
            {
                return std::string{ prompt };
            }

            std::string result;
            int remaining_tokens{ truncation_length - cfg.llm.backend->GetMaxTokens() };
            const TokenCountString truncated{ TruncateByTokens(prompt, remaining_tokens, cfg, false, token_counter) };
            result += truncated.str;
            return result;
        }

        std::string Base64Encode(std::string_view input)
        {
            using namespace boost::archive::iterators;
            using Iterator = base64_from_binary<transform_width<std::string::const_iterator, 6, 8>>;

            const std::size_t missing_size{ (3 - input.size() % 3) % 3 };
            std::string padded_input{ input };
            padded_input.append(missing_size, '\0');

            std::string encoded{ Iterator{ padded_input.begin() }, Iterator{ padded_input.end() } };
            if (missing_size > 0)
            {
                encoded.replace(encoded.size() - missing_size, missing_size, missing_size, '=');
            }
            return encoded;
        }

        std::string Base64Decode(std::string_view input)
        {
            using namespace boost::archive::iterators;
            using Iterator = transform_width<binary_from_base64<std::string_view::const_iterator>, 8, 6>;

            std::size_t padding_count{};
            while (padding_count < input.size() && input[input.size() - 1 - padding_count] == '=')
            {
                ++padding_count;
            }

            const std::string_view trimed_input{ input.substr(0, input.size() - padding_count) };
            std::string decoded{ Iterator{ input.begin() }, Iterator{ input.end() } };

            std::size_t expected_size{ input.size() / 4 * 3 - padding_count };
            if (decoded.size() > expected_size)
            {
                decoded.resize(expected_size);
            }

            return decoded;
        }

        bool IsBase64(std::string_view str, std::size_t threshold)
        {
            if (str.size() >= threshold && str.size() % 4 == 0)
            {
                std::size_t padding_count{};
                for (std::size_t i{}; i < str.size(); ++i)
                {
                    const char c{ str[i] };
                    if (std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '/')
                    {
                        if (padding_count > 0)
                        {
                            return false;
                        }
                    }
                    else if (c == '=')
                    {
                        ++padding_count;
                        if (padding_count > 2 || i < str.size() - 2U)
                        {
                            return false;
                        }
                    }
                    else
                    {
                        return false;
                    }
                }
                return true;
            }
            return false;
        }

        bool HasBase64(const nlohmann::json& json, std::size_t threshold)
        {
            if (json.is_array())
            {
                for (const auto& value : json)
                {
                    if (HasBase64(value, threshold))
                    {
                        return true;
                    }
                }
            }
            else if (json.is_object())
            {
                for (const auto& [key, value] : json.items())
                {
                    if (HasBase64(value, threshold))
                    {
                        return true;
                    }
                }
            }
            else if (json.is_string())
            {
                const std::string_view str{ json.get_ref<const std::string&>() };
                if (IsBase64(str, threshold))
                {
                    return true;
                }
            }
            return false;
        }

        std::string ConsoleStringToU8String(std::string_view input)
        {
#if BOOST_OS_WINDOWS
            if (input.empty())
            {
                return std::string{};
            }

            const UINT cp{ GetConsoleOutputCP() };
            if (cp == CP_UTF8)
            {
                return std::string{ input };
            }

            const int wstring_length{ MultiByteToWideChar(cp, 0, input.data(), static_cast<int>(input.size()), nullptr, 0) };
            if (wstring_length <= 0)
            {
                return std::string{ input };
            }

            std::wstring wstring(wstring_length, L'\0');
            MultiByteToWideChar(cp, 0, input.data(), static_cast<int>(input.size()), wstring.data(), wstring_length);

            const int u8string_length{ WideCharToMultiByte(CP_UTF8, 0, wstring.data(), wstring_length, nullptr, 0, nullptr, nullptr) };
            if (u8string_length <= 0)
            {
                return std::string{ input };
            }

            std::string u8_string(u8string_length, '\0');
            WideCharToMultiByte(CP_UTF8, 0, wstring.data(), wstring_length, u8_string.data(), u8string_length, nullptr, nullptr);

            return u8_string;
#else
            return std::string{ input };
#endif
        }

        TokenCountString TruncateByTokens(std::string_view string, int max_tokens, const Config& cfg, bool reverse)
        {
            return TruncateByTokens(string, max_tokens, cfg, reverse, {});
        }

        TokenCountString TruncateByTokens(std::string_view string, int max_tokens, const Config& cfg, bool reverse,
            const std::function<int(std::string_view)>& token_counter)
        {
            TokenCountString result;

            std::vector<std::string> lines;
            boost::split(lines, string, boost::is_any_of("\n"));
            std::vector<std::string> temp;

            const auto truncate = [&](auto first, auto last)
                {
                    for (; first != last; ++first)
                    {
                        const int next_tokens{ token_counter ? token_counter(*first) : cfg.lru_cache.GetTokens(*first) };
                        if (result.tokens + next_tokens > max_tokens)
                        {
                            break;
                        }
                        temp.push_back(*first);
                        result.tokens += next_tokens;
                    }
                };

            if (reverse)
            {
                truncate(lines.rbegin(), lines.rend());
                std::reverse(temp.begin(), temp.end());
            }
            else
            {
                truncate(lines.begin(), lines.end());
            }

            for (const std::string& line : temp)
            {
                result.str += line;
            }

            return result;
        }

        void TruncatePrompt(std::string_view string, const Config& cfg, bool reverse, std::string& result, int& remaining_tokens)
        {
            const TokenCountString cruncated{ TruncateByTokens(string, remaining_tokens, cfg, reverse) };
            result += cruncated.str;
            remaining_tokens -= cruncated.tokens;
        }
    } // namespace string_utils
} // namespace Hermit
