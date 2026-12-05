#include <chrono>
#include <exception>
#include <string>
#include <utility>
#include <vector>

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

#include "public_websocket_adapter.hpp"

namespace hermit::public_api
{
    WebsocketHandshakeExecutor MakeWebsocketHandshakeExecutor()
    {
        const WebsocketExecutor executor{ MakeWebsocketExecutor() };
        return [executor](const HttpRequestData& request)
        {
            executor(request, {}, 0, {});
        };
    }

    WebsocketExecutor MakeWebsocketExecutor()
    {
        return [](const HttpRequestData& request, const std::vector<WebsocketMessage>& outgoing_messages,
            std::size_t incoming_message_count, const WebsocketMessageHandler& handler)
        {
            namespace asio = boost::asio;
            namespace beast = boost::beast;
            namespace websocket = boost::beast::websocket;
            using Tcp = asio::ip::tcp;
            asio::io_context context;
            Tcp::resolver resolver{ context };
            websocket::stream<beast::tcp_stream> socket{ context };
            const Tcp::resolver::results_type endpoints{ resolver.resolve(request.host, request.port) };
            const auto with_timeout{ [&socket, &request](auto operation)
            {
                const auto timeout{ request.options.request_timeout };
                if (timeout > std::chrono::milliseconds::zero())
                    beast::get_lowest_layer(socket).expires_after(timeout);
                operation();
                beast::get_lowest_layer(socket).expires_never();
            } };
            if (request.options.connect_timeout > std::chrono::milliseconds::zero())
                beast::get_lowest_layer(socket).expires_after(request.options.connect_timeout);
            beast::get_lowest_layer(socket).connect(endpoints);
            beast::get_lowest_layer(socket).expires_never();
            auto timeout{ websocket::stream_base::timeout::suggested(beast::role_type::client) };
            if (request.options.request_timeout > std::chrono::milliseconds::zero())
                timeout.handshake_timeout = timeout.idle_timeout = request.options.request_timeout;
            socket.set_option(timeout);
            socket.set_option(websocket::stream_base::decorator{ [&request](auto& handshake_request)
            {
                handshake_request.set(boost::beast::http::field::user_agent, BOOST_BEAST_VERSION_STRING);
                if (request.options.authorization)
                    handshake_request.set(boost::beast::http::field::authorization, *request.options.authorization);
                for (const auto& [name, value] : request.headers) handshake_request.set(name, value);
            } });
            with_timeout([&]
            {
                socket.handshake(request.host + ":" + request.port, request.target);
            });
            for (const WebsocketMessage& message : outgoing_messages)
            {
                with_timeout([&]
                {
                    socket.binary(message.binary);
                    socket.write(asio::buffer(message.data));
                });
            }
            for (std::size_t index{}; index < incoming_message_count; ++index)
            {
                beast::flat_buffer buffer;
                with_timeout([&]
                {
                    socket.read(buffer);
                });
                const WebsocketMessage message{ beast::buffers_to_string(buffer.data()), socket.got_binary() };
                if (handler && !handler(message)) break;
            }
            if (socket.is_open())
            {
                boost::system::error_code close_error;
                bool close_timed_out{};
                asio::steady_timer close_timer{ context };
                try
                {
                    socket.async_close(websocket::close_code::normal, [&close_error, &close_timer](boost::system::error_code error)
                    {
                        close_error = error;
                        close_timer.cancel();
                    });
                }
                catch (const std::exception& error)
                {
                    throw std::runtime_error{ std::string{ "WebSocket async_close: " } + error.what() };
                }
                if (request.options.request_timeout > std::chrono::milliseconds::zero())
                {
                    close_timer.expires_after(request.options.request_timeout);
                    close_timer.async_wait([&socket, &close_timed_out](boost::system::error_code error)
                    {
                        if (!error)
                        {
                            close_timed_out = true;
                            boost::system::error_code ignored_error;
                            beast::get_lowest_layer(socket).socket().cancel(ignored_error);
                        }
                    });
                }
                try
                {
                    context.restart();
                    context.run();
                }
                catch (const std::exception& error)
                {
                    throw std::runtime_error{ std::string{ "WebSocket close run: " } + error.what() };
                }
                if (close_timed_out) throw boost::system::system_error{ asio::error::timed_out };
                if (close_error && close_error != asio::error::connection_reset)
                    throw boost::system::system_error{ close_error };
            }
        };
    }

    WebsocketSessionExecutor MakeWebsocketSessionExecutor()
    {
        return [](const HttpRequestData& request, const WebsocketMessageSource& source,
            const WebsocketMessageHandler& handler)
        {
            namespace asio = boost::asio;
            namespace beast = boost::beast;
            namespace websocket = beast::websocket;
            using Tcp = asio::ip::tcp;
            asio::io_context context;
            Tcp::resolver resolver{ context };
            websocket::stream<beast::tcp_stream> socket{ context };
            const Tcp::resolver::results_type endpoints{ resolver.resolve(request.host, request.port) };
            if (request.options.connect_timeout > std::chrono::milliseconds::zero())
                beast::get_lowest_layer(socket).expires_after(request.options.connect_timeout);
            beast::get_lowest_layer(socket).connect(endpoints);
            beast::get_lowest_layer(socket).expires_never();
            auto timeout{ websocket::stream_base::timeout::suggested(beast::role_type::client) };
            if (request.options.request_timeout > std::chrono::milliseconds::zero())
                timeout.handshake_timeout = timeout.idle_timeout = request.options.request_timeout;
            socket.set_option(timeout);
            socket.set_option(websocket::stream_base::decorator{ [&request](auto& handshake_request)
            {
                handshake_request.set(beast::http::field::user_agent, BOOST_BEAST_VERSION_STRING);
                if (request.options.authorization)
                    handshake_request.set(beast::http::field::authorization, *request.options.authorization);
                for (const auto& [name, value] : request.headers) handshake_request.set(name, value);
            } });
            socket.handshake(request.host + ":" + request.port, request.target);

            beast::flat_buffer read_buffer;
            std::string write_buffer;
            std::exception_ptr exception;
            bool writing{};
            bool closing{};
            bool close_requested{};
            bool source_done{};
            const auto fail{ [&context, &exception](std::exception_ptr error)
            {
                if (!exception) exception = std::move(error);
                context.stop();
            } };
            const auto begin_close{ [&socket, &closing, &close_requested, &writing, &fail]()
            {
                if (closing || !close_requested || writing) return;
                closing = true;
                socket.async_close(websocket::close_code::normal, [&fail](boost::system::error_code error)
                {
                    if (error && error != asio::error::connection_reset)
                        fail(std::make_exception_ptr(boost::system::system_error{ error }));
                });
            } };
            std::function<void()> schedule_source;
            schedule_source = [&source, &socket, &writing, &write_buffer, &begin_close, &fail, &schedule_source,
                &close_requested, &source_done]()
            {
                if (writing || close_requested || source_done) return;
                try
                {
                    write_buffer.clear();
                    const WebsocketMessageSourceResult result{ source(write_buffer) };
                    if (result == WebsocketMessageSourceResult::kMessage)
                    {
                        writing = true;
                        socket.async_write(asio::buffer(write_buffer), [&writing, &begin_close, &fail, &schedule_source](
                            boost::system::error_code error, std::size_t)
                        {
                            writing = false;
                            if (error) fail(std::make_exception_ptr(boost::system::system_error{ error }));
                            else
                            {
                                begin_close();
                                schedule_source();
                            }
                        });
                    }
                    else if (result == WebsocketMessageSourceResult::kDone)
                    {
                        source_done = true;
                    }
                }
                catch (...)
                {
                    fail(std::current_exception());
                }
            };
            std::function<void()> read_next;
            read_next = [&read_next, &socket, &read_buffer, &handler, &schedule_source, &fail, &begin_close, &close_requested]()
            {
                socket.async_read(read_buffer, [&read_next, &socket, &read_buffer, &handler, &schedule_source,
                    &fail, &begin_close, &close_requested](boost::system::error_code error, std::size_t)
                {
                    if (error)
                    {
                        if (error != websocket::error::closed)
                            fail(std::make_exception_ptr(boost::system::system_error{ error }));
                        return;
                    }
                    try
                    {
                        const WebsocketMessage message{ beast::buffers_to_string(read_buffer.data()), socket.got_binary() };
                        read_buffer.consume(read_buffer.size());
                        if (handler && !handler(message))
                        {
                            close_requested = true;
                            begin_close();
                            return;
                        }
                        schedule_source();
                        read_next();
                    }
                    catch (...)
                    {
                        fail(std::current_exception());
                    }
                });
            };
            schedule_source();
            read_next();
            context.run();
            if (exception) std::rethrow_exception(exception);
        };
    }
}
