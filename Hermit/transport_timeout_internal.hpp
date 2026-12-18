#ifndef HERMIT_TRANSPORT_TIMEOUT_INTERNAL_HPP
#define HERMIT_TRANSPORT_TIMEOUT_INTERNAL_HPP

#include <algorithm>
#include <chrono>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace hermit::public_api::internal
{
    // WinHttpSetTimeouts accepts signed milliseconds, with zero meaning infinite.
    inline int WinHttpTimeoutMilliseconds(std::chrono::milliseconds timeout)
    {
        return static_cast<int>(std::clamp<std::int64_t>(timeout.count(), 0, std::numeric_limits<int>::max()));
    }

    // WinHTTP length parameters are DWORDs even in 64-bit processes.
    inline std::uint32_t WinHttpBufferLength(std::size_t size)
    {
        if (size > std::numeric_limits<std::uint32_t>::max())
            throw std::length_error{ "WinHTTP buffer exceeds its length limit" };
        return static_cast<std::uint32_t>(size);
    }

    inline int WindowsConversionLength(std::size_t size)
    {
        if (size > static_cast<std::size_t>(std::numeric_limits<int>::max()))
            throw std::length_error{ "Windows conversion exceeds its length limit" };
        return static_cast<int>(size);
    }

    inline std::uint16_t WindowsNetworkPort(std::string_view text)
    {
        if (text.empty()) throw std::invalid_argument{ "Network port must be a decimal number from 1 to 65535" };
        unsigned port{};
        const auto parsed{ std::from_chars(text.data(), text.data() + text.size(), port) };
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || port == 0 || port > 65535)
            throw std::invalid_argument{ "Network port must be a decimal number from 1 to 65535" };
        return static_cast<std::uint16_t>(port);
    }
}

#endif
