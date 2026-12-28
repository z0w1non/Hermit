#include <exception>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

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
                const bool inherit_language{ target.find("text=inherit-language") != std::string::npos };
                if (inherit_language ? (request.method() != boost::beast::http::verb::post
                        || target.find("language=") != std::string::npos)
                    : (request.method() != boost::beast::http::verb::post
                    || target.find("model_name=voice-model") == std::string::npos
                    || target.find("model_id=") != std::string::npos
                    || target.find("encoding=utf-8") == std::string::npos
                    || (target.find("assist_text=") != std::string::npos
                        && target.find("assist_text_weight=1.5") == std::string::npos)))
                    response.result(boost::beast::http::status::bad_request);
                response.set(boost::beast::http::field::content_type, "audio/wav");
                response.body() = "RIFF0000WAVE";
            }
            else if (request.target() == "/api/deploy/summary")
                response.body() = R"({"custom_nodes":2,"models":3})";
            else if (request.target() == "/api/deploy/bundle")
            {
                if (request.method() != boost::beast::http::verb::post
                    || request["X-API-Key"] != "fixture")
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"url":"https://example.invalid","bundle_id":"b","workspace_id":"w","expires_at":"later"})";
            }
            else if (request.target() == "/api/chat/files" || request.target() == "/chat/files")
            {
                if (request.method() == boost::beast::http::verb::post)
                {
                    response.result(boost::beast::http::status::created);
                    response.body() = request.body();
                }
                else response.body() = R"(["example"])";
            }
            else if (request.target() == "/api/chat/history?filename=example" || request.target() == "/chat/history?filename=example")
                response.body() = R"([{"kind":"user","text":"hello","message_id":"1"},{"kind":"assistant","text":"reply","message_id":"2"}])";
            else if (request.target() == "/api/chat/history?filename=invalid")
                response.body() = R"([{"kind":"user"}])";
            else if (request.target() == "/api/chat/history?filename=malformed")
                response.body() = "secret invalid JSON";
            else if (request.target() == "/api/chat/waiting?client_id=client" || request.target() == "/chat/waiting?client_id=client")
                response.body() = R"([{"prompt_id":"p","request_id":"r","node_id":"1"}])";
            else if (request.target() == "/api/chat/input" || request.target() == "/chat/input")
                response.body() = R"({"request_id":"r"})";
            else if (request.target() == "/api/chat/reset" || request.target() == "/chat/reset")
                response.body() = request.body();
            else if (request.target() == "/api/chat")
            {
                if (nlohmann::json::parse(request.body()).value("model", std::string{}) == "invalid")
                    response.body() = R"({"model":"invalid","created_at":"now","message":{"role":false},"done":true})";
                else if (nlohmann::json::parse(request.body()).value("stream", false))
                {
                    response.set(boost::beast::http::field::content_type, "application/x-ndjson");
                    response.body() = "{\"model\":\"m\",\"created_at\":\"now\",\"message\":{\"role\":\"assistant\",\"content\":\"hello\"},\"done\":true}\n";
                }
                else response.body() = R"({"model":"m","created_at":"now","message":{"role":"assistant","content":"hello"},"done":true})";
            }
            else if (request.target() == "/api/generate")
            {
                if (nlohmann::json::parse(request.body()).value("model", std::string{}) == "invalid")
                    response.body() = R"({"model":"invalid","created_at":"now","response":"partial","done":false})";
                else if (nlohmann::json::parse(request.body()).value("stream", false))
                {
                    response.set(boost::beast::http::field::content_type, "application/x-ndjson");
                    response.body() = "{\"model\":\"m\",\"created_at\":\"now\",\"response\":\"hello\",\"done\":true}\n";
                }
                else response.body() = R"({"model":"m","created_at":"now","response":"hello","done":true})";
            }
            else if (request.target() == "/inference/v1/generate")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (body.value("stream", false))
                {
                    response.set(boost::beast::http::field::content_type, "text/event-stream");
                    response.body() = "data: {\"output_mode\":\"tokens\",\"choices\":[{\"index\":0,\"token_ids\":[2]}]}\n\ndata: [DONE]\n\n";
                }
                else response.body() = R"({"output_mode":"tokens","choices":[{"index":0,"token_ids":[2]}]})";
            }
            else if (request.target() == "/sdapi/v1/txt2img")
            {
                const auto body = nlohmann::json::parse(request.body());
                if ((body.at("width") != 768 && body.at("width") != 999) || body.at("negative_prompt") != "blur")
                    response.result(boost::beast::http::status::bad_request);
                response.body() = body.value("width", 0) == 999 ? R"({"images":["invalid!"]})" : R"({"images":["YQBi"]})";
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
            else if (request.target() == "/api/tags")
                response.body() = R"({"models":[{"name":"m"}]})";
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
                if (body.value("stream", false))
                {
                    response.set(boost::beast::http::field::content_type, "text/event-stream");
                    response.body() = "data: {\"choices\":[{\"index\":0,\"text\":\"world\",\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n";
                }
                else response.body() = R"({"choices":[{"index":0,"text":"world"}]})";
            }
            else if (request.target() == "/v1/images/segmentations" || request.target() == "/v1/videos/segmentations"
                || request.target() == "/v1/videos/depth" || request.target() == "/v1/videos/bodies"
                || request.target() == "/v1/audio/generate" || request.target() == "/v1/audio/speech/batch")
                response.body() = R"({"invalid":true})";
            else if (request.target() == "/cohere/v2/chat" || request.target() == "/v2/embed")
                response.body() = R"({"invalid":true})";
            else if (request.target() == "/generative_scoring")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (body.value("model", std::string{}) != "selected")
                    response.result(boost::beast::http::status::bad_request);
                response.body() = R"({"data":[{"index":0,"object":"score","score":0.9}]})";
            }
            else if (request.target() == "/api/balance")
                response.body() = R"({"invalid":true})";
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
                const auto tokens = nlohmann::json::parse(request.body()).at("tokens");
                if (tokens != nlohmann::json::array({1, 2}) && tokens != nlohmann::json::array({0, 1, 2147483647})
                    && tokens != nlohmann::json::array({0, 1}))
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
            else if (request.target() == "/v1/audio/speech")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (body.value("stream_format", std::string{}) == "sse")
                {
                    response.set(boost::beast::http::field::content_type, "text/event-stream");
                    response.body() = "event: speech.audio.delta\ndata: {\"type\":\"speech.audio.delta\",\"audio\":\"AQI=\",\"response_format\":\"pcm\",\"sample_rate\":24000,\"channels\":1}\n\n"
                        "event: speech.audio.done\ndata: {\"type\":\"speech.audio.done\",\"duration\":1.0,\"usage\":{\"input_tokens\":1,\"output_tokens\":1,\"total_tokens\":2}}\n\n";
                }
                else
                {
                    response.set(boost::beast::http::field::content_type, "audio/pcm");
                    response.body() = std::string{ "\x01\x02", 2 };
                }
            }
            else if (request.target() == "/tts")
            {
                const auto body = nlohmann::json::parse(request.body());
                response.set(boost::beast::http::field::content_type, "audio/pcm");
                if (body.value("input", std::string{}) != "hello" || body.value("response_format", std::string{}) != "pcm")
                    response.result(boost::beast::http::status::bad_request);
                response.body() = std::string{ "\x01\x02\0\x03", 4 };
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
            else if (request.target() == "/props")
                response.body() = "[]";
            else if (request.target() == "/api/admin/save_state")
            {
                const auto body = nlohmann::json::parse(request.body());
                if (body == nlohmann::json{{"slot", 999}})
                {
                    response.body() = R"({"success":false})";
                    return response;
                }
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
        // Preserve the JSON number spelling rather than round-tripping through
        // a serializer, which may normalize integral floating-point values.
        for (const char* field : { "connect_timeout", "request_timeout" })
        {
            const auto request_with = [&](const char* value)
            {
                return std::string{ R"({"backend":"ollama","operation":"request","method":"GET","path":"/test","host":"127.0.0.1","port":")" }
                    + server.port() + "\",\"" + field + "\":" + value + "}";
            };
            for (const char* value : { "1", "1.0", "1e0", "2147483.0" })
                Require(library.Execute(request_with(value)).status == HERMIT_OK);
            for (const char* value : { "0", "-1.0", "1.5", "2147484", "\"1\"", "null", "true" })
                Require(library.Execute(request_with(value)).status == HERMIT_INVALID_REQUEST);
        }
        const auto json_prefix = std::string{ R"({"host":"127.0.0.1","port":")" } + server.port() + "\",";
        for (const char* field : { "model_id", "speaker_id" })
        {
            const auto style_request = [&](const char* value)
            {
                return json_prefix + R"("backend":"style-bert-vits2","operation":"synthesize","prompt":"inherit-language","parameters":{)"
                    + "\"" + field + "\":" + value + "}}";
            };
            for (const char* value : { "0.0", "1e0" })
                Require(library.Execute(style_request(value)).status == HERMIT_OK);
            for (const char* value : { "-1", "1.5", "2147483648" })
                Require(library.Execute(style_request(value)).status == HERMIT_INVALID_REQUEST);
        }
        for (const char* tokens : { "[0.0,1e0,2147483647.0]", "[0,1]" })
        {
            const auto request = json_prefix + R"("backend":"text-generation-webui","operation":"detokenize","tokens":)"
                + tokens + "}";
            Require(library.Execute(request).status == HERMIT_OK);
        }
        for (const char* tokens : { "[]", "[-1]", "[1.5]", "[2147483648]" })
        {
            const auto request = json_prefix + R"("backend":"text-generation-webui","operation":"detokenize","tokens":)"
                + tokens + "}";
            Require(library.Execute(request).status == HERMIT_INVALID_REQUEST);
        }
        {
            Json request{ {"backend", "llama-cpp"}, {"operation", "tts"}, {"host", "127.0.0.1"},
                {"port", server.port()}, {"body", {{"input", "hello"}, {"response_format", "pcm"}, {"stream", true}}} };
            Require(library.Execute(request.dump()).status == HERMIT_INVALID_REQUEST);
            std::string received;
            auto streamed = library.Execute(request.dump(), [&](std::string_view bytes) { received += bytes; return true; });
            Require(streamed.status == HERMIT_OK && received == std::string{ "\x01\x02\0\x03", 4 }
                && streamed.data == received);
            streamed = library.Execute(request.dump(), [](std::string_view) { return false; });
            Require(streamed.status == HERMIT_CANCELLED);
            request["body"]["stream"] = false;
            Require(library.Execute(request.dump(), [](std::string_view) { return true; }).status == HERMIT_INVALID_REQUEST);
            Require(library.Execute(request.dump()).status == HERMIT_OK);
        }
        for (const char* backend : { "llama-cpp", "ollama", "vllm" })
        {
            Json request{ {"backend", backend}, {"operation", "speech"}, {"host", "127.0.0.1"},
                {"port", server.port()}, {"body", {{"model", "m"}, {"input", "hello"},
                    {"response_format", "pcm"}, {"stream_format", "audio"}}} };
            Require(library.Execute(request.dump()).status == HERMIT_INVALID_REQUEST);
            std::string received;
            auto result = library.Execute(request.dump(), [&](std::string_view bytes) { received += bytes; return true; });
            Require(result.status == HERMIT_OK && received == std::string{ "\x01\x02", 2 } && result.data == received);
            result = library.Execute(request.dump(), [](std::string_view) { return false; });
            Require(result.status == HERMIT_CANCELLED);
            request["body"].erase("stream_format");
            Require(library.Execute(request.dump(), [](std::string_view) { return true; }).status == HERMIT_INVALID_REQUEST);
            Require(library.Execute(request.dump()).status == HERMIT_OK);
            if (std::string_view{ backend } == "vllm")
            {
                request["body"]["stream_format"] = "sse";
                received.clear();
                result = library.Execute(request.dump(), [&](std::string_view bytes) { received += bytes; return true; });
                Require(result.status == HERMIT_OK && result.data == std::string{ "\x01\x02", 2 }
                    && received.find("speech.audio.done") != std::string::npos);
                result = library.Execute(request.dump(), [](std::string_view) { return false; });
                Require(result.status == HERMIT_CANCELLED);
            }
        }
        for (const auto& request : std::vector<Json>{
            {{"backend", "ollama"}, {"operation", "web-search"}, {"parameters", {{"query", "hello"}, {"url", "ignored"}}}},
            {{"backend", "ollama"}, {"operation", "web-fetch"}, {"parameters", {{"url", "https://example.com"}, {"max_results", 1}}}},
            {{"backend", "koboldcpp"}, {"operation", "web-search"}, {"parameters", {{"query", "hello"}, {"web_target", "local"}}}} })
            Require(run(request).status == HERMIT_INVALID_REQUEST);
        for (const char* field : { "query", "url", "web_target", "max_results" })
        {
            Json parameters = Json::object();
            parameters[field] = std::string_view{ field } == "max_results" ? Json{ 2 } : Json{ "ignored" };
            Require(run({{"backend", "ollama"}, {"operation", "models"}, {"parameters", parameters}}).status == HERMIT_INVALID_REQUEST);
        }
        for (const char* digest : { "", "sha256:abc", "sha256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA" })
            Require(run({{"backend", "ollama"}, {"operation", "blob-check"}, {"parameters", {{"digest", digest}}}}).status == HERMIT_INVALID_REQUEST);
        Require(run({{"backend", "ollama"}, {"operation", "create-blob"},
            {"parameters", {{"digest", "sha256:0000000000000000000000000000000000000000000000000000000000000000"}}}}).status == HERMIT_INVALID_REQUEST);
        for (const char* key : { "", ".", "..", "a/../b", "a\\b", "a\n" })
            Require(run({{"backend", "ollama"}, {"operation", "disconnect"}, {"parameters", {{"account_key", key}}}}).status == HERMIT_INVALID_REQUEST);
        for (const char* operation : { "chat", "generate" })
        {
            Json body = {{"model", "invalid"}, {"stream", false}};
            if (std::string_view{ operation } == "chat")
                body["messages"] = Json::array({{{"role", "user"}, {"content", "hello"}}});
            else body["prompt"] = "hello";
            const auto result = run({{"backend", "ollama"}, {"operation", operation}, {"body", body}});
            Require(result.status == HERMIT_BACKEND_ERROR && result.http_status == 200);
        }
        // A valid request followed by a malformed HTTP 200 response is a
        // backend failure even for multimodal operations that use multipart.
        for (const auto& request : std::vector<Json>{
            {{"operation", "image-segment"}, {"media", {{"input.png", "YQ=="}}},
                {"parameters", {{"image", "input.png"}}}, {"body", {{"prompt", "person"}}}},
            {{"operation", "video-segment"}, {"media", {{"input.mp4", "YQ=="}}},
                {"parameters", {{"video", "input.mp4"}}}, {"body", {{"prompt", "person"}}}},
            {{"operation", "video-depth"}, {"media", {{"input.mp4", "YQ=="}}},
                {"parameters", {{"video", "input.mp4"}}}},
            {{"operation", "video-bodies"}, {"media", {{"input.mp4", "YQ=="}}},
                {"parameters", {{"video", "input.mp4"}}},
                {"body", {{"frames", {{{"frame_index", 0}, {"instances", {{{"id", 0}, {"box", {0, 0, 10, 10}}}}}}}}}}},
            {{"operation", "audio-generate"}, {"body", {{"input", "hello"}}}},
            {{"operation", "speech-batch"}, {"body", {{"items", {{{"input", "hello"}}}}}}}
        })
        {
            Json input = request;
            input["backend"] = "vllm";
            const auto result = run(input);
            Require(result.status == HERMIT_BACKEND_ERROR && result.http_status == 200);
        }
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
            // Exercise ownership and callback cancellation directly through the C ABI.
            const std::string streaming = Json{ {"backend", "ollama"}, {"operation", "stream"},
                {"host", "127.0.0.1"}, {"port", server.port()}, {"method", "GET"}, {"path", "/stream"} }.dump();
            struct CallbackState
            {
                unsigned int calls{};
                std::string bytes;
            } state;
            const auto cancel = [](void* user, const char* bytes, size_t size) -> int
            {
                auto& current = *static_cast<CallbackState*>(user);
                ++current.calls;
                current.bytes.append(bytes, size);
                return 0;
            };
            for (unsigned int iteration = 0; iteration < 8; ++iteration)
            {
                state = {};
                auto cancelled = api->execute(streaming.data(), streaming.size(), cancel, &state);
                Require(cancelled.status == HERMIT_CANCELLED && state.calls == 1 && state.bytes == "stream-data");
                api->release(&cancelled);
                Require(!cancelled.data && cancelled.size == 0 && cancelled.status == 0 && cancelled.http_status == 0);
            }
            raw = api->execute(with_trailer.data(), with_trailer.size(), nullptr, nullptr);
            Require(raw.status == HERMIT_INVALID_REQUEST && raw.http_status == 0);
            api->release(&raw);
        }
        for (const char* backend : { "text-generation-webui", "koboldcpp", "lm-studio", "ollama" })
        {
            const auto unsupported = run({ {"backend", backend}, {"operation", "count-message-tokens"},
                {"body", {{"model", "m"}, {"messages", Json::array({{{"role", "user"}, {"content", "hello"}}})}}} });
            Require(unsupported.status == HERMIT_INVALID_REQUEST && unsupported.http_status == 0);
        }
        for (const char* backend : { "vllm", "llama-cpp" })
        {
            const auto request = Json{ { "backend", backend }, { "operation", "count-message-tokens" },
                { "body", { { "model", "m" }, { "messages", Json::array({ { { "role", "user" }, { "content", "hello" } } }) } } } };
            const auto result = library.Execute(request.dump(), [](std::string_view) { return true; });
            Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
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
        for (const char* backend : { "ollama", "koboldcpp" })
        {
            Json chat = { {"backend", backend}, {"operation", "chat"}, {"host", "127.0.0.1"},
                {"port", server.port()}, {"body", {{"model", "m"}, {"messages", Json::array({{{"role", "user"}, {"content", "hello"}}})}}} };
            if (std::string_view{ backend } == "koboldcpp") chat["parameters"] = {{"http_path", "/api/chat"}};
            Require(library.Execute(chat.dump()).status == HERMIT_OK);
            auto invalid = chat;
            invalid["prompt"] = "ignored";
            Require(library.Execute(invalid.dump()).status == HERMIT_INVALID_REQUEST);
            invalid = chat;
            invalid["model"] = "other";
            Require(library.Execute(invalid.dump()).status == HERMIT_INVALID_REQUEST);
            invalid["model"] = "m";
            Require(library.Execute(invalid.dump()).status == HERMIT_OK);
        }
        {
            Json chat = { {"backend", "lm-studio"}, {"operation", "chat"}, {"host", "127.0.0.1"},
                {"port", server.port()}, {"body", {{"model", "m"}, {"input", "hello"}}} };
            for (const char* path : { "/api/v1/chat", "" })
            {
                if (*path) chat["parameters"] = {{"http_path", path}};
                else chat.erase("parameters");
                auto invalid = chat;
                invalid["prompt"] = "ignored";
                Require(library.Execute(invalid.dump()).status == HERMIT_INVALID_REQUEST);
                invalid.erase("prompt");
                invalid["model"] = "other";
                Require(library.Execute(invalid.dump()).status == HERMIT_INVALID_REQUEST);
            }
        }
        result = run({ {"backend", "ollama"}, {"operation", "generate"}, {"model", "different"},
            {"body", {{"model", "m"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        std::string generated;
        result = library.Execute(Json{ {"backend", "ollama"}, {"operation", "generate"},
            {"host", "127.0.0.1"}, {"port", server.port()},
            {"body", {{"model", "m"}, {"prompt", "hello"}, {"stream", true}}} }.dump(),
            [&](std::string_view chunk) { generated += chunk; return true; });
        Require(result.status == 0 && result.http_status == 200 && generated.find("hello") != std::string::npos);
        {
            Json completion = { {"backend", "koboldcpp"}, {"operation", "generate"}, {"host", "127.0.0.1"},
                {"port", server.port()}, {"parameters", {{"http_path", "/v1/completions"}}},
                {"model", "m"}, {"prompt", "hello"}, {"body", {{"stream", false}}} };
            result = library.Execute(completion.dump());
            Require(result.status == HERMIT_OK && Json::parse(result.data).at("choices").at(0).at("text") == "world");
            completion["body"]["stream"] = true;
            generated.clear();
            result = library.Execute(completion.dump(), [&](std::string_view bytes) { generated += bytes; return true; });
            Require(result.status == HERMIT_OK && generated.find("[DONE]") != std::string::npos);
            result = library.Execute(completion.dump(), [](std::string_view) { return false; });
            Require(result.status == HERMIT_CANCELLED);
        }
        for (const auto& [operation, path, field] : std::vector<std::tuple<std::string, std::string, std::string>>{
            {"generate", "/api/generate", "response"}, {"chat", "/api/chat", "message"} })
        {
            Json native = { {"backend", "koboldcpp"}, {"operation", operation}, {"host", "127.0.0.1"},
                {"port", server.port()}, {"parameters", {{"http_path", path}}}, {"body", {{"model", "m"}, {"stream", false}}} };
            if (operation == "generate") native["body"]["prompt"] = "hello";
            else native["body"]["messages"] = Json::array({{{"role", "user"}, {"content", "hello"}}});
            result = library.Execute(native.dump());
            Require(result.status == HERMIT_OK && Json::parse(result.data).contains(field));
            native["body"]["stream"] = true;
            generated.clear();
            result = library.Execute(native.dump(), [&](std::string_view bytes) { generated += bytes; return true; });
            Require(result.status == HERMIT_OK && generated.find("hello") != std::string::npos);
            result = library.Execute(native.dump(), [](std::string_view) { return false; });
            Require(result.status == HERMIT_CANCELLED);
            native["parameters"]["http_path"] = "/invalid";
            Require(library.Execute(native.dump()).status == HERMIT_INVALID_REQUEST);
        }
        generated.clear();
        const auto chat_stream = Json{ {"backend", "llama-cpp"}, {"operation", "chat"},
            {"host", "127.0.0.1"}, {"port", server.port()},
            {"body", {{"model", "m"}, {"messages", Json::array({{{"role", "user"}, {"content", "hello"}}})},
                {"stream", true}}} }.dump();
        result = library.Execute(chat_stream, [&](std::string_view chunk) { generated += chunk; return true; });
        Require(result.status == HERMIT_OK && result.http_status == 200 && generated.find("hello") != std::string::npos);
        result = library.Execute(chat_stream, [](std::string_view) { return false; });
        Require(result.status == HERMIT_CANCELLED);
        {
            Json token = { {"backend", "vllm"}, {"operation", "token-generation"}, {"host", "127.0.0.1"},
                {"port", server.port()}, {"body", {{"token_ids", {1}}, {"sampling_params", {{"max_tokens", 1}}}}} };
            Require(library.Execute(token.dump()).status == HERMIT_OK);
            token["model"] = "selected";
            Require(library.Execute(token.dump()).status == HERMIT_OK);
            token["body"]["model"] = "other";
            Require(library.Execute(token.dump()).status == HERMIT_INVALID_REQUEST);
            token["body"]["model"] = "selected";
            token["body"]["cache_salt"] = "invalid/salt";
            Require(library.Execute(token.dump()).status == HERMIT_INVALID_REQUEST);
            token["body"].erase("cache_salt");
            Json scoring = { {"backend", "vllm"}, {"operation", "generative-score"}, {"host", "127.0.0.1"},
                {"port", server.port()}, {"model", "selected"},
                {"body", {{"model", "other"}, {"query", "hi"}, {"items", {"yes"}}, {"label_token_ids", {1}}}} };
            Require(library.Execute(scoring.dump()).status == HERMIT_INVALID_REQUEST);
            scoring["body"].erase("model");
            Require(library.Execute(scoring.dump()).status == HERMIT_OK);
            Require(library.Execute(token.dump(), [](std::string_view) { return true; }).status == HERMIT_INVALID_REQUEST);
            token["body"]["stream"] = true;
            Require(library.Execute(token.dump()).status == HERMIT_INVALID_REQUEST);
            generated.clear();
            result = library.Execute(token.dump(), [&](std::string_view bytes) { generated += bytes; return true; });
            Require(result.status == HERMIT_OK && generated.find("[DONE]") != std::string::npos);
            Require(library.Execute(token.dump(), [](std::string_view) { return false; }).status == HERMIT_CANCELLED);
        }
        result = run({ {"backend", "style-bert-vits2"}, {"operation", "synthesize"}, {"prompt", "hello"},
            {"parameters", {{"model_name", "voice-model"}, {"model_id", 2}, {"encoding", "utf-8"},
                {"assist_text", "example"}, {"assist_text_weight", 1.5}}} });
        Require(result.status == HERMIT_OK && result.http_status == 200);
        for (const Json& request : {
            Json{{"path", "/api/g2p"}, {"method", "POST"}, {"body", Json::object()}},
            Json{{"path", "/api/synthesis"}, {"method", "POST"}, {"body", {{"speed", 0}}}},
            Json{{"path", "/api/multi_synthesis"}, {"method", "POST"}, {"body", {{"lines", Json::array()}}}},
            Json{{"path", "/api/user_dict_word"}, {"method", "POST"},
                {"body", {{"surface", "a"}, {"pronunciation", "a"}, {"accent_type", 4294967296LL}}}},
            Json{{"path", "/api/user_dict_word/not-a-uuid"}, {"method", "DELETE"}},
            Json{{"path", "/api/version"}, {"method", "POST"}} })
        {
            auto invalid = request;
            invalid["backend"] = "style-bert-vits2";
            invalid["operation"] = "request";
            result = run(invalid);
            Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
        }
        result = run({ {"backend", "style-bert-vits2"}, {"operation", "synthesize"}, {"prompt", "inherit-language"} });
        Require(result.status == HERMIT_OK && result.http_status == 200);
        for (const char* operation : { "synthesize", "phonemes", "audio-get" })
        {
            result = run({ {"backend", "style-bert-vits2"}, {"operation", operation} });
            Require(result.status == HERMIT_INVALID_REQUEST);
        }
        for (const Json& parameters : { Json{{"language", "invalid"}}, Json{{"language", "jp"}},
            Json{{"split_interval", -0.01}}, Json{{"model_id", -1}}, Json{{"speaker_id", -1}},
            Json{{"model_id", 2147483648LL}}, Json{{"speaker_id", 1.5}} })
        {
            result = run({ {"backend", "style-bert-vits2"}, {"operation", "synthesize"},
                {"prompt", "hello"}, {"parameters", parameters} });
            Require(result.status == HERMIT_INVALID_REQUEST);
        }
        const Json synthesis_parameters{ {"target", "/voice"}, {"model_id", 1}, {"speaker_id", 2},
            {"speaker_name", "speaker"}, {"language", "JP"}, {"assist_text", "example"},
            {"assist_text_weight", 1.5}, {"style", "Neutral"}, {"style_weight", 1}, {"sdp_ratio", 0.2},
            {"noise", 0.6}, {"noisew", 0.8}, {"length", 1}, {"auto_split", true},
            {"split_interval", 0.5}, {"reference_audio_path", "/server/reference.wav"} };
        for (const auto& [name, value] : synthesis_parameters.items())
        {
            result = run({ {"backend", "style-bert-vits2"}, {"operation", "phonemes"},
                {"parameters", {{name, value}}} });
            Require(result.status == HERMIT_INVALID_REQUEST);
            result = run({ {"backend", "ollama"}, {"operation", "generate"},
                {"parameters", {{name, value}}} });
            Require(result.status == HERMIT_INVALID_REQUEST);
        }
        result = run({ {"backend", "style-bert-vits2"}, {"operation", "synthesize"},
            {"parameters", {{"audio_path", "/server/audio.wav"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        for (const char* operation : { "synthesize", "audio-get", "sb-models", "sb-refresh", "sb-status", "phonemes" })
        {
            result = run({ {"backend", "style-bert-vits2"}, {"operation", operation}, {"body", Json::object()} });
            Require(result.status == HERMIT_INVALID_REQUEST);
            result = run({ {"backend", "style-bert-vits2"}, {"operation", operation}, {"body_json", "{}"} });
            Require(result.status == HERMIT_INVALID_REQUEST);
        }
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
            {"api_key", "fixture"}, {"body", {{"slot", 999}}} });
        Require(result.status == HERMIT_BACKEND_ERROR && result.http_status == 200);
        result = run({ {"backend", "koboldcpp"}, {"operation", "properties"} });
        Require(result.status == HERMIT_BACKEND_ERROR && result.http_status == 200);
        result = run({ {"backend", "koboldcpp"}, {"operation", "admin-state"}, {"action", "save"},
            {"api_key", "fixture"}, {"body", {{"slot", -1}}} });
        Require(result.status == HERMIT_INVALID_REQUEST);
        result = run({ {"backend", "vllm"}, {"operation", "generate"}, {"model", "m"}, {"prompt", "hello"} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("choices").size() == 1);
        result = run({ {"backend", "vllm"}, {"operation", "cohere-chat"},
            {"body", {{"model", "m"}, {"messages", {{{"role", "user"}, {"content", "hello"}}}}}} });
        Require(result.status == HERMIT_BACKEND_ERROR && result.http_status == 200);
        result = run({ {"backend", "vllm"}, {"operation", "cohere-embed"},
            {"body", {{"model", "m"}, {"texts", {"hello"}}}} });
        Require(result.status == HERMIT_BACKEND_ERROR && result.http_status == 200);
        result = run({ {"backend", "ollama"}, {"operation", "balance"},
            {"parameters", {{"http_path", "/api/balance"}}} });
        Require(result.status == HERMIT_BACKEND_ERROR && result.http_status == 200);
        result = run({ {"backend", "vllm"}, {"operation", "rerank"},
            {"body", {{"model", "m"}, {"query", "hello"}, {"documents", {"hello"}}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("results").size() == 1);
        result = run({ {"backend", "vllm"}, {"operation", "rerank"}, {"model", "other"},
            {"body", {{"model", "m"}, {"query", "hello"}, {"documents", {"hello"}}}} });
        Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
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
        result = run({ {"backend", "koboldcpp"}, {"operation", "models"}, {"parameters", {{"http_path", "/v1/models"}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("data").at(0).at("id") == "m");
        result = run({ {"backend", "koboldcpp"}, {"operation", "models"} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("models").size() == 1);
        result = run({ {"backend", "koboldcpp"}, {"operation", "models"}, {"parameters", {{"http_path", "/invalid"}}} });
        Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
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
        result = run({ {"backend", "comfyui"}, {"operation", "comfy"}, {"action", "deploy-summary"} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("models") == 3);
        result = run({ {"backend", "comfyui"}, {"operation", "comfy"}, {"action", "deploy-bundle"},
            {"headers", {{"X-API-Key", "fixture"}}}, {"body", {{"name", "test"}, {"workflow", Json::object()}}} });
        Require(result.status == HERMIT_OK && Json::parse(result.data).at("bundle_id") == "b");
        result = run({ {"backend", "comfyui"}, {"operation", "comfy"}, {"action", "deploy-bundle"},
            {"body", {{"name", 42}}} });
        Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
        for (const auto& entry : std::vector<std::pair<std::string, Json>>{
            {"chat-files", nullptr}, {"chat-create", {{"filename", "example"}}},
            {"chat-history", {{"filename", "example"}}}, {"chat-waiting", {{"client_id", "client"}}},
            {"chat-input", {{"prompt_id", "p"}, {"request_id", "r"}, {"client_id", "client"}, {"text", "hello"}}},
            {"chat-reset", {{"filename", "example"}}} })
        {
            Json request{ {"backend", "comfyui"}, {"operation", "comfy"}, {"action", entry.first},
                {"parameters", {{"prefix", "api"}}} };
            if (!entry.second.is_null()) request["body"] = entry.second;
            result = run(request);
            Require(result.status == HERMIT_OK);
            if (!entry.second.is_null())
            {
                request["body"] = Json::object();
                result = run(request);
                Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
            }
        }
        result = run({ {"backend", "comfyui"}, {"operation", "comfy"}, {"action", "chat-history"},
            {"parameters", {{"prefix", "api"}}}, {"body", {{"filename", "invalid"}}} });
        Require(result.status == HERMIT_BACKEND_ERROR);
        result = run({ {"backend", "comfyui"}, {"operation", "comfy"}, {"action", "chat-history"},
            {"parameters", {{"prefix", "api"}}}, {"body", {{"filename", "malformed"}}} });
        Require(result.status == HERMIT_BACKEND_ERROR && result.http_status == 200
            && result.data.find("secret") == std::string::npos);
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
        for (const Json& invalid : { Json{{"operation", "model"}, {"action", "load"}, {"body", {{"model_name", "m"}, {"args", 1}}}},
            Json{{"operation", "model"}, {"action", "load"}, {"body", {{"model_name", "m"}, {"instruction_template", false}}}},
            Json{{"operation", "lora"}, {"action", "load"}, {"body", {{"lora_names", {1}}}}},
            Json{{"operation", "model"}, {"action", "unload"}, {"body", Json::object()}},
            Json{{"operation", "lora"}, {"action", "unload"}, {"body_json", "{}"}} })
        {
            auto request = invalid;
            request["backend"] = "text-generation-webui";
            result = run(request);
            Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
        }
        for (const Json& invalid : { Json{{"operation", "detokenize"}, {"tokens", Json::array()}},
            Json{{"operation", "detokenize"}, {"tokens", {-1}}}, Json{{"operation", "detokenize"}, {"tokens", {1.5}}},
            Json{{"operation", "detokenize"}, {"tokens_json", "[4294967297]"}},
            Json{{"operation", "detokenize"}, {"tokens", {1}}, {"prompt", "ignored"}},
            Json{{"operation", "tokenize"}}, Json{{"operation", "tokenize"}, {"prompt", "hello"}, {"body", Json::object()}} })
        {
            auto request = invalid;
            request["backend"] = "text-generation-webui";
            result = run(request);
            Require(result.status == HERMIT_INVALID_REQUEST && result.http_status == 0);
        }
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
        result = run({ {"backend", "stable-diffusion-webui"}, {"operation", "sd-generate"}, {"prompt", "test"},
            {"parameters", {{"negative_prompt", "blur"}}}, {"body", {{"width", 999}}} });
        Require(result.status == HERMIT_BACKEND_ERROR && result.http_status == 200);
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
