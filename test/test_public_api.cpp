#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <future>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>

#include <boost/asio/error.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <nlohmann/json.hpp>
#include <gtest/gtest.h>

#include "generation.hpp"
#include "errors.hpp"
#include "backend_failure_internal.hpp"
#include "public_http_api.hpp"
#include "public.hpp"
#include "public_http_adapter.hpp"
#include "platform/platform_http_adapter.hpp"
#include "public_websocket_adapter.hpp"
#include "public_types.hpp"
#include "llm.hpp"
#if !defined(_WIN32)
#include "platform/platform_http_adapter.hpp"
#endif

namespace
{
    void AcceptWithin(boost::asio::ip::tcp::acceptor& acceptor, boost::asio::ip::tcp::socket& socket)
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
                throw std::runtime_error{ "WebSocket test server timed out while accepting a client" };
            std::this_thread::sleep_for(std::chrono::milliseconds{ 5 });
        }
    }
}

TEST(public_api, lightweight_header_keeps_macro_entrypoint_compatible)
{
    using Signature = std::string(*)(std::string_view, const hermit::Config&, const hermit::Context&);
    EXPECT_TRUE((std::is_same_v<decltype(&hermit::ExpandMacro), Signature>));
}

TEST(public_api, type_erased_backend_contract_is_polymorphic)
{
    EXPECT_TRUE(std::is_polymorphic_v<hermit::public_api::LlmBackend>);
    EXPECT_TRUE(std::is_move_constructible_v<hermit::public_api::HttpRequest>);
}

TEST(public_api, http_executor_contract_carries_transport_metadata)
{
    hermit::public_api::HttpRequestData request;
    request.host = "localhost";
    request.port = "8080";
    request.target = "/v1/completions";
    request.body = "{}";
    request.options.connect_timeout = std::chrono::milliseconds{ 1000 };
    request.options.request_timeout = std::chrono::milliseconds{ 2000 };
    request.options.authorization = "Bearer token";

    const hermit::public_api::HttpExecutor executor{ [](const auto& value)
    {
        hermit::public_api::HttpResponseData response;
        response.status_code = value.options.authorization ? 200 : 401;
        response.body = "ok";
        response.content_type = "application/json";
        return response;
    } };

    const auto response{ executor(request) };
    EXPECT_EQ(response.status_code, 200);
    EXPECT_EQ(response.content_type, "application/json");
}

TEST(public_api, http_status_contract_rejects_failures_unless_explicitly_accepted)
{
    for (const int status : { 401, 429, 500 })
    {
        hermit::public_api::HttpResponseData response;
        response.status_code = status;
        response.body = "not json";
        EXPECT_THROW(hermit::public_api::EnsureSuccess(response), hermit::HttpStatusException);
        EXPECT_NO_THROW(hermit::public_api::EnsureSuccess(response, { status }));
    }
    hermit::public_api::HttpResponseData response;
    response.status_code = 200;
    EXPECT_NO_THROW(hermit::public_api::EnsureSuccess(response));
}

TEST(public_api, https_url_routes_through_injected_secure_transport)
{
    auto request{ hermit::public_api::MakeHttpRequestData("https://ollama.com", "", "/api/usage", {}) };
    EXPECT_EQ(request.host, "ollama.com");
    EXPECT_EQ(request.port, "443");
    EXPECT_TRUE(request.secure_transport);

    bool secure_executor_called{};
    const hermit::public_api::HttpExecutor executor{ hermit::public_api::MakeHttpExecutor(
        [](std::string_view, std::string_view, const hermit::Tcp::Request&) -> hermit::Tcp::Response
        {
            ADD_FAILURE() << "Plain TCP executor called for HTTPS";
            return {};
        },
        [&secure_executor_called](const hermit::public_api::HttpRequestData& data)
        {
            secure_executor_called = data.secure_transport;
            hermit::public_api::HttpResponseData response;
            response.status_code = 200;
            return response;
        }) };
    EXPECT_EQ(executor(request).status_code, 200);
    EXPECT_TRUE(secure_executor_called);
}

#if !defined(_WIN32)
TEST(public_api, posix_https_rejects_invalid_authority_without_network_access)
{
    const hermit::public_api::HttpExecutor executor{ hermit::public_api::MakePlatformHttpsExecutor() };
    hermit::public_api::HttpRequestData request;
    request.port = "443";
    request.target = "/";
    request.secure_transport = true;

    for (const std::string host : { "api.example.test/path", "user@api.example.test", "[2001:db8::1" })
    {
        request.host = host;
        EXPECT_THROW(static_cast<void>(executor(request)), std::runtime_error) << host;
    }

    request.host = "api.example.test";
    request.port = "443;@attacker.example";
    EXPECT_THROW(static_cast<void>(executor(request)), std::runtime_error);
}
#endif

TEST(public_api, websocket_handshake_adapter_completes_upgrade_and_closes_cleanly)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;

    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool close_received{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            AcceptWithin(acceptor, beast::get_lowest_layer(socket).socket());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept();
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer buffer;
            boost::system::error_code error;
            socket.read(buffer, error);
            close_received = error == websocket::error::closed || error == asio::error::connection_reset;
            if (error && !close_received) throw boost::system::system_error{ error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };

    hermit::public_api::HttpRequestData request;
    request.host = "127.0.0.1";
    request.port = port;
    request.target = "/ws?clientId=client-1";
    request.options.connect_timeout = std::chrono::milliseconds{ 5000 };
    request.options.request_timeout = std::chrono::milliseconds{ 5000 };
    request.options.authorization = "Bearer test-key";
    request.headers.emplace("X-Trace", "trace-1");
    std::exception_ptr client_error;
    try
    {
        hermit::public_api::MakeWebsocketHandshakeExecutor()(request);
    }
    catch (...)
    {
        client_error = std::current_exception();
    }
    server.join();

    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "WebSocket test server: " << error.what(); }
    }
    if (client_error)
    {
        try { std::rethrow_exception(client_error); }
        catch (const std::exception& error) { FAIL() << "WebSocket test client: " << error.what(); }
    }
    EXPECT_TRUE(close_received);
}

TEST(public_api, http_and_websocket_adapters_do_not_forward_credentials_on_redirect)
{
    for (const bool websocket_request : { false, true })
    {
        SCOPED_TRACE(websocket_request ? "websocket" : "http");
        namespace asio = boost::asio;
        namespace beast = boost::beast;
        namespace http = beast::http;
        using Tcp = asio::ip::tcp;

        asio::io_context server_context;
        Tcp::acceptor origin{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
        Tcp::acceptor redirect_target{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
        redirect_target.non_blocking(true);
        const std::string origin_port{ std::to_string(origin.local_endpoint().port()) };
        const std::string redirect_port{ std::to_string(redirect_target.local_endpoint().port()) };
        bool redirect_followed{};
        bool credential_forwarded{};
        std::exception_ptr server_error;
        std::thread server{ [&]
        {
            try
            {
                Tcp::socket socket{ server_context };
                AcceptWithin(origin, socket);
                beast::flat_buffer buffer;
                http::request<http::string_body> initial_request;
                http::read(socket, buffer, initial_request);
                http::response<http::string_body> redirect{ http::status::found, 11 };
                redirect.set(http::field::location, "http://127.0.0.1:" + redirect_port + "/capture");
                redirect.keep_alive(false);
                http::write(socket, redirect);
                boost::system::error_code ignored;
                socket.shutdown(Tcp::socket::shutdown_both, ignored);
                socket.close(ignored);

                const auto deadline{ std::chrono::steady_clock::now() + std::chrono::milliseconds{ 500 } };
                while (std::chrono::steady_clock::now() < deadline)
                {
                    Tcp::socket redirected_socket{ server_context };
                    boost::system::error_code error;
                    redirect_target.accept(redirected_socket, error);
                    if (!error)
                    {
                        redirect_followed = true;
                        beast::flat_buffer redirect_buffer;
                        http::request<http::string_body> redirected_request;
                        http::read(redirected_socket, redirect_buffer, redirected_request);
                        credential_forwarded = redirected_request["Authorization"] == "Bearer test-only";
                        http::response<http::string_body> rejection{ http::status::bad_request, 11 };
                        rejection.keep_alive(false);
                        http::write(redirected_socket, rejection);
                        break;
                    }
                    if (error != asio::error::would_block && error != asio::error::try_again)
                        throw boost::system::system_error{ error };
                    std::this_thread::sleep_for(std::chrono::milliseconds{ 5 });
                }
            }
            catch (...)
            {
                server_error = std::current_exception();
            }
        } };

        hermit::public_api::HttpRequestData request;
        request.host = "127.0.0.1";
        request.port = origin_port;
        request.target = "/initial";
        request.options.connect_timeout = std::chrono::milliseconds{ 2000 };
        request.options.request_timeout = std::chrono::milliseconds{ 2000 };
        request.options.authorization = "Bearer test-only";
        std::exception_ptr client_error;
        try
        {
            if (websocket_request) hermit::public_api::MakeWebsocketHandshakeExecutor()(request);
            else
            {
                hermit::Tcp transport;
                const auto executor = hermit::public_api::MakeHttpExecutor([&transport](auto host, auto port, const auto& outgoing)
                {
                    transport.expires_after(std::chrono::seconds{ 2 }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ 2 }).PerformRequest(outgoing, false);
                });
                static_cast<void>(executor(request));
            }
        }
        catch (...)
        {
            client_error = std::current_exception();
        }
        server.join();

        if (server_error)
        {
            try { std::rethrow_exception(server_error); }
            catch (const std::exception& error) { FAIL() << "WebSocket redirect test server: " << error.what(); }
        }
        EXPECT_TRUE(client_error) << "A redirect response must not be treated as a successful WebSocket handshake";
        EXPECT_FALSE(redirect_followed);
        EXPECT_FALSE(credential_forwarded);
    }
}

TEST(public_api, comfyui_websocket_operation_exchanges_frames_over_loopback)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    hermit::Config cfg;
    cfg.cu.host = "127.0.0.1";
    cfg.cu.port = std::to_string(acceptor.local_endpoint().port());
    cfg.cu.api_path = "/events?cursor=latest";
    cfg.cu.api_websocket_token = "secret";
    cfg.cu.api_user_id = "client-1";
    cfg.http_headers = R"({"Authorization":"Bearer test-key"})";
    cfg.cu.api_websocket_messages = { R"({"type":"ping"})" };
    cfg.cu.api_websocket_binary_files = { "preview.bin" };
    cfg.cu.api_websocket_receive_count = 2;
    cfg.timeout_connect = 5;
    cfg.timeout_request = 5;
    std::exception_ptr server_error;
    bool received_expected_upgrade{};
    bool received_expected_message{};
    bool received_expected_binary{};
    bool client_closed{};
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            AcceptWithin(acceptor, beast::get_lowest_layer(socket).socket());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_upgrade = upgrade_request.target() == "/events?cursor=latest&token=secret"
                && upgrade_request["comfy-user"] == "client-1"
                && upgrade_request["Authorization"] == "Bearer test-key";
            socket.accept(upgrade_request);
            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_message = beast::buffers_to_string(incoming.data()) == R"({"type":"ping"})";
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_binary = socket.got_binary()
                && beast::buffers_to_string(incoming.data()) == std::string{ "\x00\x01\xFE\xFF", 4 };
            socket.text(true);
            const std::string response{ R"({"type":"pong"})" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            const std::size_t split_index{ response.size() / 2 };
            socket.write_some(false, asio::buffer(response.data(), split_index));
            socket.write_some(true, asio::buffer(response.data() + split_index, response.size() - split_index));
            socket.binary(true);
            const std::string binary_response{ "\x10\x20", 2 };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(binary_response));
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code error;
            socket.read(incoming, error);
            client_closed = error == websocket::error::closed || error == asio::error::connection_reset;
            if (error && !client_closed) throw boost::system::system_error{ error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    std::vector<std::string> received;
    const hermit::public_api::WebsocketMessageHandler handler{ [&received](const hermit::public_api::WebsocketMessage& message)
    {
        received.push_back(hermit::public_api::FormatWebsocketMessageForOutput(message));
        return true;
    } };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "\x00\x01\xFE\xFF", 4 };
    } };
    EXPECT_NO_THROW(hermit::cu::PerformApiWebsocket(cfg, hermit::public_api::MakeWebsocketExecutor(), reader, handler));
    server.join();
    if (server_error) std::rethrow_exception(server_error);
    EXPECT_TRUE(received_expected_upgrade);
    EXPECT_TRUE(received_expected_message);
    EXPECT_TRUE(received_expected_binary);
    EXPECT_TRUE(client_closed);
    ASSERT_EQ(received.size(), 2U);
    EXPECT_EQ(received.front(), R"({"type":"pong"})");
    const nlohmann::json binary_event = nlohmann::json::parse(received.back());
    EXPECT_EQ(binary_event.at("type"), "binary");
    EXPECT_EQ(binary_event.at("data"), "ECA=");
}

TEST(public_api, websocket_session_adapter_sends_after_inbound_event_and_closes_on_handler_stop)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    hermit::public_api::HttpRequestData request;
    request.host = "127.0.0.1";
    request.port = std::to_string(acceptor.local_endpoint().port());
    request.target = "/realtime";
    request.options.connect_timeout = std::chrono::milliseconds{ 5000 };
    request.options.request_timeout = std::chrono::milliseconds{ 5000 };
    std::exception_ptr server_error;
    bool client_closed{};
    bool received_client_event{};
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            AcceptWithin(acceptor, beast::get_lowest_layer(socket).socket());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept();
            socket.text(true);
            const std::string ready{ R"({"type":"ready"})" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(ready));
            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_client_event = beast::buffers_to_string(incoming.data()) == R"({"type":"configured"})";
            incoming.consume(incoming.size());
            const std::string complete{ R"({"type":"complete"})" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(complete));
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code error;
            socket.read(incoming, error);
            client_closed = error == websocket::error::closed || error == asio::error::connection_reset;
            if (error && !client_closed) throw boost::system::system_error{ error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    bool ready_received{};
    bool message_sent{};
    bool handler_stopped{};
    const hermit::public_api::WebsocketMessageSource source{ [&ready_received, &message_sent, &handler_stopped](std::string& message)
    {
        EXPECT_FALSE(handler_stopped);
        if (!ready_received) return hermit::public_api::WebsocketMessageSourceResult::kWait;
        if (message_sent) return hermit::public_api::WebsocketMessageSourceResult::kDone;
        message = R"({"type":"configured"})";
        message_sent = true;
        return hermit::public_api::WebsocketMessageSourceResult::kMessage;
    } };
    std::vector<std::string> received;
    const hermit::public_api::WebsocketMessageHandler handler{ [&received, &ready_received, &handler_stopped](const hermit::public_api::WebsocketMessage& message)
    {
        received.push_back(message.data);
        if (message.data == R"({"type":"ready"})") ready_received = true;
        handler_stopped = message.data == R"({"type":"complete"})";
        return !handler_stopped;
    } };
    EXPECT_NO_THROW(hermit::public_api::MakeWebsocketSessionExecutor()(request, source, handler));
    server.join();
    if (server_error) std::rethrow_exception(server_error);
    EXPECT_TRUE(received_client_event);
    EXPECT_TRUE(client_closed);
    ASSERT_EQ(received.size(), 2U);
    EXPECT_EQ(received.front(), R"({"type":"ready"})");
    EXPECT_EQ(received.back(), R"({"type":"complete"})");
}

TEST(public_api, websocket_session_releases_connection_when_consumer_throws)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    using TcpSocket = asio::ip::tcp;
    asio::io_context context;
    TcpSocket::acceptor acceptor{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
    hermit::public_api::HttpRequestData request;
    request.host = "127.0.0.1";
    request.port = std::to_string(acceptor.local_endpoint().port());
    request.target = "/session";
    request.options.connect_timeout = std::chrono::seconds{ 5 };
    request.options.request_timeout = std::chrono::seconds{ 5 };
    bool closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            beast::websocket::stream<beast::tcp_stream> socket{ context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            AcceptWithin(acceptor, beast::get_lowest_layer(socket).socket());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept();
            socket.text(true);
            socket.write(asio::buffer(std::string{ "event" }));
            beast::flat_buffer buffer;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code error;
            socket.read(buffer, error);
            closed = error == beast::websocket::error::closed || error == asio::error::eof
                || error == asio::error::connection_reset;
            if (!closed) throw std::runtime_error{ "WebSocket remained open after consumer failure" };
        }
        catch (...) { server_error = std::current_exception(); }
    } };
    const auto source = [](hermit::public_api::WebsocketMessage&) { return hermit::public_api::WebsocketMessageSourceResult::kDone; };
    const auto handler = [](const hermit::public_api::WebsocketMessage&) -> bool { throw std::runtime_error{ "consumer failure" }; };
    EXPECT_THROW(hermit::public_api::MakeWebsocketFrameSessionExecutor()(request, source, handler), std::runtime_error);
    server.join();
    EXPECT_FALSE(server_error);
    EXPECT_TRUE(closed);
}

TEST(public_api, websocket_source_failure_closes_send_side_and_propagates)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    using TcpSocket = asio::ip::tcp;
    asio::io_context context;
    TcpSocket::acceptor acceptor{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
    hermit::public_api::HttpRequestData request;
    request.host = "127.0.0.1";
    request.port = std::to_string(acceptor.local_endpoint().port());
    request.target = "/session";
    request.options.connect_timeout = std::chrono::seconds{ 5 };
    request.options.request_timeout = std::chrono::seconds{ 5 };
    bool closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            beast::websocket::stream<beast::tcp_stream> socket{ context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            AcceptWithin(acceptor, beast::get_lowest_layer(socket).socket());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept();
            beast::flat_buffer buffer;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code error;
            socket.read(buffer, error);
            closed = error == beast::websocket::error::closed || error == asio::error::eof
                || error == asio::error::connection_reset;
        }
        catch (...) { server_error = std::current_exception(); }
    } };
    const auto source = [ready = std::chrono::steady_clock::time_point{}]
        (hermit::public_api::WebsocketMessage&) mutable -> hermit::public_api::WebsocketMessageSourceResult
    {
        if (ready == std::chrono::steady_clock::time_point{}) ready = std::chrono::steady_clock::now() + std::chrono::milliseconds{ 50 };
        if (std::chrono::steady_clock::now() < ready) return hermit::public_api::WebsocketMessageSourceResult::kWait;
        throw std::runtime_error{ "source failure" };
    };
    const auto handler = [](const hermit::public_api::WebsocketMessage&) { return true; };
    EXPECT_THROW(hermit::public_api::MakeWebsocketFrameSessionExecutor()(request, source, handler), std::runtime_error);
    server.join();
    EXPECT_FALSE(server_error);
    EXPECT_TRUE(closed);
}

TEST(public_api, public_http_contract_supports_comfyui_binary_and_wait_boundaries)
{
    hermit::public_api::HttpRequestData request;
    request.method = hermit::public_api::HttpMethod::kGet;
    EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);

    hermit::public_api::HttpResponseData response;
    response.body.assign("\0\1", 2);
    response.is_binary = true;
    EXPECT_TRUE(response.is_binary);
    EXPECT_EQ(response.body.size(), 2U);

    bool waited{};
    const hermit::public_api::WaitCallback wait{ [&waited](std::chrono::milliseconds duration) { waited = duration.count() == 100; } };
    wait(std::chrono::milliseconds{ 100 });
    EXPECT_TRUE(waited);
}

TEST(public_api, adapts_executor_with_status_and_headers)
{
    const hermit::public_api::HttpExecutor executor{ hermit::public_api::MakeHttpExecutor(
        [](std::string_view, std::string_view, const hermit::Tcp::Request&)
        {
            hermit::Tcp::Response response;
            response.result(boost::beast::http::status::ok);
            response.set(boost::beast::http::field::content_type, "application/json");
            response.insert(boost::beast::http::field::set_cookie, "access-token=secure-token; HttpOnly; Secure");
            response.insert(boost::beast::http::field::set_cookie, "access-token-unsecure=local-token; HttpOnly");
            response.body() = "{}";
            return response;
        }) };
    hermit::public_api::HttpRequestData request;
    request.host = "host";
    request.port = "80";
    request.target = "/target";
    const auto response{ executor(request) };
    EXPECT_EQ(response.status_code, 200);
    EXPECT_EQ(response.content_type, "application/json");
    ASSERT_EQ(response.headers.size(), 3U);
    EXPECT_EQ(response.headers[1].first, "Set-Cookie");
    EXPECT_EQ(response.headers[1].second, "access-token=secure-token; HttpOnly; Secure");
    EXPECT_EQ(response.headers[2].second, "access-token-unsecure=local-token; HttpOnly");
}

TEST(public_api, adapts_http_stream_executor_with_metadata_and_incremental_callback)
{
    const hermit::public_api::HttpStreamExecutor executor{ hermit::public_api::MakeHttpStreamExecutor(
        [](std::string_view host, std::string_view port, const hermit::Tcp::Request& request,
            const hermit::Tcp::StreamHandler& handler)
        {
            EXPECT_EQ(host, "stream-host");
            EXPECT_EQ(port, "1234");
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_TRUE(handler("data: first\n\n"));
            hermit::Tcp::StreamResponse response{ boost::beast::http::status::ok, 11 };
            response.insert("X-Trace", "first");
            response.insert("X-Trace", "second");
            return response;
        }) };
    hermit::public_api::HttpRequestData request;
    request.host = "stream-host";
    request.port = "1234";
    request.target = "/v1/responses";
    request.body = R"({"stream":true})";
    std::string chunk;
    const hermit::public_api::HttpStreamResponseData response{ executor(request, [&chunk](std::string_view data)
    {
        chunk.append(data);
        return true;
    }) };
    EXPECT_EQ(response.status_code, 200);
    EXPECT_EQ(chunk, "data: first\n\n");
    EXPECT_EQ(response.headers.size(), 2U);
}

TEST(public_api, tcp_status_failure_preserves_retry_after_without_retrying)
{
    hermit::Tcp::Response response{ boost::beast::http::status::service_unavailable, 11 };
    response.set("Retry-After", "17");
    try { hermit::Tcp::EnsureSuccess(response); FAIL() << "Expected status failure"; }
    catch (const hermit::HttpStatusException& error)
    {
        const auto* seconds = boost::get_error_info<hermit::internal::RetryAfterSeconds>(error);
        ASSERT_NE(seconds, nullptr);
        EXPECT_EQ(*seconds, 17U);
        const auto* failure = boost::get_error_info<hermit::internal::FailureInfo>(error);
        ASSERT_NE(failure, nullptr);
        EXPECT_EQ(failure->retry, hermit::internal::RetryAdvice::kNever);
    }
}

TEST(public_api, tcp_adapter_preserves_repeated_response_headers)
{
    const hermit::public_api::HttpExecutor executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, "body", "text/plain", false,
            { { "Set-Cookie", "a=1" }, { "Set-Cookie", "b=2" } } };
    } };
    const auto tcp = hermit::public_api::MakeTcpExecutor(executor);
    const hermit::Tcp::Request request{ boost::beast::http::verb::get, "/fixture", 11 };
    const auto response{ tcp("localhost", "1234", request) };
    EXPECT_EQ(response.version(), request.version());
    EXPECT_EQ(response.body(), "body");
    EXPECT_EQ(response.count(boost::beast::http::field::set_cookie), 2U);
    EXPECT_EQ(response[boost::beast::http::field::content_type], "text/plain");
}

TEST(public_api, tcp_adapter_represents_content_type_only_once)
{
    const auto tcp = hermit::public_api::MakeTcpExecutor([](const auto& request)
    {
        EXPECT_EQ(request.content_type, "application/octet-stream");
        for (const auto& [name, value] : request.headers)
            EXPECT_NE(name, "Content-Type");
        return hermit::public_api::HttpResponseData{ 200 };
    });
    auto request{ hermit::Tcp::MakePostJsonRequest("example.test", "/", "binary") };
    request.set(boost::beast::http::field::content_type, "application/octet-stream");
    EXPECT_NO_THROW(tcp("example.test", "80", request));
}

TEST(public_api, preserves_loopback_stream_error_headers_without_delivering_error_body)
{
    namespace asio = boost::asio;
    using TcpSocket = asio::ip::tcp;
    asio::io_context context;
    TcpSocket::acceptor acceptor{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            TcpSocket::socket socket{ context };
            AcceptWithin(acceptor, socket);
            boost::beast::flat_buffer buffer;
            boost::beast::http::request<boost::beast::http::string_body> request;
            boost::beast::http::read(socket, buffer, request);
            const std::string response{ "HTTP/1.1 429 Too Many Requests\r\nRetry-After: 12\r\nContent-Length: 5\r\n\r\nerror" };
            asio::write(socket, asio::buffer(response));
        }
        catch (...) { server_error = std::current_exception(); }
    } };
    hermit::public_api::HttpRequestData request;
    request.host = "127.0.0.1";
    request.port = std::to_string(acceptor.local_endpoint().port());
    request.target = "/stream";
    std::size_t calls{};
    hermit::public_api::HttpStreamResponseData response;
    std::exception_ptr client_error;
    try
    {
        const auto executor = hermit::public_api::MakeHttpStreamExecutor(
            [](std::string_view host, std::string_view port, const auto& message, const auto& handler)
            {
                hermit::Tcp transport;
                transport.expires_after(std::chrono::seconds{ 5 }).Connect(host, port);
                return transport.StreamRequest(message, handler);
            });
        response = executor(request, [&calls](std::string_view) { ++calls; return true; });
    }
    catch (...) { client_error = std::current_exception(); }
    server.join();
    EXPECT_FALSE(server_error);
    EXPECT_FALSE(client_error);
    EXPECT_EQ(response.status_code, 429);
    EXPECT_EQ(calls, 0U);
    EXPECT_EQ(response.delivered_bytes, 0U);
    EXPECT_NE(std::find(response.headers.begin(), response.headers.end(),
        std::pair<std::string, std::string>{ "Retry-After", "12" }), response.headers.end());
    EXPECT_THROW(hermit::public_api::EnsureSuccess({ response.status_code, {}, {}, false, response.headers }),
        hermit::HttpStatusException);
}

TEST(public_api, request_construction_moves_large_binary_body)
{
    std::string body(4U * 1024U * 1024U, '\0');
    body.front() = 'a';
    body.back() = 'z';
    const char* buffer{ body.data() };
    const auto request{ hermit::public_api::MakeHttpRequestData("localhost", "80", "/upload", std::move(body)) };
    EXPECT_EQ(request.body.data(), buffer);
    ASSERT_EQ(request.body.size(), 4U * 1024U * 1024U);
    EXPECT_EQ(request.body.front(), 'a');
    EXPECT_EQ(request.body.back(), 'z');
}

TEST(public_api, tcp_stream_and_regular_requests_share_wire_fields)
{
    using namespace hermit::public_api;
    const std::vector<std::pair<HttpMethod, boost::beast::http::verb>> methods{
        { HttpMethod::kGet, boost::beast::http::verb::get }, { HttpMethod::kPost, boost::beast::http::verb::post },
        { HttpMethod::kPut, boost::beast::http::verb::put }, { HttpMethod::kPatch, boost::beast::http::verb::patch },
        { HttpMethod::kDelete, boost::beast::http::verb::delete_ }, { HttpMethod::kHead, boost::beast::http::verb::head },
        { HttpMethod::kOptions, boost::beast::http::verb::options } };
    for (const auto& [method, expected] : methods)
    {
        for (const bool explicit_type : { false, true })
        {
            HttpRequestData data;
            data.host = "fixture.test";
            data.port = "80";
            data.target = "/fixture";
            data.method = method;
            data.body = std::string{ "a\0b", 3 };
            data.content_type = explicit_type ? "application/octet-stream" : "";
            data.options.authorization = "Bearer fixture";
            data.headers.emplace("X-Fixture", "value");
            hermit::Tcp::Request regular;
            const auto send = MakeHttpExecutor([&](auto host, auto port, const auto& request)
            {
                EXPECT_EQ(host, data.host);
                EXPECT_EQ(port, data.port);
                regular = request;
                return hermit::Tcp::Response{ boost::beast::http::status::ok, 11 };
            });
            send(data);
            EXPECT_EQ(regular.method(), expected);
            const auto reverse = MakeTcpExecutor([&](const auto& request)
            {
                EXPECT_EQ(request.method, method);
                EXPECT_EQ(request.body, data.body);
                return HttpResponseData{ 200 };
            });
            EXPECT_EQ(reverse(data.host, data.port, regular).result_int(), 200);
            EXPECT_EQ(regular.target(), data.target);
            EXPECT_EQ(regular.body(), data.body);
            EXPECT_EQ(regular[boost::beast::http::field::authorization], "Bearer fixture");
            EXPECT_EQ(regular["X-Fixture"], "value");
            const bool json_default{ method == HttpMethod::kPost || method == HttpMethod::kPut || method == HttpMethod::kPatch };
            EXPECT_EQ(regular[boost::beast::http::field::content_type],
                explicit_type ? "application/octet-stream" : json_default ? "application/json" : "");
            const auto stream = MakeHttpStreamExecutor([&](auto host, auto port, const auto& request, const auto&)
            {
                EXPECT_EQ(host, data.host);
                EXPECT_EQ(port, data.port);
                EXPECT_EQ(request.method(), regular.method());
                EXPECT_EQ(request.target(), regular.target());
                EXPECT_EQ(request.body(), regular.body());
                EXPECT_EQ(std::distance(request.begin(), request.end()), std::distance(regular.begin(), regular.end()));
                for (const auto& field : regular)
                    EXPECT_EQ(request[field.name_string()], field.value());
                return hermit::Tcp::StreamResponse{ boost::beast::http::status::ok, 11 };
            });
            EXPECT_EQ(stream(data, [](std::string_view) { return true; }).status_code, 200);
        }
    }
}

TEST(public_api, tcp_adapter_moves_large_binary_response)
{
    std::string body(4U * 1024U * 1024U, '\0');
    body.front() = 'a';
    body.back() = 'z';
    const char* buffer{ body.data() };
    const auto executor{ hermit::public_api::MakeTcpExecutor([&body](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, std::move(body), "application/octet-stream", true };
    }) };
    const auto response{ executor("localhost", "80", hermit::Tcp::MakeGetJsonRequest("localhost", "/binary")) };
    EXPECT_EQ(response.body().data(), buffer);
    ASSERT_EQ(response.body().size(), 4U * 1024U * 1024U);
    EXPECT_EQ(response.body().front(), 'a');
    EXPECT_EQ(response.body().back(), 'z');
}

TEST(public_api, timed_tcp_adapter_preserves_per_request_timeout_options)
{
    using namespace hermit::public_api;
    HttpRequestData request;
    request.host = "fixture.test";
    request.port = "80";
    request.target = "/history";
    request.method = HttpMethod::kGet;
    request.options.connect_timeout = std::chrono::milliseconds{ 125 };
    request.options.request_timeout = std::chrono::milliseconds{ 250 };
    int calls{};
    const auto executor{ MakeTimedHttpExecutor([&](auto host, auto port, const auto& outgoing, const auto& options)
    {
        ++calls;
        EXPECT_EQ(host, request.host);
        EXPECT_EQ(port, request.port);
        EXPECT_EQ(outgoing.target(), request.target);
        EXPECT_EQ(options.connect_timeout, request.options.connect_timeout);
        EXPECT_EQ(options.request_timeout, request.options.request_timeout);
        return hermit::Tcp::Response{ boost::beast::http::status::ok, 11 };
    }) };
    EXPECT_EQ(executor(request).status_code, 200);
    EXPECT_EQ(calls, 1);
}

TEST(public_api, timed_tcp_stream_preserves_per_request_timeout_options)
{
    using namespace hermit::public_api;
    HttpRequestData request;
    request.host = "fixture.test";
    request.port = "80";
    request.target = "/stream";
    request.method = HttpMethod::kGet;
    request.options.connect_timeout = std::chrono::milliseconds{ 125 };
    request.options.request_timeout = std::chrono::milliseconds{ 250 };
    int calls{};
    const auto executor{ MakeTimedHttpStreamExecutor([&](auto host, auto port, const auto& outgoing,
        const auto& handler, const auto& options)
    {
        ++calls;
        EXPECT_EQ(host, request.host);
        EXPECT_EQ(port, request.port);
        EXPECT_EQ(outgoing.target(), request.target);
        EXPECT_EQ(options.connect_timeout, request.options.connect_timeout);
        EXPECT_EQ(options.request_timeout, request.options.request_timeout);
        EXPECT_FALSE(handler("chunk"));
        return hermit::Tcp::StreamResponse{ boost::beast::http::status::ok, 11 };
    }) };
    const auto response{ executor(request, [](std::string_view) { return false; }) };
    EXPECT_EQ(response.status_code, 200);
    EXPECT_TRUE(response.stopped_by_handler);
    EXPECT_EQ(response.delivered_bytes, 5);
    EXPECT_EQ(calls, 1);
}

TEST(public_api, reports_stream_handler_cancellation)
{
    const auto executor = hermit::public_api::MakeHttpStreamExecutor(
        [](std::string_view, std::string_view, const hermit::Tcp::Request&, const hermit::Tcp::StreamHandler& handler)
        {
            EXPECT_FALSE(handler("first"));
            EXPECT_FALSE(handler("ignored"));
            return hermit::Tcp::StreamResponse{ boost::beast::http::status::ok, 11 };
        });
    int calls{};
    hermit::public_api::HttpRequestData request;
    const auto response = executor(request, [&calls](std::string_view) { ++calls; return false; });
    EXPECT_TRUE(response.stopped_by_handler);
    EXPECT_EQ(response.delivered_bytes, 5);
    EXPECT_EQ(calls, 1);
}

TEST(public_api, counts_delivered_bytes_for_secure_streams)
{
    const auto executor = hermit::public_api::MakeHttpStreamExecutor({}, [](const auto&, const auto& handler)
    {
        EXPECT_TRUE(handler("abc"));
        EXPECT_TRUE(handler("de"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/plain" };
    });
    hermit::public_api::HttpRequestData request;
    request.secure_transport = true;
    const auto response = executor(request, [](std::string_view) { return true; });
    EXPECT_EQ(response.delivered_bytes, 5);
    EXPECT_FALSE(response.stopped_by_handler);
}

TEST(public_api, platform_https_stream_rejects_empty_handler_before_connecting)
{
    hermit::public_api::HttpRequestData request;
    request.host = "invalid.invalid";
    request.port = "443";
    request.secure_transport = true;
    const auto executor{ hermit::public_api::MakePlatformHttpsStreamExecutor() };
    EXPECT_THROW(executor(request, {}), std::invalid_argument);
}

TEST(public_api, secure_stream_stops_delivering_after_cancellation)
{
    bool called{};
    const auto executor = hermit::public_api::MakeHttpStreamExecutor({}, [&](const auto&, const auto& handler)
    {
        called = true;
        EXPECT_FALSE(handler("first"));
        EXPECT_FALSE(handler("late"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/plain" };
    });
    hermit::public_api::HttpRequestData request;
    request.secure_transport = true;
    EXPECT_THROW(executor(request, {}), std::invalid_argument);
    EXPECT_FALSE(called);
    int deliveries{};
    const auto response = executor(request, [&](std::string_view) { ++deliveries; return false; });
    EXPECT_TRUE(called);
    EXPECT_TRUE(response.stopped_by_handler);
    EXPECT_EQ(response.delivered_bytes, 5U);
    EXPECT_EQ(deliveries, 1);
}

TEST(public_api, stream_executor_waits_for_consumer_before_delivering_next_chunk)
{
    bool consumer_active{};
    int delivered{};
    const auto executor = hermit::public_api::MakeHttpStreamExecutor({}, [&](const auto&, const auto& handler)
    {
        EXPECT_TRUE(handler("first"));
        EXPECT_FALSE(consumer_active);
        EXPECT_EQ(delivered, 1);
        EXPECT_TRUE(handler("second"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/plain" };
    });
    hermit::public_api::HttpRequestData request;
    request.secure_transport = true;
    const auto response = executor(request, [&](std::string_view)
    {
        consumer_active = true;
        std::this_thread::sleep_for(std::chrono::milliseconds{ 2 });
        ++delivered;
        consumer_active = false;
        return true;
    });
    EXPECT_EQ(delivered, 2);
    EXPECT_EQ(response.delivered_bytes, 11);
}

TEST(public_api, shared_stream_executor_isolates_concurrent_cancellation_and_exceptions)
{
    std::promise<void> first_entered;
    std::promise<void> second_entered;
    auto first_ready{ first_entered.get_future() };
    auto second_ready{ second_entered.get_future() };
    const auto executor{ hermit::public_api::MakeHttpStreamExecutor({}, [&](const auto& request, const auto& handler)
    {
        if (request.target == "/cancel")
        {
            first_entered.set_value();
            if (second_ready.wait_for(std::chrono::seconds{ 10 }) != std::future_status::ready)
                throw std::runtime_error{ "stream synchronization timed out" };
            EXPECT_FALSE(handler("cancel"));
            EXPECT_FALSE(handler("late"));
        }
        else
        {
            second_entered.set_value();
            if (first_ready.wait_for(std::chrono::seconds{ 10 }) != std::future_status::ready)
                throw std::runtime_error{ "stream synchronization timed out" };
            handler("failure");
        }
        return hermit::public_api::HttpStreamResponseData{ 200, "text/plain" };
    }) };
    auto cancelled{ std::async(std::launch::async, [&]
    {
        hermit::public_api::HttpRequestData request;
        request.secure_transport = true;
        request.target = "/cancel";
        int calls{};
        const auto response{ executor(request, [&calls](std::string_view) { ++calls; return false; }) };
        EXPECT_EQ(calls, 1);
        return response;
    }) };
    auto failed{ std::async(std::launch::async, [&]
    {
        hermit::public_api::HttpRequestData request;
        request.secure_transport = true;
        request.target = "/fail";
        return executor(request, [](std::string_view) -> bool { throw std::runtime_error{ "consumer failure" }; });
    }) };
    const auto response{ cancelled.get() };
    EXPECT_TRUE(response.stopped_by_handler);
    EXPECT_EQ(response.delivered_bytes, 6U);
    EXPECT_THROW(failed.get(), std::runtime_error);
}

TEST(public_api, cancelling_a_loopback_stream_closes_the_connection)
{
    namespace asio = boost::asio;
    using TcpSocket = asio::ip::tcp;
    asio::io_context context;
    TcpSocket::acceptor acceptor{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const auto port = std::to_string(acceptor.local_endpoint().port());
    bool closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            TcpSocket::socket socket{ context };
            AcceptWithin(acceptor, socket);
            boost::beast::flat_buffer buffer;
            boost::beast::http::request<boost::beast::http::string_body> request;
            boost::beast::http::read(socket, buffer, request);
            const std::string partial{ "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: 100000\r\n\r\nfirst" };
            asio::write(socket, asio::buffer(partial));
            socket.non_blocking(true);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
            while (std::chrono::steady_clock::now() < deadline)
            {
                char byte{};
                boost::system::error_code error;
                socket.read_some(asio::buffer(&byte, 1), error);
                if (error == asio::error::eof || error == asio::error::connection_reset) { closed = true; break; }
                if (error && error != asio::error::would_block && error != asio::error::try_again)
                    throw boost::system::system_error{ error };
                std::this_thread::sleep_for(std::chrono::milliseconds{ 5 });
            }
        }
        catch (...) { server_error = std::current_exception(); }
    } };
    hermit::public_api::HttpRequestData request;
    request.host = "127.0.0.1";
    request.port = port;
    request.target = "/stream";
    std::exception_ptr client_error;
    hermit::public_api::HttpStreamResponseData response;
    try
    {
        const auto executor = hermit::public_api::MakeHttpStreamExecutor(
            [](std::string_view host, std::string_view port, const auto& request, const auto& handler)
            {
                hermit::Tcp transport;
                transport.expires_after(std::chrono::seconds{ 5 }).Connect(host, port);
                return transport.expires_after(std::chrono::seconds{ 5 }).StreamRequest(request, handler);
            });
        response = executor(request, [](std::string_view) { return false; });
    }
    catch (...) { client_error = std::current_exception(); }
    server.join();
    EXPECT_FALSE(server_error);
    EXPECT_FALSE(client_error);
    EXPECT_TRUE(closed);
    EXPECT_TRUE(response.stopped_by_handler);
    EXPECT_GT(response.delivered_bytes, 0);
    EXPECT_LE(response.delivered_bytes, 5);
}

TEST(public_api, tcp_stream_error_closes_connection_without_delivering_error_body)
{
    namespace asio = boost::asio;
    using TcpSocket = asio::ip::tcp;
    asio::io_context context;
    TcpSocket::acceptor acceptor{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    auto server = std::async(std::launch::async, [&]
    {
        TcpSocket::socket socket{ context };
        AcceptWithin(acceptor, socket);
        boost::beast::flat_buffer buffer;
        boost::beast::http::request<boost::beast::http::string_body> request;
        boost::beast::http::read(socket, buffer, request);
        const std::string header{ "HTTP/1.1 503 Service Unavailable\r\nRetry-After: 7\r\nContent-Length: 100000\r\n\r\n" };
        asio::write(socket, asio::buffer(header));
        socket.non_blocking(true);
        const auto deadline{ std::chrono::steady_clock::now() + std::chrono::seconds{ 5 } };
        while (std::chrono::steady_clock::now() < deadline)
        {
            char byte{};
            boost::system::error_code error;
            socket.read_some(asio::buffer(&byte, 1), error);
            if (error == asio::error::eof || error == asio::error::connection_reset) return true;
            if (error && error != asio::error::would_block && error != asio::error::try_again)
                throw boost::system::system_error{ error };
            std::this_thread::sleep_for(std::chrono::milliseconds{ 5 });
        }
        return false;
    });
    hermit::Tcp transport;
    transport.expires_after(std::chrono::seconds{ 5 }).Connect("127.0.0.1", port);
    const auto response{ transport.StreamRequest(hermit::Tcp::MakeGetJsonRequest("localhost", "/stream"),
        [](std::string_view) { ADD_FAILURE() << "Error body reached stream handler"; return true; }) };
    EXPECT_EQ(response.result_int(), 503U);
    EXPECT_EQ(response["Retry-After"], "7");
    EXPECT_TRUE(server.get());
}

TEST(public_api, concurrent_tcp_stream_cancellation_and_consumer_failure_close_both_connections)
{
    namespace asio = boost::asio;
    using TcpSocket = asio::ip::tcp;
    asio::io_context context;
    TcpSocket::acceptor first{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
    TcpSocket::acceptor second{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string first_port{ std::to_string(first.local_endpoint().port()) };
    const std::string second_port{ std::to_string(second.local_endpoint().port()) };
    const auto serve = [](TcpSocket::acceptor& acceptor, asio::io_context& io)
    {
        TcpSocket::socket socket{ io };
        AcceptWithin(acceptor, socket);
        boost::beast::flat_buffer buffer;
        boost::beast::http::request<boost::beast::http::string_body> request;
        boost::beast::http::read(socket, buffer, request);
        const std::string partial{ "HTTP/1.1 200 OK\r\nContent-Length: 100000\r\n\r\nfirst" };
        asio::write(socket, asio::buffer(partial));
        socket.non_blocking(true);
        const auto deadline{ std::chrono::steady_clock::now() + std::chrono::seconds{ 5 } };
        while (std::chrono::steady_clock::now() < deadline)
        {
            char byte{};
            boost::system::error_code error;
            socket.read_some(asio::buffer(&byte, 1), error);
            if (error == asio::error::eof || error == asio::error::connection_reset) return true;
            if (error && error != asio::error::would_block && error != asio::error::try_again)
                throw boost::system::system_error{ error };
            std::this_thread::sleep_for(std::chrono::milliseconds{ 5 });
        }
        return false;
    };
    auto first_server{ std::async(std::launch::async, [&] { return serve(first, context); }) };
    auto second_server{ std::async(std::launch::async, [&] { return serve(second, context); }) };
    std::promise<void> first_entered;
    std::promise<void> second_entered;
    auto first_ready{ first_entered.get_future() };
    auto second_ready{ second_entered.get_future() };
    auto cancelled = std::async(std::launch::async, [&]
    {
        hermit::Tcp transport;
        transport.expires_after(std::chrono::seconds{ 10 }).Connect("127.0.0.1", first_port);
        bool cancelled_by_consumer{};
        transport.StreamRequest(hermit::Tcp::MakeGetJsonRequest("127.0.0.1", "/stream"), [&](std::string_view)
        {
            first_entered.set_value();
            if (second_ready.wait_for(std::chrono::seconds{ 5 }) != std::future_status::ready)
                throw std::runtime_error{ "stream synchronization timed out" };
            cancelled_by_consumer = true;
            return false;
        });
        return cancelled_by_consumer;
    });
    auto failed = std::async(std::launch::async, [&]
    {
        hermit::Tcp transport;
        transport.expires_after(std::chrono::seconds{ 10 }).Connect("127.0.0.1", second_port);
        transport.StreamRequest(hermit::Tcp::MakeGetJsonRequest("127.0.0.1", "/stream"), [&](std::string_view) -> bool
        {
            second_entered.set_value();
            if (first_ready.wait_for(std::chrono::seconds{ 5 }) != std::future_status::ready)
                throw std::runtime_error{ "stream synchronization timed out" };
            throw std::runtime_error{ "consumer failure" };
        });
    });
    EXPECT_TRUE(cancelled.get());
    EXPECT_THROW(failed.get(), std::runtime_error);
    EXPECT_TRUE(first_server.get());
    EXPECT_TRUE(second_server.get());
}

TEST(public_api, consumer_exception_closes_a_retained_tcp_stream)
{
    namespace asio = boost::asio;
    using TcpSocket = asio::ip::tcp;
    asio::io_context context;
    TcpSocket::acceptor acceptor{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
    bool closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            TcpSocket::socket socket{ context };
            AcceptWithin(acceptor, socket);
            boost::beast::flat_buffer buffer;
            boost::beast::http::request<boost::beast::http::string_body> request;
            boost::beast::http::read(socket, buffer, request);
            const std::string partial{ "HTTP/1.1 200 OK\r\nContent-Length: 100000\r\n\r\nfirst" };
            asio::write(socket, asio::buffer(partial));
            socket.non_blocking(true);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
            while (std::chrono::steady_clock::now() < deadline)
            {
                char byte{};
                boost::system::error_code error;
                socket.read_some(asio::buffer(&byte, 1), error);
                if (error == asio::error::eof || error == asio::error::connection_reset) { closed = true; break; }
                if (error && error != asio::error::would_block && error != asio::error::try_again)
                    throw boost::system::system_error{ error };
                std::this_thread::sleep_for(std::chrono::milliseconds{ 5 });
            }
        }
        catch (...) { server_error = std::current_exception(); }
    } };
    hermit::Tcp transport;
    bool original_exception{};
    std::exception_ptr client_error;
    try
    {
        transport.expires_after(std::chrono::seconds{ 5 }).Connect("127.0.0.1", std::to_string(acceptor.local_endpoint().port()));
        const hermit::Tcp::Request request{ boost::beast::http::verb::get, "/stream", 11 };
        try
        {
            transport.StreamRequest(request, [](std::string_view) -> bool { throw std::domain_error{ "consumer" }; });
        }
        catch (const std::domain_error& error) { original_exception = std::string_view{ error.what() } == "consumer"; }
    }
    catch (...) { client_error = std::current_exception(); }
    // Keep the transport alive until the server has observed the close.
    server.join();
    EXPECT_FALSE(server_error);
    EXPECT_FALSE(client_error);
    EXPECT_TRUE(original_exception);
    EXPECT_TRUE(closed);
}

TEST(public_api, truncated_response_closes_a_retained_tcp_stream)
{
    namespace asio = boost::asio;
    using TcpSocket = asio::ip::tcp;
    asio::io_context context;
    TcpSocket::acceptor acceptor{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
    bool closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            TcpSocket::socket socket{ context };
            AcceptWithin(acceptor, socket);
            boost::beast::flat_buffer buffer;
            boost::beast::http::request<boost::beast::http::string_body> request;
            boost::beast::http::read(socket, buffer, request);
            const std::string partial{ "HTTP/1.1 200 OK\r\nContent-Length: 100000\r\n\r\nfirst" };
            asio::write(socket, asio::buffer(partial));
            socket.shutdown(TcpSocket::socket::shutdown_send);
            socket.non_blocking(true);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
            while (std::chrono::steady_clock::now() < deadline)
            {
                char byte{};
                boost::system::error_code error;
                socket.read_some(asio::buffer(&byte, 1), error);
                if (error == asio::error::eof || error == asio::error::connection_reset) { closed = true; break; }
                if (error && error != asio::error::would_block && error != asio::error::try_again)
                    throw boost::system::system_error{ error };
                std::this_thread::sleep_for(std::chrono::milliseconds{ 5 });
            }
        }
        catch (...) { server_error = std::current_exception(); }
    } };
    hermit::Tcp transport;
    bool receive_error{};
    std::exception_ptr client_error;
    try
    {
        transport.expires_after(std::chrono::seconds{ 5 }).Connect("127.0.0.1", std::to_string(acceptor.local_endpoint().port()));
        const hermit::Tcp::Request request{ boost::beast::http::verb::get, "/stream", 11 };
        try { transport.StreamRequest(request, [](std::string_view) { return true; }); }
        catch (const hermit::HttpReceiveException&) { receive_error = true; }
    }
    catch (...) { client_error = std::current_exception(); }
    server.join();
    EXPECT_FALSE(server_error);
    EXPECT_FALSE(client_error);
    EXPECT_TRUE(receive_error);
    EXPECT_TRUE(closed);
}

TEST(public_api, adapts_http_stream_executor_with_get_method_without_json_content_type)
{
    const hermit::public_api::HttpStreamExecutor executor{ hermit::public_api::MakeHttpStreamExecutor(
        [](std::string_view, std::string_view, const hermit::Tcp::Request& request,
            const hermit::Tcp::StreamHandler&)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.find(boost::beast::http::field::content_type), request.end());
            return hermit::Tcp::StreamResponse{ boost::beast::http::status::ok, 11 };
        }) };
    hermit::public_api::HttpRequestData request;
    request.host = "stream-host";
    request.port = "1234";
    request.target = "/call/api_name/event_id";
    request.method = hermit::public_api::HttpMethod::kGet;
    const hermit::public_api::HttpStreamResponseData response{ executor(request, [](std::string_view) { return true; }) };
    EXPECT_EQ(response.status_code, 200);
}

TEST(public_api, adapts_delete_http_method_with_json_body)
{
    const hermit::public_api::HttpExecutor executor{ hermit::public_api::MakeHttpExecutor(
        [](std::string_view, std::string_view, const hermit::Tcp::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::delete_);
            EXPECT_EQ(request.body(), R"({"model":"old-model"})");
            hermit::Tcp::Response response;
            response.result(boost::beast::http::status::ok);
            response.body() = "deleted";
            return response;
        }) };
    hermit::public_api::HttpRequestData request;
    request.method = hermit::public_api::HttpMethod::kDelete;
    request.body = R"({"model":"old-model"})";
    EXPECT_EQ(executor(request).body, "deleted");
}

TEST(public_api, adapts_custom_headers_and_accepts_no_content_success)
{
    const hermit::public_api::HttpExecutor executor{ hermit::public_api::MakeHttpExecutor(
        [](std::string_view, std::string_view, const hermit::Tcp::Request& request)
        {
            EXPECT_EQ(request["comfy-user"], "user_123");
            hermit::Tcp::Response response;
            response.result(boost::beast::http::status::no_content);
            return response;
        }) };
    hermit::public_api::HttpRequestData request;
    request.method = hermit::public_api::HttpMethod::kDelete;
    request.headers.emplace("comfy-user", "user_123");
    EXPECT_EQ(executor(request).status_code, 204);
}

TEST(public_api, adapts_custom_headers_from_tcp_request)
{
    bool header_forwarded{};
    const hermit::Tcp::RequestExecutor executor{ hermit::public_api::MakeTcpExecutor(
        [&header_forwarded](const hermit::public_api::HttpRequestData& request)
    {
        header_forwarded = request.headers.at("comfy-user") == "user_123";
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
    }) };
    hermit::Tcp::Request request{ hermit::Tcp::MakeGetJsonRequest("host", "/users") };
    request.set("comfy-user", "user_123");
    static_cast<void>(executor("host", "8188", request));
    EXPECT_TRUE(header_forwarded);
}

TEST(public_api, marks_binary_download_responses)
{
    const hermit::public_api::HttpExecutor executor{ hermit::public_api::MakeHttpExecutor(
        [](std::string_view, std::string_view, const hermit::Tcp::Request&)
        {
            hermit::Tcp::Response response;
            response.set(boost::beast::http::field::content_type, "image/png");
            response.body() = "binary";
            return response;
        }) };
    hermit::public_api::HttpRequestData request;
    request.method = hermit::public_api::HttpMethod::kGet;
    const auto response{ executor(request) };
    EXPECT_TRUE(response.is_binary);
}

TEST(public_api, separates_json_body_from_transport_data)
{
    hermit::public_api::HttpTransportOptions options;
    options.authorization = "Bearer token";
    const auto request{ hermit::public_api::MakeHttpRequestData("host", "8080", "/target", "{\"prompt\":\"hello\"}", options) };
    EXPECT_EQ(request.host, "host");
    EXPECT_EQ(request.port, "8080");
    EXPECT_EQ(request.target, "/target");
    EXPECT_EQ(request.body, "{\"prompt\":\"hello\"}");
    EXPECT_EQ(request.options.authorization, "Bearer token");
}

TEST(public_api, adapts_tcp_executor_to_string_http_boundary)
{
    std::string captured_host;
    std::string captured_target;
    std::string captured_body;
    const hermit::public_api::HttpRequest request{ hermit::public_api::MakeHttpRequest(
        [&](std::string_view host, std::string_view target, const hermit::Tcp::Request& value)
        {
            captured_host = std::string{ host };
            captured_target = std::string{ target };
            captured_body = value.body();
            hermit::Tcp::Response response;
            response.body() = "ok";
            return response;
        }) };

    EXPECT_EQ(request("host", "/target", "body"), "ok");
    EXPECT_EQ(captured_host, "host");
    EXPECT_EQ(captured_target, "/target");
    EXPECT_EQ(captured_body, "body");
}
