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

TEST(llm_backend_parameters, lists_vllm_models_and_validates_openai_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.models_target = "/v1/models";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"models"})";
    const std::string body{ R"({"object":"list","data":[{"id":"model-a","object":"model","owned_by":"vllm"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "vllm-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "models");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), body);

    cfg.llm.models_target = "/v1/models?filter=ready";
    const hermit::public_api::HttpExecutor query_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/models?filter=ready");
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, query_executor), body);

    for (const std::string& invalid_body : std::vector<std::string>{ "{}", R"({"object":"model","data":[]})",
        R"({"object":"list","data":{}})", R"({"object":"list","data":[{}]})",
        R"({"object":"list","data":[{"id":42}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException) << invalid_body;
    }

    cfg.llm.models_target = "/custom/models";
    const std::string custom_body{ "backend-specific response" };
    const hermit::public_api::HttpExecutor custom_executor{ [&custom_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/custom/models");
        return hermit::public_api::HttpResponseData{ 200, custom_body, "text/plain", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, custom_executor), custom_body);
}

TEST(llm_backend_parameters, validates_vllm_openai_completion_and_chat_sse_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    struct StreamCase
    {
        std::string path;
        std::string request_body;
        std::vector<std::string> chunks;
    };
    const std::vector<StreamCase> routes{
        { "/v1/completions",
            R"({"model":"m","prompt":"hello","stream":true,"stream_options":{"include_usage":true,"continuous_usage_stats":true}})",
            { "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1,\"total_tokens\":3}}\r",
                "\n\r\ndata: {\"choices\":[{\"index\":0,\"text\":\"!\",\"finish_reason\":\"stop\"}],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":2,\"total_tokens\":4}}\n\ndata: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":2,\"total_tokens\":4}}\n\ndata: [DONE]\n\n" } },
        { "/v1/chat/completions",
            R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":true,"stream_options":{"include_usage":true}})",
            { "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"world\"},\"finish_reason\":null}]}\n\ndata: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\ndata: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1,\"total_tokens\":3}}\n\ndata: [DONE]\n\n" } }
    };
    for (const StreamCase& route : routes)
    {
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        std::string received;
        const hermit::public_api::HttpStreamExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            for (const std::string& chunk : route.chunks) EXPECT_TRUE(stream_handler(chunk));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
        std::string expected;
        for (const std::string& chunk : route.chunks) expected += chunk;
        EXPECT_EQ(response.content_type, "text/event-stream; charset=utf-8");
        EXPECT_EQ(received, expected);
    }

    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_options = R"({"prompt":"hello","stream":true,"stream_options":{"include_usage":true}})";
    const hermit::public_api::HttpStreamHandler unused_handler{ [](std::string_view) { return true; } };
    const auto expect_invalid_stream = [&cfg, &unused_handler](const std::vector<std::string>& chunks,
        std::string_view content_type = "text/event-stream")
    {
        const hermit::public_api::HttpStreamExecutor executor{ [&chunks, content_type](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
            return hermit::public_api::HttpStreamResponseData{ 200, std::string{ content_type } };
        } };
        EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, unused_handler), hermit::CommandLineException);
    };
    expect_invalid_stream({ "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
        "data: [DONE]\n\n" });
    expect_invalid_stream({ "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":null}]}\n\n",
        "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1,\"total_tokens\":4}}\n\n",
        "data: [DONE]\n\n" });
    expect_invalid_stream({ "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
        "data: [DONE]\n\n" }, "application/json");
    cfg.llm.api_options = R"({"prompt":"hello","stream":false})";
    bool executor_called{};
    const hermit::public_api::HttpStreamExecutor invalid_request_executor{ [&executor_called](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        executor_called = true;
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_request_executor, unused_handler), hermit::CommandLineException);
    EXPECT_FALSE(executor_called);
}

TEST(llm_backend_parameters, tokenizes_and_detokenizes_with_vllm_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "served-model";
    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"add_special_tokens":false,"return_token_strs":true})";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"token-proxy"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor tokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tokenize");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "served-model");
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_FALSE(body.at("add_special_tokens").get<bool>());
        EXPECT_TRUE(body.at("return_token_strs").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"count":2,"max_model_len":4096,"tokens":[1,2],"token_strs":["hello"," world"]})", "application/json" };
    } };
    EXPECT_NE(hermit::llm::Tokenize(cfg, tokenize_executor).find("token_strs"), std::string::npos);

    cfg.llm.prompt.clear();
    cfg.llm.tokenize_options = R"({"messages":[{"role":"system","content":"Be concise."},{"role":"user","content":[{"type":"text","text":"Hello"}]}],"add_generation_prompt":false,"chat_template_kwargs":{"enable_thinking":false},"return_token_strs":true})";
    const hermit::public_api::HttpExecutor chat_tokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "served-model");
        EXPECT_FALSE(body.contains("prompt"));
        EXPECT_EQ(body.at("messages").size(), 2);
        EXPECT_EQ(body.at("messages").at(1).at("content").at(0).at("text"), "Hello");
        EXPECT_FALSE(body.at("add_generation_prompt").get<bool>());
        EXPECT_FALSE(body.at("chat_template_kwargs").at("enable_thinking").get<bool>());
        EXPECT_TRUE(body.at("return_token_strs").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"count":2,"max_model_len":4096,"tokens":[1,2],"token_strs":["Hello"," world"]})", "application/json" };
    } };
    EXPECT_NE(hermit::llm::Tokenize(cfg, chat_tokenize_executor).find("token_strs"), std::string::npos);

    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"add_special_tokens":false,"return_token_strs":true})";

    for (const std::string& response_body : std::vector<std::string>{
        R"({"count":3,"max_model_len":4096,"tokens":[1,2]})",
        R"({"count":2,"max_model_len":4096,"tokens":[1,-2]})",
        R"({"count":-1,"max_model_len":4096,"tokens":[]})",
        R"({"count":18446744073709551615,"max_model_len":4096,"tokens":[]})",
        R"({"count":0,"max_model_len":-1,"tokens":[]})",
        R"({"count":2,"max_model_len":4096,"tokens":[1,2],"token_strs":["one",3]})",
        R"({"count":1,"count":2,"max_model_len":4096,"tokens":[1,2]})",
        R"({"count":2,"max_model_len":0,"tokens":[1,2]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::Tokenize(cfg, invalid_executor), hermit::CommandLineException) << response_body;
    }
    cfg.llm.tokenize_options = R"({"return_token_strs":"yes"})";
    EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
    cfg.llm.tokenize_options = R"({"prompt":"override"})";
    EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
    cfg.llm.prompt.clear();
    for (const std::string& invalid_messages : std::vector<std::string>{ R"({"messages":[]})", R"({"messages":[{"content":"missing role"}]})" })
    {
        cfg.llm.tokenize_options = invalid_messages;
        EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
    }
    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"add_special_tokens":true,"return_token_strs":true})";

    cfg.llm.token_ids = { 1, 2 };
    const hermit::public_api::HttpExecutor detokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/detokenize");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "served-model");
        EXPECT_EQ(body.at("tokens"), nlohmann::json({ 1, 2 }));
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":"hello world"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Detokenize(cfg, detokenize_executor), R"({"prompt":"hello world"})");

    const hermit::public_api::HttpExecutor malformed_detokenize_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"hello world"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::Detokenize(cfg, malformed_detokenize_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor duplicate_detokenize_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":"discarded","prompt":"hello world"})" };
    } };
    EXPECT_THROW(hermit::llm::Detokenize(cfg, duplicate_detokenize_executor), hermit::CommandLineException);

    cfg.llm.token_ids = { -1 };
    EXPECT_THROW(hermit::llm::Detokenize(cfg, detokenize_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, routes_vllm_sagemaker_and_elastic_ep_operations)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "configured-but-not-used-by-these-routes";
    cfg.llm.api_method = "GET";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;

    cfg.llm.model_action = "ping";
    const hermit::public_api::HttpExecutor ping_get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/ping");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, ping_get_executor).empty());
    cfg.llm.api_method = "POST";
    const hermit::public_api::HttpExecutor ping_post_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/ping");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, ping_post_executor).empty());

    cfg.llm.model_action = "invocations";
    cfg.llm.api_options = R"({"prompt":"hello","max_tokens":12})";
    cfg.http_headers = R"({"X-Amzn-SageMaker-Custom-Attributes":"session-id=session-1"})";
    const hermit::public_api::HttpExecutor invocations_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/invocations");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Amzn-SageMaker-Custom-Attributes"), "session-id=session-1");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json({ { "prompt", "hello" }, { "max_tokens", 12 } }));
        return hermit::public_api::HttpResponseData{ 200, R"({"generated_text":"hello world"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, invocations_executor), R"({"generated_text":"hello world"})");
    cfg.llm.model_action = "run";
    cfg.llm.api_options = R"({"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1})";
    cfg.http_headers = R"({"X-Request-ID":"stage-0"})";
    cfg.backend_connection.api_key = "run-key";
    const hermit::public_api::HttpExecutor run_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/run");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Request-ID"), "stage-0");
        EXPECT_EQ(request.options.authorization.value_or(""), "Bearer run-key");
        EXPECT_EQ(request.body, R"({"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1})");
        return hermit::public_api::HttpResponseData{ 200, R"({"stage_input":{"hidden_states":[0.1,0.2]}})" };
    } };
    const std::string run_response{ hermit::llm::ExecuteVllmServerAction(cfg, run_executor) };
    EXPECT_EQ(run_response, R"({"stage_input":{"hidden_states":[0.1,0.2]}})");
    const hermit::public_api::HttpExecutor malformed_run_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not-json" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, malformed_run_response_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor unused_run_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid /v1/run payloads must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    cfg.llm.api_options = R"({"stage_input":[]})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"stage_input":{},"replica_id":-1})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"stage_input":{},"replica_id":1.5})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), hermit::CommandLineException);
    cfg.llm.api_options.clear();
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), nlohmann::json::exception);
    cfg.backend_connection.api_key.clear();
    cfg.http_headers.clear();
    cfg.llm.model_action = "invocations";
    cfg.llm.api_options = "[]";
    const hermit::public_api::HttpExecutor unused_invocations_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Non-object invocation bodies must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_invocations_executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"prompt":"hello"})";
    cfg.http_headers = R"({"Content-Type":"text/plain"})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_invocations_executor), hermit::CommandLineException);
    cfg.http_headers.clear();

    cfg.llm.model_action = "scale-elastic-ep";
    cfg.vllm.elastic_ep_options = R"({"new_data_parallel_size":4,"drain_timeout":90})";
    const hermit::public_api::HttpExecutor scale_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/scale_elastic_ep");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("new_data_parallel_size"), 4);
        EXPECT_EQ(body.at("drain_timeout"), 90);
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Scaled to 4 data parallel engines"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, scale_executor), R"({"message":"Scaled to 4 data parallel engines"})");
    cfg.vllm.elastic_ep_options = R"({"new_data_parallel_size":4,"drain_timeout":0})";
    const hermit::public_api::HttpExecutor unused_scale_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid elastic EP options must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"ok"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_scale_executor), hermit::CommandLineException);

    cfg.llm.model_action = "is-scaling-elastic-ep";
    const hermit::public_api::HttpExecutor scaling_status_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/is_scaling_elastic_ep");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"is_scaling_elastic_ep":true,"phase":"PREPARING","epoch":3,"error":null,"requested_data_parallel_size":4})" };
    } };
    EXPECT_NE(hermit::llm::ExecuteVllmServerAction(cfg, scaling_status_executor).find("PREPARING"), std::string::npos);
    const hermit::public_api::HttpExecutor invalid_scaling_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"is_scaling_elastic_ep":"true"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_scaling_status_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, explains_how_to_enable_vllm_elastic_ep_on_rust_frontend)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model_action = "scale-elastic-ep";
    cfg.vllm.elastic_ep_options = R"({"new_data_parallel_size":4})";
    const hermit::public_api::HttpExecutor rust_frontend{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 501,
            R"({"error":{"message":"POST /scale_elastic_ep is not supported by the Rust frontend yet. Set VLLM_USE_RUST_FRONTEND=0 to use the Python frontend.","type":"NotImplementedError","code":501}})",
            "application/json" };
    } };
    try
    {
        (void)hermit::llm::ExecuteVllmServerAction(cfg, rust_frontend);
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

TEST(llm_backend_parameters, routes_vllm_weight_checker_actions)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.model_action = "weight-checker";
    const std::string digest(64, 'a');
    const hermit::public_api::HttpExecutor checksum_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/weight_checker");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(nlohmann::json::parse(request.body), (nlohmann::json{ { "action", "checksum" } }));
        return hermit::public_api::HttpResponseData{ 200, nlohmann::json{ { "checksums", { { "tensor", digest } } } }.dump() };
    } };
    cfg.vllm.weight_checker_options = R"({"action":"checksum"})";
    EXPECT_NE(hermit::llm::ExecuteVllmServerAction(cfg, checksum_executor).find(digest), std::string::npos);

    const hermit::public_api::HttpExecutor reset_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/weight_checker");
        EXPECT_EQ(nlohmann::json::parse(request.body), (nlohmann::json{ { "action", "reset" } }));
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"reset"})" };
    } };
    cfg.vllm.weight_checker_options = R"({"action":"reset"})";
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, reset_executor), R"({"status":"reset"})");

    const hermit::public_api::HttpExecutor compare_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("baseline").at("tensor"), digest);
        return hermit::public_api::HttpResponseData{ 200, R"({"match":true,"mismatches":[]})" };
    } };
    cfg.vllm.weight_checker_options = nlohmann::json{ { "action", "compare" },
        { "baseline", { { "tensor", digest } } } }.dump();
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, compare_executor), R"({"match":true,"mismatches":[]})");

    cfg.vllm.weight_checker_options = R"({"action":"compare","baseline":{"tensor":"not-a-sha256"}})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, compare_executor), hermit::CommandLineException);
    cfg.vllm.weight_checker_options = R"({"action":"reset"})";
    const hermit::public_api::HttpExecutor invalid_reset_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"awake"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_reset_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_vllm_kv_event_sources)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model_action = "kv-event-sources";
    const nlohmann::json sources{ { "0", { { "endpoint", "tcp://*:5557" }, { "topic", "events" } } },
        { "1", { { "endpoint", "tcp://*:5558" }, { "topic", "events" } } } };
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/kv_event_sources");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, sources.dump() };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::ExecuteVllmServerAction(cfg, executor)), sources);

    const hermit::public_api::HttpExecutor empty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, empty_executor), "{}");

    for (const std::string response_body : { "[]", R"({"0":"tcp://*:5557"})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, applies_and_gets_vllm_fault_tolerance_status)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"server"})";
    cfg.llm.model_action = "fault-tolerance-apply";
    cfg.llm.api_options = R"({"instruction":"scale_down","params":{"removed_dp_ranks":[2],"abort":true},"request_id":"recovery-1"})";
    const hermit::public_api::HttpExecutor apply_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/fault_tolerance/apply");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "server");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(
            R"({"instruction":"scale_down","params":{"removed_dp_ranks":[2],"abort":true},"request_id":"recovery-1"})"));
        return hermit::public_api::HttpResponseData{ 202,
            R"({"message":"Request accepted; poll status.","request_id":"recovery-1"})" };
    } };
    EXPECT_NO_THROW(hermit::llm::ExecuteVllmServerAction(cfg, apply_executor));

    cfg.llm.api_options = R"({"instruction":"retry","request_id":"recovery-1"})";
    const hermit::public_api::HttpExecutor mismatched_id_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 202, R"({"message":"accepted","request_id":"other"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, mismatched_id_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor invalid_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"accepted","request_id":"recovery-1"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_status_executor), hermit::CommandLineException);
    for (const std::string request_body : { "[]", R"({"instruction":"resume","request_id":"r1"})",
        R"({"instruction":"retry","request_id":"","params":{}})", R"({"instruction":"retry","request_id":"r1","params":{"abort":"true"}})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, apply_executor), hermit::CommandLineException);
    }

    cfg.llm.model_action = "fault-tolerance-status";
    const std::string status_body{ R"({"schema_version":1,"total_engines":2,"engines":[{"id":0,"status":"healthy"},{"id":1,"status":"unhealthy","ft_state":"failed","last_ft_request_id":"recovery-1","ft_error":"worker unavailable"}]})" };
    const hermit::public_api::HttpExecutor status_executor{ [&status_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/fault_tolerance/status");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, status_body };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, status_executor), status_body);
    const hermit::public_api::HttpExecutor invalid_status_body_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"schema_version":1,"total_engines":1,"engines":[{"id":0,"status":true}]})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_status_body_executor), hermit::CommandLineException);
    for (const std::string body : {
        R"({"schema_version":1,"total_engines":2,"engines":[{"id":0,"status":"healthy"}]})",
        R"({"schema_version":1,"total_engines":2,"engines":[{"id":0,"status":"healthy"},{"id":0,"status":"healthy"}]})",
        R"({"schema_version":1,"total_engines":1,"engines":[{"id":-1,"status":"healthy"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid{ [&body](const auto&)
            { return hermit::public_api::HttpResponseData{ 200, body }; } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid), hermit::CommandLineException);
    }
}

