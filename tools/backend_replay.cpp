#include <iostream>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

#include "config.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "public_types.hpp"
#include "sd_runtime_api.hpp"
#include "sb_runtime_api.hpp"

namespace
{
    using hermit::public_api::HttpMethod;
    using hermit::public_api::HttpRequestData;

    const char* MethodName(HttpMethod method)
    {
        switch (method)
        {
        case HttpMethod::kGet: return "GET";
        case HttpMethod::kPost: return "POST";
        case HttpMethod::kPut: return "PUT";
        case HttpMethod::kPatch: return "PATCH";
        case HttpMethod::kDelete: return "DELETE";
        case HttpMethod::kHead: return "HEAD";
        case HttpMethod::kOptions: return "OPTIONS";
        }
        return "UNKNOWN";
    }

    nlohmann::json DescribeRequest(const HttpRequestData& request)
    {
        // All inputs are fixed synthetic values. Never include credentials or host paths.
        return { { "method", MethodName(request.method) }, { "target", request.target },
            { "content_type", request.content_type }, { "secure", request.secure_transport },
            { "authorization_present", request.options.authorization.has_value() },
            { "connect_timeout_ms", request.options.connect_timeout.count() },
            { "request_timeout_ms", request.options.request_timeout.count() },
            { "headers", request.headers }, { "accepted_status_codes", request.accepted_status_codes },
            { "body", request.body.empty() ? nlohmann::json(nullptr) : nlohmann::json::parse(request.body) } };
    }

    struct Captured {};

    template<class Operation>
    nlohmann::json CaptureRequest(Operation operation)
    {
        nlohmann::json result;
        const hermit::public_api::HttpExecutor executor = [&](const HttpRequestData& request)
            -> hermit::public_api::HttpResponseData
        {
            result = DescribeRequest(request);
            throw Captured{};
        };
        try { operation(executor); }
        catch (const Captured&) { return result; }
        throw std::runtime_error{ "No request captured" };
    }

    template<class Operation>
    nlohmann::json ReplayResponse(Operation operation, int status, const std::string& body)
    {
        nlohmann::json result = nlohmann::json::object();
        int calls{};
        const hermit::public_api::HttpExecutor executor = [&](const HttpRequestData& request)
        {
            ++calls;
            result["request"] = DescribeRequest(request);
            return hermit::public_api::HttpResponseData{ status, body, "application/json" };
        };
        try
        {
            result["output"] = nlohmann::json::parse(operation(executor));
            result["outcome"] = "success";
        }
        catch (const hermit::HttpStatusException&) { result["outcome"] = "http-error"; }
        catch (const hermit::CommandLineException&) { result["outcome"] = "contract-error"; }
        catch (const std::exception&) { result["outcome"] = "exception"; }
        result["calls"] = calls;
        return result;
    }

    nlohmann::json ReplayResponsesStream(const hermit::Config& cfg, const std::vector<std::string>& chunks, bool cancel)
    {
        nlohmann::json result = nlohmann::json::object();
        int calls{};
        std::string forwarded;
        const hermit::public_api::HttpStreamExecutor executor = [&](const HttpRequestData& request, const auto& handler)
        {
            ++calls;
            result["request"] = DescribeRequest(request);
            for (const auto& chunk : chunks)
            {
                if (!handler(chunk)) return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream", true };
            }
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        };
        try
        {
            const auto response{ hermit::llm::CreateOpenAiResponseStream(cfg, executor, [&](std::string_view chunk)
            {
                forwarded.append(chunk);
                return !cancel;
            }) };
            result["outcome"] = response.stopped_by_handler ? "cancelled" : "success";
        }
        catch (const hermit::HttpStatusException&) { result["outcome"] = "http-error"; }
        catch (const hermit::CommandLineException&) { result["outcome"] = "contract-error"; }
        catch (const std::exception&) { result["outcome"] = "exception"; }
        result["forwarded"] = std::move(forwarded);
        result["calls"] = calls;
        return result;
    }

    nlohmann::json ReplayOllamaStream(const hermit::Config& cfg, const std::vector<std::string>& chunks, bool cancel)
    {
        nlohmann::json result = nlohmann::json::object();
        int calls{};
        std::string forwarded;
        bool consumer_cancelled{};
        const hermit::public_api::HttpExecutor buffered = [](const auto&) -> hermit::public_api::HttpResponseData
        { throw std::runtime_error{ "Unexpected buffered request" }; };
        const hermit::public_api::HttpStreamExecutor stream = [&](const HttpRequestData& request, const auto& handler)
        {
            ++calls;
            result["request"] = DescribeRequest(request);
            for (const auto& chunk : chunks)
            {
                if (!handler(chunk)) return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson", true };
            }
            return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
        };
        try
        {
            hermit::llm::CreateOllamaGenerate(cfg, buffered, stream, [&](std::string_view chunk)
            {
                forwarded.append(chunk);
                consumer_cancelled = cancel;
                return !consumer_cancelled;
            });
            result["outcome"] = consumer_cancelled ? "cancelled" : "success";
        }
        catch (const hermit::HttpStatusException&) { result["outcome"] = "http-error"; }
        catch (const hermit::CommandLineException&) { result["outcome"] = "contract-error"; }
        catch (const std::exception&) { result["outcome"] = "exception"; }
        result["forwarded"] = std::move(forwarded);
        result["calls"] = calls;
        return result;
    }

    template<class Operation>
    nlohmann::json ReplayBinary(Operation operation, const std::string& body, const std::string& content_type)
    {
        nlohmann::json result = nlohmann::json::object();
        int calls{};
        const hermit::public_api::HttpExecutor executor = [&](const HttpRequestData& request)
        {
            ++calls;
            result["request"] = DescribeRequest(request);
            return hermit::public_api::HttpResponseData{ 200, body, content_type, true };
        };
        try
        {
            const auto output = operation(executor);
            auto bytes = nlohmann::json::array();
            for (const unsigned char byte : output) bytes.push_back(byte);
            result["bytes"] = std::move(bytes);
            result["outcome"] = "success";
        }
        catch (const hermit::HttpStatusException&) { result["outcome"] = "http-error"; }
        catch (const std::exception&) { result["outcome"] = "exception"; }
        result["calls"] = calls;
        return result;
    }
}

int main()
{
    try
    {
        nlohmann::json records = nlohmann::json::object();
        hermit::Config cfg;
        cfg.llm.backend_name = "llama-cpp";
        cfg.llm.prompt = "hello";
        cfg.llm.token_ids = { 1, 2 };
        // The CLI supplies these defaults in older revisions.
        cfg.llm.tokenize_target = "/tokenize";
        cfg.llm.detokenize_target = "/detokenize";
        records["llama-cpp/tokenize"] = CaptureRequest([&](const auto& send) { hermit::llm::Tokenize(cfg, send); });
        records["llama-cpp/detokenize"] = CaptureRequest([&](const auto& send) { hermit::llm::Detokenize(cfg, send); });
        const hermit::public_api::HttpExecutor tokenize = [](const auto&)
        {
            return hermit::public_api::HttpResponseData{ 200, R"({"tokens":[1,2]})", "application/json" };
        };
        const hermit::public_api::HttpExecutor detokenize = [](const auto&)
        {
            return hermit::public_api::HttpResponseData{ 200, R"({"content":"hello"})", "application/json" };
        };
        records["llama-cpp/tokenize-response"] = nlohmann::json::parse(hermit::llm::Tokenize(cfg, tokenize));
        records["llama-cpp/detokenize-response"] = nlohmann::json::parse(hermit::llm::Detokenize(cfg, detokenize));
        cfg.llm.backend_name = "vllm";
        cfg.llm.model = "fixture-model";
        cfg.llm.embedding_target = "/v1/embeddings";
        cfg.llm.embedding_inputs = { "first", "second" };
        records["vllm/embeddings"] = CaptureRequest([&](const auto& send) { hermit::llm::CreateEmbeddings(cfg, send); });
        const auto embeddings = [&](const auto& send) { return hermit::llm::CreateEmbeddings(cfg, send); };
        records["vllm/embeddings-success"] = ReplayResponse(embeddings, 200,
            R"({"object":"list","model":"fixture-model","data":[{"object":"embedding","index":0,"embedding":[0.1]},{"object":"embedding","index":1,"embedding":[0.2]}],"usage":{"prompt_tokens":2,"total_tokens":2}})");
        records["vllm/embeddings-duplicate-index"] = ReplayResponse(embeddings, 200,
            R"({"data":[{"index":0,"embedding":[0.1]},{"index":0,"embedding":[0.2]}]})");
        cfg.llm.backend_name = "llama-cpp";
        const auto original_connect_timeout = cfg.timeout_connect;
        const auto original_request_timeout = cfg.timeout_request;
        cfg.backend_connection.api_key = "fixture-token";
        cfg.http_headers = R"({"X-Fixture-Trace":"fixture-trace"})";
        cfg.timeout_connect = 3;
        cfg.timeout_request = 7;
        cfg.llm.api_options = R"({"model":"fixture-model","input":[{"role":"user","content":"hello"}],"extension_field":{"enabled":true}})";
        const auto response = [&](const auto& send) { return hermit::llm::CreateOpenAiResponse(cfg, send); };
        records["llama-cpp/responses-success"] = ReplayResponse(response, 200,
            R"({"id":"fixture-response","output":[{"type":"message","content":[{"type":"output_text","text":"world"}]}]})");
        records["llama-cpp/responses-invalid"] = ReplayResponse(response, 200, R"({"id":"fixture-response","output":null})");
        cfg.llm.api_options = R"({"model":"fixture-model","input":"hello","stream":true})";
        const std::string created{ "data: {\"type\":\"response.created\"}\n\n" };
        const std::string completed{ "data: {\"type\":\"response.completed\"}\n\n" };
        records["llama-cpp/responses-stream-success"] = ReplayResponsesStream(cfg,
            { created.substr(0, 9), created.substr(9) + completed }, false);
        records["llama-cpp/responses-stream-incomplete"] = ReplayResponsesStream(cfg, { created }, false);
        records["llama-cpp/responses-stream-duplicate"] = ReplayResponsesStream(cfg, { created, completed, completed }, false);
        records["llama-cpp/responses-stream-cancel"] = ReplayResponsesStream(cfg, { created, completed }, true);
        cfg.backend_connection.api_key.clear();
        cfg.http_headers.clear();
        cfg.timeout_connect = original_connect_timeout;
        cfg.timeout_request = original_request_timeout;
        cfg.llm.backend_name = "ollama";
        cfg.llm.model_action = "copy";
        cfg.llm.model_action_options = R"({"source":"fixture-a","destination":"fixture-b"})";
        records["ollama/copy"] = CaptureRequest([&](const auto& send) { hermit::llm::ManageOllamaModel(cfg, send); });
        cfg.llm.backend_name = "llama-cpp";
        cfg.llm.model_action = "load";
        cfg.llm.model_action_options.clear();
        records["llama-cpp/load"] = CaptureRequest([&](const auto& send) { hermit::llm::ManageLlamaCppModel(cfg, send); });
        const auto generation = cfg.tg.GetRequestForCompletions("hello", 8);
        records["text-generation-webui/completion-body"] = generation;
        cfg.llm.api_options = R"({"model":"fixture-model","messages":[{"role":"user","content":"hello"}],"stream":false})";
        const auto chat = [&](const auto& send) { return hermit::llm::CreateOllamaChat(cfg, send); };
        records["ollama/chat-success"] = ReplayResponse(chat, 200,
            R"({"model":"fixture-model","created_at":"2026-01-01T00:00:00Z","message":{"role":"assistant","content":"world"},"done":true})");
        records["ollama/chat-invalid"] = ReplayResponse(chat, 200, R"({"done":false})");
        records["ollama/chat-rate-limit"] = ReplayResponse(chat, 429, R"({"error":"rate limited"})");
        cfg.llm.api_options = R"({"model":"fixture-model","prompt":"hello","stream":true})";
        const std::string partial{ "{\"model\":\"fixture-model\",\"created_at\":\"now\",\"response\":\"hi\",\"done\":false}\n" };
        const std::string terminal{ "{\"model\":\"fixture-model\",\"created_at\":\"now\",\"response\":\"!\",\"done\":true}\n" };
        records["ollama/generate-stream-success"] = ReplayOllamaStream(cfg, { partial.substr(0, 8), partial.substr(8) + terminal }, false);
        records["ollama/generate-stream-incomplete"] = ReplayOllamaStream(cfg, { partial }, false);
        records["ollama/generate-stream-duplicate"] = ReplayOllamaStream(cfg, { partial, terminal, terminal }, false);
        records["ollama/generate-stream-cancel"] = ReplayOllamaStream(cfg, { partial, terminal }, true);
        cfg.llm.model_action = "download-status";
        cfg.llm.model_action_options = R"({"job_id":"fixture-job"})";
        const auto status = [&](const auto& send) { return hermit::llm::ManageLmstudioModel(cfg, send); };
        records["lm-studio/download-status"] = ReplayResponse(status, 200,
            R"({"job_id":"fixture-job","status":"downloading","downloaded_bytes":1,"total_size_bytes":2})");
        records["lm-studio/download-wrong-id"] = ReplayResponse(status, 200,
            R"({"job_id":"other-job","status":"downloading"})");
        cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
        cfg.stable_diffusion.txt2img.target = "/sdapi/v1/txt2img";
        const auto image = [&](const auto& send) { return hermit::sd::SendRequest(cfg, "blue square", "blur", send); };
        records["stable-diffusion/image"] = ReplayBinary(image, R"({"images":["aW1hZ2U="]})", "application/json");
        records["stable-diffusion/empty-image"] = ReplayBinary(image, R"({"images":[""]})", "application/json");
        cfg.sb.target = "/voice";
        const auto voice = [&](const auto& send) { return hermit::sb::SendRequest(cfg, "hello", send); };
        records["style-bert-vits2/voice"] = ReplayBinary(voice, std::string{ "RIFF\0\0\0\0WAVE", 12 }, "audio/wav");
        records["style-bert-vits2/invalid-audio"] = ReplayBinary(voice, "invalid", "audio/wav");
        std::cout << records.dump(2) << '\n';
        return 0;
    }
    catch (const std::exception&)
    {
        std::cerr << "Backend replay capture failed.\n";
        return 1;
    }
}
