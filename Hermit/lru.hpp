#ifndef HERMIT_LRU_HPP
#define HERMIT_LRU_HPP

#include <cstddef>
#include <functional>
#include <memory>
#include <string_view>

namespace hermit
{
    namespace detail
    {
        class TokenCache
        {
        public:
            using Callback = std::function<int(std::string_view)>;
            TokenCache(std::size_t capacity, const Callback& callback);
            TokenCache(const TokenCache& other);
            TokenCache(TokenCache&& other) noexcept;
            TokenCache& operator=(const TokenCache& other);
            TokenCache& operator=(TokenCache&& other) noexcept;
            ~TokenCache();
            int GetTokens(std::string_view str);
        private:
            struct Impl;
            std::unique_ptr<Impl> impl_;
        };
    }

    template<std::size_t Capacity>
    struct LruCache
    {
        using Callback = detail::TokenCache::Callback;
        static constexpr std::size_t kCapacity{ Capacity };
        LruCache(const Callback& callback) : cache_{ Capacity, callback } {}
        int GetTokens(std::string_view str) { return cache_.GetTokens(str); }
    private:
        detail::TokenCache cache_;
    };
}

#endif
