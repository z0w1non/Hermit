#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <gtest/gtest.h>

#include "config.hpp"
#include "filesystem.hpp"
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

TEST(lru_cache, persists_entries_and_capacity_through_cbor_file)
{
    using Cache = hermit::LruCache<2>;
    const std::filesystem::path base_path{ std::filesystem::temp_directory_path() / "hermit_lru_persistence_test" };
    std::filesystem::remove_all(base_path);
    hermit::Config cfg;
    cfg.base_path = base_path.string();
    int callback_count{};
    const auto callback{ [&callback_count](std::string_view value) { ++callback_count; return static_cast<int>(value.size()); } };

    Cache cache{ callback };
    EXPECT_EQ(cache.GetTokens("one"), 3);
    EXPECT_EQ(cache.GetTokens("two"), 3);
    cache.ToFile(cfg);

    Cache restored{ callback };
    restored.FromFile(cfg);
    EXPECT_EQ(restored.GetTokens("one"), 3);
    EXPECT_EQ(restored.GetTokens("two"), 3);
    EXPECT_EQ(callback_count, 2);
    restored.GetTokens("three");
    restored.GetTokens("one");
    EXPECT_EQ(callback_count, 4);
    std::filesystem::remove_all(base_path);
}

TEST(lru_cache, persists_and_restores_through_injected_storage)
{
    using Cache = hermit::LruCache<2>;
    hermit::Config cfg;
    cfg.base_path = "memory-store";
    Cache cache{ [](std::string_view value) { return static_cast<int>(value.size()); } };
    EXPECT_EQ(cache.GetTokens("stored"), 6);
    std::filesystem::path stored_path;
    std::string stored_bytes;
    const hermit::filesystem::FileWriter writer{ [&stored_path, &stored_bytes](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode mode)
    {
        stored_path = path;
        EXPECT_EQ(mode, std::ios::binary);
        stored_bytes.assign(data, size);
    } };

    cache.ToFile(cfg, writer);

    EXPECT_EQ(stored_path, std::filesystem::path{ "memory-store/.token_cache.bin" });
    ASSERT_FALSE(stored_bytes.empty());
    Cache restored{ [](std::string_view) { return -1; } };
    const hermit::filesystem::FileReader reader{ [&stored_path, &stored_bytes](const std::filesystem::path& path,
        std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, stored_path);
        EXPECT_EQ(mode, std::ios::binary);
        return stored_bytes;
    } };
    restored.FromFile(cfg, reader);
    EXPECT_EQ(restored.GetTokens("stored"), 6);

    const hermit::filesystem::FileReader corrupt_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "corrupt cbor" };
    } };
    EXPECT_NO_THROW(restored.FromFile(cfg, corrupt_reader));
    EXPECT_EQ(restored.GetTokens("stored"), 6);
}

TEST(lru_cache, ignores_empty_or_corrupt_persistence_without_discarding_entries)
{
    using Cache = hermit::LruCache<2>;
    const std::filesystem::path base_path{ std::filesystem::temp_directory_path() / "hermit_lru_corrupt_test" };
    std::filesystem::remove_all(base_path);
    std::filesystem::create_directories(base_path);
    hermit::Config cfg;
    cfg.base_path = base_path.string();
    Cache cache{ [](std::string_view value) { return static_cast<int>(value.size()); } };
    cache.GetTokens("preserved");
    {
        std::ofstream empty_file{ base_path / ".token_cache.bin", std::ios::binary };
    }
    EXPECT_NO_THROW(cache.FromFile(cfg));
    EXPECT_EQ(cache.GetTokens("preserved"), 9);
    {
        std::ofstream file{ base_path / ".token_cache.bin", std::ios::binary };
        file << "invalid cbor";
    }

    EXPECT_NO_THROW(cache.FromFile(cfg));
    EXPECT_EQ(cache.GetTokens("preserved"), 9);
    std::filesystem::remove_all(base_path);
}
