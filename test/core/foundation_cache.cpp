#include <string>
#include <string_view>
#include <gtest/gtest.h>

#include "lru.hpp"

TEST(lru_cache, GetTokens)
{
    using Cache = hermit::LruCache<1>;
    constexpr int factor{ 2 };
    const auto callback{ [](std::string_view str) -> int { return static_cast<int>(str.size()) * factor; } };

    Cache cache{ callback };
    const std::string str{ "test" };
    EXPECT_EQ(cache.GetTokens(str), callback(str));
    EXPECT_EQ(cache.GetTokens(str), callback(str));
}
TEST(lru_cache, lru)
{
    using Cache = hermit::LruCache<3>;
    int count{};
    const auto callback{ [&count](std::string_view str) -> int { return count++; } };

    Cache cache{ callback };
    EXPECT_EQ(cache.GetTokens("a"), 0);
    EXPECT_EQ(cache.GetTokens("a"), 0);
    EXPECT_EQ(cache.GetTokens("b"), 1);
    EXPECT_EQ(cache.GetTokens("b"), 1);
    EXPECT_EQ(cache.GetTokens("a"), 0);
    EXPECT_EQ(cache.GetTokens("b"), 1);
    EXPECT_EQ(cache.GetTokens("c"), 2);
    EXPECT_EQ(cache.GetTokens("c"), 2);
    EXPECT_EQ(cache.GetTokens("d"), 3);
    EXPECT_EQ(cache.GetTokens("a"), 4);
}

TEST(lru_cache, copies_preserve_independent_entries_and_order)
{
    int calls{};
    hermit::LruCache<2> original{ [&calls](std::string_view) { return ++calls; } };
    EXPECT_EQ(original.GetTokens("a"), 1);
    EXPECT_EQ(original.GetTokens("b"), 2);
    auto copy{ original };
    EXPECT_EQ(copy.GetTokens("a"), 1);
    EXPECT_EQ(copy.GetTokens("c"), 3);
    EXPECT_EQ(original.GetTokens("b"), 2);
    EXPECT_EQ(copy.GetTokens("b"), 4);
    EXPECT_EQ(original.GetTokens("a"), 1);
}

TEST(lru_cache, zero_capacity_and_callback_failure)
{
    int calls{};
    hermit::LruCache<0> cache{ [&calls](std::string_view) {
        if (++calls == 1) throw 1;
        return calls;
    } };
    EXPECT_THROW(cache.GetTokens("a"), int);
    EXPECT_EQ(cache.GetTokens("a"), 2);
    EXPECT_EQ(cache.GetTokens("a"), 3);
}
