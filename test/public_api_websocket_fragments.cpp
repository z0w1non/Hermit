#include <chrono>
#include <cstddef>
#include <exception>
#include <string>
#include <thread>

#include <boost/asio/buffer.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>
#include <gtest/gtest.h>

#include "core/loopback_accept.hpp"
#include "public_websocket_adapter.hpp"
#include "public_types.hpp"

TEST(public_api, websocket_reassembles_text_and_binary_at_every_split)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = beast::websocket;
    using Tcp = asio::ip::tcp;
    for (const bool binary : { false, true })
    {
        const std::string payload{ binary ? std::string{ "a\0b\xff", 4 } : std::string{ "caf\xc3\xa9" } };
        for (std::size_t split{ 1 }; split < payload.size(); ++split)
        {
            SCOPED_TRACE(binary);
            SCOPED_TRACE(split);
            asio::io_context context;
            Tcp::acceptor acceptor{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
            hermit::public_api::HttpRequestData request;
            request.host = "127.0.0.1";
            request.port = std::to_string(acceptor.local_endpoint().port());
            request.target = "/fixture";
            request.options.connect_timeout = std::chrono::seconds{ 5 };
            request.options.request_timeout = std::chrono::seconds{ 5 };
            std::exception_ptr error;
            std::jthread server{ [&]
            {
                try
                {
                    websocket::stream<beast::tcp_stream> socket{ context };
                    beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                    hermit_test::AcceptLoopbackWithin(acceptor, beast::get_lowest_layer(socket).socket());
                    socket.accept();
                    socket.binary(binary);
                    socket.write_some(false, asio::buffer(payload.data(), split));
                    socket.write_some(true, asio::buffer(payload.data() + split, payload.size() - split));
                    beast::flat_buffer buffer;
                    boost::system::error_code close_error;
                    socket.read(buffer, close_error);
                    if (close_error != websocket::error::closed && close_error != asio::error::connection_reset)
                        throw boost::system::system_error{ close_error };
                }
                catch (...) { error = std::current_exception(); }
            } };
            int received{};
            const hermit::public_api::WebsocketMessageSource source{ [](std::string&)
            {
                return hermit::public_api::WebsocketMessageSourceResult::kDone;
            } };
            const hermit::public_api::WebsocketMessageHandler handler{ [&](const auto& message)
            {
                ++received;
                EXPECT_EQ(message.binary, binary);
                EXPECT_EQ(message.data, payload);
                return false;
            } };
            EXPECT_NO_THROW(hermit::public_api::MakeWebsocketSessionExecutor()(request, source, handler));
            server.join();
            if (error) std::rethrow_exception(error);
            EXPECT_EQ(received, 1);
        }
    }
}
