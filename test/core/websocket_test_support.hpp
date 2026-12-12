#ifndef HERMIT_TEST_CORE_WEBSOCKET_TEST_SUPPORT_HPP
#define HERMIT_TEST_CORE_WEBSOCKET_TEST_SUPPORT_HPP

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <thread>
#include <vector>
#include <boost/asio/buffer.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/write.hpp>
#include <boost/system/system_error.hpp>

namespace hermit_test
{
    using TcpSocket = boost::asio::ip::tcp::socket;

    inline void ReadWebsocketFrameBytes(TcpSocket& socket, std::uint8_t* data, std::size_t size)
    {
        socket.non_blocking(true);
        const auto deadline{ std::chrono::steady_clock::now() + std::chrono::seconds{ 5 } };
        std::size_t offset{};
        while (offset < size)
        {
            boost::system::error_code error;
            const std::size_t received{ socket.read_some(boost::asio::buffer(data + offset, size - offset), error) };
            if (!error)
            {
                offset += received;
                continue;
            }
            if (error != boost::asio::error::would_block && error != boost::asio::error::try_again)
                throw boost::system::system_error{ error };
            if (std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error{ "timed out reading a WebSocket close frame" };
            std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
        }
        socket.non_blocking(false);
    }

    inline void ReplyToWebsocketCloseFrame(TcpSocket& socket)
    {
        std::array<std::uint8_t, 2> header{};
        ReadWebsocketFrameBytes(socket, header.data(), header.size());
        const std::uint8_t payload_length{ static_cast<std::uint8_t>(header[1] & 0x7F) };
        if (header[0] != 0x88 || (header[1] & 0x80) == 0 || payload_length >= 126)
            throw std::runtime_error{ "expected a final, masked WebSocket close frame" };

        std::array<std::uint8_t, 4> masking_key{};
        ReadWebsocketFrameBytes(socket, masking_key.data(), masking_key.size());
        std::vector<std::uint8_t> payload(payload_length);
        if (!payload.empty()) ReadWebsocketFrameBytes(socket, payload.data(), payload.size());
        for (std::size_t index{}; index < payload.size(); ++index)
            payload[index] ^= masking_key[index % masking_key.size()];
        if (payload.size() == 1)
            throw std::runtime_error{ "WebSocket close frame has a one-byte status payload" };

        std::vector<std::uint8_t> response{ 0x88, payload_length };
        response.insert(response.end(), payload.begin(), payload.end());
        boost::asio::write(socket, boost::asio::buffer(response));
    }

    inline void WaitForWebsocketClientOperation(const std::atomic_bool& completed)
    {
        const auto deadline{ std::chrono::steady_clock::now() + std::chrono::seconds{ 5 } };
        while (!completed.load(std::memory_order_acquire))
        {
            if (std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error{ "timed out waiting for the WebSocket client close operation" };
            std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
        }
    }
}

#endif
