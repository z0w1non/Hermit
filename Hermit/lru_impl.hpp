#ifndef HERMIT_LRU_IMPL_HPP
#define HERMIT_LRU_IMPL_HPP

#include <cstdint>
#include <filesystem>
#include <ios>
#include <vector>
#include "nlohmann/json.hpp"
#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "log.hpp"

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

    template<std::size_t Capacity>
    void LruCache<Capacity>::ToFile(const Config& cfg) const
    {
        nlohmann::json cache{ nlohmann::json::array() };
        for (const TokenCountString& element : get<ByLru>())
        {
            cache.push_back({ { "string", element.str }, { "tokens", element.tokens } });
        }
        const nlohmann::json json{ { "cache", std::move(cache) } };
        const std::vector<std::uint8_t> cbor{ nlohmann::json::to_cbor(json) };
        filesystem::WriteFile(cfg, reinterpret_cast<const char*>(cbor.data()), cbor.size(), ".token_cache.bin", std::ios::binary);
    }

    template<std::size_t Capacity>
    void LruCache<Capacity>::ToFile(const Config& cfg, const filesystem::FileWriter& writer) const
    {
        nlohmann::json cache{ nlohmann::json::array() };
        for (const TokenCountString& element : get<ByLru>())
        {
            cache.push_back({ { "string", element.str }, { "tokens", element.tokens } });
        }
        const nlohmann::json json{ { "cache", std::move(cache) } };
        const std::vector<std::uint8_t> cbor{ nlohmann::json::to_cbor(json) };
        filesystem::WriteFile(cfg, reinterpret_cast<const char*>(cbor.data()), cbor.size(), ".token_cache.bin", std::ios::binary, writer);
    }

    template<std::size_t Capacity>
    void LruCache<Capacity>::FromFile(const Config& cfg)
    {
        FromFile(cfg, [](const std::filesystem::path& file, std::ios_base::openmode mode)
        {
            return filesystem::ReadFileToString(file, mode);
        });
    }

    template<std::size_t Capacity>
    void LruCache<Capacity>::FromFile(const Config& cfg, const filesystem::FileReader& reader)
    {
        const std::filesystem::path cache_path{ filesystem::StringToPathByConfig(".token_cache.bin", cfg) };
        try
        {
            const std::string bytes{ reader(cache_path, std::ios::binary) };
            const std::vector<std::uint8_t> cbor{ bytes.begin(), bytes.end() };
            const nlohmann::json json{ nlohmann::json::from_cbor(cbor) };
            if (!json.is_object() || !json.contains("cache") || !json["cache"].is_array()) return;
            LruCache temp_lru_cache{ callback_ };
            for (const nlohmann::json& cache : json["cache"])
            {
                if (cache.is_object() && cache.contains("string") && cache.contains("tokens"))
                    temp_lru_cache.insert({ cache["string"].get<std::string>(), cache["tokens"].get<int>() });
            }
            *this = std::move(temp_lru_cache);
        }
        catch (const FileOpenException&)
        {
            return;
        }
        catch (const nlohmann::json::exception& e)
        {
            HERMIT_LOG(warning) << boost::diagnostic_information(e);
        }
    }
}

#endif
