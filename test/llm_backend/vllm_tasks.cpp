#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <boost/exception/diagnostic_information.hpp>
#include <boost/url.hpp>
#include <gtest/gtest.h>

#include "config.hpp"
#include "backend_failure_internal.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "string_utils.hpp"
#include "tg_kc_config.hpp"
#include "test_support.hpp"

TEST(llm_backend_parameters, sends_vllm_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.api_options = R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "test-model");
        EXPECT_EQ(sent.at("max_tokens"), 32);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_vllm_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"test-model","stop_reason":"end_turn"})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateAnthropicMessages(cfg, executor));
    EXPECT_EQ(response.at("id"), "msg_vllm_1");
}

TEST(llm_backend_parameters, explains_rust_frontend_501_for_vllm_messages_and_render)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"model":"m","max_tokens":16,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor rust_frontend{ [](const hermit::public_api::HttpRequestData& request)
    {
        const std::string message{ "POST " + request.target + " is not supported by the Rust frontend yet. "
            "Set VLLM_USE_RUST_FRONTEND=0 to use the Python frontend. rust-server-secret-sentinel" };
        return hermit::public_api::HttpResponseData{ 501,
            nlohmann::json{ { "error", { { "message", message }, { "type", "NotImplementedError" }, { "code", 501 } } } }.dump(),
            "application/json" };
    } };
    const auto expect_python_frontend_hint = [](auto&& operation)
    {
        try
        {
            operation();
            FAIL() << "Rust frontend 501 should produce an actionable error";
        }
        catch (const hermit::CommandLineException& error)
        {
            const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
            ASSERT_NE(description, nullptr);
            EXPECT_NE(description->find("VLLM_USE_RUST_FRONTEND=0"), std::string::npos);
            EXPECT_EQ(description->find("rust-server-secret-sentinel"), std::string::npos);
        }
    };
    expect_python_frontend_hint([&] { (void)hermit::llm::CreateAnthropicMessages(cfg, rust_frontend); });

    cfg.llm.api_path = "/v1/messages/render";
    expect_python_frontend_hint([&] { (void)hermit::llm::CreateVllmRender(cfg, rust_frontend); });

    const hermit::public_api::HttpExecutor ambiguous_frontend{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 501,
            R"({"error":{"message":"ordinary error","message":"Rust frontend"}})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, ambiguous_frontend), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, streams_vllm_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.api_options = R"({"model":"test-model","max_tokens":10,"messages":[{"role":"user","content":"hello"}],"stream":true})";
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const std::string chunk{
            "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"model\":\"m\",\"content\":[],\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":1,\"output_tokens\":0}}}\n\n"
            "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\",\"stop_sequence\":null},\"usage\":{\"output_tokens\":1}}\n\n"
            "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n" };
        EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_NE(received.find("message_start"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_vllm_anthropic_stop_sequences_before_transport)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":"x"}],"stop_sequences":["a","b","c","d","e"]})";
    const hermit::public_api::HttpExecutor unused{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid request reached transport";
        return hermit::public_api::HttpResponseData{};
    } };
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused), hermit::CommandLineException);
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":"x"}],"stop_sequences":[1],"stream":true})";
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused, {}, [](std::string_view) { return true; }),
        hermit::CommandLineException);
}

TEST(llm_backend_parameters, counts_anthropic_message_tokens_for_vllm_and_llama_cpp)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"messages-count"})";
    cfg.llm.api_options = R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/messages/count_tokens");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "messages-count");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"input_tokens":17,"context_management":{"original_input_tokens":17}})", "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CountAnthropicMessageTokens(cfg, executor));
    EXPECT_EQ(response.at("input_tokens"), 17);
    EXPECT_EQ(response.at("context_management").at("original_input_tokens"), 17);

    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"messages-count"})";
    const hermit::public_api::HttpExecutor llama_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/v1/messages/count_tokens");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "messages-count");
        return hermit::public_api::HttpResponseData{ 200, R"({"input_tokens":23})", "application/json" };
    } };
    const nlohmann::json llama_response = nlohmann::json::parse(hermit::llm::CountAnthropicMessageTokens(cfg, llama_executor));
    EXPECT_EQ(llama_response.at("input_tokens"), 23);
}

TEST(llm_backend_parameters, sends_vllm_systemone_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    cfg.http_headers = R"({"X-Proxy-Token":"systemone"})";
    cfg.llm.api_options = R"({"model":"Qwen/Qwen3-0.6B","state":{"ticket":"charged twice"},"questions":{"team":{"type":"choice","instructions":"Which team?","criteria":{"billing":"payments and refunds","shipping":"deliveries"}},"urgent":{"type":"noul","instructions":"Is a reply urgent?","criteria":{"true":"account locked"}},"tone":{"type":"score","instructions":"How upset?","criteria":["calm","annoyed","furious"]}},"joint":false,"cache_salt":"test-salt"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/systemone");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        EXPECT_TRUE(request.headers.contains("X-Proxy-Token"));
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "systemone");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("state").at("ticket"), "charged twice");
        EXPECT_EQ(sent.at("questions").size(), 3U);
        EXPECT_FALSE(sent.at("joint").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"d","object":"structured_decision","created":1,"model":"m","answers":{"team":{"type":"choice","choice":"billing","probabilities":{"billing":0.97,"shipping":0.03},"confidence":0.90},"urgent":{"type":"noul","noul":0.02,"probabilities":{"yes":0.02,"no":0.98},"confidence":0.98},"tone":{"type":"score","score":0.6,"legend":{"0":"calm","1":"annoyed","2":"furious"},"probabilities":{"0":0.2,"1":0.6,"2":0.2},"confidence":0.6}},"usage":{"input_tokens":24,"output_tokens":3},"diagnostics":{"team":{"label_mass":0.9,"argmax_is_label":true},"urgent":{"label_mass":1,"argmax_is_label":true},"tone":{"label_mass":0.6,"argmax_is_label":true}}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmSystemOne(cfg, executor).find("urgent"), std::string::npos);
    for (const int fault : { 0, 1, 2 })
    {
        const hermit::public_api::HttpExecutor invalid{ [&executor, fault](const auto& request)
        {
            auto response = executor(request);
            auto result = nlohmann::json::parse(response.body);
            if (fault == 0) result["answers"]["team"]["choice"] = "unknown";
            if (fault == 1) result["answers"]["urgent"]["probabilities"].erase("no");
            if (fault == 2) result["answers"]["tone"]["legend"]["0"] = "wrong";
            response.body = result.dump();
            return response;
        } };
        EXPECT_THROW(hermit::llm::CreateVllmSystemOne(cfg, invalid), hermit::CommandLineException);
    }

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid vLLM System One request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":{}})" };
    } };
    for (const std::string salt : { std::string{}, std::string(129, 'x'), std::string("a/b"),
        std::string("a@b"), std::string("a\\b"), std::string("a\0b", 3) })
    {
        auto options = nlohmann::json::parse(R"({"state":"x","questions":{"q":{"type":"noul"}}})");
        options["cache_salt"] = salt;
        cfg.llm.api_options = options.dump();
        EXPECT_THROW(hermit::llm::CreateVllmSystemOne(cfg, unused_executor), hermit::CommandLineException);
    }
    for (const std::string options : { R"({"model":"m","questions":{"q":{"type":"noul"}}})",
        R"({"model":"m","state":"x","questions":[]})",
        R"({"model":"m","state":"x","joint":"yes","questions":{"q":{"type":"noul"}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"choice","criteria":{}}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"score","criteria":["only"]}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"noul","criteria":{"maybe":"bad"}}}})",
        R"({"state":"x","questions":{"q":{"type":"noul"}},"images":[1]})",
        R"({"state":"x","questions":{"q":{"type":"noul","unknown":1}}})",
        R"({"state":"x","questions":{"q":{"type":"noul"}},"unknown":1})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmSystemOne(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    {
        nlohmann::json options{ { "state", "x" }, { "questions", nlohmann::json::object() },
            { "images", nullptr }, { "cache_salt", nullptr }, { "priority", 1 }, { "request_id", "test" } };
        for (int i = 0; i < 100; ++i) options["questions"][std::to_string(i)] = { { "type", "noul" } };
        cfg.llm.api_options = options.dump();
        const hermit::public_api::HttpExecutor accepted{ [](const hermit::public_api::HttpRequestData& request)
        {
            const auto sent = nlohmann::json::parse(request.body);
            EXPECT_FALSE(sent.contains("model"));
            EXPECT_EQ(sent.at("questions").size(), 100U);
            auto answers = nlohmann::json::object();
            auto diagnostics = nlohmann::json::object();
            for (int i = 0; i < 100; ++i)
            {
                answers[std::to_string(i)] = { { "type", "noul" }, { "noul", 1 }, { "probabilities", { { "yes", 1 }, { "no", 0 } } }, { "confidence", 1 } };
                diagnostics[std::to_string(i)] = { { "label_mass", 1 }, { "argmax_is_label", true } };
            }
            return hermit::public_api::HttpResponseData{ 200, nlohmann::json{ { "id", "d" }, { "object", "structured_decision" },
                { "created", 1 }, { "model", "m" }, { "answers", answers }, { "diagnostics", diagnostics },
                { "usage", { { "input_tokens", 1 }, { "output_tokens", 0 } } } }.dump() };
        } };
        EXPECT_FALSE(hermit::llm::CreateVllmSystemOne(cfg, accepted).empty());
    }
    cfg.llm.api_options = R"({"state":"x","questions":{"z":{"type":"noul"},"a":{"type":"choice","criteria":{"zebra":null,"apple":null}}}})";
    const hermit::public_api::HttpExecutor ordered{ [](const hermit::public_api::HttpRequestData& request)
    {
        const auto sent = nlohmann::ordered_json::parse(request.body);
        EXPECT_EQ(sent.at("questions").begin().key(), "z");
        EXPECT_EQ(sent.at("questions").at("a").at("criteria").begin().key(), "zebra");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"d","object":"structured_decision","created":1,"model":"m","answers":{"z":{"type":"noul","noul":1,"probabilities":{"yes":1,"no":0},"confidence":1},"a":{"type":"choice","choice":"zebra","probabilities":{"zebra":1,"apple":0},"confidence":1}},"usage":{"input_tokens":1,"output_tokens":0},"diagnostics":{"z":{"label_mass":1,"argmax_is_label":true},"a":{"label_mass":1,"argmax_is_label":true}}})" };
    } };
    EXPECT_FALSE(hermit::llm::CreateVllmSystemOne(cfg, ordered).empty());
    cfg.llm.api_options = R"({"model":"m","state":"x","questions":{"q":{"type":"noul"}}})";
    for (const std::string joint : { R"({"canvases":[{"questions":["q"],"width":1,"slots":[]}]})",
        R"({"canvases":[{"questions":["unknown"],"width":1,"slots":[0]}]})", R"({"canvases":false})" })
    {
        const hermit::public_api::HttpExecutor malformed{ [&joint](const auto&)
        {
            auto result = nlohmann::json::parse(R"({"id":"d","object":"structured_decision","created":1,"model":"m","answers":{"q":{"type":"noul","noul":1,"probabilities":{"yes":1,"no":0},"confidence":1}},"usage":{"input_tokens":1,"output_tokens":0},"diagnostics":{"q":{"label_mass":1,"argmax_is_label":true}}})");
            result["joint"] = nlohmann::json::parse(joint);
            return hermit::public_api::HttpResponseData{ 200, result.dump() };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmSystemOne(cfg, malformed), hermit::CommandLineException);
    }
    const hermit::public_api::HttpExecutor missing_answer_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":{}})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmSystemOne(cfg, missing_answer_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_vllm_batched_chat_and_checks_choice_count)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-batch-model";
    cfg.llm.api_options = R"({"model":"test-model","messages":[[{"role":"user","content":"one"}],[{"role":"user","content":"two"}]],"max_tokens":12})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions/batch");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "cli-batch-model");
        EXPECT_EQ(body.at("messages").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"choices":[{"index":0,"message":{"role":"assistant","content":"first"}},{"index":1,"message":{"role":"assistant","content":"second"}}]})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmBatchChat(cfg, executor).find("second"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_batch_chat_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid batch chat must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[]})" };
    } };
    for (const std::string options : { "[]", R"({"messages":[[{"role":"user","content":"x"}]]})",
        R"({"model":"m","messages":[]})", R"({"model":"m","messages":[[]]})",
        R"({"model":"m","messages":[[{"role":"user","content":2}]]})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"stream":true})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"tools":[]})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"use_beam_search":true})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"n":2})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmBatchChat(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","messages":[[{"role":"user","content":"x"}],[{"role":"user","content":"y"}]]})";
    const hermit::public_api::HttpExecutor wrong_count{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0}]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmBatchChat(cfg, wrong_count), hermit::CommandLineException);
    for (const auto* body : {
        R"({"choices":[{"index":0,"message":{"role":"assistant"}},{"index":0,"message":{"role":"assistant"}}]})",
        R"({"choices":[{"index":0,"message":{"role":"assistant"}},{"index":2,"message":{"role":"assistant"}}]})",
        R"({"choices":[{"index":0,"message":{"role":"user"}},{"index":1,"message":{"role":"assistant"}}]})" })
    {
        const hermit::public_api::HttpExecutor invalid{ [body](const auto&)
            { return hermit::public_api::HttpResponseData{ 200, body }; } };
        EXPECT_THROW(hermit::llm::CreateVllmBatchChat(cfg, invalid), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, explains_how_to_enable_vllm_batch_chat_on_rust_frontend)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","messages":[[{"role":"user","content":"x"}]]})";
    const hermit::public_api::HttpExecutor rust_frontend{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 501,
            R"({"error":{"message":"POST /v1/chat/completions/batch is not supported by the Rust frontend yet. Set VLLM_USE_RUST_FRONTEND=0 to use the Python frontend.","type":"NotImplementedError","code":501}})",
            "application/json" };
    } };
    try
    {
        (void)hermit::llm::CreateVllmBatchChat(cfg, rust_frontend);
        FAIL() << "Rust frontend's unsupported route should produce an actionable error";
    }
    catch (const hermit::CommandLineException& error)
    {
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_NE(description->find("VLLM_USE_RUST_FRONTEND=0"), std::string::npos);
        EXPECT_NE(description->find("Python frontend"), std::string::npos);
    }
}

TEST(llm_backend_parameters, sends_vllm_rerank_request_and_validates_results)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-rerank-model";
    cfg.llm.api_options = R"({"model":"BAAI/bge-reranker-base","query":"capital of France","documents":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"top_n":1,"return_documents":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_TRUE(request.target == "/rerank" || request.target == "/v1/rerank" || request.target == "/v2/rerank");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("query"), "capital of France");
        EXPECT_EQ(request_json.at("model"), "cli-rerank-model");
        EXPECT_EQ(request_json.at("documents").size(), 2U);
        EXPECT_EQ(request_json.at("top_n"), 1);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"rerank-1","model":"BAAI/bge-reranker-base","usage":{"total_tokens":20},"results":[{"index":1,"relevance_score":0.99}]})",
            "application/json" };
    } };
    for (const std::string& path : { "/rerank", "/v1/rerank", "/v2/rerank" })
    {
        cfg.llm.api_path = path;
        EXPECT_NE(hermit::llm::CreateVllmRerank(cfg, executor).find("relevance_score"), std::string::npos);
    }

    cfg.llm.model.clear();
    cfg.llm.api_options = R"({"query":"query","documents":["document"]})";
    cfg.llm.api_path.clear();
    const hermit::public_api::HttpExecutor with_document{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"results":[{"index":0,"document":{"text":"document"},"relevance_score":0.9}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmRerank(cfg, with_document));
}

TEST(llm_backend_parameters, rejects_invalid_vllm_rerank_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid rerank request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[]})" };
    } };
    for (const std::string options : { "[]", R"({"documents":["x"]})", R"({"query":"x"})",
        R"({"query":null,"documents":["x"]})", R"({"query":"x","documents":5})",
        R"({"query":"x","documents":["x"],"top_n":-1})",
        R"({"query":"x","documents":["x"],"return_documents":"false"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmRerank(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"query":"x","documents":["x"]})";
    cfg.llm.api_path = "/unsupported/rerank";
    EXPECT_THROW(hermit::llm::CreateVllmRerank(cfg, unused_executor), hermit::CommandLineException);
    cfg.llm.api_path.clear();
    for (const std::string body : { "[]", R"({"results":{}})",
        R"({"results":[{"index":-1,"relevance_score":0.2}]})",
        R"({"results":[{"index":1,"relevance_score":0.2}]})",
        R"({"results":[{"index":0,"relevance_score":0.2},{"index":0,"relevance_score":0.1}]})",
        R"({"results":[{"index":0,"relevance_score":"high"}]})",
        R"({"results":[{"index":0,"relevance_score":0.2,"relevance_score":0.5}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmRerank(cfg, invalid_response), hermit::CommandLineException) << body;
    }
}

TEST(llm_backend_parameters, sends_vllm_pooling_request_and_preserves_nested_output)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-pooling-model";
    cfg.llm.api_options = R"({"model":"intfloat/e5-small","input":["first text","second text"],"task":"token_embed"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/pooling");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "cli-pooling-model");
        EXPECT_EQ(request_json.at("task"), "token_embed");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"data":[{"index":0,"data":[[0.1,0.2],[0.3,0.4]]},{"index":1,"data":[[0.5,0.6]]}]})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmPooling(cfg, executor).find("[[0.1,0.2],[0.3,0.4]]"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_pooling_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid pooling request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"input":null})", R"({"input":[]})",
        R"({"input":"x","model":3})", R"({"input":"x","task":false})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmPooling(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"input":"x"})";
    for (const std::string response_body : { "[]", R"({"data":{}})",
        R"({"data":[{"index":0}]})", R"({"data":[{"index":-1,"data":[0.1]}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmPooling(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, validates_vllm_pooling_result_indices_and_input_count)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"input":["first","second"]})";
    for (const std::string response_body : {
        R"({"data":[]})", R"({"data":[{"index":0,"data":[1]}]})",
        R"({"data":[{"index":0,"data":[1]},{"index":0,"data":[2]}]})",
        R"({"data":[{"index":0,"data":[1]},{"index":2,"data":[2]}]})" })
    {
        const hermit::public_api::HttpExecutor executor{ [response_body](const auto&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmPooling(cfg, executor), hermit::CommandLineException) << response_body;
    }
    cfg.llm.api_options = R"({"input":[1,2,3]})";
    const hermit::public_api::HttpExecutor executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"index":0,"data":[1]}]})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmPooling(cfg, executor));
}

TEST(llm_backend_parameters, distinguishes_vllm_task_response_failures_from_input_errors)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"input":"hello"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    try
    {
        hermit::llm::CreateVllmPooling(cfg, invalid_response);
        FAIL() << "Expected invalid backend response";
    }
    catch (const hermit::CommandLineException& error)
    {
        const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
        ASSERT_NE(origin, nullptr);
        EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
    }
    cfg.llm.api_options = "{}";
    try
    {
        hermit::llm::CreateVllmPooling(cfg, invalid_response);
        FAIL() << "Expected invalid input";
    }
    catch (const hermit::CommandLineException& error)
    {
        EXPECT_EQ(boost::get_error_info<hermit::error_info::Origin>(error), nullptr);
    }
}

TEST(llm_backend_parameters, sends_vllm_classification_request_and_validates_probabilities)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-classify-model";
    cfg.llm.api_options = R"({"model":"jason9693/Qwen2.5-1.5B-apeach","input":["loved it","hated it"],"user":"review-import","truncate_prompt_tokens":-1})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/classify");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "cli-classify-model");
        EXPECT_EQ(request_json.at("input").size(), 2U);
        EXPECT_EQ(request_json.at("user"), "review-import");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"classify-1","object":"list","model":"jason9693/Qwen2.5-1.5B-apeach","data":[{"index":0,"label":"Default","probs":[0.2,0.8],"num_classes":2},{"index":1,"label":"Spoiled","probs":[0.9,0.1],"num_classes":2}],"usage":{"total_tokens":12}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmClassify(cfg, executor).find("Spoiled"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_classification_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid classification request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"input":null})", R"({"input":[]})",
        R"({"input":5})", R"({"input":"x","model":false})", R"({"input":"x","user":3})",
        R"({"input":"x","truncate_prompt_tokens":-2})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmClassify(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"input":"x"})";
    for (const std::string response_body : { "[]", R"({"data":{}})",
        R"({"data":[{"index":0,"label":"a","probs":[0.5]}]})",
        R"({"data":[{"index":-1,"label":"a","probs":[0.5],"num_classes":1}]})",
        R"({"data":[{"index":1,"label":"a","probs":[0.5],"num_classes":1}]})",
        R"({"data":[]})",
        R"({"data":[{"index":0,"label":1,"probs":[0.5],"num_classes":1}]})",
        R"({"data":[{"index":0,"label":"a","probs":["high"],"num_classes":1}]})",
        R"({"data":[{"index":0,"label":"a","probs":[0.5],"num_classes":2}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmClassify(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
    cfg.llm.api_options = R"({"input":[1,2,3]})";
    const hermit::public_api::HttpExecutor token_input{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200,
            R"({"data":[{"index":0,"label":null,"probs":[1],"num_classes":1}]})" }; } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmClassify(cfg, token_input));
    cfg.llm.api_options = R"({"input":[[1,2],[3,4]]})";
    const hermit::public_api::HttpExecutor duplicate{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200,
            R"({"data":[{"index":0,"label":null,"probs":[1],"num_classes":1},{"index":0,"label":null,"probs":[1],"num_classes":1}]})" }; } };
    EXPECT_THROW(hermit::llm::CreateVllmClassify(cfg, duplicate), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_vllm_score_to_both_aliases_and_validates_scores)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-score-model";
    cfg.llm.api_options = R"({"model":"BAAI/bge-reranker-v2-m3","queries":"capital of France","documents":["Brasilia","Paris"],"max_tokens_per_doc":128})";
    for (const std::string target : { "/score", "/v1/score" })
    {
        cfg.llm.api_path = target;
        const hermit::public_api::HttpExecutor executor{ [target](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, target);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
            EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
            const nlohmann::json request_json = nlohmann::json::parse(request.body);
            EXPECT_EQ(request_json.at("model"), "cli-score-model");
            EXPECT_EQ(request_json.at("queries"), "capital of France");
            EXPECT_EQ(request_json.at("documents").size(), 2U);
            return hermit::public_api::HttpResponseData{ 200,
                R"({"id":"score-1","object":"list","model":"BAAI/bge-reranker-v2-m3","data":[{"index":0,"object":"score","score":0.1},{"index":1,"object":"score","score":0.9}],"usage":{}})",
                "application/json" };
        } };
        EXPECT_NE(hermit::llm::CreateVllmScore(cfg, executor).find("0.9"), std::string::npos);
    }
}

TEST(llm_backend_parameters, rejects_invalid_vllm_score_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid score request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"queries":null,"documents":"x"})",
        R"({"queries":"x","documents":[]})", R"({"queries":"x","documents":"d","truncate_prompt_tokens":-2})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmScore(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"queries":"x","documents":["d"]})";
    for (const std::string response_body : { "[]", R"({"data":{}})",
        R"({"data":[{"index":-1,"object":"score","score":0.5}]})",
        R"({"data":[{"index":1,"object":"score","score":0.5}]})",
        R"({"data":[{"index":0,"object":"other","score":0.5}]})",
        R"({"data":[{"index":0,"object":"score","score":"high"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmScore(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
    cfg.llm.api_options = R"({"queries":"q","documents":["a","b"]})";
    const hermit::public_api::HttpExecutor duplicate{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200,
            R"({"data":[{"index":0,"object":"score","score":0.5},{"index":0,"object":"score","score":0.2}]})" }; } };
    EXPECT_THROW(hermit::llm::CreateVllmScore(cfg, duplicate), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_vllm_generative_score_and_validates_results)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-generative-score-model";
    cfg.llm.api_options = R"({"model":"Qwen/Qwen3-0.6B","query":"capital of France?","items":["Paris","London"],"label_token_ids":[9454,2753],"item_first":false,"apply_softmax":true})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/generative_scoring");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "cli-generative-score-model");
        EXPECT_EQ(request_json.at("label_token_ids").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"generative-scoring-1","object":"list","model":"Qwen/Qwen3-0.6B","data":[{"index":0,"object":"score","score":0.95},{"index":1,"object":"score","score":0.08}],"usage":{"total_tokens":8}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmGenerativeScore(cfg, executor).find("0.95"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_generative_score_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid generative score request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"query":"q","items":[],"label_token_ids":[1]})",
        R"({"query":"q","items":["x"],"label_token_ids":[]})",
        R"({"query":"q","items":["x"],"label_token_ids":[-1]})",
        R"({"query":"q","items":["x"],"label_token_ids":[1],"apply_softmax":"yes"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmGenerativeScore(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"query":"q","items":["x"],"label_token_ids":[1]})";
    for (const std::string response_body : { "[]", R"({"data":[]})", R"({"data":[{"index":-1,"object":"score","score":0.5}]})",
        R"({"data":[{"index":1,"object":"score","score":0.5}]})",
        R"({"data":[{"index":0,"object":"other","score":0.5}]})", R"({"data":[{"index":0,"object":"score","score":"high"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmGenerativeScore(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, renders_vllm_chat_and_completion_requests_with_token_ids)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-render";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "render-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "override-model";
    cfg.llm.api_path = "/v1/chat/completions/render";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"max_tokens":8})";
    const hermit::public_api::HttpExecutor chat_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/chat/completions/render");
        EXPECT_EQ(request.options.authorization, "Bearer render-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"token_ids":[1,2,3],"sampling_params":{"max_tokens":8},"features":{"mm_hashes":{},"kwargs_data":{}}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, chat_executor).find("features"), std::string::npos);

    cfg.llm.api_path = "/v1/messages/render";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"max_tokens":8})";
    const hermit::public_api::HttpExecutor messages_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/messages/render");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"token_ids":[7,8],"parse_context":{"messages":[]},"sampling_params":{"max_tokens":8}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, messages_executor).find("parse_context"), std::string::npos);

    cfg.llm.api_path = "/v1/completions/render";
    cfg.llm.api_options = R"({"model":"m","prompt":["one","two"]})";
    const hermit::public_api::HttpExecutor completion_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/completions/render");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"token_ids":[4]},{"token_ids":[5,6]}])" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, completion_executor).find("token_ids"), std::string::npos);

    cfg.llm.api_path = "/cohere/v2/chat/render";
    cfg.backend_connection.api_key = "cohere-render-token";
    cfg.llm.api_options = R"({"model":"command-a","messages":[{"role":"user","content":[{"type":"text","text":"hello"}]}]})";
    const hermit::public_api::HttpExecutor cohere_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/cohere/v2/chat/render");
        EXPECT_EQ(request.options.authorization, "Bearer cohere-render-token");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"token_ids":[12,13],"sampling_params":{},"features":{"kwargs_data":{}}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, cohere_executor).find("token_ids"), std::string::npos);
}

TEST(llm_backend_parameters, derenders_vllm_token_responses_and_validates_context)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-render";
    cfg.backend_connection.port = "8000";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.api_path = "/v1/chat/completions/derender";
    cfg.llm.api_options = R"({"generate_response":{"outputs":[{"token_ids":[10,11],"finish_reason":"stop"}],"output_mode":"tokens"},"prompt_tokens":3,"prompt_token_ids":[1,2,3],"chat_request":{"messages":[{"role":"user","content":"hello"}]}})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/chat/completions/derender");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0,"message":{"role":"assistant","content":"hello"}}]})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmDerender(cfg, executor).find("assistant"), std::string::npos);
    cfg.llm.api_options = R"({"generate_response":{"choices":[{"index":0,"token_ids":[10],"finish_reason":"stop"}],"output_mode":"tokens"},"chat_request":{"messages":[{"role":"user","content":"hello"}]}})";
    EXPECT_NO_THROW(hermit::llm::CreateVllmDerender(cfg, executor));

    cfg.llm.api_path = "/v1/completions/derender";
    cfg.llm.api_options = R"({"generate_responses":[{"outputs":[{"token_ids":[10]}],"output_mode":"tokens"}],"prompt_tokens":[1],"prompt_token_ids":[[1,2]],"completion_request":{"prompt":"hello"}})";
    const hermit::public_api::HttpExecutor completion_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/completions/derender");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0,"text":"hello"}]})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmDerender(cfg, completion_executor));
}

TEST(llm_backend_parameters, rejects_invalid_vllm_render_or_derender_contracts)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid renderer request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"token_ids":[1]})" };
    } };
    cfg.llm.api_path = "/v1/chat/completions/render";
    for (const std::string options : { "[]", "{}", R"({"messages":[]})", R"({"messages":[{"role":"user"}],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_path = "/v1/messages/render";
    for (const std::string options : { "{}", R"({"messages":[]})", R"({"messages":[{"content":"missing role"}]})",
        R"({"messages":[{"role":"user"}],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"messages":[{"role":"user","content":"hi"}]})";
    for (const std::string response_body : { "[]", R"({"token_ids":[]})", R"({"token_ids":[-1]})",
        R"([{"token_ids":[1]},{}])", R"({"token_ids":[1],"token_ids":[2]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }

    cfg.llm.api_path = "/v1/chat/completions/derender";
    for (const std::string options : { "{}", R"({"generate_response":{"outputs":[],"output_mode":"text"}})",
        R"({"generate_response":{"outputs":[{"token_ids":[-1]}]}})",
        R"({"generate_response":{"outputs":[{"token_ids":[1]}]},"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmDerender(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"generate_response":{"outputs":[{"token_ids":[1]}]}})";
    for (const std::string response_body : { R"({"choices":[]})", R"({"choices":[{"index":-1,"message":{"role":"assistant"}}]})",
        R"({"choices":[{"index":0,"message":null}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmDerender(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, sends_vllm_token_generation_and_validates_token_id_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.api_options = R"({"token_ids":[151644,872,198],"sampling_params":{"max_tokens":16,"temperature":0.2},"output_mode":"tokens"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/inference/v1/generate");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("token_ids"), (nlohmann::json{ 151644, 872, 198 }));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"request_id":"req-1","output_mode":"tokens","choices":[{"index":0,"token_ids":[42,43],"finish_reason":"length","stop_reason":null}],"usage":{"completion_tokens":2}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmTokenGeneration(cfg, executor).find("token_ids"), std::string::npos);

    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{"max_tokens":4},"output_mode":"text"})";
    const hermit::public_api::HttpExecutor text_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"output_mode":"text","choices":[{"index":0,"token_ids":[42],"text":"hello","finish_reason":"stop"}]})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, text_executor));

    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{"max_tokens":4},"output_mode":"derender","parse_context":{"tools":[]}})";
    const hermit::public_api::HttpExecutor derender_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("parse_context"), (nlohmann::json{ { "tools", nlohmann::json::array() } }));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"assistant","content":"hello","reasoning":"reasoned","tool_calls":[]},"finish_reason":"stop"}]})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmTokenGeneration(cfg, derender_executor).find("reasoning"), std::string::npos);
    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{},"output_mode":"derender","parse_context":{"include_reasoning":false}})";
    const hermit::public_api::HttpExecutor hidden_tokens{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"output_mode":"derender","choices":[{"index":0,"token_ids":null,"message":{"role":"assistant","content":"hello","reasoning":null}}]})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, hidden_tokens));
    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{},"output_mode":"derender"})";
    EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, hidden_tokens), hermit::CommandLineException);
    for (const std::string response_body : {
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42]}]})",
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"user","content":"hello"}}]})",
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"assistant","content":false}}]})",
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"assistant","reasoning":[]}}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"output_mode":"text"})";
    const hermit::public_api::HttpExecutor missing_text{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0,"token_ids":[2]}]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, missing_text), hermit::CommandLineException);
    for (const std::string options : { R"({"token_ids":[],"sampling_params":{}})",
        R"({"token_ids":[-1],"sampling_params":{}})", R"({"token_ids":[1],"sampling_params":[],"stream":true})",
        R"({"token_ids":[1],"sampling_params":{},"cache_salt":"invalid/salt"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{}})";
    for (const std::string response_body : { R"({"choices":[]})",
        R"({"choices":[{"index":0,"token_ids":[-1]}]})",
        R"({"output_mode":"text","choices":[{"index":0,"token_ids":[]}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, streams_vllm_token_generation_sse_and_preserves_chunks)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{"max_tokens":2},"output_mode":"tokens","stream":true})";
    const std::string first{ "data: {\"output_mode\":\"tokens\",\"choices\":[{\"index\":0,\"token_ids\":[42],\"finish_reason\":null}]}\r\n\r\n" };
    const std::string usage{ "data: {\"output_mode\":\"tokens\",\"choices\":[],\"usage\":{\"completion_tokens\":2}}\r\n\r\n" };
    const std::string final{ "data: {\"output_mode\":\"tokens\",\"choices\":[{\"index\":0,\"token_ids\":[43],\"finish_reason\":\"length\"}]}\r\n\r\n" };
    const std::string done{ "data: [DONE]\r\n\r\n" };
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming token generation must use the streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& validator)
    {
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/inference/v1/generate");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        const std::string chunks{ first + usage + final + done };
        EXPECT_TRUE(validator(std::string_view{ chunks }.substr(0, 41)));
        EXPECT_TRUE(validator(std::string_view{ chunks }.substr(41)));
        return hermit::public_api::HttpStreamResponseData{ 200, "Text/Event-Stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler output_handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateVllmTokenGeneration(cfg, unused_executor, stream_executor, output_handler).empty());
    EXPECT_EQ(received, first + usage + final + done);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_token_generation_stream_contracts)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming token generation must not use the non-streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamHandler output_handler{ [](std::string_view) { return true; } };
    for (const std::pair<std::string, std::string> response : {
        std::pair{ std::string{ "text/event-stream" }, std::string{ "data: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"choices\":[{\"index\":0,\"token_ids\":[-1]}]}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "application/json" }, std::string{
            "data: {\"choices\":[{\"index\":0,\"token_ids\":[1]}]}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"choices\":[{\"index\":0,\"token_ids\":[1]}]}\n\n" } } })
    {
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&response](
            const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& validator)
        {
            EXPECT_TRUE(validator(response.second));
            return hermit::public_api::HttpStreamResponseData{ 200, response.first };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, unused_executor, stream_executor, output_handler),
            hermit::CommandLineException);
    }
    const hermit::public_api::HttpExecutor valid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0,"token_ids":[2]}]})" };
    } };
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{}})";
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, valid_executor, {}, output_handler));
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"stream":false})";
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, valid_executor, {}, output_handler));
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"stream":"yes"})";
    EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, valid_executor, {}, output_handler),
        hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_vllm_token_generation_text_and_derender_modes)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming token generation must use the streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::pair<std::string, std::string> mode : {
        std::pair{ std::string{ "text" }, std::string{
            R"({"output_mode":"text","choices":[{"index":0,"token_ids":[2],"text":"hi","finish_reason":"stop"}]})" } },
        std::pair{ std::string{ "derender" }, std::string{
            R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[2],"delta":{"role":"assistant","content":"hi","reasoning":"think","tool_calls":[]},"finish_reason":null}]})" } } })
    {
        cfg.llm.api_options = "{\"token_ids\":[1],\"sampling_params\":{},\"output_mode\":\""
            + mode.first + "\",\"stream\":true}";
        const std::string stream{ "data: " + mode.second + "\n\ndata: [DONE]\n\n" };
        std::string received;
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&stream](
            const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& validator)
        {
            EXPECT_TRUE(validator(stream));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler output_handler{ [&received](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        EXPECT_TRUE(hermit::llm::CreateVllmTokenGeneration(cfg, unused_executor, stream_executor, output_handler).empty());
        EXPECT_EQ(received, stream);
    }
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"output_mode":"derender","parse_context":{"include_reasoning":false},"stream":true})";
    const hermit::public_api::HttpStreamExecutor hidden_stream{ [](
        const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& validator)
    {
        EXPECT_TRUE(validator("data: {\"output_mode\":\"derender\",\"choices\":[{\"index\":0,\"token_ids\":null,\"delta\":{\"content\":\"hi\"}}]}\n\ndata: [DONE]\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler discard{ [](std::string_view) { return true; } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, unused_executor, hidden_stream, discard));
}

TEST(llm_backend_parameters, sends_vllm_cohere_embed_and_validates_each_embedding_type)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "override-embed-model";
    cfg.llm.api_options = R"({"model":"Snowflake/snowflake-arctic-embed-m-v1.5","input_type":"query","texts":["hello","world"],"embedding_types":["float","binary"],"truncate":"END","output_dimension":2})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v2/embed");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "override-embed-model");
        EXPECT_EQ(request_json.at("input_type"), "query");
        EXPECT_EQ(request_json.at("embedding_types").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"embd-1","embeddings":{"float":[[0.1,0.2],[0.3,0.4]],"binary":[[42,-117],[7,2]]},"texts":["hello","world"],"meta":{"api_version":{"version":"2"},"billed_units":{"input_tokens":4}}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmCohereEmbed(cfg, executor).find("embd-1"), std::string::npos);

    cfg.llm.api_options = R"({"model":"multimodal-model","inputs":[{"content":[{"type":"text","text":"cat"},{"type":"image_url","image_url":{"url":"data:image/png;base64,AA=="}}]}],"embedding_types":["base64"]})";
    const hermit::public_api::HttpExecutor multimodal_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "override-embed-model");
        EXPECT_TRUE(request_json.at("inputs").at(0).contains("content"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"embd-2","embeddings":{"base64":["AAAAAA=="]},"meta":{}})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmCohereEmbed(cfg, multimodal_executor));
}

TEST(llm_backend_parameters, sends_vllm_cohere_chat_and_validates_response_envelope)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    cfg.llm.model = "override-model";
    cfg.http_headers = R"({"x-client-name":"Hermit"})";
    cfg.llm.api_options = R"({"model":"command-a","messages":[{"role":"user","content":[{"type":"text","text":"hello"}]}],"documents":["reference"],"stream":false})";
    const std::string response_body{ R"({"id":"chat-1","finish_reason":"COMPLETE","message":{"role":"assistant","content":[{"type":"text","text":"hello"}]},"usage":{"billed_units":{"input_tokens":1,"output_tokens":1}},"logprobs":[]})" };
    std::string expected_model{ "override-model" };
    const hermit::public_api::HttpExecutor executor{ [&response_body, &expected_model](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/cohere/v2/chat");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.count("x-client-name"), 1U);
        EXPECT_EQ(request.headers.at("x-client-name"), "Hermit");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), expected_model);
        EXPECT_TRUE(sent.at("messages").is_array());
        EXPECT_EQ(sent.at("documents").size(), 1U);
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateVllmCohereChat(cfg, executor), response_body);
    cfg.llm.model.clear();
    expected_model = "command-a";
    EXPECT_EQ(hermit::llm::CreateVllmCohereChat(cfg, executor), response_body);

    for (const std::string options : { "[]", "{}", R"({"model":"m","messages":[]})",
        R"({"model":"m","messages":[{}],"stream":true})", R"({"model":"m","messages":[{}],"stream":"true"})",
        R"({"model":"m","messages":[{"role":"unknown"}]})",
        R"({"model":"m","messages":[{"role":"user"}],"max_tokens":-1})",
        R"({"model":"m","messages":[{"role":"user"}],"temperature":"warm"})",
        R"({"model":"m","messages":[{"role":"user"}],"stop_sequences":[1]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmCohereChat(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hi"}]})";
    for (const std::string response : { "[]", R"({"finish_reason":"COMPLETE","message":{}})",
        R"({"id":"chat-1","finish_reason":"COMPLETE","message":[],"usage":{}})",
        R"({"id":"chat-1","finish_reason":"COMPLETE","message":{},"logprobs":{}})",
        R"({"id":"chat-1","finish_reason":"COMPLETE","message":{"role":"user","role":"assistant"}})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmCohereChat(cfg, invalid_response), hermit::CommandLineException) << response;
    }
}

TEST(llm_backend_parameters, streams_vllm_cohere_chat_events_and_validates_lifecycle)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    cfg.llm.model = "override-model";
    cfg.http_headers = R"({"x-client-name":"Hermit"})";
    cfg.llm.api_options = R"({"model":"chat-model","messages":[{"role":"user","content":"hello"}],"stream":true})";
    const std::string body{
        "data: {\"type\":\"message-start\",\"id\":\"chat-1\"}\n\n"
        "data: {\"type\":\"content-start\",\"index\":0}\n\n"
        "data: {\"type\":\"content-delta\",\"index\":0,\"delta\":{\"message\":{\"content\":{\"text\":\"hello\"}}}}\n\n"
        "data: {\"type\":\"content-end\",\"index\":0}\n\n"
        "data: {\"type\":\"message-end\",\"delta\":{\"finish_reason\":\"COMPLETE\"}}\n\n" };
    std::string forwarded;
    const hermit::public_api::HttpStreamExecutor executor{ [&body, &forwarded](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/cohere/v2/chat");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.count("x-client-name"), 1U);
        EXPECT_EQ(request.headers.at("x-client-name"), "Hermit");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        for (std::size_t offset = 0; offset < body.size();)
        {
            const std::size_t size = std::min<std::size_t>(13, body.size() - offset);
            const std::string_view chunk{ body.data() + offset, size };
            EXPECT_TRUE(handler(chunk));
            forwarded.append(chunk);
            offset += size;
        }
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    EXPECT_TRUE(hermit::llm::StreamVllmCohereChat(cfg, executor, [](std::string_view) { return true; }).empty());
    EXPECT_EQ(forwarded, body);
    const hermit::public_api::HttpStreamExecutor terminated_executor{ [&body](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        handler(body);
        handler("data: [DONE]\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_TRUE(hermit::llm::StreamVllmCohereChat(cfg, terminated_executor, [](std::string_view) { return true; }).empty());
    const hermit::public_api::HttpStreamExecutor trailing_executor{ [&body](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        handler(body + "data: [DONE]\n\ndata: [DONE]\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamVllmCohereChat(cfg, trailing_executor, [](std::string_view) { return true; }),
        hermit::CommandLineException);

    cfg.llm.api_options = "[]";
    const hermit::public_api::HttpStreamExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        ADD_FAILURE() << "non-object Cohere streaming request must fail before transport";
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamVllmCohereChat(cfg, unused_executor, [](std::string_view) { return true; }),
        hermit::CommandLineException);

    for (const std::string invalid_body : {
        "data: {\"type\":\"content-delta\"}\n\n",
        "data: {\"type\":\"message-start\",\"id\":\"chat-1\"}\n\n",
        "data: {\"type\":\"unknown\"}\n\n" })
    {
        const hermit::public_api::HttpStreamExecutor invalid_executor{ [invalid_body](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            handler(invalid_body);
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        EXPECT_THROW(hermit::llm::StreamVllmCohereChat(cfg, invalid_executor, [](std::string_view) { return true; }),
            hermit::CommandLineException) << invalid_body;
    }
    const hermit::public_api::HttpStreamExecutor wrong_media_type{ [&body](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        handler(body);
        return hermit::public_api::HttpStreamResponseData{ 200, "application/json" };
    } };
    EXPECT_THROW(hermit::llm::StreamVllmCohereChat(cfg, wrong_media_type, [](std::string_view) { return true; }),
        hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_cohere_embed_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Cohere embed request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"x","embeddings":{},"meta":{}})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"texts":["x"]})",
        R"({"model":"m","texts":[]})", R"({"model":"m","texts":["x"],"images":["data:image/png;base64,AA=="]})",
        R"({"model":"m","texts":[3]})", R"({"model":"m","texts":["x"],"embedding_types":["int8"]})",
        R"({"model":"m","inputs":["not-an-object"]})", R"({"model":"m","images":["data:image/png;base64,AA=="],"truncate":"middle"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmCohereEmbed(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","texts":["x"],"embedding_types":["float"]})";
    for (const std::string response_body : { "[]", R"({"embeddings":{},"meta":{}})",
        R"({"id":"x","embeddings":{"float":[]},"meta":{}})",
        R"({"id":"x","embeddings":{"float":[["bad"]]},"meta":{}})",
        R"({"id":"x","embeddings":{"float":[[0.1]]}})",
        R"({"id":"x","embeddings":{"float":[],"float":[[0.1]]},"meta":{},"texts":["x"]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmCohereEmbed(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

