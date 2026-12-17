#ifndef HERMIT_STREAM_BUFFER_INTERNAL_HPP
#define HERMIT_STREAM_BUFFER_INTERNAL_HPP

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

namespace hermit::llm::internal
{
    inline constexpr std::size_t kMaxPendingEventBytes{ 16 * 1024 * 1024 };

    inline void AppendStreamEvent(std::string& buffer, std::string_view chunk)
    {
        if (buffer.size() > kMaxPendingEventBytes || chunk.size() > kMaxPendingEventBytes - buffer.size())
            throw std::length_error{ "Stream event exceeds the 16 MiB limit" };
        buffer.append(chunk);
    }
}

#endif
