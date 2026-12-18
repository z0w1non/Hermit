#ifndef HERMIT_HTTP_HEADERS_INTERNAL_HPP
#define HERMIT_HTTP_HEADERS_INTERNAL_HPP

#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

#include "public_types.hpp"

namespace hermit::public_api::internal
{
    inline bool HttpHeaderNameEquals(std::string_view name, std::string_view expected)
    {
        return name.size() == expected.size() && std::equal(name.begin(), name.end(), expected.begin(),
            [](unsigned char left, unsigned char right) { return std::tolower(left) == std::tolower(right); });
    }

    inline bool HasHttpHeader(const HttpRequestData& request, std::string_view name)
    {
        return std::any_of(request.headers.begin(), request.headers.end(), [name](const auto& header)
        {
            return HttpHeaderNameEquals(header.first, name);
        });
    }

    inline bool IsValidHttpHeaderValue(std::string_view value)
    {
        return std::none_of(value.begin(), value.end(), [](unsigned char character)
        {
            return (character < 0x20 && character != '\t') || character == 0x7f;
        });
    }

    inline bool HasAuthenticationHeader(const HttpRequestData& request)
    {
        if (request.options.authorization) return true;
        return std::any_of(request.headers.begin(), request.headers.end(), [](const auto& header)
        {
            return HttpHeaderNameEquals(header.first, "authorization") || HttpHeaderNameEquals(header.first, "x-api-key")
                || HttpHeaderNameEquals(header.first, "api-key");
        });
    }

    inline void ValidateHttpHeaders(const HttpRequestData& request)
    {
        if (request.options.authorization && !IsValidHttpHeaderValue(*request.options.authorization))
            throw std::invalid_argument{ "HTTP authorization contains an invalid control character" };
        if (!IsValidHttpHeaderValue(request.content_type))
            throw std::invalid_argument{ "HTTP content type contains an invalid control character" };

        std::set<std::string> names;
        if (request.options.authorization) names.emplace("authorization");
        constexpr std::string_view token_characters{ "!#$%&'*+-.^_`|~" };
        for (const auto& [name, value] : request.headers)
        {
            const bool valid_name{ !name.empty() && std::all_of(name.begin(), name.end(), [token_characters](unsigned char character)
            {
                return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                    || (character >= '0' && character <= '9') || token_characters.find(static_cast<char>(character)) != std::string_view::npos;
            }) };
            if (!valid_name || !IsValidHttpHeaderValue(value))
                throw std::invalid_argument{ "HTTP header contains an invalid name or value" };
            std::string normalized{ name };
            std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char character)
                { return static_cast<char>(std::tolower(character)); });
            if (!names.insert(std::move(normalized)).second)
                throw std::invalid_argument{ "HTTP headers contain a conflicting field" };
        }
    }
}

#endif
