#include <filesystem>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <utility>

#include <boost/asio.hpp>

#include <hermit/library.hpp>
#include "example_errors.hpp"

namespace
{
    bool CheckConsumer(const hermit::Library& library)
    {
        if (library.Execute(std::string_view{ "{}" }).status != HERMIT_INVALID_REQUEST) return false;
        namespace asio = boost::asio;
        asio::io_context context;
        asio::ip::tcp::acceptor acceptor{ context, { asio::ip::address_v4::loopback(), 0 } };
        const auto port{ acceptor.local_endpoint().port() };
        std::exception_ptr server_error;
        std::jthread server{ [&]
        {
            try
            {
                asio::ip::tcp::socket socket{ context };
                acceptor.non_blocking(true);
                const auto deadline{ std::chrono::steady_clock::now() + std::chrono::seconds{ 15 } };
                for (;;)
                {
                    boost::system::error_code error;
                    acceptor.accept(socket, error);
                    if (!error) break;
                    if (error != asio::error::would_block && error != asio::error::try_again)
                        throw boost::system::system_error{ error };
                    if (std::chrono::steady_clock::now() >= deadline) throw std::runtime_error{ "Loopback accept timeout" };
                    std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
                }
                socket.non_blocking(false);
                asio::streambuf headers;
                asio::read_until(socket, headers, "\r\n\r\n");
                const std::string response{ "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 13\r\nConnection: close\r\n\r\n{\"models\":[]}" };
                asio::write(socket, asio::buffer(response));
            }
            catch (...) { server_error = std::current_exception(); }
        } };
        hermit::LibraryRequest request;
        request.backend = "ollama";
        request.operation = "models";
        request.host = "127.0.0.1";
        request.port = std::to_string(port);
        const auto result{ library.Execute(request) };
        server.join();
        if (server_error) std::rethrow_exception(server_error);
        return result.status == HERMIT_OK && result.http_status == 200 && result.data == "{\"models\":[]}";
    }
}

int main(int argc, char** argv)
{
    if (argc < 2 || argc > 3)
    {
        std::cerr << "Usage: hermit_consumer <library-path> [--check]\n";
        return 2;
    }
    try
    {
        hermit::Library library{ std::filesystem::path{ argv[1] } };
        if (argc == 3)
            return std::string_view{ argv[2] } == "--check"
                && CheckConsumer(library) ? 0 : 1;
        hermit::LibraryRequest request;
        request.backend = "ollama";
        request.operation = "models";
        const auto result{ library.Execute(request) };
        if (result.status != HERMIT_OK)
        {
            ReportFailure(result);
            return 1;
        }
        std::cout << result.data << '\n';
        return 0;
    }
    catch (const std::exception&)
    {
        std::cerr << "Unable to run Hermit example.\n";
        return 1;
    }
}
