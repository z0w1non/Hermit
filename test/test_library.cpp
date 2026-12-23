#include <exception>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <string>
#include <thread>

#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <nlohmann/json.hpp>

#include "hermit/library.hpp"
#include "core/loopback_http_server.hpp"
#include "core/loopback_accept.hpp"

namespace
{
    void Require(bool condition, const std::source_location location = std::source_location::current())
    {
        if (!condition) throw std::runtime_error{ "Library integration check failed at line " + std::to_string(location.line()) };
    }

    void TestWebsocket(const hermit::Library& library, bool cancel)
    {
        namespace asio = boost::asio;
        namespace beast = boost::beast;
        using Tcp = asio::ip::tcp;
        asio::io_context context;
        Tcp::acceptor acceptor{ context, { asio::ip::make_address("127.0.0.1"), 0 } };
        std::exception_ptr error;
        std::jthread server{ [&]
        {
            try
            {
                beast::websocket::stream<beast::tcp_stream> socket{ context };
                hermit_test::AcceptLoopbackWithin(acceptor, beast::get_lowest_layer(socket).socket());
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.accept();
                beast::flat_buffer buffer;
                socket.read(buffer);
                Require(socket.got_text() && beast::buffers_to_string(buffer.data()) == R"({"type":"ping"})");
                buffer.consume(buffer.size());
                socket.read(buffer);
                Require(socket.got_binary() && beast::buffers_to_string(buffer.data()) == std::string{ "a\0b", 3 });
                socket.text(true);
                socket.write(asio::buffer(std::string{ "pong" }));
                if (!cancel)
                {
                    socket.binary(true);
                    socket.write(asio::buffer(std::string{ "a\0b", 3 }));
                }
                buffer.consume(buffer.size());
                boost::system::error_code code;
                socket.read(buffer, code);
                Require(code == beast::websocket::error::closed || code == asio::error::connection_reset);
            }
            catch (...) { error = std::current_exception(); }
        } };
        nlohmann::json received = nlohmann::json::array();
        const auto result = library.Execute(nlohmann::json{
            {"backend", "vllm"}, {"operation", "websocket"}, {"host", "127.0.0.1"},
            {"port", std::to_string(acceptor.local_endpoint().port())}, {"path", "/events"},
            {"receive_count", 2}, {"messages", {{{"text", R"({"type":"ping"})"}}, {{"binary_base64", "YQBi"}}}}
        }.dump(), [&](std::string_view bytes) { received.push_back(nlohmann::json::parse(bytes)); return !cancel; });
        server.join();
        if (error) std::rethrow_exception(error);
        if (cancel)
        {
            Require(result.status == HERMIT_CANCELLED && received.size() == 1 && received.at(0).at("text") == "pong");
        }
        else
        {
            Require(result.status == HERMIT_OK && received.size() == 2);
            Require(received.at(0).at("text") == "pong" && received.at(1).at("binary_base64") == "YQBi");
        }
    }
}

int main(int argc, char** argv)
{
    try
    {
        Require(argc == 2);
        hermit::Library library{ std::filesystem::path{ argv[1] } };
        LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
        {
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            if (request.target() == "/api/generate")
            {
                if (nlohmann::json::parse(request.body()).value("stream", false))
                {
                    response.set(boost::beast::http::field::content_type, "application/x-ndjson");
                    response.body() = "{\"model\":\"m\",\"created_at\":\"now\",\"response\":\"hello\",\"done\":true}\n";
                }
                else response.body() = R"({"model":"m","created_at":"now","response":"hello","done":true})";
            }
            else if (request.target() == "/sdapi/v1/txt2img")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (body.at("width") != 768 || body.at("negative_prompt") != "blur")
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"images":["YQBi"]})";
            }
            else if (request.target() == "/prompt")
            {
                if (!nlohmann::json::parse(request.body()).at("prompt").contains("1"))
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"prompt_id":"test"})";
            }
            else if (request.target() == "/history/test")
                response.body() = R"({"test":{"status":{"completed":true,"status_str":"success"},"outputs":{"1":{"images":[{"filename":"test.png","subfolder":"","type":"output"}]}}}})";
            else if (request.target().starts_with("/?filename="))
            {
                response.set(boost::beast::http::field::content_type, "image/png");
                response.body() = std::string{ "a\0b", 3 };
            }
            else if (request.target() == "/api/embed")
                response.body() = R"({"model":"m","embeddings":[[1.0,2.0]]})";
            else if (request.target() == "/v1/completions")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (body.value("prompt", std::string{}) != "hello" || body.value("model", std::string{}) != "m")
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"choices":[{"text":"world"}]})";
            }
            else if (request.target() == "/v1/rerank")
                response.body() = R"({"results":[{"index":0,"relevance_score":0.9}]})";
            else if (request.target() == "/v1/responses")
                response.body() = R"({"id":"r","output":[]})";
            else if (request.target() == "/models?reload=1")
                response.body() = R"({"data":[]})";
            else if (request.target() == "/models/sse")
            {
                if (request.method() != boost::beast::http::verb::get)
                    response.result(boost::beast::http::status::bad_request);
                response.set(boost::beast::http::field::content_type, "text/event-stream");
                response.body() = "data: {\"model\":\"m\",\"event\":\"model_status\",\"data\":{\"status\":\"loaded\"}}\n\n";
            }
            else if (request.target() == "/tokenize")
                response.body() = R"({"tokens":[1,2]})";
            else if (request.target() == "/detokenize")
                response.body() = R"({"content":"hello"})";
            else if (request.target() == "/v1/audio/transcriptions")
            {
                if (request.body().find("RIFF") == std::string::npos
                    || request.body().find("filename=\"input.wav\"") == std::string::npos)
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"text":"hello"})";
            }
            else if (request.target() == "/binary")
            {
                if (request.body() != std::string{ "a\0b", 3 })
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"ok":true})";
            }
            else if (request.target() == "/error") response.result(boost::beast::http::status::unauthorized);
            else if (request.target() == "/stream")
            {
                response.set(boost::beast::http::field::content_type, "text/plain");
                response.body() = "stream-data";
            }
            else if (request.target() == "/binary-stream")
            {
                response.set(boost::beast::http::field::content_type, "text/plain");
                response.body() = request.body() == std::string{ "a\0b", 3 } ? "ok" : "bad";
            }
            else response.body() = R"({"ok":true})";
            return response;
        } };
        using Json = nlohmann::json;
        const auto run = [&](Json request)
        {
            request["host"] = "127.0.0.1";
            request["port"] = server.port();
            return library.Execute(request.dump());
        };
        auto result{ run({ {"backend", "ollama"}, {"operation", "generate"},
            {"body", {{"model", "m"}, {"prompt", "hello"}, {"stream", false}}} }) };
        Require(result.status == 0 && Json::parse(result.data).at("response") == "hello");
        result = run({ {"backend", "ollama"}, {"operation", "generate"}, {"model", "m"}, {"prompt", "hello"} });
        Require(result.status == 0 && Json::parse(result.data).at("response") == "hello");
        result = run({ {"backend", "ollama"}, {"operation", "generate"}, {"model", "different"},
            {"body", {{"model", "m"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        std::string generated;
        result = library.Execute(Json{ {"backend", "ollama"}, {"operation", "generate"},
            {"host", "127.0.0.1"}, {"port", server.port()},
            {"body", {{"model", "m"}, {"prompt", "hello"}, {"stream", true}}} }.dump(),
            [&](std::string_view chunk) { generated += chunk; return true; });
        Require(result.status == 0 && result.http_status == 200 && generated.find("hello") != std::string::npos);
        result = run({ {"backend", "ollama"}, {"operation", "embeddings"}, {"model", "m"}, {"prompt", "hello"} });
        Require(result.status == 0 && Json::parse(result.data).at("embeddings").size() == 1);
        result = run({ {"backend", "vllm"}, {"operation", "generate"}, {"model", "m"}, {"prompt", "hello"} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("choices").size() == 1);
        result = run({ {"backend", "vllm"}, {"operation", "rerank"},
            {"body", {{"model", "m"}, {"query", "hello"}, {"documents", {"hello"}}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("results").size() == 1);
        result = run({ {"backend", "llama-cpp"}, {"operation", "responses"}, {"body", {{"model", "m"}, {"input", "hi"}}} });
        Require(result.status == 0 && Json::parse(result.data).at("id") == "r");
        result = run({ {"backend", "vllm"}, {"operation", "responses"}, {"body", {{"model", "m"}, {"input", "hi"}}} });
        Require(result.status == 0 && Json::parse(result.data).at("id") == "r");
        result = run({ {"backend", "llama-cpp"}, {"operation", "tokenize"}, {"prompt", "hello"} });
        Require(result.status == 0 && Json::parse(result.data).at("tokens").size() == 2);
        result = run({ {"backend", "llama-cpp"}, {"operation", "router-models"}, {"parameters", {{"reload", true}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("data").is_array());
        std::string events;
        result = library.Execute(Json{ {"backend", "llama-cpp"}, {"operation", "router-model-events"},
            {"host", "127.0.0.1"}, {"port", server.port()} }.dump(),
            [&](std::string_view chunk) { events += chunk; return true; });
        Require(result.status == HERMIT_OK && events.find("model_status") != std::string::npos);
        events.clear();
        result = library.Execute(Json{ {"backend", "llama-cpp"}, {"operation", "router-model-events"},
            {"host", "127.0.0.1"}, {"port", server.port()}, {"method", "GET"} }.dump(),
            [&](std::string_view chunk) { events += chunk; return true; });
        Require(result.status == HERMIT_OK && events.find("model_status") != std::string::npos);
        result = library.Execute(Json{ {"backend", "llama-cpp"}, {"operation", "router-model-events"},
            {"host", "127.0.0.1"}, {"port", server.port()}, {"method", "POST"} }.dump(),
            [](std::string_view) { return true; });
        Require(result.status == HERMIT_INVALID_REQUEST);
        result = run({ {"backend", "llama-cpp"}, {"operation", "detokenize"}, {"tokens", {1, 2}} });
        Require(result.status == 0 && Json::parse(result.data).at("content") == "hello");
        result = run({ {"backend", "ollama"}, {"operation", "tokenize"}, {"prompt", "hello"} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        result = run({ {"backend", "ollama"}, {"operation", "transcribe"}, {"model", "m"}, {"data_base64", "UklGRg=="} });
        Require(result.status == 0 && result.http_status == 200 && Json::parse(result.data).at("text") == "hello");
        result = run({ {"backend", "stable-diffusion-webui"}, {"operation", "sd-generate"}, {"prompt", "test"},
            {"parameters", {{"negative_prompt", "blur"}}}, {"body", {{"width", 768}}} });
        Require(result.status == HERMIT_OK && result.data == std::string{ "a\0b", 3 });
        result = run({ {"backend", "comfyui"}, {"operation", "comfy-generate"}, {"body", {{"1", {{"class_type", "Test"}}}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at(0).at("data_base64") == "YQBi");
        for (const char* backend : { "ollama", "stable-diffusion-webui", "comfyui", "style-bert-vits2" })
        {
            result = run({ {"backend", backend}, {"operation", "request"}, {"path", "/binary"},
                {"content_type", "application/octet-stream"}, {"data_base64", "YQBi"} });
            Require(result.status == 0 && result.http_status == 200);
        }
        for (const char* backend : { "ollama", "stable-diffusion-webui", "comfyui", "style-bert-vits2" })
        {
            result = run({ {"backend", backend}, {"operation", "request"}, {"method", "GET"}, {"path", "/test"} });
            Require(result.status == 0 && Json::parse(result.data).at("ok") == true);
        }
        result = run({ {"backend", "ollama"}, {"operation", "request"}, {"method", "GET"}, {"path", "/error"} });
        Require(result.status == 2 && result.http_status == 401);
        result = library.Execute(R"({"backend":"ollama","backend":"vllm","operation":"request"})");
        Require(result.status != 0);
        result = run({ {"backend", "unknown"}, {"operation", "request"} });
        Require(result.status == 1);
        Require(library.Execute(R"({"backend":"ollama"})").status == HERMIT_INVALID_REQUEST);
        TestWebsocket(library, false);
        TestWebsocket(library, true);
        result = run({ {"backend", "ollama"}, {"operation", "request"}, {"path", "/test"},
            {"data_base64", "invalid!"} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        hermit::LibraryRequest request;
        request.backend = "ollama";
        request.operation = "stream";
        request.host = "127.0.0.1";
        request.port = server.port();
        request.method = "GET";
        request.path = "/stream";
        std::string received;
        result = library.Execute(request, [&](std::string_view bytes) { received += bytes; return true; });
        Require(result.status == 0 && result.http_status == 200 && received == "stream-data");
        result = library.Execute(request, [](std::string_view) { return false; });
        Require(result.status == HERMIT_CANCELLED);
        request.backend = "stable-diffusion-webui";
        request.method = "POST";
        request.path = "/binary-stream";
        request.data_base64 = "YQBi";
        received.clear();
        result = library.Execute(request, [&](std::string_view bytes) { received += bytes; return true; });
        Require(result.status == HERMIT_OK && received == "ok");
        request.backend = "ollama";
        request.method = "GET";
        request.path = "/stream";
        request.data_base64.clear();
        bool caught{};
        try { library.Execute(request, [](std::string_view) -> bool { throw std::logic_error{ "callback" }; }); }
        catch (const std::logic_error&) { caught = true; }
        Require(caught);
        request.operation = "request";
        request.path = "/../secret";
        Require(library.Execute(request).status == HERMIT_INVALID_REQUEST);
        request.path = "/test";
        request.request_timeout = 0;
        Require(library.Execute(request).status == HERMIT_INVALID_REQUEST);
        server.Finish();
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
