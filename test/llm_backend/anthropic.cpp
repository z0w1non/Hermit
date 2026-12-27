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

TEST(llm_backend_parameters, validates_compatible_anthropic_messages_response)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":"hello"}]})";
    nlohmann::json response = nlohmann::json::parse(
        R"({"id":"m","type":"message","role":"assistant","model":"m","content":[{"type":"text","text":"hello"}]})");
    const hermit::public_api::HttpExecutor executor{ [&response](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
    } };
    for (const char* backend : { "llama-cpp", "vllm", "lm-studio", "koboldcpp" })
    {
        cfg.llm.backend_name = backend;
        const auto valid = response;
        EXPECT_NO_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor));
        for (const auto& patch : {
            R"({"content":[{"type":"text","text":2}]})",
            R"({"content":[{"type":"tool_use","id":"x","name":"f","input":[]}]})",
            R"({"content":[{"type":"unknown"}]})",
            R"({"stop_reason":false})", R"({"stop_sequence":1})",
            R"({"usage":{"input_tokens":-1,"output_tokens":1}})" })
        {
            response = valid;
            response.update(nlohmann::json::parse(patch));
            EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException) << backend << patch;
        }
        response = valid;
    }
}

TEST(llm_backend_parameters, accepts_unsigned_anthropic_token_limit_without_signed_conversion)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_options = R"({"model":"m","max_tokens":9223372036854775808,"messages":[{"role":"user","content":"x"}]})";
    bool sent{};
    const hermit::public_api::HttpExecutor executor{ [&sent](const hermit::public_api::HttpRequestData& request)
    {
        sent = nlohmann::json::parse(request.body).at("max_tokens").get<std::uint64_t>() == (std::uint64_t{1} << 63);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"m","type":"message","role":"assistant","model":"m","content":[]})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor));
    EXPECT_TRUE(sent);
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
        { message_start,
            "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"tool_use\",\"id\":\"t\",\"name\":\"lookup\",\"input\":{}}}\n\n",
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"[]\"}}\n\n", block_stop },
        { message_start,
            "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"tool_use\",\"id\":\"t\",\"name\":\"lookup\",\"input\":{}}}\n\n",
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"x\\\":1,\\\"x\\\":2}\"}}\n\n", block_stop },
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

TEST(llm_backend_parameters, rejects_invalid_textgen_anthropic_option_types)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    const hermit::public_api::HttpExecutor unused{ [](const auto&)
    {
        ADD_FAILURE() << "Invalid options reached transport";
        return hermit::public_api::HttpResponseData{};
    } };
    for (const char* field : { "model", "temperature", "top_p", "system", "stop_sequences", "tools", "tool_choice", "thinking", "metadata" })
    {
        nlohmann::json body{ {"max_tokens", 10}, {"messages", nlohmann::json::array({{{"role", "user"}, {"content", "x"}}})} };
        body[field] = false;
        cfg.llm.api_options = body.dump();
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused), hermit::CommandLineException) << field;
    }
    cfg.llm.api_options = R"({"max_tokens":10,"messages":[{"role":"user","content":"x"}],"model":null,"temperature":null,"tools":[],"stop_sequences":[1]})";
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused), hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_unsupported_textgen_anthropic_blocks_before_transport)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    const hermit::public_api::HttpExecutor unused{ [](const auto&)
    {
        ADD_FAILURE() << "Invalid content reached transport";
        return hermit::public_api::HttpResponseData{};
    } };
    const nlohmann::json base = nlohmann::json::parse(
        R"({"max_tokens":10,"messages":[{"role":"user","content":"hello"}]})");
    for (const std::string patch : {
        R"({"system":[{"type":"image","source":{}}]})",
        R"({"messages":[{"role":"user","content":[null]}]})",
        R"({"messages":[{"role":"user","content":[{"type":"image","source":{"type":"url","url":"https://example.test"}}]}]})",
        R"({"messages":[{"role":"user","content":[{"type":"tool_result","tool_use_id":"x","content":[{"type":"image"}]}]}]})",
        R"({"messages":[{"role":"assistant","content":[{"type":"tool_use","id":"x","name":"f","input":1}]}]})",
        R"({"tools":[{}]})", R"({"tool_choice":{"type":"unknown"}})", R"({"tool_choice":{"type":"tool"}})" })
    {
        auto body = base;
        body.update(nlohmann::json::parse(patch));
        cfg.llm.api_options = body.dump();
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused), hermit::CommandLineException) << patch;
    }
}

TEST(llm_backend_parameters, rejects_invalid_vllm_messages_cache_salt_before_transport)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    const hermit::public_api::HttpExecutor unused{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid cache salt reached transport";
        return hermit::public_api::HttpResponseData{};
    } };
    for (const auto& salt : std::vector<nlohmann::json>{ "", "a/b", "a@b", "a\\b", 1, std::string(129, 'x') })
    {
        nlohmann::json body = { { "model", "m" }, { "max_tokens", 10 },
            { "messages", nlohmann::json::array({ { { "role", "user" }, { "content", "hello" } } }) },
            { "cache_salt", salt } };
        cfg.llm.api_options = body.dump();
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, accepts_null_vllm_messages_stream)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"stream":null,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").is_null());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg","type":"message","role":"assistant","model":"m","content":[{"type":"text","text":"ok"}]})" };
    } };
    EXPECT_FALSE(hermit::llm::CreateAnthropicMessages(cfg, executor).empty());
}

TEST(llm_backend_parameters, accepts_system_role_for_vllm_messages)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"system","content":"policy"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("messages").at(0).at("role"), "system");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg","type":"message","role":"assistant","model":"m","content":[{"type":"text","text":"ok"}]})" };
    } };
    EXPECT_FALSE(hermit::llm::CreateAnthropicMessages(cfg, executor).empty());
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":[{"type":"tool_removal"}]}]})";
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_messages_tools_and_thinking)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    const hermit::public_api::HttpExecutor unused{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid tool configuration reached transport";
        return hermit::public_api::HttpResponseData{};
    } };
    for (const char* patch : { R"({"tools":[{}]})", R"({"tool_choice":{"type":"tool"}})", R"({"output_config":{"effort":"invalid"}})",
        R"({"system":[{"type":"tool_removal"}]})", R"({"top_k":"1"})",
        R"({"thinking":{"type":"enabled"}})", R"({"thinking":{"type":"enabled","budget_tokens":1024}})" })
    {
        auto body = nlohmann::json::parse(R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":"hello"}]})");
        body.update(nlohmann::json::parse(patch));
        cfg.llm.api_options = body.dump();
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused), hermit::CommandLineException) << patch;
    }
}

TEST(llm_backend_parameters, validates_vllm_messages_nullable_response_metadata)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":"hello"}]})";
    auto response = nlohmann::json::parse(R"({"id":"msg","type":"message","role":"assistant","model":"m","content":[{"type":"text","text":"ok"}],"stop_reason":null,"usage":null})");
    const hermit::public_api::HttpExecutor executor{ [&response](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, response.dump() };
    } };
    EXPECT_FALSE(hermit::llm::CreateAnthropicMessages(cfg, executor).empty());
    response["stop_reason"] = "unknown";
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_vllm_requested_tool_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":"hello"}],"tool_choice":{"type":"tool","name":"lookup"}})";
    auto response = nlohmann::json::parse(R"({"id":"msg","type":"message","role":"assistant","model":"m","content":[{"type":"text","text":"ok"}]})");
    const hermit::public_api::HttpExecutor executor{ [&response](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, response.dump() };
    } };
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException);
    response["content"] = nlohmann::json::array({ { { "type", "tool_use" }, { "id", "t" },
        { "name", "lookup" }, { "input", nlohmann::json::object() } } });
    EXPECT_FALSE(hermit::llm::CreateAnthropicMessages(cfg, executor).empty());
}

TEST(llm_backend_parameters, rejects_invalid_anthropic_token_count_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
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
    cfg.llm.backend_name = "vllm";
    const hermit::public_api::HttpExecutor missing_original{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"input_tokens":0,"context_management":{}})" };
    } };
    EXPECT_THROW(hermit::llm::CountAnthropicMessageTokens(cfg, missing_original), hermit::CommandLineException);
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

TEST(llm_backend_parameters, validates_vllm_count_tokens_with_system_and_tools)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"system","content":"policy"}],"thinking":{"type":"enabled","budget_tokens":1024},"tools":[{"name":"lookup","input_schema":{"type":"object"}}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/messages/count_tokens");
        return hermit::public_api::HttpResponseData{ 200, R"({"input_tokens":3})" };
    } };
    EXPECT_FALSE(hermit::llm::CountAnthropicMessageTokens(cfg, executor).empty());
    cfg.llm.api_options = R"({"model":"m","messages":[],"tools":[{}]})";
    EXPECT_THROW(hermit::llm::CountAnthropicMessageTokens(cfg, executor), hermit::CommandLineException);
}

