#ifndef HERMIT_TEST_CORE_LOOPBACK_ACCEPT_HPP
#define HERMIT_TEST_CORE_LOOPBACK_ACCEPT_HPP

#include <chrono>
#include <stdexcept>
#include <thread>
#include <boost/asio/error.hpp>
#include <boost/asio/ip/tcp.hpp>

namespace hermit_test
{
    inline void AcceptLoopbackWithin(boost::asio::ip::tcp::acceptor& acceptor, boost::asio::ip::tcp::socket& socket)
    {
        acceptor.non_blocking(true);
        const auto deadline{ std::chrono::steady_clock::now() + std::chrono::seconds{ 5 } };
        for (;;)
        {
            boost::system::error_code error;
            acceptor.accept(socket, error);
            if (!error)
            {
                acceptor.non_blocking(false);
                return;
            }
            if (error != boost::asio::error::would_block && error != boost::asio::error::try_again)
                throw boost::system::system_error{ error };
            if (std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error{ "Loopback server timed out while accepting a client" };
            std::this_thread::sleep_for(std::chrono::milliseconds{ 5 });
        }
    }
}

#endif
