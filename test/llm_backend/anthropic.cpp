#include <algorithm>
#include <chrono>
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

TEST(llm_backend_parameters, sends_textgen_anthropic_messages_with_x_api_key)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "anthropic-token";
    cfg.llm.api_options = R"({"max_tokens":64,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "textgen-host");
        EXPECT_EQ(request.port, "5000");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("x-api-key"), "anthropic-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_FALSE(nlohmann::json::parse(request.body).contains("model"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":3,"output_tokens":1}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, executor).find("msg_1"), std::string::npos);
}

TEST(llm_backend_parameters, preserves_textgen_anthropic_messages_request_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "anthropic-token";
    const nlohmann::json api_options = nlohmann::json::parse(R"({
        "max_tokens":64,
        "system":[{"type":"text","text":"Follow the tool policy."}],
        "messages":[
            {"role":"user","content":[
                {"type":"text","text":"Inspect this image and query."},
                {"type":"image","source":{"type":"base64","media_type":"image/png","data":"aGVsbG8="}}
            ]},
            {"role":"assistant","content":[
                {"type":"thinking","thinking":"I should call the lookup tool."},
                {"type":"tool_use","id":"toolu_1","name":"lookup","input":{"query":"Hermit"}}
            ]},
            {"role":"user","content":[{"type":"tool_result","tool_use_id":"toolu_1","content":"Found Hermit."}]}
        ],
        "tools":[{"name":"lookup","description":"Search records.","input_schema":{"type":"object","properties":{"query":{"type":"string"}},"required":["query"]}}],
        "tool_choice":{"type":"tool","name":"lookup"},
        "thinking":{"type":"enabled","budget_tokens":1024},
        "metadata":{"user_id":"contract-test"},
        "stop_sequences":["<END>"],
        "temperature":0.2,
        "top_p":0.9,
        "top_k":20
    })");
    cfg.llm.api_options = api_options.dump();
    const hermit::public_api::HttpExecutor executor{ [&api_options](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.headers.at("x-api-key"), "anthropic-token");
        EXPECT_EQ(nlohmann::json::parse(request.body), api_options);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"complete"}],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":12,"output_tokens":3}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, executor).find("msg_1"), std::string::npos);
}

TEST(llm_backend_parameters, validates_textgen_anthropic_messages_response_blocks_and_usage)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.llm.api_options = R"({"max_tokens":32,"messages":[{"role":"user","content":"hello"}]})";
    std::string response_body{ R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"},{"type":"thinking","thinking":"reasoning"},{"type":"tool_use","id":"toolu_1","name":"lookup","input":{"query":"x"}}],"model":"model-a","stop_reason":"tool_use","stop_sequence":null,"usage":{"input_tokens":3,"output_tokens":1}})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateAnthropicMessages(cfg, executor));
    EXPECT_EQ(response.at("content").size(), 3);
    EXPECT_EQ(response.at("usage").at("input_tokens"), 3);

    for (const std::string invalid_response : {
        R"({"id":"msg_1","type":"message","role":"assistant","content":[],"model":"model-a","stop_reason":"end_turn","stop_sequence":null})",
        R"({"id":"msg_1","type":"message","role":"assistant","content":[],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":-1,"output_tokens":1}})",
        R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":2}],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":1,"output_tokens":1}})",
        R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"tool_use","id":"toolu_1","name":"lookup","input":[]}],"model":"model-a","stop_reason":"tool_use","stop_sequence":null,"usage":{"input_tokens":1,"output_tokens":1}})",
        R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"unknown"}],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":1,"output_tokens":1}})" })
    {
        response_body = invalid_response;
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException) << invalid_response;
    }
}

TEST(llm_backend_parameters, rejects_duplicate_anthropic_response_keys)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.llm.api_options = R"({"max_tokens":32,"messages":[{"role":"user","content":"hello"}]})";
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&calls](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"a","id":"b","type":"message","role":"assistant","content":[],"model":"fixture"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException);
    EXPECT_EQ(calls, 1);
}

TEST(llm_backend_parameters, streams_textgen_anthropic_messages_sse_as_received)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "anthropic-token";
    cfg.llm.api_options = R"({"max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
    std::string received;
    const std::vector<std::string> chunks{
        "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"content\":[],\"model\":\"model-a\",\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":1,\"output_tokens\":1}}}\n\n",
        "event: ping\ndata: {\"type\":\"ping\"}\n\n",
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"hello\"}}\n\n",
        "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":0}\n\n",
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"reason\"}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"signed\"}}\n\n",
        "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":1}\n\n",
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":2,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_1\",\"name\":\"lookup\",\"input\":{}}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"query\\\":\\\"x\\\"}\"}}\n\n",
        "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":2}\n\n",
        "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\",\"stop_sequence\":null},\"usage\":{\"output_tokens\":1}}\n\n",
        "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n"
    };
    std::string expected_stream;
    for (const std::string& chunk : chunks) expected_stream += chunk;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Anthropic streaming must use the stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.host, "textgen-host");
        EXPECT_EQ(request.port, "5000");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.headers.at("x-api-key"), "anthropic-token");
        for (const std::string& chunk : chunks)
        {
            const std::size_t midpoint{ chunk.size() / 2 };
            EXPECT_TRUE(handler(std::string_view{ chunk }.substr(0, midpoint)));
            EXPECT_TRUE(handler(std::string_view{ chunk }.substr(midpoint)));
        }
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_EQ(received, expected_stream);
}

TEST(llm_backend_parameters, rejects_invalid_textgen_anthropic_sse_lifecycle)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.llm.api_options = R"({"max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
    const std::string message_start{
        "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"content\":[],\"model\":\"m\",\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":1,\"output_tokens\":0}}}\n\n" };
    const std::string block_start{
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n" };
    const std::string block_delta{
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"x\"}}\n\n" };
    const std::string block_stop{
        "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":0}\n\n" };
    const std::string message_delta{
        "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\",\"stop_sequence\":null},\"usage\":{\"output_tokens\":1}}\n\n" };
    std::vector<std::string> chunks;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&chunks](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    const std::vector<std::vector<std::string>> invalid_streams{
        { "event: ping\ndata: {\"type\":\"ping\"}\n\n" },
        { message_start, block_start,
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":\"x\"}}\n\n" },
        { message_start, block_start,
            "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":1}\n\n" },
        { message_start, block_start, block_delta, block_stop, message_delta }
    };
    for (const std::vector<std::string>& invalid_stream : invalid_streams)
    {
        chunks = invalid_stream;
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler),
            hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, forwards_textgen_anthropic_sse_error_event)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.llm.api_options = R"({"max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
    const std::string error_event{
        "event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"api_error\",\"message\":\"inference failed\"}}\n\n" };
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&error_event](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler(error_event));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_EQ(received, error_event);
}

TEST(llm_backend_parameters, rejects_invalid_textgen_anthropic_stream_messages_before_transport)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid streaming messages must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor unused_stream_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        ADD_FAILURE() << "invalid streaming messages must be rejected before transport";
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler unused_handler{ [](std::string_view)
    {
        ADD_FAILURE() << "invalid streaming messages must be rejected before transport";
        return true;
    } };
    for (const std::string options : { R"({"max_tokens":10,"messages":[{}],"stream":true})",
        R"({"max_tokens":10,"messages":[{"role":"system","content":"x"}],"stream":true})",
        R"({"max_tokens":10,"messages":[{"role":"user","content":2}],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, unused_stream_executor, unused_handler),
            hermit::CommandLineException) << options;
    }
}

TEST(llm_backend_parameters, rejects_invalid_anthropic_token_count_contracts)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid count-tokens request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"input_tokens":0})" };
    } };
    for (const std::string options : { "[]", R"({"messages":[]})", R"({"model":"m","messages":[{}]})",
        R"({"model":"","messages":[{"role":"user","content":"x"}]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CountAnthropicMessageTokens(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"x"}]})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"input_tokens":-1})" };
    } };
    EXPECT_THROW(hermit::llm::CountAnthropicMessageTokens(cfg, invalid_response), hermit::CommandLineException);
    const std::string large_count{ R"({"input_tokens":18446744073709551615,"context_management":{"original_input_tokens":18446744073709551615}})" };
    const hermit::public_api::HttpExecutor large_response{ [&large_count](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, large_count };
    } };
    EXPECT_EQ(hermit::llm::CountAnthropicMessageTokens(cfg, large_response), large_count);
    for (const std::string body : { R"({"input_tokens":1.5})", R"({"input_tokens":0,"context_management":{"original_input_tokens":-1}})" })
    {
        const hermit::public_api::HttpExecutor invalid{ [&body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body };
        } };
        EXPECT_THROW(hermit::llm::CountAnthropicMessageTokens(cfg, invalid), hermit::CommandLineException);
    }
}

