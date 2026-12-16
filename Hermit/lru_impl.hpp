#ifndef HERMIT_LRU_IMPL_HPP
#define HERMIT_LRU_IMPL_HPP

#include <string>
#include <string_view>

#include "lru.hpp"

namespace hermit
{
    template<std::size_t Capacity>
    LruCache<Capacity>::LruCache(const LruCache::Callback& callback)
        : callback_{ callback }
    {
    }

    template<std::size_t Capacity>
    int LruCache<Capacity>::GetTokens(std::string_view str)
    {
        int tokens{};
        if (const LruCache::const_iterator iter{ get<ByKey>().find(str) }; iter != get<ByKey>().end())
        {
            tokens = iter->tokens;
            get<ByLru>().relocate(get<ByLru>().end(), get<ByLru>().iterator_to(*iter));
        }
        else
        {
            tokens = callback_(str);
            insert({ std::string{ str }, tokens });
        }
        if (size() > kCapacity)
        {
            get<ByLru>().pop_front();
        }
        return tokens;
    }

}

#endif
