#include "lru.hpp"

#include <string>
#include <boost/multi_index_container.hpp>
#include <boost/multi_index/hashed_index.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/sequenced_index.hpp>

#include "context.hpp"
#include "value.hpp"

namespace hermit::detail
{
    namespace
    {
        struct ByKey {};
        struct ByLru {};
        using KeyIndex = boost::multi_index::hashed_unique<boost::multi_index::tag<ByKey>,
            boost::multi_index::member<TokenCountString, std::string, &TokenCountString::str>,
            StringHash, std::equal_to<std::string_view>>;
        using LruIndex = boost::multi_index::sequenced<boost::multi_index::tag<ByLru>>;
        using Entries = boost::multi_index::multi_index_container<TokenCountString,
            boost::multi_index::indexed_by<KeyIndex, LruIndex>>;
    }

    struct TokenCache::Impl
    {
        std::size_t capacity;
        Callback callback;
        Entries entries;
    };

    TokenCache::TokenCache(std::size_t capacity, const Callback& callback)
        : impl_{ std::make_unique<Impl>(Impl{ capacity, callback, {} }) } {}
    TokenCache::TokenCache(const TokenCache& other)
        : impl_{ other.impl_ ? std::make_unique<Impl>(*other.impl_) : nullptr } {}
    TokenCache::TokenCache(TokenCache&& other) noexcept = default;
    TokenCache& TokenCache::operator=(const TokenCache& other)
    {
        if (this != &other)
        {
            TokenCache copy{ other };
            impl_.swap(copy.impl_);
        }
        return *this;
    }
    TokenCache& TokenCache::operator=(TokenCache&& other) noexcept = default;
    TokenCache::~TokenCache() = default;

    int TokenCache::GetTokens(std::string_view str)
    {
        auto& entries{ impl_->entries };
        auto& keys{ entries.get<ByKey>() };
        auto& order{ entries.get<ByLru>() };
        int tokens{};
        if (const auto iter{ keys.find(str) }; iter != keys.end())
        {
            tokens = iter->tokens;
            order.relocate(order.end(), entries.project<ByLru>(iter));
        }
        else
        {
            tokens = impl_->callback(str);
            entries.insert({ std::string{ str }, tokens });
        }
        if (entries.size() > impl_->capacity) order.pop_front();
        return tokens;
    }
}
