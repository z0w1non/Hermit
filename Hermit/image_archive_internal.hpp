#ifndef HERMIT_IMAGE_ARCHIVE_INTERNAL_HPP
#define HERMIT_IMAGE_ARCHIVE_INTERNAL_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_set>

#include <boost/endian/conversion.hpp>

namespace hermit::llm::internal
{
    // Inspect the ZIP directory without extracting or trusting member names as paths.
    inline bool HasImageArchiveCount(std::string_view bytes, std::size_t expected, std::string_view format)
    {
        const auto word = [bytes](std::size_t offset) -> std::uint16_t
        {
            return boost::endian::endian_load<std::uint16_t, 2, boost::endian::order::little>(
                reinterpret_cast<const unsigned char*>(bytes.data() + offset));
        };
        const auto dword = [bytes](std::size_t offset) -> std::uint32_t
        {
            return boost::endian::endian_load<std::uint32_t, 4, boost::endian::order::little>(
                reinterpret_cast<const unsigned char*>(bytes.data() + offset));
        };
        if (bytes.size() < 22) return false;
        const std::size_t first{ bytes.size() > 65557 ? bytes.size() - 65557 : 0 };
        std::size_t end{ bytes.size() - 22 };
        while (true)
        {
            if (dword(end) == 0x06054b50 && word(end + 20) == bytes.size() - end - 22) break;
            if (end == first) return false;
            --end;
        }
        if (word(end + 4) || word(end + 6) || word(end + 8) != word(end + 10)) return false;
        const std::size_t entries{ word(end + 10) };
        const std::size_t directory_size{ dword(end + 12) };
        std::size_t cursor{ dword(end + 16) };
        if (entries == 0xffff || directory_size == 0xffffffffU || cursor == 0xffffffffU) return false;
        if (cursor > end || directory_size != end - cursor) return false;
        std::size_t images{};
        std::unordered_set<std::string_view> names;
        for (std::size_t index{}; index < entries; ++index)
        {
            if (cursor > end || end - cursor < 46 || dword(cursor) != 0x02014b50) return false;
            const std::size_t name_size{ word(cursor + 28) };
            const std::size_t extra_size{ word(cursor + 30) };
            const std::size_t comment_size{ word(cursor + 32) };
            const std::size_t record_size{ 46 + name_size + extra_size + comment_size };
            if (record_size > end - cursor || word(cursor + 34) != 0) return false;
            const std::size_t local{ dword(cursor + 42) };
            if (local > dword(end + 16) || dword(end + 16) - local < 30 || dword(local) != 0x04034b50) return false;
            const std::string_view name{ bytes.substr(cursor + 46, name_size) };
            const std::size_t local_name_size{ word(local + 26) };
            const std::size_t local_extra_size{ word(local + 28) };
            if (local_name_size != name_size || local_name_size + local_extra_size > dword(end + 16) - local - 30
                || bytes.substr(local + 30, local_name_size) != name || !names.insert(name).second) return false;
            const std::size_t data_start{ local + 30 + local_name_size + local_extra_size };
            if (dword(cursor + 20) > dword(end + 16) - data_start) return false;
            const auto suffix = [&name](std::string_view extension)
            {
                if (name.size() <= extension.size()) return false;
                const auto tail{ name.substr(name.size() - extension.size()) };
                for (std::size_t i{}; i < tail.size(); ++i)
                {
                    const char c{ tail[i] };
                    if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c) != extension[i]) return false;
                }
                return true;
            };
            if ((format == "png" && suffix(".png")) || (format == "jpeg" && (suffix(".jpg") || suffix(".jpeg")))
                || (format == "webp" && suffix(".webp"))) ++images;
            cursor += record_size;
        }
        return cursor == end && images == expected;
    }
}

#endif
