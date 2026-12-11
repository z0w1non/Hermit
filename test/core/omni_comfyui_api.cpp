#include <atomic>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include <boost/exception/diagnostic_information.hpp>
#include <boost/program_options.hpp>
#include <boost/nowide/iostream.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include "app_types.hpp"
#include "builtin.hpp"
#include "cli/command_line_models_internal.hpp"
#include "command_line.hpp"
#include "config.hpp"
#include "context.hpp"
#include "core.hpp"
#include "filesystem.hpp"
#include "errors.hpp"
#include "generation.hpp"
#include "llm.hpp"
#include "llm_types.hpp"
#include "lru.hpp"
#include "lru_impl.hpp"
#include "log.hpp"
#include "media_config.hpp"
#include "parser.hpp"
#include "png.hpp"
#include "runtime.hpp"
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ExceptionSafeMain, resumes_vllm_omni_duplex_session_from_cli)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    acceptor.non_blocking(true);
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_upgrade{};
    bool received_expected_resume{};
    bool received_expected_acknowledgements{};
    bool received_expected_close{};
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code accept_error;
            for (unsigned int attempt{}; attempt < 500U; ++attempt)
            {
                acceptor.accept(beast::get_lowest_layer(socket).socket(), accept_error);
                if (!accept_error) break;
                if (accept_error != asio::error::would_block && accept_error != asio::error::try_again)
                    throw boost::system::system_error{ accept_error };
                std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
            }
            if (accept_error) throw boost::system::system_error{ accept_error };
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_upgrade = upgrade_request.target() == "/v1/realtime?duplex=1&autostart=0"
                && upgrade_request["Authorization"] == "Bearer resume-key"
                && upgrade_request["X-Trace"] == "duplex-resume";
            socket.accept(upgrade_request);

            const auto read_event = [&socket]()
            {
                beast::flat_buffer buffer;
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.read(buffer);
                return nlohmann::json::parse(beast::buffers_to_string(buffer.data()));
            };
            const auto send_event = [&socket](const std::string& event)
            {
                socket.text(true);
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.write(asio::buffer(event));
            };
            const nlohmann::json resume = read_event();
            received_expected_resume = resume.at("type") == "session.resume"
                && resume.at("session_id") == "duplex-session-1"
                && resume.at("resume_token") == "resume-secret"
                && resume.at("last_received_server_event_seq") == 40U;
            send_event(R"({"type":"session.resumed","server_event_seq":41,"session_id":"duplex-session-1","session":{"id":"duplex-session-1","state":"open"},"attachment_generation":2,"resume_token":"rotated-secret"})");
            const nlohmann::json resumed_ack = read_event();
            send_event(R"({"type":"response.done","server_event_seq":42,"response":{"id":"response-1"}})");
            const nlohmann::json response_ack = read_event();
            const nlohmann::json close = read_event();
            received_expected_acknowledgements = resumed_ack.at("type") == "session.event_ack"
                && resumed_ack.at("server_event_seq") == 41U && response_ack.at("type") == "session.event_ack"
                && response_ack.at("server_event_seq") == 42U;
            received_expected_close = close.at("type") == "session.close";
            send_event(R"({"type":"session.closed","server_event_seq":43})");
            beast::flat_buffer close_buffer;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            socket.read(close_buffer, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", port, "--api-key", "resume-key", "--http-headers", R"({"X-Trace":"duplex-resume"})",
        "--vllm-omni-duplex-session-id", "duplex-session-1", "--vllm-omni-duplex-resume-token", "resume-secret",
        "--vllm-omni-duplex-last-server-event-seq", "40", "--vllm-omni-duplex-response-count", "1", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "vLLM-Omni duplex resume loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_upgrade);
    EXPECT_TRUE(received_expected_resume);
    EXPECT_TRUE(received_expected_acknowledgements);
    EXPECT_TRUE(received_expected_close);
    EXPECT_TRUE(client_closed);
    EXPECT_NE(cout.str().find(R"("resume_token":"rotated-secret")"), std::string::npos);
}

TEST(ExceptionSafeMain, starts_vllm_omni_duplex_session_from_cli)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    acceptor.non_blocking(true);
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_upgrade{};
    bool received_expected_session{};
    bool received_expected_event{};
    bool received_expected_acknowledgements{};
    bool received_expected_close{};
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code accept_error;
            for (unsigned int attempt{}; attempt < 500U; ++attempt)
            {
                acceptor.accept(beast::get_lowest_layer(socket).socket(), accept_error);
                if (!accept_error) break;
                if (accept_error != asio::error::would_block && accept_error != asio::error::try_again)
                    throw boost::system::system_error{ accept_error };
                std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
            }
            if (accept_error) throw boost::system::system_error{ accept_error };
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_upgrade = upgrade_request.target() == "/v1/realtime?duplex=1"
                && upgrade_request["Authorization"] == "Bearer duplex-key"
                && upgrade_request["X-Trace"] == "duplex-start";
            socket.accept(upgrade_request);

            const auto read_event = [&socket]()
            {
                beast::flat_buffer buffer;
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.read(buffer);
                return nlohmann::json::parse(beast::buffers_to_string(buffer.data()));
            };
            const auto send_event = [&socket](const std::string& event)
            {
                socket.text(true);
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.write(asio::buffer(event));
            };
            const nlohmann::json session_update = read_event();
            received_expected_session = session_update.at("type") == "session.update"
                && session_update.at("session").at("model") == "minicpm-o"
                && session_update.at("session").at("modalities") == nlohmann::json::array({ "audio", "text" });
            send_event(R"({"type":"session.created","server_event_seq":0,"session":{"id":"session-1","capabilities":{}}})");
            const nlohmann::json created_ack = read_event();
            const nlohmann::json client_event = read_event();
            received_expected_event = client_event == nlohmann::json::object({ { "type", "response.create" } });
            send_event(R"({"type":"response.done","server_event_seq":1,"response":{"id":"response-1"}})");
            const nlohmann::json response_ack = read_event();
            const nlohmann::json close = read_event();
            received_expected_acknowledgements = created_ack.at("type") == "session.event_ack"
                && created_ack.at("server_event_seq") == 0U && response_ack.at("type") == "session.event_ack"
                && response_ack.at("server_event_seq") == 1U;
            received_expected_close = close.at("type") == "session.close";
            send_event(R"({"type":"session.closed","server_event_seq":2})");
            beast::flat_buffer close_buffer;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            socket.read(close_buffer, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
        "--request-json", R"({"modalities":["audio","text"]})", "--websocket-send", R"({"type":"response.create"})",
        "--backend-host", "127.0.0.1", "--backend-port", port, "--api-key", "duplex-key",
        "--http-headers", R"({"X-Trace":"duplex-start"})", "--vllm-omni-duplex-response-count", "1", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "vLLM-Omni duplex start loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_upgrade);
    EXPECT_TRUE(received_expected_session);
    EXPECT_TRUE(received_expected_event);
    EXPECT_TRUE(received_expected_acknowledgements);
    EXPECT_TRUE(received_expected_close);
    EXPECT_TRUE(client_closed);
    EXPECT_NE(cout.str().find(R"("type":"session.created")"), std::string::npos);
}

TEST(ExceptionSafeMain, maps_vllm_omni_video_stream_event_file_to_websocket)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-omni-video-stream-events-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);
    {
        std::ofstream events{ output_root / "events.json" };
        ASSERT_TRUE(events.is_open());
        events << R"([{"type":"video.frame","data":"aGVsbG8=","frame_id":"frame-1","pts_ms":0},{"type":"audio.chunk","data":"AQIDBA=="},{"type":"video.query","text":"Describe this scene"}])";
    }
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    acceptor.non_blocking(true);
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_upgrade{};
    bool received_expected_inputs{};
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code accept_error;
            for (unsigned int attempt{}; attempt < 500U; ++attempt)
            {
                acceptor.accept(beast::get_lowest_layer(socket).socket(), accept_error);
                if (!accept_error) break;
                if (accept_error != asio::error::would_block && accept_error != asio::error::try_again)
                    throw boost::system::system_error{ accept_error };
                std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
            }
            if (accept_error) throw boost::system::system_error{ accept_error };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_upgrade = upgrade_request.target() == "/v1/video/chat/stream"
                && upgrade_request["Authorization"] == "Bearer video-stream-key"
                && upgrade_request["X-Proxy-Token"] == "video-stream";
            socket.accept(upgrade_request);

            std::vector<nlohmann::json> incoming_events;
            beast::flat_buffer incoming;
            for (int index{}; index < 5; ++index)
            {
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.read(incoming);
                incoming_events.push_back(nlohmann::json::parse(beast::buffers_to_string(incoming.data())));
                incoming.consume(incoming.size());
            }
            received_expected_inputs = incoming_events.size() == 5U
                && incoming_events[0].at("type") == "session.config"
                && incoming_events[0].at("model") == "Qwen/Qwen3-Omni"
                && incoming_events[0].at("modalities") == nlohmann::json::array({ "text" })
                && incoming_events[1].at("type") == "video.frame"
                && incoming_events[1].at("data") == "aGVsbG8="
                && incoming_events[1].at("frame_id") == "frame-1"
                && incoming_events[2].at("type") == "audio.chunk"
                && incoming_events[2].at("data") == "AQIDBA=="
                && incoming_events[3].at("type") == "video.query"
                && incoming_events[3].at("text") == "Describe this scene"
                && incoming_events[4].at("type") == "video.done";
            const auto send_text = [&socket](const std::string& event)
            {
                socket.text(true);
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.write(asio::buffer(event));
            };
            send_text(R"({"type":"response.start"})");
            send_text(R"({"type":"response.text.delta","delta":"A person"})");
            send_text(R"({"type":"response.text.done","text":"A person walks."})");
            send_text(R"({"type":"session.done"})");
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "stream", "--backend", "vllm", "--model", "Qwen/Qwen3-Omni",
        "--request-json", R"({"modalities":["text"],"num_frames":4})", "--video-stream-events-file", "events.json",
        "--backend-host", "127.0.0.1", "--backend-port", port, "--api-key", "video-stream-key",
        "--http-headers", R"({"X-Proxy-Token":"video-stream"})", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "vLLM-Omni video WebSocket loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_upgrade);
    EXPECT_TRUE(received_expected_inputs);
    EXPECT_TRUE(client_closed);
    EXPECT_THAT(cout.str(), testing::HasSubstr(R"({"delta":"A person","type":"response.text.delta"})"));
    EXPECT_THAT(cout.str(), testing::HasSubstr(R"({"text":"A person walks.","type":"response.text.done"})"));
    EXPECT_THAT(cout.str(), testing::HasSubstr(R"({"type":"session.done"})"));
}

TEST(ExceptionSafeMain, runs_vllm_omni_openpi_policy_session_from_cli)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_handshake{};
    bool received_expected_inference{};
    std::string received_inference_dump;
    bool received_expected_reset{};
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            acceptor.accept(beast::get_lowest_layer(socket).socket());
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_handshake = upgrade_request.target() == "/v1/realtime/robot/openpi"
                && upgrade_request["Authorization"] == "Api-Key openpi-token"
                && upgrade_request["X-Trace"] == "openpi-cli";
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept(upgrade_request);

            const auto send_message = [&socket](const nlohmann::json& message)
            {
                const std::vector<std::uint8_t> bytes{ nlohmann::json::to_msgpack(message) };
                socket.binary(true);
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.write(asio::buffer(bytes));
            };
            send_message(nlohmann::json::object({
                { "action_space", "joint_position" }, { "action_horizon", 1 }, { "action_dim", 1 } }));

            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            const std::string incoming_data{ beast::buffers_to_string(incoming.data()) };
            const nlohmann::json inference = nlohmann::json::from_msgpack(incoming_data.begin(), incoming_data.end());
            received_inference_dump = inference.dump();
            if (inference.is_object() && inference.contains("observation")
                && inference.at("observation").is_object() && inference.at("observation").contains("image"))
            {
                received_expected_inference = received_inference_dump.find(R"("endpoint":"infer")") != std::string::npos
                    && received_inference_dump.find(R"("__ndarray__":true)") != std::string::npos
                    && received_inference_dump.find(R"("shape":[2])") != std::string::npos
                    && received_inference_dump.find(R"("bytes":[1,2])") != std::string::npos;
            }
            const nlohmann::json action{ { "__ndarray__", true }, { "dtype", "<f4" },
                { "shape", nlohmann::json::array({ 1, 1 }) },
                { "data", nlohmann::json::binary(std::vector<std::uint8_t>{ 0U, 0U, 0x80U, 0x3fU }) } };
            send_message(action);
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            const std::string reset_data{ beast::buffers_to_string(incoming.data()) };
            received_expected_reset = socket.got_binary()
                && nlohmann::json::from_msgpack(reset_data.begin(), reset_data.end())
                    == nlohmann::json::object({ { "endpoint", "reset" } });
            send_message(nlohmann::json::object({ { "status", "reset successful" } }));
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "robot-policy", "session", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", port, "--api-key", "openpi-token", "--http-headers", R"({"X-Trace":"openpi-cli"})",
        "--request-json", R"({"requests":[{"observation":{"image":{"__ndarray__":true,"dtype":"|u1","shape":[2],"data_base64":"AQI="}}},{"endpoint":"reset"}]})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "vLLM-Omni OpenPI WebSocket loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_handshake);
    EXPECT_TRUE(received_expected_inference) << received_inference_dump;
    EXPECT_TRUE(received_expected_reset);
    EXPECT_TRUE(client_closed);
    const std::string output{ cout.str() };
    EXPECT_THAT(output, testing::HasSubstr(R"({"config":{"action_dim":1,"action_horizon":1,"action_space":"joint_position"},"type":"policy_server_config"})"));
    EXPECT_THAT(output, testing::HasSubstr(R"({"endpoint":"infer","result":{"__ndarray__":true,"data_base64":)"));
    EXPECT_THAT(output, testing::HasSubstr(R"("shape":[1,1]})"));
    EXPECT_THAT(output, testing::HasSubstr(R"({"endpoint":"reset","result":{"status":"reset successful"}})"));
}

TEST(ExceptionSafeMain, maps_koboldcpp_image_interrogation_options_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-interrogation-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    {
        std::ofstream image{ output_root / "inputs" / "input.png", std::ios::binary };
        ASSERT_TRUE(image.is_open());
        image << "image-bytes";
    }
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/interrogate");
        EXPECT_EQ(request["X-Proxy-Token"], "image-proxy");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("image"), "aW1hZ2UtYnl0ZXM=");
        EXPECT_EQ(body.at("model"), "deepdanbooru");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"caption":"A small blue square."})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "interrogate", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--input-image", "inputs/input.png", "--request-json", R"({"model":"deepdanbooru"})",
        "--http-headers", R"({"X-Proxy-Token":"image-proxy"})", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "A small blue square.\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_image_progress_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/sdapi/v1/progress?genkey=generation-123&skip_current_image=false");
        EXPECT_EQ(request["X-Proxy-Token"], "progress-proxy");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"progress":0.25,"eta_relative":3.5,"state":{"skipped":false},"current_image":null,"textinfo":"sampling","future_field":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "progress", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", R"({"genkey":"generation-123","skip_current_image":false})",
        "--http-headers", R"({"X-Proxy-Token":"progress-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(nlohmann::json::parse(cout.str()).at("future_field"), true);
}

TEST(ExceptionSafeMain, maps_koboldcpp_image_upscalers_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/sdapi/v1/upscalers");
        EXPECT_EQ(request["X-Proxy-Token"], "upscaler-proxy");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"([{"name":"ESRGAN","model_name":"4xESRGAN","model_path":"models/4xESRGAN.pth","model_url":null,"scale":4,"vendor_extension":true},{"name":"Lanczos","model_name":null,"model_path":null,"model_url":null,"scale":null}])";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "upscalers", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"upscaler-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    const nlohmann::json output = nlohmann::json::parse(cout.str());
    ASSERT_EQ(output.size(), 2U);
    EXPECT_EQ(output[0].at("name"), "ESRGAN");
    EXPECT_TRUE(output[0].at("vendor_extension").get<bool>());
    EXPECT_TRUE(output[1].at("model_name").is_null());
}

TEST(ExceptionSafeMain, maps_koboldcpp_image_catalog_routes_to_cli_requests)
{
    struct Route
    {
        std::vector<std::string> command;
        std::string path;
        std::string response_body;
    };
    const std::vector<Route> routes{
        { { "images", "options" }, "/sdapi/v1/options",
            R"({"sd_model_checkpoint":"model.safetensors","samples_format":"png","extension_field":{"enabled":true}})" },
        { { "loras", "list" }, "/sdapi/v1/loras",
            R"([{"name":"style","alias":"style alias","path":"loras/style.safetensors","metadata":{"ss_output_name":"style"},"vendor_extension":true}])" },
        { { "images", "latent-upscale-modes" }, "/sdapi/v1/latent-upscale-modes", "[]" }
    };
    for (const Route& route : routes)
    {
        LoopbackHttpServer server{ [&route](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), route.path);
            EXPECT_TRUE(request.body().empty());
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            EXPECT_EQ(request["X-Proxy-Token"], "kobold-image-catalog");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = route.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe" };
        arguments.insert(arguments.end(), route.command.begin(), route.command.end());
        arguments.insert(arguments.end(), { "--backend", "koboldcpp", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--http-headers", R"({"X-Proxy-Token":"kobold-image-catalog"})", "--logging-file", "" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route.path;
        server.Finish();
        EXPECT_EQ(nlohmann::json::parse(cout.str()), nlohmann::json::parse(route.response_body)) << route.path;
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_cached_image_result_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/sdapi/v1/get_last.json?genkey=generation-42");
        EXPECT_EQ(request["X-Proxy-Token"], "cached-image-proxy");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"images":["aW1hZ2U="],"parameters":{"prompt":"kobold"},"info":"{}","future_field":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "cached-result", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", R"({"genkey":"generation-42"})",
        "--http-headers", R"({"X-Proxy-Token":"cached-image-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    const nlohmann::json output = nlohmann::json::parse(cout.str());
    EXPECT_EQ(output.at("images"), nlohmann::json::array({ "aW1hZ2U=" }));
    EXPECT_TRUE(output.at("future_field").get<bool>());
}

TEST(ExceptionSafeMain, maps_koboldcpp_image_samplers_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/sdapi/v1/samplers");
        EXPECT_EQ(request["X-Proxy-Token"], "sampler-proxy");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"([{"name":"Euler a","aliases":["k_euler_a"],"options":{},"vendor_extension":true}])";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "samplers", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"sampler-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    const nlohmann::json output = nlohmann::json::parse(cout.str());
    ASSERT_EQ(output.size(), 1U);
    EXPECT_EQ(output[0].at("name"), "Euler a");
    EXPECT_TRUE(output[0].at("vendor_extension").get<bool>());
}

TEST(ExceptionSafeMain, maps_koboldcpp_image_schedulers_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/sdapi/v1/schedulers");
        EXPECT_EQ(request["X-Proxy-Token"], "scheduler-proxy");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"([{"name":"Euler","label":"Euler scheduler","aliases":["k_euler"],"default_rho":0.5,"need_inner_model":false,"vendor_extension":true},{"name":"DDIM","label":"DDIM","aliases":null,"default_rho":null,"need_inner_model":null}])";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "schedulers", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"scheduler-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    const nlohmann::json output = nlohmann::json::parse(cout.str());
    ASSERT_EQ(output.size(), 2U);
    EXPECT_EQ(output[0].at("label"), "Euler scheduler");
    EXPECT_DOUBLE_EQ(output[0].at("default_rho").get<double>(), 0.5);
    EXPECT_TRUE(output[0].at("vendor_extension").get<bool>());
    EXPECT_TRUE(output[1].at("aliases").is_null());
}

TEST(ExceptionSafeMain, maps_koboldcpp_image_models_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/sdapi/v1/sd-models");
        EXPECT_EQ(request["X-Proxy-Token"], "image-model-proxy");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"([{"title":"image model","model_name":"model","hash":null,"sha256":"abc","filename":"model.safetensors","config":null,"vendor_extension":true}])";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "models", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"image-model-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    const nlohmann::json output = nlohmann::json::parse(cout.str());
    ASSERT_EQ(output.size(), 1U);
    EXPECT_EQ(output[0].at("title"), "image model");
    EXPECT_TRUE(output[0].at("hash").is_null());
    EXPECT_TRUE(output[0].at("vendor_extension").get<bool>());
}

TEST(ExceptionSafeMain, maps_koboldcpp_server_properties_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/props");
        EXPECT_EQ(request["X-Proxy-Token"], "properties-proxy");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"n_ctx":8192,"chat_template":"template","vision":true,"audio":false,"vendor_extension":"preserved"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "properties", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"properties-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    const nlohmann::json output = nlohmann::json::parse(cout.str());
    EXPECT_EQ(output.at("n_ctx"), 8192);
    EXPECT_TRUE(output.at("vision").get<bool>());
    EXPECT_EQ(output.at("vendor_extension"), "preserved");
}

TEST(ExceptionSafeMain, maps_koboldcpp_music_options_to_cli_requests)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-music-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    {
        std::ofstream audio{ output_root / "inputs" / "track.wav", std::ios::binary };
        ASSERT_TRUE(audio.is_open());
        audio << "wav-data";
    }
    int request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer music-key");
        EXPECT_EQ(request["X-Proxy-Token"], "music-options");
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request_count++ == 0)
        {
            EXPECT_EQ(request.target(), "/api/extra/music/prepare");
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("caption"), "calm piano");
            EXPECT_EQ(body.at("duration"), 30);
            response.body() = R"({"plan":"generated-plan"})";
            return response;
        }
        EXPECT_EQ(request.target(), "/api/extra/music/transcribe");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"file\"; filename=\"track.wav\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("Content-Type: audio/wav\r\n\r\nwav-data\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"language\"\r\n\r\nen\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"prompt\"\r\n\r\nrecognize notes\r\n"));
        response.body() = R"({"text":"recognized","abc":"C D E"})";
        return response;
    } };
    CommandLineArgs prepare_args{ "Hermit.exe", "music", "prepare", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "music-key", "--http-headers", R"({"X-Proxy-Token":"music-options"})",
        "--request-json", R"({"caption":"calm piano","duration":30})", "--logging-file", "" };
    {
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(prepare_args.argc(), prepare_args.argv()), 0);
        EXPECT_EQ(cout.str(), "{\"plan\":\"generated-plan\"}\n");
    }
    CommandLineArgs transcribe_args{ "Hermit.exe", "music", "transcribe", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "music-key", "--http-headers", R"({"X-Proxy-Token":"music-options"})",
        "--input-audio", "inputs/track.wav", "--request-json", R"({"language":"en","prompt":"recognize notes"})",
        "--path-base", output_root.string(), "--logging-file", "" };
    {
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(transcribe_args.argc(), transcribe_args.argv()), 0);
        EXPECT_EQ(nlohmann::json::parse(cout.str()).at("abc"), "C D E");
    }
    server.Finish();
    EXPECT_EQ(request_count, 2);
}

TEST(ExceptionSafeMain, saves_vllm_video_stream_output_to_mp4_file)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-stream-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);
    {
        std::ofstream controls{ output_root / "controls.json" };
        ASSERT_TRUE(controls.is_open());
        controls << R"([{"at":0.05,"event":{"type":"session.ping"}},{"at":0.05,"event":{"type":"session.stop"}}])";
    }
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    acceptor.non_blocking(true);
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_upgrade{};
    bool received_expected_start{};
    bool received_expected_controls{};
    bool client_closed{};
    std::chrono::steady_clock::duration control_delay{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code accept_error;
            for (unsigned int attempt{}; attempt < 500U; ++attempt)
            {
                acceptor.accept(beast::get_lowest_layer(socket).socket(), accept_error);
                if (!accept_error) break;
                if (accept_error != asio::error::would_block && accept_error != asio::error::try_again)
                    throw boost::system::system_error{ accept_error };
                std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
            }
            if (accept_error) throw boost::system::system_error{ accept_error };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_upgrade = upgrade_request.target() == "/v1/realtime/video"
                && upgrade_request["Authorization"] == "Bearer video-token"
                && upgrade_request["X-Trace"] == "stream-output";
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept(upgrade_request);

            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            const nlohmann::json start = nlohmann::json::parse(beast::buffers_to_string(incoming.data()));
            received_expected_start = start.at("type") == "session.start" && start.at("format") == "m4s"
                && start.at("model") == "Helios-Distilled" && start.at("prompt") == "sunset timelapse";
            const auto send_text = [&socket](const std::string& event)
            {
                socket.text(true);
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.write(asio::buffer(event));
            };
            const auto video_start_sent_at{ std::chrono::steady_clock::now() };
            send_text(R"({"type":"video.start","request_id":"request-1","format":"m4s"})");
            std::vector<std::string> controls;
            for (int index{}; index < 2; ++index)
            {
                beast::flat_buffer control_buffer;
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.read(control_buffer);
                controls.emplace_back(beast::buffers_to_string(control_buffer.data()));
            }
            control_delay = std::chrono::steady_clock::now() - video_start_sent_at;
            const nlohmann::json ping = nlohmann::json::parse(controls.at(0));
            const nlohmann::json stop = nlohmann::json::parse(controls.at(1));
            received_expected_controls = ping.at("type") == "session.ping" && stop.at("type") == "session.stop";
            send_text(R"({"type":"video.chunk_metadata","request_id":"request-1","byte_length":3,"num_frames":1})");
            const std::string chunk{ "abc" };
            socket.binary(true);
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(chunk));
            send_text(R"({"type":"session.done","request_id":"request-1","chunks":1,"stopped":true})");
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "stream-output", "--backend", "vllm", "--model", "Helios-Distilled",
        "--request-json", R"({"prompt":"sunset timelapse"})", "--backend-host", "127.0.0.1", "--backend-port", port,
        "--api-key", "video-token", "--http-headers", R"({"X-Trace":"stream-output"})", "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "renders/streamed", "--video-output-controls-file", "controls.json" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "vLLM video WebSocket loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_upgrade);
    EXPECT_TRUE(received_expected_start);
    EXPECT_TRUE(received_expected_controls);
    EXPECT_GE(control_delay, std::chrono::milliseconds{ 40 });
    EXPECT_TRUE(client_closed);
    const std::filesystem::path video_path{ output_root / "renders" / "streamed.mp4" };
    std::ifstream video{ video_path, std::ios::binary };
    ASSERT_TRUE(video.is_open()) << video_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ video }, std::istreambuf_iterator<char>{} }), "abc");
}

TEST(ExceptionSafeMain, saves_vllm_omni_audio_generation_with_mp3_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-audio-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "ID3\0audio", 9 };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &audio](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/generate");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer audio-generation-key");
        EXPECT_EQ(request["X-Trace"], "audio-output");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "stable-audio");
        EXPECT_EQ(body.at("input"), "Ocean waves");
        EXPECT_EQ(body.at("response_format"), "mp3");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/mpeg;rate=44100");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "audio", "generate", "--backend", "vllm", "--model", "stable-audio",
        "--request-json", R"({"input":"Ocean waves","audio_length":5,"response_format":"mp3"})",
        "--api-key", "audio-generation-key", "--http-headers", R"({"X-Trace":"audio-output"})",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "renders/waves" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path audio_path{ output_root / "renders" / "waves.mp3" };
    std::ifstream output{ audio_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << audio_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, saves_vllm_omni_speech_with_mime_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-speech-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "MP3\0voice", 9 };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &audio](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/speech");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["Authorization"], "Bearer speech-token");
        EXPECT_EQ(request["X-Trace"], "speech-create");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "tts-model");
        EXPECT_EQ(body.at("input"), "Hello there.");
        EXPECT_EQ(body.at("response_format"), "mp3");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/mpeg;rate=24000");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "vllm", "--model", "tts-model",
        "--request-json", R"({"input":"Hello there.","voice":"vivian","response_format":"mp3"})",
        "--api-key", "speech-token", "--http-headers", R"({"X-Trace":"speech-create"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/voice" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path audio_path{ output_root / "renders" / "voice.mp3" };
    std::ifstream output{ audio_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << audio_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, saves_ollama_speech_with_mime_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-ollama-speech-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "WAV\0voice", 9 };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &audio](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/speech");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["Authorization"], "Bearer ollama-token");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-speech");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "tts-model");
        EXPECT_EQ(body.at("input"), "Hello there.");
        EXPECT_EQ(body.at("response_format"), "wav");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav;rate=24000");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "ollama", "--model", "tts-model",
        "--request-json", R"({"input":"Hello there.","response_format":"wav"})", "--api-key", "ollama-token",
        "--http-headers", R"({"X-Proxy-Token":"ollama-speech"})",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "renders/voice" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path audio_path{ output_root / "renders" / "voice.wav" };
    std::ifstream output{ audio_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << audio_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, maps_style_bert_vits2_editor_text_and_version_options_to_cli_requests)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-sb-editor-cli-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    {
        std::ofstream prompt_file{ output_root / "inputs" / "normalize.txt" };
        ASSERT_TRUE(prompt_file.is_open());
        prompt_file << "text from file";
    }
    struct Case
    {
        std::string action;
        std::string target;
        boost::beast::http::verb method;
        std::string body;
        std::string response;
        std::string prompt_option;
        std::string prompt_value;
    };
    const std::vector<Case> cases
    {
        { "version", "/api/version", boost::beast::http::verb::get, "", R"("1.2.3")", "", "" },
        { "g2p", "/api/g2p", boost::beast::http::verb::post, R"({"text":"hello"})",
            R"([{"mora":"HELLO","tone":0}])", "--prompt", "hello" },
        { "normalize", "/api/normalize", boost::beast::http::verb::post, R"({"text":"text from file"})",
            R"("normalized text")", "--prompt-file", "inputs/normalize.txt" },
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_EQ(request["X-Proxy-Token"], "sb-editor");
            if (test_case.method == boost::beast::http::verb::post)
            {
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
                EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body));
            }
            else EXPECT_TRUE(request.body().empty());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "editor", test_case.action, "--backend", "style-bert-vits2",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"sb-editor"})",
            "--path-base", output_root.string(), "--logging-file", "" };
        if (!test_case.prompt_option.empty())
        {
            arguments.push_back(test_case.prompt_option);
            arguments.push_back(test_case.prompt_value);
        }
        std::vector<char*> argv;
        argv.reserve(arguments.size());
        for (std::string& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_style_bert_vits2_editor_dictionary_options_to_cli_requests)
{
    constexpr std::string_view word_id{ "550e8400-e29b-41d4-a716-446655440000" };
    struct Case
    {
        std::string action;
        boost::beast::http::verb method;
        std::string target;
        std::string body;
        std::string response;
        int status;
        bool with_word_id;
        bool with_request_json;
    };
    const std::vector<Case> cases
    {
        { "dictionary-list", boost::beast::http::verb::get, "/api/user_dict", "", "{}", 200, false, false },
        { "dictionary-add", boost::beast::http::verb::post, "/api/user_dict_word",
            R"({"surface":"Hermit","pronunciation":"ヘルミット","accent_type":0,"priority":5})",
            R"({"uuid":"550e8400-e29b-41d4-a716-446655440000"})", 201, false, true },
        { "dictionary-update", boost::beast::http::verb::put, "/api/user_dict_word/550e8400-e29b-41d4-a716-446655440000",
            R"({"surface":"Hermit","pronunciation":"ヘルミット","accent_type":0,"priority":5})",
            R"({"uuid":"550e8400-e29b-41d4-a716-446655440000"})", 200, true, true },
        { "dictionary-delete", boost::beast::http::verb::delete_, "/api/user_dict_word/550e8400-e29b-41d4-a716-446655440000",
            "", R"({"uuid":"550e8400-e29b-41d4-a716-446655440000"})", 200, true, false },
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_EQ(request["X-Proxy-Token"], "sb-editor-dictionary");
            if (test_case.body.empty()) EXPECT_TRUE(request.body().empty());
            else
            {
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
                EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body));
            }
            LoopbackHttpServer::Response response{ static_cast<boost::beast::http::status>(test_case.status), 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "editor", test_case.action, "--backend", "style-bert-vits2",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"sb-editor-dictionary"})", "--logging-file", "" };
        if (test_case.with_word_id)
        {
            arguments.emplace_back("--style-bert-vits2-editor-word-id");
            arguments.emplace_back(word_id);
        }
        if (test_case.with_request_json)
        {
            arguments.emplace_back("--request-json");
            arguments.push_back(test_case.body);
        }
        std::vector<char*> argv;
        argv.reserve(arguments.size());
        for (std::string& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_style_bert_vits2_editor_model_and_synthesis_options_to_cli_requests)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-sb-editor-synthesis-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    const std::string wav{ "RIFF\0\0\0\0WAVE", 12 };
    struct Case
    {
        std::string command;
        std::string action;
        boost::beast::http::verb method;
        std::string target;
        std::string body;
        std::string response;
        bool saves_audio;
        bool uses_default_output;
    };
    const std::vector<Case> cases
    {
        { "models", "editor-list", boost::beast::http::verb::get, "/api/models_info", "",
            R"([{"name":"voice","files":["G_1000.safetensors"],"styles":["Neutral"],"speakers":["speaker"]}])", false, false },
        { "editor", "synthesis", boost::beast::http::verb::post, "/api/synthesis",
            R"({"model":"voice","modelFile":"G_1000.safetensors","text":"hello","moraToneList":[{"mora":"コ","tone":0}]})", "", true, true },
        { "editor", "multi-synthesis", boost::beast::http::verb::post, "/api/multi_synthesis",
            R"({"lines":[{"model":"voice","modelFile":"G_1000.safetensors","text":"hello","moraToneList":[{"mora":"コ","tone":1}]}]})", "", true, false },
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case, &wav](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_EQ(request["X-Proxy-Token"], "sb-editor-synthesis");
            if (test_case.body.empty()) EXPECT_TRUE(request.body().empty());
            else
            {
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
                EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body));
            }
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            if (test_case.saves_audio)
            {
                response.set(boost::beast::http::field::content_type, "audio/wav; charset=binary");
                response.body() = wav;
            }
            else
            {
                response.set(boost::beast::http::field::content_type, "application/json");
                response.body() = test_case.response;
            }
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", test_case.command, test_case.action, "--backend", "style-bert-vits2",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"sb-editor-synthesis"})",
            "--path-base", output_root.string(), "--logging-file", "" };
        if (!test_case.body.empty())
        {
            arguments.emplace_back("--request-json");
            arguments.push_back(test_case.body);
        }
        if (test_case.saves_audio && !test_case.uses_default_output)
        {
            arguments.emplace_back("--style-bert-vits2-output-file");
            arguments.push_back("renders/" + test_case.action + ".wav");
        }
        std::vector<char*> argv;
        argv.reserve(arguments.size());
        for (std::string& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0) << test_case.action;
        server.Finish();
        if (test_case.saves_audio)
        {
            const std::filesystem::path output_directory{ test_case.uses_default_output ? output_root : output_root / "renders" };
            std::filesystem::directory_iterator output{ output_directory };
            ASSERT_NE(output, std::filesystem::directory_iterator{});
            const std::filesystem::path output_path{ output->path() };
            EXPECT_EQ(output_path.extension(), ".wav");
            if (test_case.uses_default_output)
            {
                const std::string stem{ output_path.stem().string() };
                ASSERT_EQ(stem.size(), 14U);
                for (const char character : stem) EXPECT_TRUE(character >= '0' && character <= '9');
            }
            else EXPECT_EQ(output_path.filename(), test_case.action + ".wav");
            ++output;
            EXPECT_EQ(output, std::filesystem::directory_iterator{});
            std::ifstream audio{ output_path, std::ios::binary };
            ASSERT_TRUE(audio.is_open()) << test_case.action;
            EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ audio }, std::istreambuf_iterator<char>{} }), wav) << test_case.action;
        }
        else EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_style_bert_vits2_voice_options_to_cli_request_and_saves_wav)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-sb-synthesis-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "RIFF0000WAVE-synthesis-bytes" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &audio](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_THAT(std::string{ request.target() }, testing::StartsWith("/voice/custom?"));
        const std::string target{ request.target() };
        EXPECT_NE(target.find("mode=custom"), std::string::npos);
        EXPECT_EQ(target.find("text=old"), std::string::npos);
        for (const std::string_view query : { "text=hello", "encoding=utf-8", "sdp_ratio=0.35", "noise=0.45", "noisew=0.55",
            "length=1.25", "language=JP", "auto_split=false", "split_interval=0.75", "model_name=demo-model",
            "speaker_name=demo-speaker", "assist_text=assist", "assist_text_weight=0.65", "style=calm", "style_weight=0.85",
            "reference_audio_path=reference.wav" })
        {
            EXPECT_NE(target.find(query), std::string::npos) << query;
        }
        EXPECT_EQ(target.find("model_id="), std::string::npos);
        EXPECT_EQ(target.find("speaker_id="), std::string::npos);
        EXPECT_EQ(request["X-Proxy-Token"], "sb-generation");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-host", "127.0.0.1",
        "--style-bert-vits2-port", server.port(), "--style-bert-vits2-target", "/voice/custom?mode=custom&text=old", "--style-bert-vits2-text", "hello",
        "--style-bert-vits2-encoding", "utf-8", "--style-bert-vits2-model-name", "demo-model", "--style-bert-vits2-model-id", "7",
        "--style-bert-vits2-speaker-name", "demo-speaker", "--style-bert-vits2-speaker-id", "9",
        "--style-bert-vits2-stochastic-duration-predictor-ratio", "0.35", "--style-bert-vits2-noise", "0.45",
        "--style-bert-vits2-stochastic-duration-predictor-noise-scale", "0.55", "--style-bert-vits2-length", "1.25",
        "--style-bert-vits2-language", "JP", "--style-bert-vits2-auto-split", "false", "--style-bert-vits2-split-interval", "0.75",
        "--style-bert-vits2-assist-text", "assist", "--style-bert-vits2-assist-text-weight", "0.65", "--style-bert-vits2-style", "calm",
        "--style-bert-vits2-style-weight", "0.85", "--style-bert-vits2-reference-audio-path", "reference.wav",
        "--http-headers", R"({"X-Proxy-Token":"sb-generation"})", "--path-base", output_root.string(), "--logging-file", "",
        "--style-bert-vits2-output-file", "renders/speech.wav" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    std::ifstream output{ output_root / "renders" / "speech.wav", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, maps_style_bert_vits2_model_and_speaker_ids_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-sb-id-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "RIFF0000WAVE-id-options" };
    LoopbackHttpServer server{ [&audio](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        const std::string target{ request.target() };
        EXPECT_THAT(target, testing::StartsWith("/voice?"));
        EXPECT_NE(target.find("text=hello"), std::string::npos);
        EXPECT_NE(target.find("model_id=7"), std::string::npos);
        EXPECT_NE(target.find("speaker_id=9"), std::string::npos);
        EXPECT_EQ(target.find("model_name="), std::string::npos);
        EXPECT_EQ(target.find("speaker_name="), std::string::npos);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-host", "127.0.0.1",
        "--style-bert-vits2-port", server.port(), "--style-bert-vits2-text", "hello", "--style-bert-vits2-model-id", "7",
        "--style-bert-vits2-speaker-id", "9", "--path-base", output_root.string(), "--logging-file", "",
        "--style-bert-vits2-output-file", "renders/speech.wav" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "speech.wav", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, retrieves_style_bert_vits2_audio_path_and_saves_wav)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-sb-audio-path-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "RIFF0000WAVE-audio-path-bytes" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &audio](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/tools/GetAudio?token=custom&path=generated.wav");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2",
        "--style-bert-vits2-host", "127.0.0.1", "--style-bert-vits2-port", server.port(),
        "--style-bert-vits2-audio-path", "generated.wav", "--style-bert-vits2-audio-target",
        "/tools/GetAudio?token=custom&path=old",
        "--style-bert-vits2-output-file", "renders/copied.wav", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path audio_path{ output_root / "renders" / "copied.wav" };
    std::ifstream output{ audio_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << audio_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, sends_comfyui_custom_request_options_to_loopback)
{
    const std::filesystem::path input_root{ std::filesystem::current_path() / "runtime-comfyui-custom-request-test" };
    std::filesystem::remove_all(input_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ input_root };
    std::filesystem::create_directories(input_root);
    std::string request_body{
        "--node-boundary\r\n"
        "Content-Disposition: form-data; name=\"message\"\r\n\r\n"
        "hello from CLI\r\n"
        "binary=" };
    request_body.push_back('\0');
    request_body.push_back(static_cast<char>(0xff));
    request_body.append("\r\n--node-boundary--\r\n");
    {
        std::ofstream body_file{ input_root / "custom-node-form.bin", std::ios::binary };
        ASSERT_TRUE(body_file.is_open());
        body_file.write(request_body.data(), static_cast<std::streamsize>(request_body.size()));
        ASSERT_TRUE(body_file.good());
    }
    std::size_t request_count{};
    std::string response_body{ "raw response bytes" };
    response_body.push_back('\0');
    response_body.push_back(static_cast<char>(0xff));
    LoopbackHttpServer server{ [&request_count, &request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::patch);
        EXPECT_EQ(request.target(), "/example-node/submit");
        EXPECT_EQ(request.body(), request_body);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "multipart/form-data; boundary=node-boundary");
        EXPECT_EQ(request["X-Node-Token"], "node-token");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/octet-stream");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "request", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--path-base", input_root.string(), "--comfyui-api-method", "PATCH", "--comfyui-api-path", "/example-node/submit",
        "--comfyui-api-body-file", "custom-node-form.bin", "--comfyui-api-content-type", "multipart/form-data; boundary=node-boundary",
        "--comfyui-api-raw-response", "--http-headers", R"({"X-Node-Token":"node-token"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    EXPECT_EQ(cout.str(), response_body);
}

TEST(ExceptionSafeMain, sends_comfyui_options_method_to_loopback)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::options);
        EXPECT_EQ(request.target(), "/custom-capabilities");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"allow":["GET","POST"]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "request", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-method", "OPTIONS", "--comfyui-api-path", "/custom-capabilities", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "{\"allow\":[\"GET\",\"POST\"]}\n");
}

TEST(ExceptionSafeMain, maps_backend_api_http_request_options_to_loopback)
{
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::patch);
        EXPECT_EQ(request.target(), "/proxy/v1/responses?trace=cli");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/vnd.hermit+json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer backend-api-token");
        EXPECT_EQ(request["X-Proxy-Token"], "backend-api-options");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::parse(R"({"model":"local-model","input":"hello","extension":{"keep":true}})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"id":"resp-cli","status":"accepted"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "PATCH", "--http-path", "/proxy/v1/responses?trace=cli",
        "--request-json", R"({"model":"local-model","input":"hello","extension":{"keep":true}})",
        "--request-content-type", "application/vnd.hermit+json", "--api-key", "backend-api-token",
        "--http-headers", R"({"X-Proxy-Token":"backend-api-options"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    EXPECT_EQ(cout.str(), "{\"id\":\"resp-cli\",\"status\":\"accepted\"}\n");
}

TEST(ExceptionSafeMain, maps_ollama_head_routes_to_generic_cli_request)
{
    const std::vector<std::string> paths{ "/api/tags", "/api/version" };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&paths, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, paths.size());
        if (request_index >= paths.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        EXPECT_EQ(request.method(), boost::beast::http::verb::head);
        EXPECT_EQ(request.target(), paths[request_index++]);
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-head");
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    for (const std::string& path : paths)
    {
        CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "ollama", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-method", "HEAD", "--http-path", path,
            "--http-headers", R"({"X-Proxy-Token":"ollama-head"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << path;
        EXPECT_EQ(cout.str(), "\n") << path;
    }
    server.Finish();
    EXPECT_EQ(request_index, paths.size());
}

TEST(ExceptionSafeMain, maps_ollama_pprof_routes_to_generic_cli_request)
{
    struct Route
    {
        std::string path;
        std::string content_type;
        std::string response_body;
    };
    const std::vector<Route> routes{
        { "/debug/pprof/", "text/html; charset=utf-8", "<html>profiles</html>" },
        { "/debug/pprof/cmdline", "text/plain; charset=utf-8", std::string{ "Hermit\0--diag", 13 } },
        { "/debug/pprof/symbol?0x1234", "text/plain; charset=utf-8", "num_symbols: 1\n0x1234 example.symbol\n" },
        { "/debug/pprof/profile?seconds=1", "application/octet-stream", std::string{ "CPU\0profile", 11 } },
        { "/debug/pprof/trace?seconds=1", "application/octet-stream", std::string{ "\x10\x20TRACE", 7 } }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&routes, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, routes.size());
        if (request_index >= routes.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const Route& route{ routes[request_index++] };
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), route.path);
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-pprof");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, route.content_type);
        response.body() = route.response_body;
        return response;
    } };
    for (const Route& route : routes)
    {
        CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "ollama", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-method", "GET", "--http-path", route.path,
            "--http-headers", R"({"X-Proxy-Token":"ollama-pprof"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route.path;
        const bool binary{ route.content_type == "application/octet-stream" };
        EXPECT_EQ(cout.str(), binary ? route.response_body : route.response_body + "\n") << route.path;
    }
    server.Finish();
    EXPECT_EQ(request_index, routes.size());
}

TEST(ExceptionSafeMain, maps_style_bert_vits2_model_and_status_api_routes_to_generic_cli)
{
    struct Route
    {
        std::string method;
        std::string path;
        std::string request_body;
        std::string response_body;
        std::string content_type{ "application/json" };
    };
    const std::vector<Route> routes{
        { "GET", "/models/info", "", R"({"0":{"model_path":"models/voice","config_path":"configs/voice.json"}})" },
        { "POST", "/models/refresh", "{}", R"({"0":{"model_path":"models/voice","config_path":"configs/voice.json"}})" },
        { "GET", "/status", "", R"({"devices":["cpu"],"cpu_memory_used":0,"cpu_memory_total":1,"cpu_memory_usage":0,"gpus":[]})" },
        { "GET", "/openapi.json", "", R"({"openapi":"3.1.0","paths":{}})" },
        { "GET", "/docs", "", "<!doctype html><html>Swagger UI</html>", "text/html" },
        { "GET", "/redoc", "", "<!doctype html><html>ReDoc</html>", "text/html" }
    };
    for (const Route& route : routes)
    {
        LoopbackHttpServer server{ [&route](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method_string(), route.method);
            EXPECT_EQ(request.target(), route.path);
            EXPECT_EQ(request.body(), route.request_body);
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer style-editor-api-token");
            EXPECT_EQ(request["X-Proxy-Token"], "style-editor-api");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, route.content_type);
            response.body() = route.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "backend-api", "request", "--backend", "style-bert-vits2",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-method", route.method,
            "--http-path", route.path, "--api-key", "style-editor-api-token", "--http-headers",
            R"({"X-Proxy-Token":"style-editor-api"})", "--logging-file", "" };
        if (!route.request_body.empty())
        {
            arguments.emplace_back("--request-json");
            arguments.push_back(route.request_body);
        }
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route.path;
        server.Finish();
        EXPECT_EQ(cout.str(), route.response_body + "\n") << route.path;
    }
}

TEST(ExceptionSafeMain, requests_vllm_fastapi_documentation_routes_from_generic_cli)
{
    struct Route
    {
        std::string method;
        std::string path;
        std::string content_type;
        std::string response_body;
    };
    const std::vector<Route> routes{
        { "GET", "/openapi.json", "application/json", R"({"openapi":"3.1.0","paths":{"/v1/chat/completions":{}}})" },
        { "HEAD", "/openapi.json", "application/json", "" },
        { "GET", "/docs", "text/html; charset=utf-8", "<html>swagger ui</html>" },
        { "HEAD", "/docs", "text/html; charset=utf-8", "" },
        { "GET", "/redoc", "text/html; charset=utf-8", "<html>redoc</html>" },
        { "HEAD", "/redoc", "text/html; charset=utf-8", "" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&routes, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, routes.size());
        if (request_index >= routes.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const Route& route = routes[request_index++];
        EXPECT_EQ(request.method_string(), route.method);
        EXPECT_EQ(request.target(), route.path);
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-openapi-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-openapi-cli");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, route.content_type);
        response.body() = route.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    for (const Route& route : routes)
    {
        CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "vllm", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-method", route.method, "--http-path", route.path,
            "--api-key", "vllm-openapi-key", "--http-headers", R"({"X-Proxy-Token":"vllm-openapi-cli"})", "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route.method << ' ' << route.path;
    }
    server.Finish();
    EXPECT_EQ(request_index, routes.size());
    std::string expected_output;
    for (const Route& route : routes) expected_output.append(route.response_body).push_back('\n');
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, requests_vllm_swagger_oauth_redirect_from_generic_cli)
{
    const std::vector<std::pair<std::string, std::string>> requests{
        { "GET", "<html>swagger oauth redirect</html>" },
        { "HEAD", "" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&requests, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, requests.size());
        if (request_index >= requests.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const auto& [method, response_body] = requests[request_index++];
        EXPECT_EQ(request.method_string(), method);
        EXPECT_EQ(request.target(), "/docs/oauth2-redirect");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-oauth-docs-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-oauth-docs");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/html; charset=utf-8");
        response.body() = response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    for (const auto& request_case : requests)
    {
        const std::string& method = request_case.first;
        CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "vllm", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-method", method, "--http-path", "/docs/oauth2-redirect",
            "--api-key", "vllm-oauth-docs-key", "--http-headers", R"({"X-Proxy-Token":"vllm-oauth-docs"})", "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << method;
    }
    server.Finish();
    EXPECT_EQ(request_index, requests.size());
    EXPECT_EQ(cout.str(), "<html>swagger oauth redirect</html>\n\n");
}

TEST(ExceptionSafeMain, requests_vllm_endpoint_plugin_route_from_generic_cli)
{
    const std::string request_body{ R"({"refresh":true,"scope":"model-cache"})" };
    const std::string response_body{ R"({"enabled":true,"refreshed":1})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/plugins/example/admin/status?refresh=1");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-plugin-key");
        EXPECT_EQ(request["X-Plugin-Trace"], "plugin-route-cli");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(request_body));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "POST", "--http-path", "/plugins/example/admin/status?refresh=1",
        "--request-json", request_body, "--api-key", "vllm-plugin-key",
        "--http-headers", R"({"X-Plugin-Trace":"plugin-route-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, requests_koboldcpp_api_catalog_from_generic_cli)
{
    const std::string response_body{ R"({"paths":{"/api/v1/generate":{"post":{}},"/api/extra/websearch":{"post":{}}}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api");
        EXPECT_TRUE(request.body().empty());
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-api-catalog");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "GET", "--http-path", "/api",
        "--http-headers", R"({"X-Proxy-Token":"kobold-api-catalog"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_utility_routes_to_generic_cli_requests)
{
    struct Route
    {
        std::string path;
        std::string content_type;
        std::string response_body;
    };
    const std::vector<Route> routes{
        { "/docs", "text/html; charset=utf-8", "swagger documentation" },
        { "/v1", "text/html; charset=utf-8", "openai compatible routes" },
        { "/.well-known/serviceinfo", "application/json", R"({"name":"koboldcpp"})" },
        { "/", "text/html; charset=utf-8", "default UI" },
        { "/noscript", "text/html; charset=utf-8", "no-script UI" },
        { "/lcpp/", "text/html; charset=utf-8", "KoboldCpp UI" },
        { "/sdui", "text/html; charset=utf-8", "Stable Diffusion UI" },
        { "/musicui", "text/html; charset=utf-8", "music UI" },
        { "/manifest.json", "application/manifest+json", R"({"name":"KoboldCpp"})" }
    };
    for (const Route& route : routes)
    {
        LoopbackHttpServer server{ [&route](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), route.path);
            EXPECT_TRUE(request.body().empty());
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            EXPECT_EQ(request["X-Proxy-Token"], "kobold-utility-route");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, route.content_type);
            response.body() = route.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-method", "GET", "--http-path", route.path,
            "--http-headers", R"({"X-Proxy-Token":"kobold-utility-route"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route.path;
        server.Finish();
        EXPECT_EQ(cout.str(), route.response_body + "\n") << route.path;
    }
}

TEST(ExceptionSafeMain, reports_koboldcpp_slots_as_unavailable_from_generic_cli)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/slots");
        EXPECT_TRUE(request.body().empty());
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-slots-unavailable");
        LoopbackHttpServer::Response response{ boost::beast::http::status::not_implemented, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"detail":"Not Implemented"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "GET", "--http-path", "/slots",
        "--http-headers", R"({"X-Proxy-Token":"kobold-slots-unavailable"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), -1);
    server.Finish();
    EXPECT_TRUE(cout.str().empty());
}

TEST(ExceptionSafeMain, maps_koboldcpp_comfyui_compatibility_routes_to_generic_cli)
{
    struct Route
    {
        std::string path;
        std::string response_body;
    };
    const std::vector<Route> routes{
        { "/system_stats", R"({"system":{},"devices":[]})" },
        { "/object_info", R"({"CheckpointLoaderSimple":{"input":{}}})" },
        { "/models/checkpoints", R"(["model.safetensors"])" },
        { "/api/models/checkpoints", R"(["model.safetensors"])" },
        { "/models/loras", R"(["detailer.safetensors"])" },
        { "/api/models/loras", R"(["detailer.safetensors"])" }
    };
    for (const Route& route : routes)
    {
        LoopbackHttpServer server{ [&route](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), route.path);
            EXPECT_TRUE(request.body().empty());
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            EXPECT_EQ(request["X-Proxy-Token"], "kobold-comfyui-compatible");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = route.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-method", "GET", "--http-path", route.path,
            "--http-headers", R"({"X-Proxy-Token":"kobold-comfyui-compatible"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route.path;
        server.Finish();
        EXPECT_EQ(cout.str(), route.response_body + "\n") << route.path;
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_shared_story_and_server_saves_to_cli_requests)
{
    struct Action
    {
        std::string command;
        std::string name;
        std::string path;
        std::string request_body;
        std::string response_body;
        std::string response_content_type;
    };
    const std::vector<Action> actions{
        { "shared-story", "status", "/api/extra/multiplayer/status",
            R"({"sender":"client-1","senderbusy":false})",
            R"({"turn_major":1,"turn_minor":2,"idle":true,"data_format":"kcpp_lzma_b64"})", "application/json" },
        { "shared-story", "get", "/api/extra/multiplayer/getstory", "", "Y29tcHJlc3NlZC1zdG9yeQ==", "text/plain" },
        { "shared-story", "set", "/api/extra/multiplayer/setstory",
            R"({"full_update":true,"sender":"client-1","data_format":"kcpp_lzma_b64","data":"eA=="})",
            R"({"success":true,"turn_major":1,"turn_minor":3,"idle":true,"data_format":"kcpp_lzma_b64"})", "application/json" },
        { "server-saves", "list", "/api/extra/data/list", "", R"(["Story 1",""])" , "application/json" },
        { "server-saves", "load", "/api/extra/data/load", R"({"slot":"1"})",
            R"({"success":true,"data":{"title":"Story 1","format":"kcpp_lzma_b64","data":"eA=="}})", "application/json" },
        { "server-saves", "save", "/api/extra/data/save",
            R"({"slot":"1","format":"kcpp_lzma_b64","title":"Story 1","data":"eA=="})",
            R"({"success":true,"error":""})", "application/json" }
    };
    for (const Action& action : actions)
    {
        LoopbackHttpServer server{ [&action](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post) << action.name;
            EXPECT_EQ(request.target(), action.path) << action.name;
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json") << action.name;
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer feature-password") << action.name;
            EXPECT_TRUE(request["X-Proxy-Token"].empty()) << action.name;
            if (action.request_body.empty()) EXPECT_TRUE(request.body().empty()) << action.name;
            else EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(action.request_body)) << action.name;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, action.response_content_type);
            response.body() = action.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", action.command, action.name, "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "feature-password", "--logging-file", "" };
        if (!action.request_body.empty())
        {
            arguments.emplace_back("--request-json");
            arguments.push_back(action.request_body);
        }
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << action.command << ' ' << action.name;
        server.Finish();
        EXPECT_EQ(cout.str(), action.response_body + "\n") << action.command << ' ' << action.name;
    }
}

TEST(ExceptionSafeMain, requests_koboldcpp_legacy_endpoint_from_generic_cli)
{
    const std::string response_body{ R"({"data":{"seqs":["legacy answer"]}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/request");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-legacy-key");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-legacy-request");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json({ { "text", "hello" }, { "max", 32 } }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "POST", "--http-path", "/request",
        "--request-json", R"({"text":"hello","max":32})", "--api-key", "kobold-legacy-key",
        "--http-headers", R"({"X-Proxy-Token":"kobold-legacy-request"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, submits_koboldcpp_comfyui_prompt_from_generic_cli)
{
    const std::string request_body{ R"({"prompt":{"1":{"class_type":"EmptyLatentImage","inputs":{"width":512,"height":512}}},"client_id":"hermit-test"})" };
    const std::string response_body{ R"({"prompt_id":"kobold-job","number":1,"node_errors":{}})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/prompt");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-comfyui-prompt");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(request_body));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "POST", "--http-path", "/prompt", "--request-json", request_body,
        "--http-headers", R"({"X-Proxy-Token":"kobold-comfyui-prompt"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, uploads_koboldcpp_comfyui_image_from_generic_cli)
{
    const std::filesystem::path input_root{ std::filesystem::current_path() / "runtime-koboldcpp-comfyui-upload-test" };
    std::filesystem::remove_all(input_root);
    std::filesystem::create_directories(input_root / "inputs");
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ input_root };

    const std::string boundary{ "HermitKoboldUploadBoundary" };
    const std::string body{
        "--" + boundary + "\r\n"
        "Content-Disposition: form-data; name=\"image\"; filename=\"source.png\"\r\n"
        "Content-Type: image/png\r\n\r\n"
        "PNG-bytes\r\n"
        "--" + boundary + "\r\n"
        "Content-Disposition: form-data; name=\"type\"\r\n\r\n"
        "input\r\n"
        "--" + boundary + "\r\n"
        "Content-Disposition: form-data; name=\"overwrite\"\r\n\r\n"
        "true\r\n"
        "--" + boundary + "--\r\n" };
    {
        std::ofstream file{ input_root / "inputs" / "upload.multipart", std::ios::binary };
        ASSERT_TRUE(file.is_open());
        file.write(body.data(), static_cast<std::streamsize>(body.size()));
        ASSERT_TRUE(file.good());
    }

    const std::string response_body{ R"({"name":"source.png","subfolder":"","type":"input"})" };
    const std::vector<std::string> targets{ "/upload/image", "/api/upload/image" };
    for (const std::string& target : targets)
    {
        LoopbackHttpServer server{ [&body, &boundary, &response_body, &target](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), target);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "multipart/form-data; boundary=" + boundary);
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            EXPECT_EQ(request["X-Proxy-Token"], "kobold-comfy-upload");
            EXPECT_EQ(request.body(), body);
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-method", "POST", "--http-path", target,
            "--request-body-file", "inputs/upload.multipart", "--request-content-type", "multipart/form-data; boundary=" + boundary,
            "--http-headers", R"({"X-Proxy-Token":"kobold-comfy-upload"})", "--path-base", input_root.string(), "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), response_body + "\n");
    }
}

TEST(ExceptionSafeMain, retrieves_koboldcpp_comfyui_image_and_history_from_generic_cli)
{
    struct TestCase
    {
        std::string target;
        std::string content_type;
        std::string body;
        bool binary;
    };
    const char png_bytes[]{ '\x89', 'P', 'N', 'G', '\r', '\n', '\x1a', '\n', '\0', static_cast<char>(0xff), 'i', 'm', 'g' };
    const std::string image_body{ png_bytes, sizeof(png_bytes) };
    const std::vector<TestCase> cases{
        { "/view?filename=generated.png&type=output&subfolder=results", "image/png", image_body, true },
        { "/view.png?filename=generated.png&type=output&subfolder=results", "image/png", image_body, true },
        { "/api/view?filename=generated.png&type=output&subfolder=results", "image/png", image_body, true },
        { "/view_image?filename=generated.png&type=output&subfolder=results", "image/png", image_body, true },
        { "/history", "application/json", R"({"last-prompt":{"outputs":{"9":{"images":[{"filename":"generated.png","subfolder":"results","type":"output"}]}}}})", false },
        { "/api/history", "application/json", R"({"last-prompt":{"outputs":{"9":{"images":[{"filename":"generated.png","subfolder":"results","type":"output"}]}}}})", false }
    };
    for (const TestCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_TRUE(request.body().empty());
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            EXPECT_EQ(request["X-Proxy-Token"], "kobold-comfy-image-read");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, test_case.content_type);
            response.body() = test_case.body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-method", "GET", "--http-path", test_case.target,
            "--http-headers", R"({"X-Proxy-Token":"kobold-comfy-image-read"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.binary ? test_case.body : test_case.body + "\n");
    }
}

TEST(ExceptionSafeMain, forwards_llama_cpp_props_noop_from_generic_cli_request)
{
    const std::string response_body{ R"({"success":true})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/props");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-props-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-props-noop");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "POST", "--http-path", "/props", "--api-key", "llama-props-key",
        "--http-headers", R"({"X-Proxy-Token":"llama-props-noop"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_internal_tools_routes_to_cli_requests)
{
    struct TestCase
    {
        std::string method;
        std::string request_body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "GET", "", R"({"tools":[{"tool":"model_search","display_name":"Model search","type":"search","permissions":[],"definition":{}}]})" },
        { "POST", R"({"tool":"model_search","params":{"query":"Qwen3"}})", R"({"plain_text_response":"Found Qwen3 models","error":false})" }
    };
    for (const TestCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method_string(), test_case.method);
            EXPECT_EQ(request.target(), "/tools");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-tools-key");
            EXPECT_EQ(request["X-Proxy-Token"], "llama-internal-tools");
            if (test_case.request_body.empty()) EXPECT_TRUE(request.body().empty());
            else
            {
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
                EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.request_body));
            }
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-method", test_case.method,
            "--http-path", "/tools", "--api-key", "llama-tools-key", "--http-headers",
            R"({"X-Proxy-Token":"llama-internal-tools"})" };
        if (!test_case.request_body.empty()) arguments.insert(arguments.end(), { "--request-json", test_case.request_body,
            "--request-content-type", "application/json" });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.method;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.method;
    }
}

TEST(ExceptionSafeMain, maps_llama_cpp_cors_proxy_routes_to_cli_requests)
{
    struct TestCase
    {
        std::string method;
        std::string request_body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "GET", "", R"({"upstream":"remote tool catalog"})" },
        { "POST", R"({"query":"list available tools"})", R"({"upstream":{"accepted":true}})" }
    };
    for (const TestCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method_string(), test_case.method);
            EXPECT_EQ(request.target(), "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-cors-proxy-key");
            EXPECT_EQ(request["X-Proxy-Token"], "llama-cors-proxy-client");
            EXPECT_EQ(request["X-Llama-Server-Proxy-Header-Authorization"], "Bearer remote-mcp-token");
            if (test_case.request_body.empty()) EXPECT_TRUE(request.body().empty());
            else
            {
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
                EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.request_body));
            }
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-method", test_case.method,
            "--http-path", "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp", "--api-key", "llama-cors-proxy-key",
            "--http-headers", R"({"X-Proxy-Token":"llama-cors-proxy-client","X-Llama-Server-Proxy-Header-Authorization":"Bearer remote-mcp-token"})" };
        if (!test_case.request_body.empty()) arguments.insert(arguments.end(), { "--request-json", test_case.request_body,
            "--request-content-type", "application/json" });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.method;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.method;
    }
}

TEST(ExceptionSafeMain, maps_llama_cpp_background_tool_task_routes_to_cli_requests)
{
    struct TestCase
    {
        std::string command;
        std::string method;
        std::string path;
        std::string request_body;
        std::string response_body;
        bool streaming{};
    };
    const std::vector<TestCase> cases{
        { "request", "POST", "/tools/tasks", R"({"conv_id":"chat-1","from_exec_id":3})", R"({"id":3,"status":"running"})", false },
        { "request", "GET", "/tools/tasks/output?conv_id=chat-1&id=3&from=0", "",
            R"({"id":3,"output":"hello","next":5,"skipped":false})", false },
        { "request", "DELETE", "/tools/tasks?conv_id=chat-1&id=3", "", R"({"success":true})", false },
        { "stream", "GET", "/tools/tasks/events?conv_ids=chat-1,chat-2", "",
            "event: task_output\ndata: {\"id\":3,\"offset\":0,\"output\":\"hello\\n\"}\n\nevent: task_exited\ndata: {\"id\":3,\"exit_code\":0}\n\n", true }
    };
    for (const TestCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method_string(), test_case.method);
            EXPECT_EQ(request.target(), test_case.path);
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-task-api-key");
            EXPECT_EQ(request["X-Proxy-Token"], "llama-background-tasks");
            if (test_case.request_body.empty()) EXPECT_TRUE(request.body().empty());
            else
            {
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
                EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.request_body));
            }
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, test_case.streaming ? "text/event-stream" : "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "backend-api", test_case.command, "--backend", "llama-cpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-method", test_case.method,
            "--http-path", test_case.path, "--api-key", "llama-task-api-key", "--http-headers",
            R"({"X-Proxy-Token":"llama-background-tasks"})" };
        if (!test_case.request_body.empty()) arguments.insert(arguments.end(), { "--request-json", test_case.request_body,
            "--request-content-type", "application/json" });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.path;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + (test_case.streaming ? "" : "\n")) << test_case.path;
    }
}

TEST(ExceptionSafeMain, streams_llama_cpp_internal_tool_invocation_from_cli)
{
    const std::string request_body{ R"({"tool":"model_search","params":{"query":"Qwen3"},"stream":true})" };
    const std::string response_body{ "data: {\"chunk\":\"Found Qwen3 models\\n\"}\n\ndata: {\"done\":true}\n\n" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/tools");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-tools-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-tool-stream");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(request_body));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "stream", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "POST", "--http-path", "/tools", "--request-json", request_body,
        "--request-content-type", "application/json", "--api-key", "llama-tools-stream-key", "--http-headers",
        R"({"X-Proxy-Token":"llama-tool-stream"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body);
}

TEST(ExceptionSafeMain, sends_backend_api_request_body_file_from_path_base)
{
    const std::filesystem::path input_root{ std::filesystem::current_path() / "runtime-backend-api-body-file-test" };
    std::filesystem::remove_all(input_root);
    std::filesystem::create_directories(input_root / "inputs");
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ input_root };
    const char body_bytes[]{ "multipart/raw\r\n\0\xFFpayload" };
    const std::string body{ body_bytes, sizeof(body_bytes) - 1 };
    {
        std::ofstream file{ input_root / "inputs" / "payload.bin", std::ios::binary };
        ASSERT_TRUE(file.is_open());
        file.write(body.data(), static_cast<std::streamsize>(body.size()));
        ASSERT_TRUE(file.good());
    }
    LoopbackHttpServer server{ [&body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/proxy/upload?raw=true");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/octet-stream");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer body-file-token");
        EXPECT_EQ(request["X-Proxy-Token"], "backend-api-body-file");
        EXPECT_EQ(request.body(), body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/plain; charset=utf-8");
        response.body() = "body file received";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "POST", "--http-path", "/proxy/upload?raw=true",
        "--request-body-file", "inputs/payload.bin", "--request-content-type", "application/octet-stream",
        "--api-key", "body-file-token", "--http-headers", R"({"X-Proxy-Token":"backend-api-body-file"})",
        "--path-base", input_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "body file received\n");
}

TEST(ExceptionSafeMain, calls_koboldcpp_mcp_from_cli_to_loopback)
{
    const nlohmann::json request_body{ { "jsonrpc", "2.0" }, { "id", 7 }, { "method", "tools/call" },
        { "params", { { "name", "model_search" }, { "arguments", { { "query", "Qwen3" } } } } } };
    const nlohmann::json response_body{ { "jsonrpc", "2.0" }, { "id", 7 },
        { "result", { { "content", nlohmann::json::array({ { { "type", "text" }, { "text", "Found Qwen3 models" } } }) },
            { "isError", false } } } };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/mcp");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer koboldcpp-password");
        EXPECT_EQ(request["X-Proxy-Token"], "koboldcpp-mcp");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "mcp", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--api-key", "koboldcpp-password",
        "--http-headers", R"({"X-Proxy-Token":"koboldcpp-mcp"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    EXPECT_EQ(nlohmann::json::parse(cout.str()), response_body);
}

TEST(ExceptionSafeMain, streams_backend_api_response_chunks_to_cli_output)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace http = beast::http;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    const std::string first_chunk{ "first event\n" };
    const std::string second_chunk{ "second event\n" };
    bool received_expected_request{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            beast::tcp_stream stream{ server_context };
            stream.expires_after(std::chrono::seconds{ 5 });
            acceptor.accept(stream.socket());
            beast::flat_buffer request_buffer;
            http::request<http::string_body> request;
            http::read(stream, request_buffer, request);
            received_expected_request = request.method() == http::verb::put
                && request.target() == "/proxy/events?cursor=7"
                && request[http::field::content_type] == "application/vnd.hermit+json"
                && request[http::field::authorization] == "Bearer stream-api-token"
                && request["X-Proxy-Token"] == "backend-api-stream"
                && nlohmann::json::parse(request.body())
                    == nlohmann::json::parse(R"({"filter":{"kind":"response.completed"}})");

            http::response<http::empty_body> response{ http::status::ok, 11 };
            response.set(http::field::content_type, "text/event-stream");
            response.keep_alive(false);
            response.chunked(true);
            http::response_serializer<http::empty_body> serializer{ response };
            http::write_header(stream, serializer);
            asio::write(stream, http::make_chunk(asio::buffer(first_chunk)));
            asio::write(stream, http::make_chunk(asio::buffer(second_chunk)));
            asio::write(stream, http::make_chunk_last());
            boost::system::error_code shutdown_error;
            stream.socket().shutdown(asio::socket_base::shutdown_send, shutdown_error);
            if (shutdown_error) throw boost::system::system_error{ shutdown_error };

            std::array<char, 256> discarded_client_data{};
            stream.expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code client_close_error;
            while (!client_close_error)
            {
                stream.read_some(asio::buffer(discarded_client_data), client_close_error);
            }
            if (client_close_error != asio::error::eof && client_close_error != asio::error::connection_reset)
            {
                throw boost::system::system_error{ client_close_error };
            }
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };

    CommandLineArgs args{ "Hermit.exe", "backend-api", "stream", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", port, "--http-method", "PUT", "--http-path", "/proxy/events?cursor=7",
        "--request-json", R"({"filter":{"kind":"response.completed"}})", "--request-content-type", "application/vnd.hermit+json",
        "--api-key", "stream-api-token", "--http-headers", R"({"X-Proxy-Token":"backend-api-stream"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "backend-api stream loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_request);
    EXPECT_EQ(cout.str(), first_chunk + second_chunk);
}

TEST(ExceptionSafeMain, streams_llama_cpp_router_model_events_from_cli)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace http = beast::http;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    const std::string event{ "data: {\"model\":\"model-a\",\"event\":\"model_status\",\"data\":{\"status\":\"loading\"}}\n\n" };
    bool received_expected_request{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            beast::tcp_stream stream{ server_context };
            stream.expires_after(std::chrono::seconds{ 5 });
            acceptor.accept(stream.socket());
            beast::flat_buffer request_buffer;
            http::request<http::string_body> request;
            http::read(stream, request_buffer, request);
            received_expected_request = request.method() == http::verb::get
                && request.target() == "/models/sse"
                && request.body().empty()
                && request[http::field::authorization] == "Bearer llama-router-sse-key"
                && request["X-Proxy-Token"] == "llama-router-model-events";

            http::response<http::string_body> response{ http::status::ok, 11 };
            response.set(http::field::content_type, "text/event-stream; charset=utf-8");
            response.keep_alive(false);
            response.body() = event;
            response.prepare_payload();
            http::write(stream, response);
            boost::system::error_code shutdown_error;
            stream.socket().shutdown(Tcp::socket::shutdown_send, shutdown_error);
            if (shutdown_error && shutdown_error != asio::error::not_connected)
                throw boost::system::system_error{ shutdown_error };
            std::array<char, 256> drain{};
            for (;;)
            {
                const std::size_t bytes_read{ stream.socket().read_some(asio::buffer(drain), shutdown_error) };
                if (shutdown_error == asio::error::eof || shutdown_error == asio::error::connection_reset) break;
                if (shutdown_error) throw boost::system::system_error{ shutdown_error };
                if (bytes_read == 0) break;
            }
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };

    CommandLineArgs args{ "Hermit.exe", "backend-api", "stream", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", port, "--http-method", "GET", "--http-path", "/models/sse", "--api-key", "llama-router-sse-key",
        "--http-headers", R"({"X-Proxy-Token":"llama-router-model-events"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "llama.cpp router SSE loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_request);
    EXPECT_EQ(cout.str(), event);
}

TEST(ExceptionSafeMain, maps_backend_api_websocket_options_to_cli_frames)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    const std::filesystem::path input_root{ std::filesystem::current_path() / "runtime-backend-api-websocket-options-test" };
    std::filesystem::remove_all(input_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ input_root };
    std::filesystem::create_directories(input_root / "inputs");
    const std::string binary_payload{ "\x00\xFF" "audio", 7 };
    {
        std::ofstream file{ input_root / "inputs" / "audio.bin", std::ios::binary };
        ASSERT_TRUE(file.is_open());
        file.write(binary_payload.data(), static_cast<std::streamsize>(binary_payload.size()));
    }

    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_handshake{};
    bool received_expected_text{};
    bool received_expected_binary{};
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            acceptor.accept(beast::get_lowest_layer(socket).socket());
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_handshake = upgrade_request.target() == "/api/ws?mode=raw"
                && upgrade_request[boost::beast::http::field::authorization] == "Bearer websocket-key"
                && upgrade_request["X-Proxy-Token"] == "backend-ws";
            socket.accept(upgrade_request);

            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_text = !socket.got_binary()
                && nlohmann::json::parse(beast::buffers_to_string(incoming.data()))
                    == nlohmann::json::parse(R"({"type":"session.update","model":"asr"})");
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_binary = socket.got_binary() && beast::buffers_to_string(incoming.data()) == binary_payload;

            socket.text(true);
            const std::string text_response{ R"({"type":"session.created"})" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(text_response));
            socket.binary(true);
            const std::string binary_response{ "\x10\x20", 2 };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(binary_response));
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };

    CommandLineArgs args{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", port, "--http-path", "/api/ws?mode=raw", "--websocket-receive-count", "2",
        "--websocket-send", R"({"type":"session.update","model":"asr"})", "--websocket-send-binary-file", "inputs/audio.bin",
        "--api-key", "websocket-key", "--http-headers", R"({"X-Proxy-Token":"backend-ws"})",
        "--path-base", input_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "backend-api WebSocket loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_handshake);
    EXPECT_TRUE(received_expected_text);
    EXPECT_TRUE(received_expected_binary);
    EXPECT_TRUE(client_closed);
    EXPECT_THAT(cout.str(), testing::HasSubstr(R"({"type":"session.created"})"));
    EXPECT_THAT(cout.str(), testing::HasSubstr(R"({"data":"ECA=","type":"binary"})"));
}

TEST(ExceptionSafeMain, performs_backend_api_websocket_handshake_from_cli)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace http = beast::http;
    namespace websocket = beast::websocket;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_handshake{};
    bool client_closed_without_frames{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            acceptor.accept(beast::get_lowest_layer(socket).socket());
            beast::flat_buffer handshake_buffer;
            http::request<http::string_body> upgrade_request;
            http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_handshake = upgrade_request.method() == http::verb::get
                && upgrade_request.target() == "/api/ws?client=cli"
                && upgrade_request.body().empty()
                && !upgrade_request.count(http::field::content_type)
                && upgrade_request[http::field::authorization] == "Bearer handshake-token"
                && upgrade_request["X-Proxy-Token"] == "backend-api-handshake";
            socket.accept(upgrade_request);

            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            client_closed_without_frames = close_error == websocket::error::closed && incoming.size() == 0;
            if (close_error && close_error != websocket::error::closed)
                throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };

    CommandLineArgs args{ "Hermit.exe", "backend-api", "handshake", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", port, "--http-path", "/api/ws?client=cli", "--api-key", "handshake-token",
        "--http-headers", R"({"X-Proxy-Token":"backend-api-handshake"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "backend-api handshake loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_handshake);
    EXPECT_TRUE(client_closed_without_frames);
    EXPECT_EQ(cout.str(), "WebSocket handshake completed\n");
}

TEST(ExceptionSafeMain, performs_koboldcpp_websocket_handshake_from_generic_cli)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace http = beast::http;
    namespace websocket = beast::websocket;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_handshake{};
    bool client_closed_without_frames{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            acceptor.accept(beast::get_lowest_layer(socket).socket());
            beast::flat_buffer handshake_buffer;
            http::request<http::string_body> upgrade_request;
            http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_handshake = upgrade_request.method() == http::verb::get
                && upgrade_request.target() == "/ws"
                && upgrade_request.body().empty()
                && !upgrade_request.count(http::field::content_type)
                && upgrade_request["X-Proxy-Token"] == "koboldcpp-ws-handshake";
            socket.accept(upgrade_request);

            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            client_closed_without_frames = close_error == websocket::error::closed && incoming.size() == 0;
            if (close_error && close_error != websocket::error::closed)
                throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };

    CommandLineArgs args{ "Hermit.exe", "backend-api", "handshake", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", port, "--http-path", "/ws", "--http-headers", R"({"X-Proxy-Token":"koboldcpp-ws-handshake"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "KoboldCpp WebSocket handshake loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_handshake);
    EXPECT_TRUE(client_closed_without_frames);
    EXPECT_EQ(cout.str(), "WebSocket handshake completed\n");
}

TEST(ExceptionSafeMain, maps_comfyui_websocket_options_to_loopback_frames)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    const std::filesystem::path input_root{ std::filesystem::current_path() / "runtime-comfyui-websocket-options-test" };
    std::filesystem::remove_all(input_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ input_root };
    std::filesystem::create_directories(input_root / "inputs");
    {
        const std::string bytes{ "\x00\xFF" "frame", 7 };
        std::ofstream file{ input_root / "inputs" / "frame.bin", std::ios::binary };
        ASSERT_TRUE(file.is_open());
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        const std::string bytes{ "\x31\x32", 2 };
        std::ofstream file{ input_root / "inputs" / "frame-2.bin", std::ios::binary };
        ASSERT_TRUE(file.is_open());
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_handshake{};
    bool received_expected_text{};
    bool received_expected_escaped_text{};
    bool received_expected_binary{};
    bool received_expected_second_binary{};
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            acceptor.accept(beast::get_lowest_layer(socket).socket());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_handshake = upgrade_request.target() == "/api/agent/events?cursor=latest&token=a%26b"
                && upgrade_request["comfy-user"] == "user_1" && upgrade_request["X-Proxy-Token"] == "comfy-ws";
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept(upgrade_request);

            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_text = !socket.got_binary()
                && nlohmann::json::parse(beast::buffers_to_string(incoming.data())) == nlohmann::json::parse(R"({"type":"ping","value":7})");
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_escaped_text = !socket.got_binary()
                && beast::buffers_to_string(incoming.data()) == R"({"type":"text","value":"line\nbreak"})";
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_binary = socket.got_binary() && beast::buffers_to_string(incoming.data()) == std::string{ "\x00\xFF" "frame", 7 };
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_second_binary = socket.got_binary() && beast::buffers_to_string(incoming.data()) == std::string{ "\x31\x32", 2 };

            socket.text(true);
            const std::string text_response{ R"({"type":"ack"})" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(text_response));
            socket.binary(true);
            const std::string binary_response{ "\x10\x20", 2 };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(binary_response));
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            incoming.consume(incoming.size());
            socket.read(incoming, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "websocket", "--comfyui-host", "127.0.0.1", "--comfyui-port", port,
        "--comfyui-api-path", "/api/agent/events?cursor=latest", "--comfyui-api-websocket-token", "a&b",
        "--comfyui-api-websocket-send", R"({"type":"ping","value":7})", R"({"type":"text","value":"line\nbreak"})",
        "--comfyui-api-websocket-send-binary-file", "inputs/frame.bin", "inputs/frame-2.bin",
        "--comfyui-api-websocket-receive-count", "2", "--comfyui-user-id", "user_1", "--http-headers",
        R"({"X-Proxy-Token":"comfy-ws"})", "--path-base", input_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "ComfyUI generic WebSocket loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_handshake);
    EXPECT_TRUE(received_expected_text);
    EXPECT_TRUE(received_expected_escaped_text);
    EXPECT_TRUE(received_expected_binary);
    EXPECT_TRUE(received_expected_second_binary);
    EXPECT_TRUE(client_closed);
}

TEST(ExceptionSafeMain, maps_comfyui_event_options_to_loopback_session)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_handshake{};
    std::string received_target;
    std::string received_user;
    std::string received_proxy;
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            acceptor.accept(beast::get_lowest_layer(socket).socket());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_target = upgrade_request.target();
            received_user = upgrade_request["comfy-user"];
            received_proxy = upgrade_request["X-Proxy-Token"];
            received_expected_handshake = received_target == "/api/ws?clientId=cli-client"
                && received_user == "event-user" && received_proxy == "comfy-events";
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept(upgrade_request);

            socket.text(true);
            const std::string progress{ R"({"type":"progress","value":0.5})" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(progress));
            socket.binary(true);
            const std::string payload{ "abc" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(payload));
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer incoming;
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "events", "--comfyui-host", "127.0.0.1", "--comfyui-port", port,
        "--comfyui-api-prefix", "api", "--comfyui-client-id", "cli-client", "--comfyui-event-count", "2",
        "--comfyui-user-id", "event-user", "--http-headers", R"({"X-Proxy-Token":"comfy-events"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "ComfyUI events loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_handshake);
    EXPECT_EQ(received_target, "/api/ws?clientId=cli-client");
    EXPECT_EQ(received_user, "event-user");
    EXPECT_EQ(received_proxy, "comfy-events");
    EXPECT_TRUE(client_closed);
    EXPECT_NE(cout.str().find(R"({"type":"progress","value":0.5})"), std::string::npos);
    EXPECT_NE(cout.str().find(R"({"data":"YWJj","type":"binary"})"), std::string::npos);
}

TEST(ExceptionSafeMain, maps_comfyui_settings_options_to_api_route_and_user_header)
{
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/settings/theme");
        EXPECT_EQ(request.body(), R"("dark")");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["comfy-user"], "user_123");
        EXPECT_EQ(request["X-Proxy-Token"], "settings-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "settings-set", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-user-id", "user_123", "--comfyui-setting-id", "theme",
        "--comfyui-api-options", R"("dark")", "--http-headers", R"({"X-Proxy-Token":"settings-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
}

TEST(ExceptionSafeMain, maps_comfyui_resource_and_userdata_options_to_loopback_requests)
{
    struct ApiCase
    {
        std::string action;
        std::vector<std::string> options;
        boost::beast::http::verb method;
        std::string target;
        std::string response_body;
        std::string request_body;
        boost::beast::http::status response_status{ boost::beast::http::status::ok };
        std::string api_prefix{ "api" };
    };
    const std::vector<ApiCase> cases
    {
        { "settings-get", { "--comfyui-setting-id", "theme" }, boost::beast::http::verb::get,
            "/api/settings/theme", R"("dark")" },
        { "models", {}, boost::beast::http::verb::get,
            "/api/models", R"(["checkpoints","loras"])" },
        { "models-experimental", {}, boost::beast::http::verb::get,
            "/api/experiment/models", R"([{"name":"checkpoints","folders":["checkpoints"],"extensions":[".safetensors"]}])" },
        { "prompt-status", {}, boost::beast::http::verb::get,
            "/api/prompt", R"({"exec_info":{"queue_remaining":3}})" },
        { "history-item", { "--comfyui-prompt-id", "prompt-1" }, boost::beast::http::verb::get,
            "/api/history/prompt-1", R"({"prompt_id":"prompt-1"})" },
        { "job", { "--comfyui-prompt-id", "prompt-1" }, boost::beast::http::verb::get,
            "/api/jobs/prompt-1", R"({"job_id":"prompt-1"})" },
        { "job-cancel", { "--comfyui-prompt-id", "prompt-1" }, boost::beast::http::verb::post,
            "/api/jobs/prompt-1/cancel", R"({"cancelled":true})", "{}" },
        { "system-stats", {}, boost::beast::http::verb::get,
            "/api/system_stats", R"({"system":{"comfyui_version":"test"},"devices":[]})" },
        { "subgraphs", {}, boost::beast::http::verb::get,
            "/api/global_subgraphs", R"({"subgraph-1":{"source":"templates","name":"example","info":{"node_pack":"comfyui"}}})" },
        { "subgraph", { "--comfyui-subgraph-id", "group/name" }, boost::beast::http::verb::get,
            "/api/global_subgraphs/group%2Fname", R"({"source":"templates","name":"example","info":{"node_pack":"comfyui"},"data":"{}"})" },
        { "asset-export-status", { "--comfyui-task-id", "4f1f3c6a-0d64-4ee5-86b0-5e558a4bf011" }, boost::beast::http::verb::get,
            "/api/tasks/4f1f3c6a-0d64-4ee5-86b0-5e558a4bf011",
            R"({"id":"4f1f3c6a-0d64-4ee5-86b0-5e558a4bf011","task_name":"task:export","idempotency_key":"export:key","payload":{"job_ids":[],"asset_ids":[],"naming_strategy":"preserve","job_asset_name_filters":{},"include_previews":false},"status":"completed","create_time":"2026-12-04T00:00:00Z","update_time":"2026-12-04T00:00:01Z","result":{"success":true}})" },
        { "request", { "--comfyui-api-path", "/api/agent/identity" }, boost::beast::http::verb::get,
            "/api/agent/identity", R"({"user_id":"user-1"})" },
        { "request", { "--comfyui-api-path", "/api/agent/owner", "--comfyui-api-method", "POST",
            "--comfyui-api-options", R"({"previous_credential":"previous-account-token"})" },
            boost::beast::http::verb::post, "/api/agent/owner", "", R"({"previous_credential":"previous-account-token"})",
            boost::beast::http::status::no_content },
        { "request", { "--comfyui-api-path", "/api/workflows" }, boost::beast::http::verb::get,
            "/api/workflows", R"({"workflows":[]})" },
        { "web-ui", {}, boost::beast::http::verb::get, "/", "<!doctype html><html>ComfyUI</html>", "",
            boost::beast::http::status::ok, "legacy" },
        { "extensions", {}, boost::beast::http::verb::get, "/extensions", "[\"web\"]", "",
            boost::beast::http::status::ok, "legacy" },
        { "workflow-templates", {}, boost::beast::http::verb::get, "/workflow_templates", "{}", "",
            boost::beast::http::status::ok, "legacy" },
        { "i18n", {}, boost::beast::http::verb::get, "/i18n", "{}", "",
            boost::beast::http::status::ok, "legacy" },
        { "request", { "--comfyui-api-path", "/user.css" }, boost::beast::http::verb::get,
            "/user.css", "body { color: red; }", "", boost::beast::http::status::ok, "legacy" },
        { "request", { "--comfyui-api-path", "/extensions/node/plugin.js" }, boost::beast::http::verb::get,
            "/extensions/node/plugin.js", "export const plugin = true;", "", boost::beast::http::status::ok, "legacy" },
        { "request", { "--comfyui-api-path", "/templates/workflow.json" }, boost::beast::http::verb::get,
            "/templates/workflow.json", R"({"prompt":{}})", "", boost::beast::http::status::ok, "legacy" },
        { "request", { "--comfyui-api-path", "/docs/index.html" }, boost::beast::http::verb::get,
            "/docs/index.html", "<!doctype html><html>docs</html>", "", boost::beast::http::status::ok, "legacy" },
        { "request", { "--comfyui-api-path", "/not-found.html" }, boost::beast::http::verb::get,
            "/not-found.html", "frontend fallback", "", boost::beast::http::status::ok, "legacy" },
        { "request", { "--comfyui-api-method", "HEAD", "--comfyui-api-path", "/user.css" }, boost::beast::http::verb::head,
            "/user.css", "", "", boost::beast::http::status::ok, "legacy" },
        { "request", { "--comfyui-api-method", "HEAD", "--comfyui-api-path", "/extensions/node/plugin.js" },
            boost::beast::http::verb::head, "/extensions/node/plugin.js", "", "", boost::beast::http::status::ok, "legacy" },
        { "request", { "--comfyui-api-method", "HEAD", "--comfyui-api-path", "/templates/workflow.json" },
            boost::beast::http::verb::head, "/templates/workflow.json", "", "", boost::beast::http::status::ok, "legacy" },
        { "request", { "--comfyui-api-method", "HEAD", "--comfyui-api-path", "/docs/index.html" },
            boost::beast::http::verb::head, "/docs/index.html", "", "", boost::beast::http::status::ok, "legacy" },
        { "request", { "--comfyui-api-path", "/internal/logs" }, boost::beast::http::verb::get,
            "/internal/logs", "formatted frontend logs" },
        { "request", { "--comfyui-api-path", "/internal/logs/raw" }, boost::beast::http::verb::get,
            "/internal/logs/raw", R"({"logs":[]})" },
        { "request", { "--comfyui-api-path", "/internal/logs/subscribe", "--comfyui-api-method", "PATCH",
            "--comfyui-api-options", R"({"clientId":"test-client","enabled":true})" },
            boost::beast::http::verb::patch, "/internal/logs/subscribe", R"({"ok":true})",
            R"({"clientId":"test-client","enabled":true})" },
        { "request", { "--comfyui-api-path", "/internal/folder_paths" }, boost::beast::http::verb::get,
            "/internal/folder_paths", R"({"output":"/runtime/output"})" },
        { "request", { "--comfyui-api-path", "/internal/files/output" }, boost::beast::http::verb::get,
            "/internal/files/output", R"(["image.png"])" },
        { "object-info", { "--comfyui-node-class", "LoadImage/node" }, boost::beast::http::verb::get,
            "/api/object_info/LoadImage%2Fnode", R"({})" },
        { "view-metadata", { "--comfyui-metadata-folder", "checkpoints", "--comfyui-api-options", R"({"filename":"model.safetensors"})" },
            boost::beast::http::verb::get, "/api/view_metadata/checkpoints?filename=model.safetensors", R"({"format":"safetensors"})" },
        { "template-file", { "--comfyui-template-path", "custom-node/workflow.json" }, boost::beast::http::verb::get,
            "/api/workflow_templates/custom-node/workflow.json", R"({"prompt":{}})" },
        { "userdata-move", { "--comfyui-userdata-path", "source/name.bin", "--comfyui-userdata-destination", "archive/name.bin",
            "--comfyui-api-options", R"({"overwrite":false})" }, boost::beast::http::verb::post,
            "/api/userdata/source%2Fname.bin/move/archive%2Fname.bin?overwrite=false", R"("archive/name.bin")" }
    };

    for (const ApiCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method) << test_case.action;
            EXPECT_EQ(request.target(), test_case.target) << test_case.action;
            EXPECT_EQ(request.body(), test_case.request_body) << test_case.action;
            EXPECT_EQ(request["X-Proxy-Token"], "comfy-resource-selectors") << test_case.action;
            LoopbackHttpServer::Response response{ test_case.response_status, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "comfyui", test_case.action,
            "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(), "--comfyui-api-prefix", test_case.api_prefix,
            "--http-headers", R"({"X-Proxy-Token":"comfy-resource-selectors"})", "--logging-file", "" };
        arguments.insert(arguments.end(), test_case.options.begin(), test_case.options.end());
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_comfyui_view_options_to_binary_loopback_response)
{
    const std::string image_bytes{ "PNG\0view-image\xFF", 15 };
    LoopbackHttpServer server{ [&image_bytes](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/view?channel=rgb&filename=image+one.png&preview=webp;90&subfolder=nested&type=output");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["comfy-user"], "view-user");
        EXPECT_EQ(request["X-Proxy-Token"], "view-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "image/png");
        response.body() = image_bytes;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "view", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-api-options",
        R"({"filename":"image one.png","type":"output","subfolder":"nested","preview":"webp;90","channel":"rgb"})",
        "--comfyui-user-id", "view-user", "--http-headers", R"({"X-Proxy-Token":"view-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), image_bytes);
}

TEST(ExceptionSafeMain, maps_comfyui_userdata_put_options_and_file_to_request)
{
    const std::filesystem::path input_root{ std::filesystem::current_path() / "runtime-comfyui-userdata-put-test" };
    std::filesystem::remove_all(input_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ input_root };
    std::filesystem::create_directories(input_root);
    const std::string file_bytes{ "{\"theme\":\"dark\"}\x00\xFF", 18 };
    {
        std::ofstream file{ input_root / "userdata.bin", std::ios::binary };
        ASSERT_TRUE(file.is_open());
        file.write(file_bytes.data(), static_cast<std::streamsize>(file_bytes.size()));
    }
    LoopbackHttpServer server{ [&file_bytes](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/userdata/settings%2Fconfig.json?full_info=false&overwrite=true");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/octet-stream");
        EXPECT_EQ(request["comfy-user"], "userdata_user");
        EXPECT_EQ(request["X-Proxy-Token"], "userdata-proxy");
        EXPECT_EQ(request.body(), file_bytes);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"ok":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "userdata-put", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-userdata-path", "settings/config.json", "--comfyui-upload-file", "userdata.bin",
        "--comfyui-api-options", R"({"overwrite":true,"full_info":false})", "--comfyui-user-id", "userdata_user",
        "--http-headers", R"({"X-Proxy-Token":"userdata-proxy"})", "--path-base", input_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "{\"ok\":true}\n");
}

TEST(ExceptionSafeMain, maps_comfyui_model_preview_options_to_binary_request)
{
    const std::string preview{ "RIFF0000WEBP" };
    LoopbackHttpServer server{ [&preview](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/experiment/models/preview/checkpoints/0/models/preview/experiment%20one.safetensors");
        EXPECT_EQ(request["comfy-user"], "preview_user");
        EXPECT_EQ(request["X-Proxy-Token"], "preview-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "image/webp");
        response.body() = preview;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "model-preview", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-model-folder", "checkpoints", "--comfyui-model-path-index", "0",
        "--comfyui-model-file", "models/preview/experiment one.safetensors", "--comfyui-user-id", "preview_user",
        "--http-headers", R"({"X-Proxy-Token":"preview-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), preview);
}

TEST(ExceptionSafeMain, maps_comfyui_asset_hash_option_to_existence_result)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::head);
        EXPECT_EQ(request.target(), "/api/assets/hash/blake3:" + std::string(64, 'a'));
        EXPECT_EQ(request.body(), "");
        EXPECT_EQ(request["comfy-user"], "asset_user");
        EXPECT_EQ(request["X-Proxy-Token"], "asset-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::not_found, 11 };
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "asset-hash-exists", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-asset-hash", " BLAKE3:" + std::string(64, 'A') + " ",
        "--comfyui-user-id", "asset_user", "--http-headers", R"({"X-Proxy-Token":"asset-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "{\"exists\":false}\n");
}

