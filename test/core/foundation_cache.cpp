#include <string>
#include <string_view>
#include <gtest/gtest.h>

#include "lru.hpp"
#include "lru_impl.hpp"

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
