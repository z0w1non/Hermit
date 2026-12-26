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

    void TestAbiOwnership(const std::filesystem::path& path)
    {
        const auto getter = boost::dll::import_alias<hermit_get_api_v1>(
            boost::dll::fs::path{ path.native() }, "hermit_get_api_v1");
        const auto* api = getter();
        Require(api && api->version == 1 && api->size >= sizeof(hermit_api_v1) && api->execute && api->release);
        const auto verify_release = [&](hermit_result_v1 result, int status)
        {
            Require(result.status == status && result.http_status == 0);
            Require(result.size > 0 && result.data);
            api->release(&result);
            Require(!result.data && result.size == 0 && result.status == 0 && result.http_status == 0);
            api->release(&result);
            Require(!result.data && result.size == 0);
        };
        verify_release(api->execute(nullptr, 1, nullptr, nullptr), HERMIT_INVALID_REQUEST);
        verify_release(api->execute("{}", 0, nullptr, nullptr), HERMIT_INVALID_REQUEST);
        verify_release(api->execute("{}", 128ULL * 1024 * 1024 + 1, nullptr, nullptr), HERMIT_INVALID_REQUEST);
        // The supplied length excludes trailing bytes and needs no NUL terminator.
        const char invalid[]{ '{', '}', 'x' };
        verify_release(api->execute(invalid, 2, nullptr, nullptr), HERMIT_INVALID_REQUEST);
        auto first = api->execute("{}", 2, nullptr, nullptr);
        auto second = api->execute("{}", 2, nullptr, nullptr);
        Require(first.data && second.data && first.data != second.data);
        api->release(&first);
        Require(second.status == HERMIT_INVALID_REQUEST && second.size > 0 && second.data);
        verify_release(second, HERMIT_INVALID_REQUEST);
        api->release(nullptr);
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
        TestAbiOwnership(std::filesystem::path{ argv[1] });
        hermit::Library library{ std::filesystem::path{ argv[1] } };
        LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
        {
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            if (std::string_view{ request.target().data(), request.target().size() }.starts_with("/voice?"))
            {
                const std::string target{ request.target() };
                if (request.method() != boost::beast::http::verb::post
                    || target.find("model_name=voice-model") == std::string::npos
                    || target.find("model_id=") != std::string::npos
                    || target.find("encoding=utf-8") == std::string::npos)
                    response.result(boost::beast::http::status::bad_request);
                response.set(boost::beast::http::field::content_type, "audio/wav");
                response.body() = "RIFF0000WAVE";
            }
            else if (request.target() == "/api/generate")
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
            else if (request.target().starts_with("/view?filename="))
            {
                response.set(boost::beast::http::field::content_type, "image/png");
                response.body() = std::string{ "a\0b", 3 };
            }
            else if (request.target() == "/api/embed")
                response.body() = R"({"model":"m","embeddings":[[1.0,2.0]]})";
            else if (request.target() == "/api/embeddings")
                response.body() = R"({"embedding":[1.0,2.0]})";
            else if (request.target() == "/api/extra/embeddings")
            {
                if (nlohmann::json::parse(request.body()).at("input") != "hello")
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"object":"list","data":[{"object":"embedding","index":0,"embedding":[1.0,2.0]}],"model":"m","usage":{"prompt_tokens":1,"total_tokens":1}})";
            }
            else if (request.target() == "/v1/embeddings")
                response.body() = R"({"object":"list","data":[{"object":"embedding","index":0,"embedding":[1.0,2.0]}],"model":"m","usage":{"prompt_tokens":1,"total_tokens":1}})";
            else if (request.target() == "/embedding")
                response.body() = R"({"embedding":[1.0,2.0]})";
            else if (request.target() == "/embeddings")
                response.body() = R"([{"index":0,"embedding":[1.0,2.0]}])";
            else if (request.target() == "/v1/models")
                response.body() = R"({"object":"list","data":[{"id":"m","object":"model","created":1,"owned_by":"local"}]})";
            else if (request.target() == "/api/v0/models")
                response.body() = R"({"object":"list","data":[{"id":"m","type":"llm","publisher":"p","arch":"a","compatibility_type":"gguf","quantization":"q","state":"loaded","max_context_length":4096}]})";
            else if (request.target() == "/v1/billing/usage?start_date=2024-02-29&end_date=2024-03-01")
                response.body() = R"({"total_usage":0})";
            else if (request.target() == "/api/v0/embeddings")
                response.body() = R"({"object":"list","data":[{"object":"embedding","index":0,"embedding":[1.0,2.0]}],"model":"m","usage":{"prompt_tokens":1,"total_tokens":1}})";
            else if (request.target() == "/api/v0/chat/completions")
                response.body() = R"({"choices":[{"index":0,"message":{"role":"assistant","content":"hello"}}]})";
            else if (request.target() == "/v1/chat/completions")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (request[boost::beast::http::field::content_type] != "application/json"
                    || !body.value("stream", false) || !body.contains("messages"))
                    response.result(boost::beast::http::status::bad_request);
                response.set(boost::beast::http::field::content_type, "text/event-stream");
                response.body() = "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"}}]}\n\ndata: [DONE]\n\n";
            }
            else if (request.target() == "/v1/completions" || request.target() == "/api/v0/completions")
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
            else if (request.target() == "/v1/responses/r" || request.target() == "/v1/responses/r/cancel")
            {
                const bool cancel{ request.target() == "/v1/responses/r/cancel" };
                if (request.method() != (cancel ? boost::beast::http::verb::post : boost::beast::http::verb::get)
                    || !request.body().empty())
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"id":"r","output":[],"status":"cancelled"})";
            }
            else if (request.target() == "/models?reload=1")
                response.body() = R"({"data":[]})";
            else if (request.target() == "/api/v1/models/download/status/job%2Fid")
            {
                if (request.method() != boost::beast::http::verb::get || !request.body().empty())
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"job_id":"job/id","status":"completed","completed_at":"now"})";
            }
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
            else if (request.target() == "/v1/internal/encode")
            {
                if (nlohmann::json::parse(request.body()).value("text", std::string{}) != "hello")
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"tokens":[1,2],"length":2})";
            }
            else if (request.target() == "/v1/internal/decode")
            {
                if (nlohmann::json::parse(request.body()).at("tokens") != nlohmann::json::array({1, 2}))
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"text":"hello"})";
            }
            else if (request.target() == "/v1/audio/transcriptions" || request.target() == "/v1/audio/translations")
            {
                const bool streaming{ request.body().find("name=\"stream\"\r\n\r\ntrue") != std::string::npos };
                if (request.body().find("RIFF") == std::string::npos)
                    response.result(boost::beast::http::status::bad_request);
                if (streaming)
                {
                    response.set(boost::beast::http::field::content_type, "text/event-stream");
                    response.body() = request.target() == "/v1/audio/transcriptions"
                        ? "data: {\"id\":\"t\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"m\",\"choices\":[{\"delta\":{\"content\":\"hello\"}}]}\n\ndata: [DONE]\n\n"
                        : "data: {\"id\":\"t\",\"object\":\"translation.chunk\",\"created\":1,\"model\":\"m\",\"choices\":[{\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\ndata: [DONE]\n\n";
                }
                else response.body() = R"({"text":"hello"})";
            }
            else if (request.target() == "/binary")
            {
                if (request.body() != std::string{ "a\0b", 3 })
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"ok":true})";
            }
            else if (request.target() == "/error" || request.target() == "/error-sensitive")
            {
                response.result(boost::beast::http::status::unauthorized);
                response.body() = "secret-fixture";
            }
            else if (request.target() == "/stream-large")
            {
                response.set(boost::beast::http::field::content_type, "application/octet-stream");
                response.body() = std::string(128 * 1024, 'x');
            }
            else if (request.target() == "/echo")
                response.body() = request.body();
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
            else if (request.target() == "/api/copy")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (request.method() != boost::beast::http::verb::post
                    || body != nlohmann::json{ {"source", "original"}, {"destination", "copy"} })
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"status":"success"})";
            }
            else if (request.target() == "/")
            {
                if (request.method() != boost::beast::http::verb::get)
                    response.result(boost::beast::http::status::bad_request);
                response.body() = "Ollama is running";
            }
            else if (request.target() == "/predict")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (request.method() != boost::beast::http::verb::post
                    || body.at("instances").at(0).at("@requestFormat") != "chat")
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"predictions":[{"text":"hello"}]})";
            }
            else if (request.target() == "/health")
            {
                if (request.method() != boost::beast::http::verb::get)
                    response.result(boost::beast::http::status::bad_request);
                response.body() = "ok";
            }
            else if (request.target() == "/api/extra/json_to_grammar")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (request.method() != boost::beast::http::verb::post || !body.at("schema").is_object())
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"grammar":"root ::= \"hello\""})";
            }
            else if (request.target() == "/v1/chat/completions/render")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (request.method() != boost::beast::http::verb::post || !body.at("messages").is_array())
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"token_ids":[1,2]})";
            }
            else if (request.target() == "/api/admin/save_state")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (request.method() != boost::beast::http::verb::post || body != nlohmann::json{{"slot", 2}}
                    || request[boost::beast::http::field::authorization] != "Bearer fixture")
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"success":true,"new_state_size":12})";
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
        {
            const auto getter = boost::dll::import_alias<hermit_get_api_v1>(
                boost::dll::fs::path{ std::filesystem::path{ argv[1] }.native() }, "hermit_get_api_v1");
            const auto* api = getter();
            const std::string input = Json{ {"backend", "ollama"}, {"operation", "request"},
                {"host", "127.0.0.1"}, {"port", server.port()}, {"method", "GET"}, {"path", "/test"} }.dump();
            const std::string with_trailer = input + "invalid";
            auto raw = api->execute(with_trailer.data(), input.size(), nullptr, nullptr);
            Require(raw.status == HERMIT_OK && raw.http_status == 200 && raw.data && raw.size);
            Require(Json::parse(raw.data, raw.data + raw.size).at("ok") == true);
            api->release(&raw);
            raw = api->execute(with_trailer.data(), with_trailer.size(), nullptr, nullptr);
            Require(raw.status == HERMIT_INVALID_REQUEST && raw.http_status == 0);
            api->release(&raw);
        }
        auto defaults = run({ {"backend", "ollama"}, {"operation", "health"} });
        Require(defaults.status == HERMIT_OK && defaults.data == "Ollama is running");
        defaults = run({ {"backend", "vllm"}, {"operation", "health"} });
        Require(defaults.status == HERMIT_OK);
        defaults = run({ {"backend", "llama-cpp"}, {"operation", "vertex-predict"},
            {"body", {{"instances", {{{"@requestFormat", "chat"}}}}}} });
        Require(defaults.status == HERMIT_OK && Json::parse(defaults.data).at("predictions").size() == 1);
        defaults = run({ {"backend", "koboldcpp"}, {"operation", "json-to-grammar"},
            {"body", {{"schema", {{"type", "object"}}}}} });
        Require(defaults.status == HERMIT_OK && Json::parse(defaults.data).contains("grammar"));
        defaults = run({ {"backend", "vllm"}, {"operation", "render"},
            {"body", {{"messages", {{{"role", "user"}, {"content", "hello"}}}}}} });
        Require(defaults.status == HERMIT_OK && Json::parse(defaults.data).at("token_ids").size() == 2);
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
        generated.clear();
        const auto chat_stream = Json{ {"backend", "llama-cpp"}, {"operation", "chat"},
            {"host", "127.0.0.1"}, {"port", server.port()},
            {"body", {{"model", "m"}, {"messages", Json::array({{{"role", "user"}, {"content", "hello"}}})},
                {"stream", true}}} }.dump();
        result = library.Execute(chat_stream, [&](std::string_view chunk) { generated += chunk; return true; });
        Require(result.status == HERMIT_OK && result.http_status == 200 && generated.find("hello") != std::string::npos);
        result = library.Execute(chat_stream, [](std::string_view) { return false; });
        Require(result.status == HERMIT_CANCELLED);
        result = run({ {"backend", "style-bert-vits2"}, {"operation", "synthesize"}, {"prompt", "hello"},
            {"parameters", {{"model_name", "voice-model"}, {"model_id", 2}, {"encoding", "utf-8"}}} });
        Require(result.status == HERMIT_OK && result.http_status == 200);
        result = run({ {"backend", "ollama"}, {"operation", "generate"},
            {"parameters", {{"encoding", "utf-8"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        result = run({ {"backend", "stable-diffusion-webui"}, {"operation", "sd-generate"}, {"prompt", "hello"},
            {"body", {{"send_images", false}}} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        result = run({ {"backend", "stable-diffusion-webui"}, {"operation", "sd-generate"},
            {"media", {{"mask.png", "YQ=="}}}, {"parameters", {{"mask", "mask.png"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        result = run({ {"backend", "ollama"}, {"operation", "embeddings"}, {"model", "m"}, {"prompt", "hello"} });
        Require(result.status == 0 && Json::parse(result.data).at("embeddings").size() == 1);
        result = run({ {"backend", "ollama"}, {"operation", "embeddings"}, {"model", "m"}, {"prompt", "hello"},
            {"parameters", {{"http_path", "/api/embeddings"}}} });
        Require(result.status == 0 && Json::parse(result.data).at("embedding").size() > 0);
        result = run({ {"backend", "ollama"}, {"operation", "embeddings"}, {"model", "m"}, {"prompt", "hello"},
            {"parameters", {{"http_path", "/invalid"}}} });
        Require(result.status != 0);
        for (const auto* path : { "/api/extra/embeddings", "/v1/embeddings", "/api/embed" })
        {
            result = run({ {"backend", "koboldcpp"}, {"operation", "embeddings"}, {"model", "m"}, {"prompt", "hello"},
                {"parameters", {{"http_path", path}}} });
            Require(result.status == HERMIT_OK);
        }
        result = run({ {"backend", "koboldcpp"}, {"operation", "embeddings"}, {"prompt", "hello"},
            {"parameters", {{"http_path", "/invalid"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        result = run({ {"backend", "ollama"}, {"operation", "model"}, {"action", "copy"},
            {"body", {{"source", "original"}, {"destination", "copy"}}} });
        Require(result.status == HERMIT_OK && result.http_status == 200
            && Json::parse(result.data).at("status") == "success");
        result = run({ {"backend", "koboldcpp"}, {"operation", "admin-state"}, {"action", "save"},
            {"api_key", "fixture"}, {"body", {{"slot", 2}}} });
        Require(result.status == HERMIT_OK && result.http_status == 200
            && Json::parse(result.data).at("new_state_size") == 12);
        result = run({ {"backend", "koboldcpp"}, {"operation", "admin-state"}, {"action", "save"},
            {"api_key", "fixture"}, {"body", {{"slot", -1}}} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        result = run({ {"backend", "vllm"}, {"operation", "generate"}, {"model", "m"}, {"prompt", "hello"} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("choices").size() == 1);
        result = run({ {"backend", "vllm"}, {"operation", "rerank"},
            {"body", {{"model", "m"}, {"query", "hello"}, {"documents", {"hello"}}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("results").size() == 1);
        result = run({ {"backend", "llama-cpp"}, {"operation", "responses"}, {"body", {{"model", "m"}, {"input", "hi"}}} });
        Require(result.status == 0 && Json::parse(result.data).at("id") == "r");
        result = run({ {"backend", "vllm"}, {"operation", "responses"}, {"body", {{"model", "m"}, {"input", "hi"}}} });
        Require(result.status == 0 && Json::parse(result.data).at("id") == "r");
        for (const auto* operation : { "response-get", "response-cancel" })
        {
            result = run({ {"backend", "vllm"}, {"operation", operation}, {"body", {{"response_id", "r"}}} });
            Require(result.status == HERMIT_OK && result.http_status == 200 && Json::parse(result.data).at("id") == "r");
            result = run({ {"backend", "vllm"}, {"operation", operation}, {"body", {{"response_id", "../r"}}} });
            Require(result.status == HERMIT_INVALID_REQUEST);
            result = run({ {"backend", "vllm"}, {"operation", operation}, {"model", "unused"},
                {"body", {{"response_id", "r"}}} });
            Require(result.status == HERMIT_INVALID_REQUEST);
        }
        result = run({ {"backend", "vllm"}, {"operation", "server-action"}, {"action", "version"},
            {"parameters", {{"server_info_format", "text"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
        result = run({ {"backend", "vllm"}, {"operation", "server-action"}, {"action", "info"},
            {"parameters", {{"pause_clear_cache", false}}} });
        Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
        result = run({ {"backend", "lm-studio"}, {"operation", "responses"}, {"body", {{"model", "m"}, {"input", "hi"}}} });
        Require(result.status == 0 && Json::parse(result.data).at("id") == "r");
        for (const auto* path : { "/api/v0/models", "/v1/models" })
        {
            result = run({ {"backend", "lm-studio"}, {"operation", "models"}, {"parameters", {{"http_path", path}}} });
            Require(result.status == HERMIT_OK && Json::parse(result.data).at("data").size() == 1);
        }
        result = run({ {"backend", "text-generation-webui"}, {"operation", "models"},
            {"parameters", {{"http_path", "/v1/models"}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("data").at(0).at("id") == "m");
        result = run({ {"backend", "text-generation-webui"}, {"operation", "billing"},
            {"parameters", {{"billing_start_date", "2024-02-29"}, {"billing_end_date", "2024-03-01"}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("total_usage") == 0);
        result = run({ {"backend", "text-generation-webui"}, {"operation", "billing"},
            {"parameters", {{"billing_start_date", "2025-02-29"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
        result = run({ {"backend", "lm-studio"}, {"operation", "model"}, {"action", "download-status"},
            {"body", {{"job_id", "job/id"}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("job_id") == "job/id");
        result = run({ {"backend", "lm-studio"}, {"operation", "model"}, {"action", "download-status"},
            {"body", {{"job_id", "../job"}}} });
        Require(result.status != HERMIT_OK && result.http_status == 0);
        result = run({ {"backend", "lm-studio"}, {"operation", "embeddings"}, {"model", "m"}, {"prompt", "hello"},
            {"parameters", {{"http_path", "/api/v0/embeddings"}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("data").size() == 1);
        result = run({ {"backend", "lm-studio"}, {"operation", "generate"}, {"model", "m"}, {"prompt", "hello"},
            {"parameters", {{"http_path", "/api/v0/completions"}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("choices").size() == 1);
        result = run({ {"backend", "lm-studio"}, {"operation", "chat"},
            {"parameters", {{"http_path", "/api/v0/chat/completions"}}},
            {"body", {{"model", "m"}, {"messages", {{{"role", "user"}, {"content", "hello"}}}}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("choices").size() == 1);
        result = run({ {"backend", "lm-studio"}, {"operation", "models"}, {"parameters", {{"http_path", "/invalid"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
        result = run({ {"backend", "llama-cpp"}, {"operation", "tokenize"}, {"prompt", "hello"} });
        Require(result.status == 0 && Json::parse(result.data).at("tokens").size() == 2);
        for (const auto* path : { "/embedding", "/embeddings" })
        {
            result = run({ {"backend", "llama-cpp"}, {"operation", "embeddings"}, {"model", "m"}, {"prompt", "hello"},
                {"parameters", {{"http_path", path}}} });
            Require(result.status == HERMIT_OK && !result.data.empty());
        }
        result = run({ {"backend", "llama-cpp"}, {"operation", "embeddings"}, {"prompt", "hello"},
            {"parameters", {{"http_path", "/invalid"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
        result = run({ {"backend", "llama-cpp"}, {"operation", "model"}, {"action", "delete"}, {"model", "m"},
            {"body", {{"model", "other"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
        result = run({ {"backend", "llama-cpp"}, {"operation", "model"}, {"action", "download"}, {"model", "m"},
            {"body", {{"model", "other"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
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
        result = run({ {"backend", "text-generation-webui"}, {"operation", "tokenize"}, {"prompt", "hello"} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("length") == 2);
        result = run({ {"backend", "text-generation-webui"}, {"operation", "detokenize"}, {"tokens", {1, 2}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("text") == "hello");
        result = run({ {"backend", "ollama"}, {"operation", "tokenize"}, {"prompt", "hello"} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        result = run({ {"backend", "ollama"}, {"operation", "transcribe"}, {"model", "m"}, {"data_base64", "UklGRg=="} });
        Require(result.status == 0 && result.http_status == 200 && Json::parse(result.data).at("text") == "hello");
        for (const char* operation : { "transcribe", "translate" })
        {
            Json request{ {"backend", "vllm"}, {"operation", operation}, {"model", "m"},
                {"host", "127.0.0.1"}, {"port", server.port()} };
            if (std::string_view{ operation } == "transcribe") request["data_base64"] = "UklGRg==";
            else
            {
                request["media"] = { {"input.wav", "UklGRg=="} };
                request["parameters"] = { {"audio", "input.wav"} };
            }
            request["body"] = { {"stream", true} };
            generated.clear();
            result = library.Execute(request.dump(), [&](std::string_view chunk) { generated += chunk; return true; });
            Require(result.status == HERMIT_OK && generated.find("hello") != std::string::npos);
            result = library.Execute(request.dump(), [](std::string_view) { return false; });
            Require(result.status == HERMIT_CANCELLED);
        }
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
        result = run({ {"backend", "ollama"}, {"operation", "request"}, {"method", "GET"}, {"path", "/error-sensitive"} });
        Require(result.status == HERMIT_BACKEND_ERROR && result.http_status == 401);
        Require(result.data.find("secret-fixture") == std::string::npos);
        {
            hermit::LibraryRequest structured;
            structured.backend = "ollama";
            structured.operation = "request";
            structured.host = "127.0.0.1";
            structured.port = server.port();
            structured.path = "/echo";
            structured.method = "POST";
            structured.body_json = R"({"text":"hello"})";
            const auto echoed = library.Execute(structured);
            Require(echoed.status == HERMIT_OK && Json::parse(echoed.data).at("text") == "hello");
            structured.body_json.clear();
            structured.parameters_json = R"({"unknown":true})";
            Require(library.Execute(structured).status == HERMIT_INVALID_REQUEST);
            structured.parameters_json.clear();
            structured.body_json = "{";
            Require(library.Execute(structured).status == HERMIT_INVALID_REQUEST);
        }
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
        for (const char* encoded : { "", "abc", "A===", "=AAA", "AA=A", "AAAA=", "AA==\n" })
        {
            result = run({ {"backend", "ollama"}, {"operation", "request"}, {"path", "/echo"},
                {"data_base64", encoded} });
            Require(result.status == HERMIT_INVALID_REQUEST);
        }
        for (const auto& [encoded, decoded] : std::vector<std::pair<std::string, std::string>>{
            { "YQ==", "a" }, { "YWI=", "ab" }, { "YWJj", "abc" }, { "YQBi", std::string{ "a\0b", 3 } } })
        {
            result = run({ {"backend", "ollama"}, {"operation", "request"}, {"path", "/echo"},
                {"data_base64", encoded} });
            Require(result.status == HERMIT_OK && result.data == decoded);
        }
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
        request.path = "/stream-large";
        unsigned int calls{};
        result = library.Execute(request, [&](std::string_view bytes)
        {
            Require(!bytes.empty());
            ++calls;
            return false;
        });
        Require(result.status == HERMIT_CANCELLED && calls == 1);
        received.clear();
        result = library.Execute(request, [&](std::string_view bytes) { received += bytes; return true; });
        Require(result.status == HERMIT_OK && received == std::string(128 * 1024, 'x'));
        request.path = "/stream";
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
