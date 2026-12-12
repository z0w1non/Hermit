#ifndef HERMIT_TEST_CORE_LOOPBACK_HTTP_SERVER_HPP
#define HERMIT_TEST_CORE_LOOPBACK_HTTP_SERVER_HPP

#include <array>
#include <atomic>
#include <chrono>
#include <exception>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>

class LoopbackHttpServer
{
public:
    using Request = boost::beast::http::request<boost::beast::http::string_body>;
    using Response = boost::beast::http::response<boost::beast::http::string_body>;
    using HandlerType = std::function<Response(const Request&)>;

    explicit LoopbackHttpServer(HandlerType handler)
        : acceptor_{ context_, boost::asio::ip::tcp::endpoint{ boost::asio::ip::address_v4::loopback(), 0 } },
          port_{ acceptor_.local_endpoint().port() }, handler_{ std::move(handler) }
    {
        acceptor_.non_blocking(true);
        thread_ = std::thread{ [this] { Serve(); } };
    }

    ~LoopbackHttpServer()
    {
        stop_requested_ = true;
        if (thread_.joinable()) thread_.join();
    }

    LoopbackHttpServer(const LoopbackHttpServer&) = delete;
    LoopbackHttpServer& operator=(const LoopbackHttpServer&) = delete;

    std::string port() const { return std::to_string(port_); }

    void Finish()
    {
        stop_requested_ = true;
        if (thread_.joinable()) thread_.join();
        if (error_) std::rethrow_exception(error_);
    }

private:
    void Serve() noexcept
    {
        try
        {
            boost::system::error_code error;
            while (!stop_requested_)
            {
                boost::beast::tcp_stream stream{ context_ };
                const auto deadline{ std::chrono::steady_clock::now() + std::chrono::seconds{ 5 } };
                while (!stop_requested_)
                {
                    acceptor_.accept(stream.socket(), error);
                    if (!error) break;
                    if (error != boost::asio::error::would_block && error != boost::asio::error::try_again)
                    {
                        throw boost::system::system_error{ error };
                    }
                    if (std::chrono::steady_clock::now() >= deadline)
                    {
                        throw std::runtime_error{ "loopback HTTP server timed out waiting for a request" };
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
                    error.clear();
                }
                if (stop_requested_) break;

                boost::beast::flat_buffer buffer;
                Request request;
                stream.expires_after(std::chrono::seconds{ 5 });
                boost::beast::http::read(stream, buffer, request, error);
                if (error) throw boost::system::system_error{ error };

                Response response{ handler_(request) };
                response.version(request.version());
                response.set(boost::beast::http::field::server, "Hermit loopback test");
                response.keep_alive(false);
                response.prepare_payload();
                stream.expires_after(std::chrono::seconds{ 5 });
                boost::beast::http::write(stream, response, error);
                if (error) throw boost::system::system_error{ error };
                auto& socket{ stream.socket() };
                socket.shutdown(boost::asio::ip::tcp::socket::shutdown_send, error);
                socket.non_blocking(true, error);
                const auto close_deadline{ std::chrono::steady_clock::now() + std::chrono::seconds{ 5 } };
                std::array<char, 256> trailing_data{};
                while (true)
                {
                    const std::size_t received{ socket.read_some(boost::asio::buffer(trailing_data), error) };
                    if (error == boost::asio::error::eof || error == boost::asio::error::connection_reset) break;
                    if (error && error != boost::asio::error::would_block && error != boost::asio::error::try_again)
                    {
                        throw boost::system::system_error{ error };
                    }
                    if (!error && received != 0) continue;
                    if (std::chrono::steady_clock::now() >= close_deadline) break;
                    error.clear();
                    std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
                }
            }
        }
        catch (...)
        {
            error_ = std::current_exception();
        }
    }

    boost::asio::io_context context_;
    boost::asio::ip::tcp::acceptor acceptor_;
    unsigned short port_{};
    HandlerType handler_;
    std::thread thread_;
    std::atomic_bool stop_requested_{};
    std::exception_ptr error_;
};

#endif
