#ifndef HERMIT_LRU_HPP
#define HERMIT_LRU_HPP

#include <functional>
#include <string_view>
#include <boost/multi_index_container.hpp>
#include <boost/multi_index/hashed_index.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/sequenced_index.hpp>
#include "context.hpp"
#include "filesystem.hpp"

namespace hermit
{
    struct Config;
    namespace detail::lru_cache
    {
        struct ByKey {};
        struct ByLru {};
        using KeyIndex = boost::multi_index::hashed_unique<boost::multi_index::tag<ByKey>, boost::multi_index::member<TokenCountString, std::string, &TokenCountString::str>, StringHash, std::equal_to<std::string_view>>;
        using LruSequencedIndex = boost::multi_index::sequenced<boost::multi_index::tag<ByLru>>;
        using Indices = boost::multi_index::indexed_by<KeyIndex, LruSequencedIndex>;
        using Base = boost::multi_index::multi_index_container<TokenCountString, Indices>;
    }
    template<std::size_t Capacity>
    struct LruCache : private detail::lru_cache::Base
    {
        using ByKey = detail::lru_cache::ByKey;
        using ByLru = detail::lru_cache::ByLru;
        using Callback = std::function<int(std::string_view)>;
        static constexpr std::size_t kCapacity{ Capacity };
        LruCache(const Callback& callback);
        LruCache(const LruCache&) = default;
        LruCache(LruCache&&) = default;
        LruCache& operator=(const LruCache&) = default;
        LruCache& operator=(LruCache&&) = default;
        int GetTokens(std::string_view str);
        void ToFile(const Config& cfg) const;
        void ToFile(const Config& cfg, const filesystem::FileWriter& writer) const;
        void FromFile(const Config& cfg);
        void FromFile(const Config& cfg, const filesystem::FileReader& reader);
    private:
        Callback callback_;
    };

}

#endif
