#include <chrono>
#include <string>

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

#include "public_websocket_adapter.hpp"

namespace hermit::public_api
{
    WebsocketHandshakeExecutor MakeWebsocketHandshakeExecutor()
    {
        return [](const HttpRequestData& request)
        {
            namespace asio = boost::asio;
            namespace beast = boost::beast;
            namespace websocket = boost::beast::websocket;
            using Tcp = asio::ip::tcp;

            asio::io_context context;
            Tcp::resolver resolver{ context };
            websocket::stream<beast::tcp_stream> socket{ context };
            const Tcp::resolver::results_type endpoints{ resolver.resolve(request.host, request.port) };
            if (request.options.connect_timeout > std::chrono::milliseconds::zero())
            {
                beast::get_lowest_layer(socket).expires_after(request.options.connect_timeout);
            }
            beast::get_lowest_layer(socket).connect(endpoints);
            beast::get_lowest_layer(socket).expires_never();

            auto timeout{ websocket::stream_base::timeout::suggested(beast::role_type::client) };
            if (request.options.request_timeout > std::chrono::milliseconds::zero())
            {
                timeout.handshake_timeout = request.options.request_timeout;
                timeout.idle_timeout = request.options.request_timeout;
            }
            socket.set_option(timeout);
            socket.set_option(websocket::stream_base::decorator{ [&request](auto& handshake_request)
            {
                handshake_request.set(boost::beast::http::field::user_agent, BOOST_BEAST_VERSION_STRING);
                if (request.options.authorization)
                {
                    handshake_request.set(boost::beast::http::field::authorization, *request.options.authorization);
                }
                for (const auto& [name, value] : request.headers)
                {
                    handshake_request.set(name, value);
                }
            } });
            socket.handshake(request.host + ":" + request.port, request.target);
            socket.close(websocket::close_code::normal);
        };
    }
}
