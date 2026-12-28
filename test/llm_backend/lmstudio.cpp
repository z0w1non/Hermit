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

TEST(llm_backend_parameters, shows_lmstudio_model_through_legacy_rest_v0_endpoint)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.llm.model = "publisher/model";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "test-token";
    cfg.http_headers = R"({"X-Proxy-Token":"lm-model"})";
    const std::string body{ R"({"id":"publisher/model","type":"llm","publisher":"publisher","arch":"llama","compatibility_type":"gguf","quantization":"Q4_K_M","state":"not-loaded","max_context_length":32768})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/v0/models/publisher%2Fmodel");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-model");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ShowModel(cfg, executor), body);

    cfg.llm.model = ".";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Executor must not be called for a dot-segment model ID";
        return hermit::public_api::HttpResponseData{};
    } };
    EXPECT_THROW(hermit::llm::ShowModel(cfg, unused_executor), hermit::CommandLineException);

    cfg.llm.model = "model-a";
    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"model-a"})", "application/json", false };
    } };
    EXPECT_THROW(hermit::llm::ShowModel(cfg, invalid_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, routes_lmstudio_model_management_with_json_and_encoded_job_path)
{
    struct ActionCase
    {
        std::string action;
        std::string target;
        hermit::public_api::HttpMethod method;
        std::string body;
        std::string response;
    };
    const std::vector<ActionCase> actions
    {
        { "load", "/api/v1/models/load", hermit::public_api::HttpMethod::kPost,
            R"({"context_length":8192,"flash_attention":true,"model":"catalog/model"})",
            R"({"type":"llm","instance_id":"catalog/model","load_time_seconds":2.5,"status":"loaded","load_config":{"context_length":8192,"flash_attention":true}})" },
        { "unload", "/api/v1/models/unload", hermit::public_api::HttpMethod::kPost,
            R"({"instance_id":"instance-1"})", R"({"instance_id":"instance-1"})" },
        { "download", "/api/v1/models/download", hermit::public_api::HttpMethod::kPost,
            R"({"model":"catalog/model","quantization":"Q4_K_M"})",
            R"({"job_id":"job-1","status":"downloading","total_size_bytes":1200,"started_at":"2025-10-03T15:33:23.496Z"})" },
        { "download", "/api/v1/models/download", hermit::public_api::HttpMethod::kPost,
            R"({"model":"catalog/model"})", R"({"status":"already_downloaded"})" },
        { "download-status", "/api/v1/models/download/status/job%2Fpart", hermit::public_api::HttpMethod::kGet, "",
            R"({"job_id":"job/part","status":"completed","total_size_bytes":1200,"downloaded_bytes":1200,"completed_at":"2025-10-03T15:43:12.102Z"})" }
    };
    for (const ActionCase& action : actions)
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "lm-studio";
        cfg.llm.model_action = action.action;
        cfg.llm.model_action_options = action.action == "load" ? action.body
            : action.action == "unload" ? action.body
            : action.action == "download" ? action.body : R"({"job_id":"job/part"})";
        cfg.backend_connection.host = "lm-studio-host";
        cfg.backend_connection.port = "1234";
        cfg.backend_connection.api_key = "lm-token";
        cfg.http_headers = R"({"X-Proxy-Token":"lm-model"})";
        cfg.timeout_connect = 2;
        cfg.timeout_request = 7;
        const hermit::public_api::HttpExecutor executor{ [&action](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, action.method);
            EXPECT_EQ(request.target, action.target);
            EXPECT_EQ(request.options.authorization, "Bearer lm-token");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-model");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_EQ(request.body, action.body);
            return hermit::public_api::HttpResponseData{ 200, action.response };
        } };
        EXPECT_EQ(hermit::llm::ManageLmstudioModel(cfg, executor), action.response) << action.action;
    }
    const std::vector<std::pair<std::string, std::string>> invalid_responses
    {
        { "load", R"({"type":"llm","instance_id":"id","load_time_seconds":1,"status":"loading"})" },
        { "load", R"({"type":"embedding","instance_id":"id","load_time_seconds":1,"status":"loaded","load_config":{}})" },
        { "unload", R"({"instance_id":"another-instance"})" },
        { "download", R"({"status":"already_downloaded","job_id":"unexpected"})" },
        { "download", R"({"status":"already_downloaded","total_size_bytes":100})" },
        { "download-status", R"({"job_id":"different-job","status":"completed","completed_at":"now"})" },
        { "download-status", R"({"job_id":"job-1","status":"completed","downloaded_bytes":"all","completed_at":"now"})" }
    };
    for (const auto& [action, response_body] : invalid_responses)
    {
        hermit::Config cfg;
        cfg.llm.model_action = action;
        cfg.llm.model_action_options = action == "unload" ? R"({"instance_id":"instance-1"})"
            : action == "download-status" ? R"({"job_id":"job-1"})" : R"({"model":"catalog/model"})";
        const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException) << action << response_body;
    }
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_model_management_options)
{
    hermit::Config cfg;
    cfg.llm.model_action = "load";
    cfg.llm.model_action_options = R"({"context_length":8192})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Executor must not be called for invalid LM Studio input";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action = "unload";
    cfg.llm.model_action_options = "[]";
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action = "download-status";
    cfg.llm.model_action_options = R"({"job_id":"job-1","extra":true})";
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action_options = R"({"job_id":".."})";
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action = "unknown";
    cfg.llm.model_action_options = "{}";
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_lmstudio_responses_request_and_validates_json_contract)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"lm-native-chat"})";
    cfg.llm.api_options = R"({"model":"test-model","input":[{"role":"user","content":"hello"}],"previous_response_id":"resp-previous"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(
            R"({"model":"test-model","input":[{"role":"user","content":"hello"}],"previous_response_id":"resp-previous"})"));
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-native-chat");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"resp-1","object":"response","status":"completed","output":[]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateOpenAiResponse(cfg, executor),
        R"({"id":"resp-1","object":"response","status":"completed","output":[]})");
}

TEST(llm_backend_parameters, preserves_lmstudio_responses_remote_mcp_tool_request_and_result)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-token";
    cfg.llm.api_options = R"({"model":"ibm/granite-4-micro","input":"Find Qwen3 on Hugging Face","tools":[{"type":"mcp","server_label":"huggingface","server_url":"https://huggingface.co/mcp","allowed_tools":["model_search"]}]})";
    const std::string response_body{ R"({"id":"resp-mcp-1","object":"response","status":"completed","output":[{"type":"mcp_call","id":"mc-1","server_label":"huggingface","name":"model_search","arguments":"{\"query\":\"Qwen3\"}","output":"Found Qwen3 models"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("tools").at(0).at("type"), "mcp");
        EXPECT_EQ(sent.at("tools").at(0).at("server_url"), "https://huggingface.co/mcp");
        EXPECT_EQ(sent.at("tools").at(0).at("allowed_tools").at(0), "model_search");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };

    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateOpenAiResponse(cfg, executor));
    EXPECT_EQ(response.at("output").at(0).at("type"), "mcp_call");
    EXPECT_EQ(response.at("output").at(0).at("server_label"), "huggingface");
    EXPECT_EQ(response.at("output").at(0).at("name"), "model_search");
    EXPECT_EQ(response.at("output").at(0).at("output"), "Found Qwen3 models");
}

TEST(llm_backend_parameters, sends_lmstudio_native_chat_request_and_validates_response)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"lm-native-chat"})";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-token";
    cfg.llm.api_options = R"({"model":"ibm/granite-4-micro","input":"hello","store":false,"context_length":4096})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v1/chat");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-native-chat");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("context_length"), 4096);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model_instance_id":"ibm/granite-4-micro","output":[{"type":"message","content":"hello"},{"type":"reasoning","content":"thinking"},{"type":"tool_call","tool":"search","arguments":{"q":"hello"},"output":"result","provider_info":{"type":"ephemeral_mcp","server_label":"search"}},{"type":"invalid_tool_call","reason":"bad arguments","metadata":{"type":"invalid_arguments","tool_name":"search","arguments":{"q":1}}}],"stats":{"input_tokens":1,"total_output_tokens":2,"reasoning_output_tokens":1,"tokens_per_second":3.5,"time_to_first_token_seconds":0.25,"model_load_time_seconds":1.5},"response_id":"resp-1"})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateLmstudioChat(cfg, executor));
    EXPECT_EQ(response.at("output").size(), 4U);
    EXPECT_EQ(response.at("response_id"), "resp-1");
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_native_chat_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid native chat request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"model_instance_id":"m","output":[]})" };
    } };
    for (const std::string options : { "[]", R"({"input":"hello"})", R"({"model":"m"})",
        R"({"model":"m","input":1})", R"({"model":"m","input":"hello","stream":"yes"})",
        R"({"model":"m","input":"hello","stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","input":"hello"})";
    const auto make_invalid_response_executor{ [](std::size_t variant)
    {
        return hermit::public_api::HttpExecutor{ [variant](const hermit::public_api::HttpRequestData&)
        {
            nlohmann::json response = nlohmann::json::parse(
                R"({"model_instance_id":"m","output":[],"stats":{"input_tokens":1,"total_output_tokens":1,"reasoning_output_tokens":0,"tokens_per_second":1,"time_to_first_token_seconds":0}})");
            switch (variant)
            {
            case 0: response["output"] = 1; break;
            case 1: response["output"] = nlohmann::json::array({ nlohmann::json::object({ { "type", "unknown" } }) }); break;
            case 2: response["output"] = nlohmann::json::array({ nlohmann::json::object({ { "type", "message" }, { "content", 1 } }) }); break;
            case 3: response["output"] = nlohmann::json::array({ nlohmann::json::object({ { "type", "reasoning" } }) }); break;
            case 4: response["output"] = nlohmann::json::array({ nlohmann::json::object({ { "type", "tool_call" }, { "tool", "search" }, { "arguments", nlohmann::json::array() } }) }); break;
            case 5: response["output"] = nlohmann::json::array({ nlohmann::json::object({ { "type", "invalid_tool_call" }, { "reason", "bad" }, { "metadata", nlohmann::json::object({ { "type", "unknown" }, { "tool_name", "search" } }) } }) }); break;
            case 6: response["stats"].erase("total_output_tokens"); break;
            case 7: response["stats"]["input_tokens"] = -1; break;
            case 8: response["response_id"] = 1; break;
            case 9: response["output"] = nlohmann::json::array({ nlohmann::json::object({
                { "type", "tool_call" }, { "tool", "search" }, { "arguments", nlohmann::json::object() },
                { "output", "result" }, { "provider_info", nlohmann::json::object({ { "type", "unknown" } }) } }) }); break;
            default: ADD_FAILURE() << "Unexpected response schema case"; break;
            }
            return hermit::public_api::HttpResponseData{ 200, response.dump() };
        } };
    } };
    for (std::size_t variant{}; variant < 10; ++variant)
    {
        const hermit::public_api::HttpExecutor executor_for_variant{ make_invalid_response_executor(variant) };
        EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, executor_for_variant), hermit::CommandLineException)
            << variant;
        try
        {
            hermit::llm::CreateLmstudioChat(cfg, executor_for_variant);
            FAIL() << "Invalid response was accepted";
        }
        catch (const boost::exception& error)
        {
            const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
            ASSERT_NE(origin, nullptr);
            EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
        }
    }
}

TEST(llm_backend_parameters, accepts_cancelled_lmstudio_native_chat_stream)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","input":"hello","stream":true})";
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const auto&, const auto& handler)
    {
        EXPECT_FALSE(handler("event: chat.start\ndata: {\"type\":\"chat.start\",\"model_instance_id\":\"m\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream", true };
    } };
    EXPECT_TRUE(hermit::llm::CreateLmstudioChat(cfg, {}, stream_executor, [](auto) { return false; }).empty());
}

TEST(llm_backend_parameters, streams_lmstudio_native_chat_events_as_received)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"lm-native-chat-stream"})";
    cfg.llm.api_options = R"({"model":"m","input":"hello","stream":true})";
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "non-stream executor must not be used";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/api/v1/chat");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-native-chat-stream");
        const std::vector<std::pair<std::string, std::string>> events{
            { "chat.start", R"({"type":"chat.start","model_instance_id":"m"})" },
            { "model_load.start", R"({"type":"model_load.start","model_instance_id":"m"})" },
            { "model_load.progress", R"({"type":"model_load.progress","model_instance_id":"m","progress":0.5})" },
            { "model_load.end", R"({"type":"model_load.end","model_instance_id":"m","load_time_seconds":1.5})" },
            { "prompt_processing.start", R"({"type":"prompt_processing.start"})" },
            { "prompt_processing.progress", R"({"type":"prompt_processing.progress","progress":0.5})" },
            { "prompt_processing.end", R"({"type":"prompt_processing.end"})" },
            { "reasoning.start", R"({"type":"reasoning.start"})" },
            { "reasoning.delta", R"({"type":"reasoning.delta","content":"thinking"})" },
            { "reasoning.end", R"({"type":"reasoning.end"})" },
            { "tool_call.start", R"({"type":"tool_call.start","tool":"lookup","provider_info":{"type":"ephemeral_mcp"}})" },
            { "tool_call.arguments", R"({"type":"tool_call.arguments","tool":"lookup","arguments":{"query":"x"},"provider_info":{"type":"ephemeral_mcp"}})" },
            { "tool_call.success", R"({"type":"tool_call.success","tool":"lookup","arguments":{"query":"x"},"output":"found","provider_info":{"type":"ephemeral_mcp"}})" },
            { "tool_call.failure", R"({"type":"tool_call.failure","reason":"invalid tool","metadata":{"type":"invalid_name","tool_name":"missing"}})" },
            { "message.start", R"({"type":"message.start"})" },
            { "message.delta", R"({"type":"message.delta","content":"hello"})" },
            { "message.end", R"({"type":"message.end"})" },
            { "chat.end", R"({"type":"chat.end","result":{"model_instance_id":"m","output":[],"stats":{"input_tokens":1,"total_output_tokens":1,"reasoning_output_tokens":0,"tokens_per_second":1,"time_to_first_token_seconds":0}}})" }
        };
        std::string stream;
        for (const auto& [name, payload] : events)
        {
            stream += "event: " + name + "\ndata: " + payload + "\n\n";
        }
        EXPECT_TRUE(handler(std::string_view{ stream }.substr(0, 73)));
        EXPECT_TRUE(handler(std::string_view{ stream }.substr(73)));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateLmstudioChat(cfg, unused_executor, stream_executor, writer).empty());
    EXPECT_NE(received.find("chat.start"), std::string::npos);
    EXPECT_NE(received.find("chat.end"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_native_chat_stream_events)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","input":"hello","stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming request must use the streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamHandler output_handler{ [](std::string_view) { return true; } };
    const std::string start{ "event: chat.start\ndata: {\"type\":\"chat.start\",\"model_instance_id\":\"m\"}\n\n" };
    const std::string end{ "event: chat.end\ndata: {\"type\":\"chat.end\",\"result\":{\"model_instance_id\":\"m\",\"output\":[],\"stats\":{\"input_tokens\":1,\"total_output_tokens\":1,\"reasoning_output_tokens\":0,\"tokens_per_second\":1,\"time_to_first_token_seconds\":0}}}\n\n" };
    for (const std::string stream : {
        std::string{ "event: message.start\ndata: {\"type\":\"message.start\"}\n\n" },
        start + "event: message.delta\ndata: {\"type\":\"reasoning.delta\",\"content\":\"x\"}\n\n" + end,
        start + "event: message.delta\ndata: {\"type\":\"reasoning.delta\",\"ty\\u0070e\":\"message.delta\",\"content\":\"x\"}\n\n" + end,
        start + "event: model_load.progress\ndata: {\"type\":\"model_load.progress\",\"model_instance_id\":\"m\",\"progress\":1.5}\n\n" + end,
        start + "event: prompt_processing.progress\ndata: {\"type\":\"prompt_processing.progress\",\"progress\":-0.1}\n\n" + end,
        start + "event: reasoning.delta\ndata: {\"type\":\"reasoning.delta\",\"content\":1}\n\n" + end,
        start + "event: tool_call.arguments\ndata: {\"type\":\"tool_call.arguments\",\"tool\":\"lookup\",\"arguments\":[],\"provider_info\":{\"type\":\"plugin\"}}\n\n" + end,
        start + "event: tool_call.failure\ndata: {\"type\":\"tool_call.failure\",\"reason\":\"bad\",\"metadata\":{\"type\":\"unknown\",\"tool_name\":\"lookup\"}}\n\n" + end,
        start + "event: future.event\ndata: {\"type\":\"future.event\"}\n\n" + end,
        start + "event: chat.end\ndata: {\"type\":\"chat.end\",\"result\":{\"model_instance_id\":\"m\",\"output\":[],\"stats\":{}}}\n\n",
        start + "event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"model_not_found\",\"message\":\"missing\"}}\n\n" + end,
        start + "event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"unknown_error\",\"message\":\"missing\"}}\n\n" + end })
    {
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&stream](
            const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& validator)
        {
            EXPECT_TRUE(validator(stream));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, unused_executor, stream_executor, output_handler),
            hermit::CommandLineException) << stream;
        try
        {
            hermit::llm::CreateLmstudioChat(cfg, unused_executor, stream_executor, output_handler);
            FAIL() << "Invalid stream was accepted";
        }
        catch (const boost::exception& error)
        {
            const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
            ASSERT_NE(origin, nullptr);
            EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
        }
    }
}

TEST(llm_backend_parameters, rejects_invalid_or_streaming_lmstudio_responses_requests_before_transport)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Responses input must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"resp-1","output":[]})" };
    } };
    for (const std::string options : { "[]", R"({"input":"hello"})", R"({"model":"m"})",
        R"({"model":"m","input":1})", R"({"model":"m","input":"hello","stream":true})",
        R"({"model":"m","input":"hello","stream":"yes"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateOpenAiResponse(cfg, executor), hermit::CommandLineException) << options;
    }

    cfg.llm.api_options = R"({"model":"m","input":"hello"})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"resp-1"})" };
    } };
    EXPECT_THROW(hermit::llm::CreateOpenAiResponse(cfg, invalid_response_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_lmstudio_responses_as_received_sse_chunks)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","input":"hello","stream":true})";
    std::string received;
    int chunk_count{};
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "non-stream executor must not be used";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&chunk_count](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_EQ(request.content_type, "application/json");
        const std::string first{ "event: response.created\ndata: {\"type\":\"response.created\"}\n\n" };
        const std::string second{ "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" };
        EXPECT_TRUE(handler(first));
        EXPECT_TRUE(handler(second));
        chunk_count = 2;
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateOpenAiResponse(cfg, unused_executor, stream_executor, writer).empty());
    EXPECT_EQ(chunk_count, 2);
    EXPECT_NE(received.find("response.created"), std::string::npos);
    EXPECT_NE(received.find("response.completed"), std::string::npos);
}

TEST(llm_backend_parameters, sends_lmstudio_decisions_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"lm-decisions"})";
    cfg.llm.api_options = R"({"model":"decision-model","input":"I was charged twice.","questions":[{"type":"predicate","name":"angry","instructions":"Is the customer angry?"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/decisions");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-decisions");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("questions").at(0).at("name"), "angry");
        return hermit::public_api::HttpResponseData{ 200, R"({"model":"decision-model","answers":[{"type":"predicate","name":"angry","probability":0.98}],"usage":{}})" };
    } };
    EXPECT_NE(hermit::llm::CreateLmstudioDecision(cfg, executor).find("\"answers\""), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_decisions_before_transport)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Decisions input must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":[]})" };
    } };
    for (const std::string options : { "[]", R"({"input":"text","questions":[]})",
        R"({"model":"m","input":4,"questions":[{}]})",
        R"({"model":"m","input":"text","questions":[{"type":2,"instructions":"test"}]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLmstudioDecision(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":"test"}]})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"model":"m"})" };
    } };
    EXPECT_THROW(hermit::llm::CreateLmstudioDecision(cfg, invalid_response_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor duplicate_response{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":[{}],"answers":[]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateLmstudioDecision(cfg, duplicate_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_lmstudio_anthropic_messages_request_and_validates_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-token";
    cfg.llm.api_options = R"({"model":"m","max_tokens":64,"messages":[{"role":"user","content":"hello"}],"stream":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("x-api-key"), "lm-token");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("max_tokens"), 64);
        EXPECT_EQ(sent.at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"m","stop_reason":"end_turn"})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, executor).find("msg_1"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_anthropic_messages_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Anthropic Messages request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"type":"message","role":"assistant","content":[]})" };
    } };
    for (const std::string options : { "[]", R"({"model":"m","messages":[]})",
        R"({"model":"m","max_tokens":0,"messages":[{"role":"user","content":"x"}]})",
        R"({"model":"m","max_tokens":2,"messages":[{"role":"system","content":"x"}]})",
        R"({"model":"m","max_tokens":2,"messages":[{"role":"user","content":2}]})",
        R"({"model":"m","max_tokens":2,"messages":[{"role":"user","content":"x"}],"stream":"yes"})",
        R"({"model":"m","max_tokens":2,"messages":[{"role":"user","content":"x"}],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","max_tokens":2,"messages":[{"role":"user","content":"x"}]})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"type":"not_message","content":[]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_lmstudio_anthropic_messages_sse_as_received)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.api_key = "secret";
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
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
        EXPECT_EQ(request.headers.at("x-api-key"), "secret");
        const std::string chunk{
            "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"model\":\"m\",\"content\":[],\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":1,\"output_tokens\":0}}}\n\n"
            "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\",\"stop_sequence\":null},\"usage\":{\"output_tokens\":1}}\n\n"
            "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n" };
        EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, writer).empty());
    EXPECT_NE(received.find("message_start"), std::string::npos);
}

TEST(llm_backend_parameters, sends_lmstudio_jev_systemone_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "jev-token";
    cfg.http_headers = R"({"X-Proxy-Token":"lm-systemone"})";
    cfg.llm.api_options = R"({"model":"decision-model","state":"charged twice","questions":{"angry":{"type":"noul","instructions":"Is the customer angry?"},"severity":{"type":"score","instructions":"Rate severity","criteria":["low","medium","high"]},"cause":{"type":"choice","instructions":"Choose cause","criteria":{"billing":"billing issue","other":"other"}}}})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/systemone");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer jev-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-systemone");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("state"), "charged twice");
        EXPECT_EQ(sent.at("questions").at("cause").at("type"), "choice");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"answers":{"angry":{"value":true},"severity":{"value":0.8},"cause":{"value":"billing"}}})", "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateLmstudioSystemOne(cfg, executor).find("severity"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_jev_systemone_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid System One request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":{}})" };
    } };
    for (const std::string options : { "[]", R"({"model":"m","state":"x","questions":[]})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"noul"}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"unknown","instructions":"x"}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"score","instructions":"x","criteria":[]}}})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLmstudioSystemOne(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","state":"x","questions":{"q":{"type":"noul","instructions":"x"}}})";
    const hermit::public_api::HttpExecutor missing_answer{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":{}})" };
    } };
    EXPECT_THROW(hermit::llm::CreateLmstudioSystemOne(cfg, missing_answer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, lists_lmstudio_models_through_openai_compatible_endpoint)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "test-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::string body{ R"({"object":"list","data":[{"id":"publisher/model"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };

    EXPECT_EQ(hermit::llm::ListOpenaiModels(cfg, executor), body);

    const hermit::public_api::HttpExecutor empty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"list","data":[]})", "application/json", false };
    } };
    EXPECT_NO_THROW(hermit::llm::ListOpenaiModels(cfg, empty_executor));

    for (const std::string& invalid_body : std::vector<std::string>{
        R"({"data":[]})", R"({"object":"list","data":[{}]})", R"({"object":"list","data":[{"id":""}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListOpenaiModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, sends_lmstudio_legacy_rest_v0_chat_completions_contract)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "test-token";
    cfg.llm.chat_completions_target = "/api/v0/chat/completions";
    hermit::TgParameters parameters;
    parameters.openai_compatible = true;
    parameters.common.model = "granite-3.0-2b-instruct";
    parameters.common.max_tokens = 64;
    parameters.common.temperature = 0.7;
    parameters.common.explicitly_set_fields = { "max_tokens", "temperature" };
    const nlohmann::json messages = nlohmann::json::array({
        { {"role", "system"}, {"content", "Always answer in rhymes."} },
        { {"role", "user"}, {"content", "Introduce yourself."} }
    });
    const std::string response{ R"({"id":"chatcmpl-example","object":"chat.completion","created":1731990317,"model":"granite-3.0-2b-instruct","choices":[{"index":0,"logprobs":null,"finish_reason":"stop","message":{"role":"assistant","content":"Hello in rhyme."}}],"usage":{"prompt_tokens":24,"completion_tokens":5,"total_tokens":29},"stats":{"tokens_per_second":51.4,"time_to_first_token":0.1,"generation_time":0.2,"stop_reason":"eosFound"},"model_info":{"arch":"granite","quant":"Q4_K_M","format":"gguf","context_length":4096},"runtime":{"name":"llama.cpp","version":"1.3.0","supported_formats":["gguf"]}})" };
    const hermit::public_api::HttpExecutor executor{ [&response, &messages](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v0/chat/completions");
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        const nlohmann::json request_body = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_body.at("model"), "granite-3.0-2b-instruct");
        EXPECT_EQ(request_body.at("messages"), messages);
        EXPECT_EQ(request_body.at("max_tokens"), 64);
        EXPECT_DOUBLE_EQ(request_body.at("temperature").get<double>(), 0.7);
        EXPECT_FALSE(request_body.at("stream").get<bool>());
        return hermit::public_api::HttpResponseData{ 200, response, "application/json", false };
    } };

    EXPECT_EQ(hermit::llm::SendChatCompletionsRequest(cfg, parameters, messages, executor), "Hello in rhyme.");
}

TEST(llm_backend_parameters, sends_lmstudio_legacy_rest_v0_completions_contract)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "test-token";
    cfg.llm.completions_target = "/api/v0/completions";
    cfg.tg.openai_compatible = true;
    cfg.tg.common.model = "granite-3.0-2b-instruct";
    cfg.tg.common.temperature = 0.7;
    cfg.tg.common.top_p = 0.9;
    cfg.tg.common.stop = { "\n" };
    cfg.tg.common.frequency_penalty = 0.2;
    cfg.tg.common.presence_penalty = 0.1;
    cfg.tg.common.seed = 17;
    cfg.tg.common.explicitly_set_fields = { "temperature", "top_p", "stop", "frequency_penalty", "presence_penalty" };
    const std::string prompt{ "the meaning of life is" };
    const std::string response{ R"({"id":"cmpl-example","object":"text_completion","created":1731990488,"model":"granite-3.0-2b-instruct","choices":[{"index":0,"text":" to find your purpose","logprobs":null,"finish_reason":"length"}],"usage":{"prompt_tokens":5,"completion_tokens":5,"total_tokens":10},"stats":{"tokens_per_second":57.6,"time_to_first_token":0.3,"generation_time":0.16,"stop_reason":"maxPredictedTokensReached"},"model_info":{"arch":"granite","quant":"Q4_K_M","format":"gguf","context_length":4096},"runtime":{"name":"llama.cpp","version":"1.3.0","supported_formats":["gguf"]}})" };
    const hermit::public_api::HttpExecutor executor{ [&response, &prompt](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v0/completions");
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        const nlohmann::json request_body = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_body.at("model"), "granite-3.0-2b-instruct");
        EXPECT_EQ(request_body.at("prompt"), prompt);
        EXPECT_FALSE(request_body.contains("max_tokens"));
        EXPECT_DOUBLE_EQ(request_body.at("temperature").get<double>(), 0.7);
        EXPECT_DOUBLE_EQ(request_body.at("top_p").get<double>(), 0.9);
        EXPECT_EQ(request_body.at("stop"), nlohmann::json::array({ "\n" }));
        EXPECT_FALSE(request_body.at("stream").get<bool>());
        EXPECT_DOUBLE_EQ(request_body.at("frequency_penalty").get<double>(), 0.2);
        EXPECT_DOUBLE_EQ(request_body.at("presence_penalty").get<double>(), 0.1);
        EXPECT_EQ(request_body.at("seed"), 17);
        return hermit::public_api::HttpResponseData{ 200, response, "application/json", false };
    } };

    EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, prompt, cfg.tg, 16, executor), " to find your purpose");
}

TEST(llm_backend_parameters, lists_lmstudio_models_through_legacy_rest_v0_endpoint)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.llm.models_target = "/api/v0/models";
    cfg.backend_connection.api_key = "test-token";
    const std::string body{ R"({"object":"list","data":[{"id":"model-a","type":"llm","publisher":"publisher-a","arch":"llama","compatibility_type":"gguf","quantization":"Q4_K_M","state":"not-loaded","max_context_length":32768}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/v0/models");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };

    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), body);

    const hermit::public_api::HttpExecutor empty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"list","data":[]})", "application/json", false };
    } };
    EXPECT_NO_THROW(hermit::llm::ListModels(cfg, empty_executor));

    for (const std::string& invalid_body : std::vector<std::string>{
        R"({"data":[]})",
        R"({"object":"list","data":[{}]})",
        R"({"object":"list","data":[{"id":"model-a","type":"llm","publisher":"publisher-a","arch":"llama","compatibility_type":"gguf","quantization":"Q4_K_M","state":"not-loaded","max_context_length":"32768"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, streams_lmstudio_rest_v0_completion_routes_with_openai_sse_validation)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-studio-token";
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
        { "/api/v0/completions", R"({"model":"m","prompt":"hello","stream":true})",
            { "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"text\":\"!\",\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n" } },
        { "/api/v0/chat/completions", R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":true})",
            { "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"world\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n" } }
    };
    for (const StreamCase& route : routes)
    {
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        std::string received{};
        const hermit::public_api::HttpStreamExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer lm-studio-token");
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
        std::string expected{};
        for (const std::string& chunk : route.chunks) expected += chunk;
        EXPECT_EQ(response.content_type, "text/event-stream; charset=utf-8");
        EXPECT_EQ(received, expected);
    }

    cfg.llm.api_path = "/api/v0/chat/completions";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":true})";
    const hermit::public_api::HttpStreamHandler unused_handler{ [](std::string_view) { return true; } };
    const hermit::public_api::HttpStreamExecutor invalid_stream_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_stream_executor, unused_handler), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_lmstudio_legacy_rest_v0_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.llm.model = "text-embedding-nomic-embed-text-v1.5";
    cfg.llm.prompt = "Some text to embed";
    cfg.llm.embedding_inputs = { "Some text to embed" };
    cfg.llm.embedding_target = "/api/v0/embeddings";
    cfg.backend_connection.api_key = "test-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::string response{ R"({"object":"list","data":[{"object":"embedding","embedding":[-0.0167,0.0284,-0.1407],"index":0}],"model":"text-embedding-nomic-embed-text-v1.5@q4_k_m","usage":{"prompt_tokens":0,"total_tokens":0}})" };
    const hermit::public_api::HttpExecutor executor{ [&response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v0/embeddings");
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), "Some text to embed");
        EXPECT_EQ(body.at("model"), "text-embedding-nomic-embed-text-v1.5");
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200, response, "application/json", false };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), response);

    for (const std::string invalid_response : {
        R"({"object":"list","data":[{"object":"embedding","embedding":"not-a-vector","index":0}],"model":"embed-model","usage":{"prompt_tokens":1,"total_tokens":1}})",
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"","usage":{"prompt_tokens":0,"total_tokens":0}})",
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"m","usage":{"prompt_tokens":-1,"total_tokens":0}})",
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"m","usage":{"prompt_tokens":0,"total_tokens":0.5}})",
        R"({"object":"list","data":[],"model":"embed-model","usage":{"prompt_tokens":0,"total_tokens":0}})",
        R"({"object":"list","data":[{"object":"embedding","embedding":[],"index":0}],"model":"embed-model","usage":{"prompt_tokens":0,"total_tokens":0}})",
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":1}],"model":"embed-model","usage":{"prompt_tokens":0,"total_tokens":0}})",
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"usage":{"prompt_tokens":1,"total_tokens":1}})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, invalid_executor), hermit::CommandLineException);
    }

    cfg.llm.embedding_options = R"({"encoding_format":"float"})";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);

    cfg.llm.embedding_options.clear();
    cfg.llm.embedding_inputs = { "first", "second" };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
}

