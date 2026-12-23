#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>

#include <boost/archive/iterators/binary_from_base64.hpp>
#include <boost/archive/iterators/base64_from_binary.hpp>
#include <boost/archive/iterators/transform_width.hpp>

#include "string_utils.hpp"
#include "config.hpp"
#include "platform.hpp"
#if BOOST_OS_WINDOWS
#include "platform/windows/windows_api.hpp"
#endif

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
            const auto needs_escape = [](unsigned char c) { return c < 0x20 || c == '"' || c == '\\'; };
            if (std::none_of(str.begin(), str.end(), needs_escape)) return std::string{ str };
            constexpr char kHexDigits[]{ "0123456789abcdef" };
            std::string result;
            std::size_t size{};
            for (const unsigned char c : str)
            {
                const std::size_t width{ c == '"' || c == '\\' || c == '\b' || c == '\f'
                    || c == '\n' || c == '\r' || c == '\t' ? 2U : c < 0x20 ? 6U : 1U };
                if (width > result.max_size() - size) throw std::length_error{ "JSON string too large" };
                size += width;
            }
            result.resize(size);
            auto out{ result.begin() };

            for (const char c : str)
            {
                switch (c)
                {
                case '"':   *out++ = '\\'; *out++ = '"'; break;
                case '\\':  *out++ = '\\'; *out++ = '\\'; break;
                case '\b':  *out++ = '\\'; *out++ = 'b'; break;
                case '\f':  *out++ = '\\'; *out++ = 'f'; break;
                case '\n':  *out++ = '\\'; *out++ = 'n'; break;
                case '\r':  *out++ = '\\'; *out++ = 'r'; break;
                case '\t':  *out++ = '\\'; *out++ = 't'; break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20)
                    {
                        const auto byte{ static_cast<unsigned char>(c) };
                        *out++ = '\\'; *out++ = 'u'; *out++ = '0'; *out++ = '0';
                        *out++ = kHexDigits[byte >> 4];
                        *out++ = kHexDigits[byte & 0x0f];
                    }
                    else
                    {
                        *out++ = c;
                    }
                    break;
                }
            }

            return result;
        }

        std::string TruncatePromptByConfig(std::string_view prompt, const Config& cfg)
        {
            return TruncatePromptByConfig(prompt, cfg, {});
        }

        std::string TruncatePromptByConfig(std::string_view prompt, const Config& cfg,
            const std::function<int(std::string_view)>& token_counter)
        {
            if (!cfg.llm.backend) throw std::invalid_argument{ "Prompt truncation requires a text backend" };
            const int truncation_length{ cfg.llm.backend->GetTruncationLength() };
            if (truncation_length <= 0)
            {
                return std::string{ prompt };
            }

            const int reserved{ cfg.llm.backend->GetMaxTokens() };
            if (reserved < 0 || reserved >= truncation_length) return {};
            const int budget{ truncation_length - reserved };
            const auto count = [&](std::string_view value)
            {
                const int tokens{ token_counter ? token_counter(value) : cfg.lru_cache.GetTokens(value) };
                if (tokens < 0) throw std::runtime_error{ "Token count must be nonnegative" };
                return tokens;
            };
            // Tokenization across line boundaries is not necessarily additive.
            // Count each actual candidate, keeping its original line separators.
            if (count(prompt) <= budget) return std::string{ prompt };
            std::size_t boundary{ prompt.size() };
            while (boundary != 0)
            {
                boundary = prompt.rfind('\n', boundary - 1);
                if (boundary == std::string_view::npos || boundary == 0) break;
                const auto candidate{ prompt.substr(0, boundary) };
                if (count(candidate) <= budget) return std::string{ candidate };
            }
            return {};
        }

        std::string Base64Encode(std::string_view input)
        {
            using namespace boost::archive::iterators;
            using Iterator = base64_from_binary<transform_width<std::string_view::const_iterator, 6, 8>, char>;
            std::string encoded;
            const std::size_t groups{ input.size() / 3 + (input.size() % 3 != 0) };
            if (groups > encoded.max_size() / 4) throw std::length_error{ "Base64 input too large" };
            if (input.empty()) return encoded;
            encoded.reserve(groups * 4);
            const std::size_t complete_bytes{ input.size() - input.size() % 3 };
            encoded.append(Iterator{ input.begin() }, Iterator{ input.begin() + complete_bytes });
            if (complete_bytes != input.size())
            {
                std::array<char, 3> tail{};
                const std::size_t remaining{ input.size() - complete_bytes };
                std::copy_n(input.begin() + complete_bytes, remaining, tail.begin());
                const std::string_view tail_view{ tail.data(), tail.size() };
                encoded.append(Iterator{ tail_view.begin() }, Iterator{ tail_view.end() });
                std::fill(encoded.end() - static_cast<std::ptrdiff_t>(3 - remaining), encoded.end(), '=');
            }
            return encoded;
        }

        std::string Base64Decode(std::string_view input)
        {
            using namespace boost::archive::iterators;
            using Iterator = transform_width<binary_from_base64<std::string_view::const_iterator>, 8, 6>;

            if (!IsBase64(input, 0)) throw std::invalid_argument{ "Invalid base64" };
            if (input.empty()) return {};
            std::size_t padding_count{};
            while (padding_count < input.size() && input[input.size() - 1 - padding_count] == '=')
            {
                ++padding_count;
            }

            const std::string_view trimmed_input{ input.substr(0, input.size() - padding_count) };
            std::string decoded{ Iterator{ trimmed_input.begin() }, Iterator{ trimmed_input.end() } };

            const std::size_t expected_size{ input.size() / 4 * 3 - padding_count };
            if (decoded.size() > expected_size) decoded.resize(expected_size);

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
                    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/')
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

            std::size_t position{ reverse ? string.size() : 0U };
            std::size_t boundary{ position };
            for (;;)
            {
                std::size_t start{ position };
                std::size_t end{ position };
                if (reverse)
                {
                    const std::size_t newline{ string.substr(0, end).rfind('\n') };
                    start = newline == std::string_view::npos ? 0U : newline + 1U;
                }
                else
                {
                    const std::size_t newline{ string.find('\n', start) };
                    end = newline == std::string_view::npos ? string.size() : newline;
                }
                const std::string_view line{ string.substr(start, end - start) };
                const int next_tokens{ token_counter ? token_counter(line) : cfg.lru_cache.GetTokens(line) };
                if (next_tokens < 0) throw std::runtime_error{ "Token count must be nonnegative" };
                if (max_tokens < result.tokens || next_tokens > max_tokens - result.tokens) break;
                result.tokens += next_tokens;
                boundary = reverse ? start : end;
                if (reverse ? start == 0 : end == string.size()) break;
                position = reverse ? start - 1U : end + 1U;
            }

            const std::string_view accepted{ reverse ? string.substr(boundary) : string.substr(0, boundary) };
            result.str.reserve(accepted.size());
            for (const char character : accepted)
                if (character != '\n') result.str.push_back(character);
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
