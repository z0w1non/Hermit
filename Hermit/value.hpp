#ifndef HERMIT_VALUE_HPP
#define HERMIT_VALUE_HPP

#include <map>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hermit
{
    template<typename Key, typename T, typename Compare = std::less<>, typename Allocator = std::allocator<std::pair<const Key, T>>>
    using TransparentMap = std::map<Key, T, Compare>;
    template<typename T> using StringMap = std::map<std::string, T, std::less<>>;
    template<typename T> using StringViewMap = std::map<std::string_view, T, std::less<>>;
    template<typename Key, typename T, typename Allocator = std::allocator<std::pair<const Key, T>>>
    using TransparentUnorderedMap = std::unordered_map<Key, T, std::hash<Key>, std::equal_to<>, Allocator>;
    struct StringHash
    {
        // Required by the standard library for heterogeneous unordered lookup.
        using is_transparent = void;
        std::size_t operator()(std::string_view sv) const noexcept;
        std::size_t operator()(const std::string& s) const noexcept;
        std::size_t operator()(const char* s) const noexcept;
    };
    template<typename T> using StringUnorderedMap = std::unordered_map<std::string, T, StringHash, std::equal_to<>>;
    template<typename T> using StringViewUnorderedMap = std::unordered_map<std::string_view, T, StringHash, std::equal_to<>>;
}

#endif
