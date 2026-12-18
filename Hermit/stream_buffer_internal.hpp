#ifndef HERMIT_STREAM_BUFFER_INTERNAL_HPP
#define HERMIT_STREAM_BUFFER_INTERNAL_HPP

#include <cstddef>
#include <algorithm>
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

    // A transport chunk can contain many complete records. Bound the pending
    // record while allowing the consumer to drain complete records between slices.
    template <typename Consumer>
    bool FeedStreamChunks(std::string& pending, std::string_view chunk, Consumer&& consume)
    {
        while (!chunk.empty())
        {
            if (pending.size() >= kMaxPendingEventBytes)
                throw std::length_error{ "Stream event exceeds the 16 MiB limit" };
            const std::size_t size{ std::min(chunk.size(), kMaxPendingEventBytes - pending.size()) };
            const std::size_t previous_size{ pending.size() };
            AppendStreamEvent(pending, chunk.substr(0, size));
            chunk.remove_prefix(size);
            if (!consume(previous_size)) return false;
        }
        return true;
    }

    template <typename Consumer>
    bool FeedStreamLines(std::string& pending, std::string_view chunk, Consumer&& consume)
    {
        return FeedStreamChunks(pending, chunk, [&](std::size_t) { return consume(); });
    }

    inline void NormalizeStreamLineEndings(std::string& buffer, bool rescan_previous, std::size_t search = 0)
    {
        const std::size_t first{ buffer.find("\r\n", search) };
        if (first == std::string::npos) return;
        std::size_t written{ first };
        for (std::size_t read{ first }; read < buffer.size(); ++read)
        {
            const char character{ buffer[read] };
            if (character == '\n' && written != 0 && buffer[written - 1] == '\r')
            {
                --written;
                if (rescan_previous)
                    while (written != 0 && buffer[written - 1] == '\r') --written;
            }
            buffer[written++] = character;
        }
        buffer.resize(written);
    }

    // The existing prefix must already be normalized with rescan_previous enabled.
    // Include its last byte so a CRLF split across chunks is still recognized.
    inline void NormalizeAppendedStreamLineEndings(std::string& buffer, std::size_t previous_size,
        std::size_t* frame_scanned = nullptr)
    {
        const std::size_t first{ buffer.find("\r\n", previous_size == 0 ? 0 : previous_size - 1) };
        if (first == std::string::npos) return;
        if (frame_scanned)
        {
            // Normalization can remove a CR run from the old prefix and create a delimiter.
            std::size_t changed{ first };
            while (changed != 0 && buffer[changed - 1] == '\r') --changed;
            const std::size_t restart{ changed > 3 ? changed - 3 : 0 };
            if (*frame_scanned > restart) *frame_scanned = restart;
        }
        NormalizeStreamLineEndings(buffer, true, first);
    }

    // A single replacement pass can leave CRLF in a CR run. Retain its
    // position so the next pass observes the same residual bytes.
    inline void NormalizeAppendedStreamLineEndingsOnce(std::string& buffer, std::size_t previous_size,
        std::size_t& next_normalize, std::size_t& frame_scanned)
    {
        const std::size_t start{ previous_size == 0 ? 0 : previous_size - 1 };
        const std::size_t first{ buffer.find("\r\n", next_normalize < start ? next_normalize : start) };
        if (first == std::string::npos)
        {
            next_normalize = buffer.size();
            return;
        }
        const std::size_t restart{ first > 4 ? first - 4 : 0 };
        if (frame_scanned > restart) frame_scanned = restart;
        NormalizeStreamLineEndings(buffer, false, first);
        next_normalize = buffer.find("\r\n", first == 0 ? 0 : first - 1);
        if (next_normalize == std::string::npos) next_normalize = buffer.size();
    }

    inline void AdjustStreamSearchAfterConsumption(std::size_t& search, std::size_t before, std::size_t after)
    {
        const std::size_t consumed{ before - after };
        search = search > consumed ? search - consumed : 0;
    }

    // The cursor belongs to this buffer and is retained across append-only calls.
    // Lines include the newline. A false return leaves subsequent lines pending.
    template <typename Consumer>
    bool ConsumeStreamLines(std::string& buffer, std::size_t& scanned, Consumer&& consume)
    {
        std::size_t position{};
        std::size_t search{ scanned <= buffer.size() ? scanned : 0U };
        try
        {
            while (position < buffer.size())
            {
                const std::size_t newline{ buffer.find('\n', search) };
                if (newline == std::string::npos) break;
                const std::string_view line{ buffer.data() + position, newline + 1U - position };
                position = newline + 1U;
                search = position;
                if (!consume(line))
                {
                    buffer.erase(0, position);
                    scanned = 0;
                    return false;
                }
            }
        }
        catch (...)
        {
            buffer.erase(0, position);
            scanned = 0;
            throw;
        }
        scanned = buffer.size() - position;
        if (position != 0) buffer.erase(0, position);
        return true;
    }

    // Retain up to three trailing bytes for delimiters split across chunks.
    template <typename Consumer>
    void ConsumeStreamFrames(std::string& buffer, std::size_t& scanned, Consumer&& consume, bool accept_crlf = false)
    {
        std::size_t position{};
        std::size_t search{ scanned <= buffer.size() ? scanned : 0U };
        try
        {
            for (;;)
            {
                const std::size_t newline{ buffer.find('\n', search) };
                if (newline == std::string::npos) break;
                const bool lf{ newline + 1 < buffer.size() && buffer[newline + 1] == '\n' };
                const bool crlf{ accept_crlf && newline > position && buffer[newline - 1] == '\r'
                    && buffer.size() - newline > 2 && buffer[newline + 1] == '\r' && buffer[newline + 2] == '\n' };
                if (!lf && !crlf)
                {
                    search = newline + 1;
                    continue;
                }
                const std::size_t end{ crlf ? newline - 1 : newline };
                consume(std::string_view{ buffer }.substr(position, end - position));
                position = end + (crlf ? 4U : 2U);
                search = position;
            }
        }
        catch (...)
        {
            buffer.erase(0, position);
            scanned = 0;
            throw;
        }
        const std::size_t remaining{ buffer.size() - position };
        scanned = remaining > 3U ? remaining - 3U : 0U;
        if (position != 0) buffer.erase(0, position);
    }

    template <typename Consumer>
    void ConsumeStreamFrames(std::string& buffer, Consumer&& consume, bool accept_crlf = false)
    {
        std::size_t scanned{};
        ConsumeStreamFrames(buffer, scanned, consume, accept_crlf);
    }
}

#endif
