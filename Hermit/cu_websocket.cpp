#include <chrono>
#include <stdexcept>
#include <string>
#include <string_view>

#include <boost/asio/connect.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/nowide/iostream.hpp>
#include <boost/system/system_error.hpp>
#include <boost/url.hpp>

#include "generation.hpp"
#include "http.hpp"
#include "string_utils.hpp"

namespace hermit
{
    namespace cu
    {
        std::string MakeWebsocketTarget(const CuParameters& cfg)
        {
            boost::urls::url url{};
            url.set_path("/ws");
            UrlParamsSetter{ url }.set_if(!cfg.client_id.empty(), "clientId", cfg.client_id);
            const boost::urls::pct_string_view target{ url.encoded_target() };
            return std::string{ target.data(), target.size() };
        }

        void ReceiveEvents(const Config& cfg, const WebsocketExecutor& executor, const WebsocketEventWriter& writer)
        {
            if (!executor || !writer)
            {
                throw std::invalid_argument{ "ComfyUI WebSocket executor and writer are required" };
            }
            std::size_t event_count{};
            const WebsocketEventHandler handler{ [&cfg, &writer, &event_count](std::string_view message, bool binary)
            {
                if (binary)
                {
                    const nlohmann::json event{ { "type", "binary" }, { "data", string_utils::Base64Encode(message) } };
                    writer(event.dump());
                }
                else
                {
                    writer(message);
                }
                ++event_count;
                return cfg.cu.event_count == 0 || event_count < static_cast<std::size_t>(cfg.cu.event_count);
            } };
            executor(cfg.cu.host, cfg.cu.port, MakeWebsocketTarget(cfg.cu), handler);
        }

        void ReceiveEvents(const Config& cfg)
        {
            const WebsocketExecutor executor{ [&cfg](std::string_view host, std::string_view port, std::string_view target,
                const WebsocketEventHandler& handler)
            {
                namespace asio = boost::asio;
                namespace beast = boost::beast;
                namespace websocket = boost::beast::websocket;
                using Tcp = asio::ip::tcp;

                asio::io_context Context;
                Tcp::resolver resolver{ Context };
                websocket::stream<beast::tcp_stream> socket{ Context };
                const Tcp::resolver::results_type endpoints{ resolver.resolve(std::string{ host }, std::string{ port }) };
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ cfg.timeout_connect });
                beast::get_lowest_layer(socket).connect(endpoints);
                beast::get_lowest_layer(socket).expires_never();
                socket.set_option(websocket::stream_base::timeout::suggested(beast::role_type::client));
                const std::string host_header{ std::string{ host } + ":" + std::string{ port } };
                socket.handshake(host_header, target);

                beast::flat_buffer buffer;
                bool keep_reading{ true };
                try
                {
                    while (keep_reading)
                    {
                        socket.read(buffer);
                        const std::string message{ beast::buffers_to_string(buffer.data()) };
                        keep_reading = handler(message, socket.got_binary());
                        buffer.consume(buffer.size());
                    }
                }
                catch (const boost::system::system_error& error)
                {
                    if (error.code() != websocket::error::closed) throw;
                }
                boost::system::error_code ignored;
                socket.close(websocket::close_code::normal, ignored);
            } };
            const WebsocketEventWriter writer{ [](std::string_view message)
            {
                boost::nowide::cout << message << '\n' << std::flush;
            } };
            ReceiveEvents(cfg, executor, writer);
        }
    } // namespace cu
} // namespace hermit
