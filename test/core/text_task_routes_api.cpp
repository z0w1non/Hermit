#include "../scoped_temp_directory.hpp"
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
#include "log.hpp"
#include "media_config.hpp"
#include "parser.hpp"
#include "runtime.hpp"
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ExceptionSafeMain, maps_llama_cpp_responses_routes_to_cli_requests)
{
    const std::string response_body{ R"({"id":"resp-cli","object":"response","status":"completed","output":[]})" };
    for (const auto& [path_option, expected_target] : std::vector<std::pair<std::string, std::string>>{
        { "", "/v1/responses" }, { "/responses", "/responses" } })
    {
        LoopbackHttpServer server{ [&response_body, &expected_target](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), expected_target);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-responses-key");
            EXPECT_EQ(request["X-Proxy-Token"], "llama-responses-cli");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("model"), "local-model");
            EXPECT_EQ(body.at("input"), "hello from CLI");
            EXPECT_EQ(body.at("vendor_extension").at("preserve"), true);
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "responses", "create", "--backend", "llama-cpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--request-json",
            R"({"model":"local-model","input":"hello from CLI","vendor_extension":{"preserve":true}})",
            "--api-key", "llama-responses-key", "--http-headers", R"({"X-Proxy-Token":"llama-responses-cli"})" };
        if (!path_option.empty()) arguments.insert(arguments.end(), { "--http-path", path_option });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), response_body + "\n");
    }
}

TEST(ExceptionSafeMain, maps_llama_cpp_responses_stream_to_cli_sse)
{
    const std::string events{ "event: response.created\ndata: {\"type\":\"response.created\"}\n\n"
        "event: response.output_text.delta\ndata: {\"type\":\"response.output_text.delta\",\"delta\":\"hello\"}\n\n"
        "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" };
    LoopbackHttpServer server{ [&events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/responses");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-responses-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-responses-stream-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "llama-responses-model");
        EXPECT_EQ(body.at("input"), "hello from CLI");
        EXPECT_TRUE(body.at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "llama-responses-stream-key", "--request-json",
        R"({"model":"llama-responses-model","input":"hello from CLI","stream":true})",
        "--http-headers", R"({"X-Proxy-Token":"llama-responses-stream-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), events);
}

TEST(ExceptionSafeMain, maps_llama_cpp_rerank_routes_to_cli_requests)
{
    const std::vector<std::string> routes{ "/reranking", "/rerank", "/v1/rerank", "/v1/reranking" };
    const std::string response_body{ R"({"model":"reranker","results":[{"index":0,"relevance_score":0.95,"document":"first"}]})" };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&routes, &request_index, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, routes.size());
        if (request_index >= routes.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), routes[request_index++]);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-rerank-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-rerank-routes");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-reranker");
        EXPECT_EQ(body.at("query"), "capital of France");
        EXPECT_EQ(body.at("documents"), nlohmann::json::array({ "Paris", "Brasilia" }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    for (const std::string& route : routes)
    {
        CommandLineArgs args{ "Hermit.exe", "rerank", "create", "--backend", "llama-cpp", "--http-path", route,
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--model", "selected-reranker",
            "--request-json", R"({"model":"body-reranker","query":"capital of France","documents":["Paris","Brasilia"]})",
            "--api-key", "llama-rerank-key", "--http-headers", R"({"X-Proxy-Token":"llama-rerank-routes"})",
            "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route;
    }
    server.Finish();
    EXPECT_EQ(request_index, routes.size());
    EXPECT_EQ(cout.str(), response_body + "\n" + response_body + "\n" + response_body + "\n" + response_body + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_classify_options_to_cli_request)
{
    const nlohmann::json response_body{
        {"id", "classify-cli"}, {"object", "list"}, {"model", "classifier"},
        {"data", {{{"index", 0}, {"label", "Positive"}, {"probs", {0.1, 0.9}}, {"num_classes", 2}},
            {{"index", 1}, {"label", "Negative"}, {"probs", {0.8, 0.2}}, {"num_classes", 2}}}},
        {"usage", {{"total_tokens", 12}}}
    };
    const nlohmann::json expected_body{
        {"model", "selected-classifier"}, {"input", {"great", "poor"}},
        {"user", "review-import"}, {"truncate_prompt_tokens", -1}
    };
    LoopbackHttpServer server{ [&expected_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/classify");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-classify-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-classify-cli");
        EXPECT_EQ(nlohmann::json::parse(request.body()), expected_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    CommandLineArgs args{ "Hermit.exe", "classify", "create", "--backend", "vllm",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--model", "selected-classifier",
        "--request-json", R"({"model":"request-classifier","input":["great","poor"],"user":"review-import","truncate_prompt_tokens":-1})",
        "--api-key", "vllm-classify-key", "--http-headers", R"({"X-Proxy-Token":"vllm-classify-cli"})",
        "--logging-file", "" };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_pooling_options_to_cli_request)
{
    const auto response_body = nlohmann::json{
        {"data", nlohmann::json::array({
            {{"index", 0}, {"data", {{0.1, 0.2}, {0.3, 0.4}}}},
            {{"index", 1}, {"data", {{0.5, 0.6}}}}
        })}
    };
    const nlohmann::json expected_body{
        {"model", "selected-pooling-model"}, {"input", {"hello", "world"}},
        {"task", "token_embed"}, {"dimensions", 4}
    };
    LoopbackHttpServer server{ [&expected_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/pooling");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-pooling-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-pooling-cli");
        EXPECT_EQ(nlohmann::json::parse(request.body()), expected_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    CommandLineArgs args{ "Hermit.exe", "pooling", "create", "--backend", "vllm",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--model", "selected-pooling-model",
        "--request-json", R"({"model":"request-pooling-model","input":["hello","world"],"task":"token_embed","dimensions":4})",
        "--api-key", "vllm-pooling-key", "--http-headers", R"({"X-Proxy-Token":"vllm-pooling-cli"})",
        "--logging-file", "" };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_score_routes_to_cli_requests)
{
    const std::vector<std::string> routes{ "/score", "/v1/score" };
    const std::string response_body{ R"({"id":"score-cli","object":"list","model":"BAAI/reranker","data":[{"index":0,"object":"score","score":0.15},{"index":1,"object":"score","score":0.92}],"usage":{}})" };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&routes, &request_index, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, routes.size());
        if (request_index >= routes.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), routes[request_index++]);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-score-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-score-routes");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-score-model");
        EXPECT_EQ(body.at("queries"), "capital of France");
        EXPECT_EQ(body.at("documents"), nlohmann::json::array({ "Paris", "Brasilia" }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    for (const std::string& route : routes)
    {
        CommandLineArgs args{ "Hermit.exe", "score", "create", "--backend", "vllm", "--http-path", route,
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--model", "selected-score-model",
            "--request-json", R"({"model":"body-score-model","queries":"capital of France","documents":["Paris","Brasilia"]})",
            "--api-key", "vllm-score-key", "--http-headers", R"({"X-Proxy-Token":"vllm-score-routes"})", "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route;
    }
    server.Finish();
    EXPECT_EQ(request_index, routes.size());
    EXPECT_EQ(cout.str(), response_body + "\n" + response_body + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_rerank_and_scoring_operations_to_cli_requests)
{
    struct TestCase
    {
        std::string command;
        std::string path;
        std::string request_body;
        std::string response_body;
        std::string expected_model;
        bool allow_path_override;
    };
    const std::string rerank_response{ R"({"id":"rerank-1","model":"reranker","usage":{"total_tokens":2},"results":[{"index":1,"relevance_score":0.99}]})" };
    const std::string score_response{ R"({"id":"score-1","object":"list","model":"scorer","data":[{"index":0,"object":"score","score":0.95}],"usage":{"total_tokens":2}})" };
    const std::string embed_response{ R"({"id":"embed-1","embeddings":{"float":[[0.1,0.2]]},"texts":["Paris"],"meta":{"api_version":{"version":"2"}}})" };
    const std::vector<TestCase> cases{
        { "rerank", "/rerank", R"({"query":"capital of France","documents":["Paris","London"]})", rerank_response, "selected-rerank-model", true },
        { "rerank", "/v1/rerank", R"({"query":"capital of France","documents":["Paris","London"]})", rerank_response, "selected-rerank-model", true },
        { "rerank", "/v2/rerank", R"({"query":"capital of France","documents":["Paris","London"]})", rerank_response, "selected-rerank-model", true },
        { "score", "/score", R"({"queries":"capital of France","documents":["Paris"]})", score_response, "selected-score-model", true },
        { "generative-score", "/generative_scoring",
            R"({"query":"Is Paris in France?","items":["yes","no"],"label_token_ids":[1,2]})",
            R"({"id":"generative-score-1","object":"list","model":"scorer","data":[{"index":0,"object":"score","score":0.95},{"index":1,"object":"score","score":0.05}],"usage":{"total_tokens":4}})",
            "selected-generative-score-model", false },
        { "cohere-embed", "/v2/embed", R"({"texts":["Paris"],"embedding_types":["float"]})", embed_response, "selected-embed-model", false }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case = cases[request_index++];
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-scoring-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-scoring-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), test_case.expected_model);
        EXPECT_FALSE(body.empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", test_case.command, "create", "--backend", "vllm" };
        if (test_case.allow_path_override) arguments.insert(arguments.end(), { "--http-path", test_case.path });
        arguments.insert(arguments.end(), { "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--model", test_case.expected_model, "--request-json", test_case.request_body,
            "--api-key", "vllm-scoring-key", "--http-headers", R"({"X-Proxy-Token":"vllm-scoring-cli"})",
            "--logging-file", "" });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.command << " " << test_case.path;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_vllm_render_and_derender_routes_to_cli_requests)
{
    struct TestCase
    {
        std::string command;
        std::string path;
        std::string request_body;
        std::string response_body;
        bool has_model_override;
    };
    const std::vector<TestCase> cases{
        { "render", "/v1/completions/render", R"({"model":"body-model","prompt":"hello"})",
            R"([{"token_ids":[1,2]}])", true },
        { "render", "/v1/chat/completions/render", R"({"model":"body-model","messages":[{"role":"user","content":"hello"}]})",
            R"({"token_ids":[1,2],"features":{"mm_hashes":{},"kwargs_data":{}}})", true },
        { "render", "/v1/messages/render", R"({"model":"body-model","messages":[{"role":"user","content":"hello"}]})",
            R"({"token_ids":[3,4],"parse_context":{"messages":[]}})", true },
        { "render", "/v1/responses/render", R"({"model":"body-model","input":"hello"})",
            R"({"token_ids":[5,6]})", true },
        { "render", "/cohere/v2/chat/render", R"({"model":"body-model","messages":[{"role":"user","content":[{"type":"text","text":"hello"}]}]})",
            R"({"token_ids":[7,8],"features":{"kwargs_data":{}}})", true },
        { "derender", "/v1/completions/derender",
            R"({"generate_responses":[{"outputs":[{"token_ids":[1,2],"output_mode":"tokens"}]}],"completion_request":{"prompt":"hello"}})",
            R"({"choices":[{"index":0,"text":"hello"}]})", false },
        { "derender", "/v1/chat/completions/derender",
            R"({"generate_response":{"outputs":[{"token_ids":[1,2],"output_mode":"tokens"}],"output_mode":"tokens"},"chat_request":{"messages":[{"role":"user","content":"hello"}]}})",
            R"({"choices":[{"index":0,"message":{"role":"assistant","content":"hello"}}]})", false }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-render-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-render-routes");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_FALSE(body.empty());
        if (test_case.has_model_override) EXPECT_EQ(body.at("model"), "selected-render-model");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", test_case.command, "create", "--backend", "vllm",
            "--http-path", test_case.path, "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--request-json", test_case.request_body, "--api-key", "vllm-render-key", "--http-headers",
            R"({"X-Proxy-Token":"vllm-render-routes"})" };
        if (test_case.has_model_override) arguments.insert(arguments.end(), { "--model", "selected-render-model" });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.path;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_vllm_batch_chat_options_to_cli_request)
{
    const nlohmann::json expected_request{
        { "model", "selected-batch-model" },
        { "messages", nlohmann::json::array({
            nlohmann::json::array({ nlohmann::json{ { "role", "user" }, { "content", "first prompt" } } }),
            nlohmann::json::array({ nlohmann::json{ { "role", "user" }, { "content", "second prompt" } } }) }) },
        { "max_tokens", 12 }
    };
    const std::string response_body{ R"({"choices":[{"index":0,"message":{"role":"assistant","content":"first result"}},{"index":1,"message":{"role":"assistant","content":"second result"}}]})" };
    LoopbackHttpServer server{ [&expected_request, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions/batch");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-batch-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-batch-chat");
        EXPECT_EQ(nlohmann::json::parse(request.body()), expected_request);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "batch-chat", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "vllm-batch-key", "--http-headers",
        R"({"X-Proxy-Token":"vllm-batch-chat"})", "--model", "selected-batch-model", "--request-json",
        R"({"model":"body-model","messages":[[{"role":"user","content":"first prompt"}],[{"role":"user","content":"second prompt"}]],"max_tokens":12})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_anthropic_messages_and_count_tokens_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string request_body;
        std::string response_body;
        bool streaming{};
    };
    const std::vector<TestCase> cases{
        { "create", R"({"model":"vllm-anthropic-model","max_tokens":48,"messages":[{"role":"user","content":"summarize this"}],"temperature":0.2})",
            R"({"id":"msg_vllm_cli","type":"message","role":"assistant","content":[{"type":"text","text":"summary"}],"model":"vllm-anthropic-model","stop_reason":"end_turn"})" },
        { "count-tokens", R"({"model":"vllm-anthropic-model","messages":[{"role":"user","content":"count this"}]})",
            R"({"input_tokens":23,"context_management":{"original_input_tokens":27}})" },
        { "create", R"({"model":"vllm-anthropic-model","max_tokens":48,"messages":[{"role":"user","content":"summarize this"}],"stream":true})",
            "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_vllm_stream\",\"type\":\"message\",\"role\":\"assistant\",\"content\":[],\"model\":\"vllm-anthropic-model\",\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":10,\"output_tokens\":1}}}\n\n"
            "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"summary\"}}\n\n"
            "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":0}\n\n"
            "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\",\"stop_sequence\":null},\"usage\":{\"output_tokens\":1}}\n\n"
            "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n", true }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case = cases[request_index++];
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.action == "create" ? "/v1/messages" : "/v1/messages/count_tokens");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-anthropic-cli-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-anthropic-cli");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.request_body));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, test_case.streaming ? "text/event-stream" : "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        CommandLineArgs args{ "Hermit.exe", "messages", test_case.action, "--backend", "vllm", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--api-key", "vllm-anthropic-cli-key", "--http-headers",
            R"({"X-Proxy-Token":"vllm-anthropic-cli"})", "--request-json", test_case.request_body, "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        expected_output.append(test_case.response_body);
        if (!test_case.streaming)
            expected_output.push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_llama_cpp_model_list_api_key_to_cli_request)
{
    const nlohmann::json response_body{ { "object", "list" }, { "data", nlohmann::json::array({
        nlohmann::json{ { "id", "router-model" } } }) } };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-model-list-key");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "llama-model-list-key", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_model_list_target_to_cli_request)
{
    const nlohmann::json response_body{ { "object", "list" }, { "data", nlohmann::json::array({
        nlohmann::json{ { "id", "served-model" } } }) } };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models?source=cli");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-model-list-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-model-list");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--models-target", "/v1/models?source=cli", "--api-key", "vllm-model-list-key",
        "--http-headers", R"({"X-Proxy-Token":"vllm-model-list"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_anthropic_messages_to_cli_request)
{
    const nlohmann::json request_body{ { "model", "kobold-model" }, { "max_tokens", 48 },
        { "messages", nlohmann::json::array({ nlohmann::json{ { "role", "user" }, { "content", "summarize this" } } }) },
        { "temperature", 0.2 } };
    const std::string response_body{ R"({"id":"msg_kobold","type":"message","role":"assistant","content":[{"type":"text","text":"summary"}],"model":"kobold-model"})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/messages");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-anthropic-key");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-anthropic-messages");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "kobold-anthropic-key", "--request-json", request_body.dump(),
        "--http-headers", R"({"X-Proxy-Token":"kobold-anthropic-messages"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_anthropic_messages_to_cli_request)
{
    const nlohmann::json request_body{ { "model", "router-model" }, { "max_tokens", 48 },
        { "messages", nlohmann::json::array({ nlohmann::json{ { "role", "user" }, { "content", "summarize this" } } }) },
        { "temperature", 0.2 } };
    const std::string response_body{ R"({"id":"msg_router","type":"message","role":"assistant","content":[{"type":"text","text":"summary"}],"model":"router-model"})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/messages");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-anthropic-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-anthropic-messages");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "llama-anthropic-key", "--request-json", request_body.dump(),
        "--http-headers", R"({"X-Proxy-Token":"llama-anthropic-messages"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_anthropic_message_count_tokens_to_cli_request)
{
    const nlohmann::json request_body{ { "model", "router-model" },
        { "messages", nlohmann::json::array({ nlohmann::json{ { "role", "user" }, { "content", "count this" } } }) } };
    const std::string response_body{ R"({"input_tokens":23,"context_management":{"original_input_tokens":27}})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/messages/count_tokens");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-message-count-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-message-count");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "llama-message-count-key", "--request-json", request_body.dump(),
        "--http-headers", R"({"X-Proxy-Token":"llama-message-count"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_router_model_list_reload_to_cli_request)
{
    const nlohmann::json response_body{ { "data", nlohmann::json::array({
        nlohmann::json{ { "id", "ggml-org/model:Q4_K_M" }, { "path", "/models/ggml-org/model" },
            { "status", "loaded" } } }) } };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/models?reload=1");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-router-model-list-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-router-model-list");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--models-target", "/models?reload=1", "--api-key", "llama-router-model-list-key",
        "--http-headers", R"({"X-Proxy-Token":"llama-router-model-list"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_apply_template_options_to_cli_request)
{
    const nlohmann::json request_body{ { "model", "router-model" }, { "messages", nlohmann::json::array({
        nlohmann::json{ { "role", "user" }, { "content", "format this" } } }) }, { "temperature", 0.25 } };
    const std::string response_body{ R"({"prompt":"<|user|>format this<|assistant|>"})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/apply-template");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-apply-template-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-apply-template-proxy");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "apply-template", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--api-key", "llama-apply-template-key",
        "--http-headers", R"({"X-Proxy-Token":"llama-apply-template-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_health_check_routes_to_cli_requests)
{
    for (const auto& [path_option, expected_path] : std::array<std::pair<std::string_view, std::string_view>, 2>{
        std::pair{ std::string_view{}, std::string_view{ "/health" } },
        std::pair{ std::string_view{ "/v1/health" }, std::string_view{ "/v1/health" } } })
    {
        const std::string response_body{ R"({"status":"ok"})" };
        LoopbackHttpServer server{ [&expected_path](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), expected_path);
            EXPECT_TRUE(request.body().empty());
            EXPECT_EQ(request["X-Proxy-Token"], "llama-health-proxy");
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"status":"ok"})";
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "health", "check", "--backend", "llama-cpp", "--backend-host",
            "127.0.0.1", "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"llama-health-proxy"})" };
        if (!path_option.empty()) arguments.insert(arguments.end(), { "--http-path", std::string{ path_option } });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << expected_path;
        server.Finish();
        EXPECT_EQ(cout.str(), response_body + "\n") << expected_path;
    }
}

TEST(ExceptionSafeMain, maps_llama_cpp_router_model_management_to_cli_requests)
{
    const std::string response_body{ R"({"success":true})" };
    const nlohmann::json expected_body{ { "model", "ggml-org/model:Q4_K_M" } };
    for (const std::string& action : { "load", "unload" })
    {
        const std::string target{ action == "load" ? "/models/load" : "/models/unload" };
        LoopbackHttpServer server{ [&expected_body, &response_body, &target](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), target);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-router-model-key");
            EXPECT_EQ(request["X-Proxy-Token"], "llama-router-model-action");
            EXPECT_EQ(nlohmann::json::parse(request.body()), expected_body);
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--model", "ggml-org/model:Q4_K_M", "--api-key", "llama-router-model-key",
            "--http-headers", R"({"X-Proxy-Token":"llama-router-model-action"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << action;
        server.Finish();
        EXPECT_EQ(cout.str(), response_body + "\n") << action;
    }
}

TEST(ExceptionSafeMain, maps_llama_cpp_router_status_options_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string target;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "metrics", "/metrics?model=router-model", "# TYPE llamacpp:requests_processing gauge\nllamacpp:requests_processing 0\n" },
        { "properties", "/props?model=router-model",
            R"({"default_generation_settings":{"params":{"temperature":0.7}},"total_slots":2,"modalities":{"vision":true,"audio":false},"is_sleeping":false,"build_info":"revision"})" }
    };
    for (const TestCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_TRUE(request.body().empty());
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-router-status-key");
            EXPECT_EQ(request["X-Proxy-Token"], "llama-router-status");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type,
                test_case.action == "metrics" ? "text/plain; version=0.0.4" : "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "server", test_case.action, "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--model", "router-model", "--api-key", "llama-router-status-key",
            "--http-headers", R"({"X-Proxy-Token":"llama-router-status"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_llama_cpp_router_model_actions_to_cli_requests)
{
    const nlohmann::json download_body = nlohmann::json::parse(
        R"({"model":"ggml-org/model:Q4_K_M","sidecars":["mmproj","mtp"]})");
    const std::string download_response{ R"({"success":true})" };
    LoopbackHttpServer download_server{ [&download_body, &download_response](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/models");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-router-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-router-model");
        EXPECT_EQ(nlohmann::json::parse(request.body()), download_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = download_response;
        return response;
    } };
    CommandLineArgs download_args{ "Hermit.exe", "models", "download", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", download_server.port(), "--model-action-json", download_body.dump(), "--api-key", "llama-router-key",
        "--http-headers", R"({"X-Proxy-Token":"llama-router-model"})", "--logging-file", "" };
    const ScopedOstreamRedirect download_cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(download_args.argc(), download_args.argv()), 0);
    download_server.Finish();
    EXPECT_EQ(download_cout.str(), download_response + "\n");

    const std::string delete_response{ R"({"success":true})" };
    LoopbackHttpServer delete_server{ [&delete_response](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::delete_);
        EXPECT_EQ(request.target(), "/models?model=org/model:Q4%26K_M&sidecar=mmproj");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-router-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-router-model");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = delete_response;
        return response;
    } };
    CommandLineArgs delete_args{ "Hermit.exe", "models", "delete", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", delete_server.port(), "--model", "org/model:Q4&K_M", "--model-action-json", R"({"sidecar":"mmproj"})",
        "--api-key", "llama-router-key", "--http-headers", R"({"X-Proxy-Token":"llama-router-model"})", "--logging-file", "" };
    const ScopedOstreamRedirect delete_cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(delete_args.argc(), delete_args.argv()), 0);
    delete_server.Finish();
    EXPECT_EQ(delete_cout.str(), delete_response + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_vertex_ai_prediction_to_cli_request)
{
    const nlohmann::json request_body = nlohmann::json::parse(
        R"({"instances":[{"@requestFormat":"chatCompletions","messages":[{"role":"user","content":"hello"}]}],"parameters":{"temperature":0.2}})");
    const nlohmann::json response_body = nlohmann::json::parse(
        R"({"predictions":[{"choices":[{"message":{"role":"assistant","content":"vertex answer"}}]}]})");
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/predict");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json; charset=utf-8");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-vertex-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-vertex");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "vertex-ai", "predict", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--request-content-type",
        "application/json; charset=utf-8", "--api-key", "llama-vertex-key", "--http-headers",
        R"({"X-Proxy-Token":"llama-vertex"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, preserves_vertex_ai_partial_predictions_and_reports_failure)
{
    const std::string body{ R"({"predictions":[{"choices":[]},{"error":{"code":400,"type":"invalid_request_error","message":"invalid"}}]})" };
    LoopbackHttpServer server{ [&body](const LoopbackHttpServer::Request&)
    {
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = body;
        return response;
    } };
    CommandLineArgs args{ "hermit.exe", "vertex-ai", "predict", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"instances":[{"@requestFormat":"chatCompletions"},{"@requestFormat":"unknown"}]})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 1);
    server.Finish();
    EXPECT_EQ(cout.str(), body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_chat_control_model_to_cli_request)
{
    const std::string response_body{ R"({"success":true})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions/control");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("id"), "chatcmpl-123");
        EXPECT_EQ(body.at("action"), "reasoning_end");
        EXPECT_EQ(body.at("model"), "selected-router-model");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "chat-control", "reasoning-end", "--backend", "llama-cpp",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--model", "selected-router-model",
        "--request-json", R"({"id":"chatcmpl-123","action":"reasoning_end","model":"body-model"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_task_output_to_cli_request)
{
    const std::string response_body{ R"({"id":7,"conv_id":"chat","status":"running","output":"abc","next":5,"skipped":0})" };
    LoopbackHttpServer server{ [&](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/tools/tasks/output?conv_id=chat&id=7&from=2");
        EXPECT_EQ(request["X-Proxy-Token"], "task");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "hermit.exe", "server", "task-output", "--backend", "llama-cpp",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--request-json",
        R"({"conv_id":"chat","id":7,"from":2})", "--http-headers", R"({"X-Proxy-Token":"task"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_storage_settings_to_cli_requests)
{
    for (const bool write : { false, true })
    {
        const std::string response_body{ R"({"writable":true,"path":"ui.json","settings":{"theme":"dark"}})" };
        LoopbackHttpServer server{ [&](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), write ? boost::beast::http::verb::post : boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/storage/settings");
            EXPECT_EQ(request["X-Proxy-Token"], "storage");
            if (write) EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json({ {"theme", "dark"} }));
            else EXPECT_TRUE(request.body().empty());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "hermit.exe", "server", write ? "storage-settings-set" : "storage-settings-get",
            "--backend", "llama-cpp", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--http-headers", R"({"X-Proxy-Token":"storage"})", "--logging-file", "" };
        if (write) arguments.insert(arguments.end(), { "--request-json", R"({"theme":"dark"})" });
        std::vector<char*> argv;
        for (auto& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), response_body + "\n");
    }
}

TEST(ExceptionSafeMain, maps_llama_cpp_slot_cache_options_to_cli_requests)
{
    struct Case
    {
        std::string action;
        std::string response;
    };
    const std::vector<Case> cases{
        { "save", R"({"id_slot":3,"filename":"prompt-cache.bin","n_saved":20,"n_written":1024,"timings":{"save_ms":2.5}})" },
        { "restore", R"({"id_slot":3,"filename":"prompt-cache.bin","n_restored":20,"n_read":1024,"timings":{"restore_ms":3.0}})" },
        { "erase", R"({"id_slot":3,"n_erased":20})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/slots/3?action=" + test_case.action);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request["X-Proxy-Token"], "llama-slot-cache");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("model"), "router-model");
            if (test_case.action == "erase") EXPECT_FALSE(body.contains("filename"));
            else EXPECT_EQ(body.at("filename"), "prompt-cache.bin");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "slot-cache", test_case.action, "--backend", "llama-cpp",
            "--llama-cpp-slot-id", "3", "--model", "router-model", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--http-headers", R"({"X-Proxy-Token":"llama-slot-cache"})", "--logging-file", "" };
        if (test_case.action != "erase") arguments.insert(arguments.end(), { "--llama-cpp-slot-cache-file", "prompt-cache.bin" });
        std::vector<char*> argv;
        argv.reserve(arguments.size());
        for (std::string& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_llama_cpp_slot_availability_option_to_query)
{
    const std::string response_body{ R"([{"id":0,"is_processing":false}])" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/slots?fail_on_no_slot=1");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-slots");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "slots", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--llama-cpp-fail-on-no-slot", "--http-headers", R"({"X-Proxy-Token":"llama-slots"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_resumable_stream_session_options_to_cli_requests)
{
    struct Case
    {
        std::string action;
        std::string response;
    };
    const std::vector<Case> cases{
        { "resume", "data: resumed\n\n" },
        { "lookup", R"([{"conversation_id":"session 1","is_done":true,"total_bytes":20,"started_at":1,"completed_at":2}])" },
        { "cancel", "" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-session-token");
            EXPECT_EQ(request["X-Proxy-Token"], "llama-session");
            LoopbackHttpServer::Response response{ test_case.action == "cancel"
                ? boost::beast::http::status::no_content : boost::beast::http::status::ok, 11 };
            if (test_case.action == "resume")
            {
                EXPECT_EQ(request.method(), boost::beast::http::verb::get);
                EXPECT_EQ(request.target(), "/v1/stream?conv_id=session+1&from=17");
                response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
                response.body() = test_case.response;
            }
            else if (test_case.action == "lookup")
            {
                EXPECT_EQ(request.method(), boost::beast::http::verb::post);
                EXPECT_EQ(request.target(), "/v1/streams/lookup");
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
                EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(R"({"conversation_ids":["session 1"]})"));
                response.set(boost::beast::http::field::content_type, "application/json");
                response.body() = test_case.response;
            }
            else
            {
                EXPECT_EQ(request.method(), boost::beast::http::verb::delete_);
                EXPECT_EQ(request.target(), "/v1/stream?conv_id=session+1");
                EXPECT_TRUE(request.body().empty());
                response.body().clear();
            }
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "stream-session", test_case.action, "--backend", "llama-cpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "llama-session-token",
            "--http-headers", R"({"X-Proxy-Token":"llama-session"})", "--logging-file", "" };
        if (test_case.action == "resume") arguments.insert(arguments.end(), { "--llama-cpp-conversation-id", "session 1", "--llama-cpp-stream-offset", "17" });
        else if (test_case.action == "lookup") arguments.insert(arguments.end(), { "--request-json", R"({"conversation_ids":["session 1"]})" });
        else arguments.insert(arguments.end(), { "--llama-cpp-conversation-id", "session 1" });
        std::vector<char*> argv;
        argv.reserve(arguments.size());
        for (std::string& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0) << test_case.action;
        server.Finish();
        if (test_case.action == "resume") EXPECT_EQ(cout.str(), test_case.response) << test_case.action;
        else if (test_case.action == "lookup") EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action;
        else EXPECT_TRUE(cout.str().empty()) << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_realtime_transcription_options_to_cli_websocket_sessions)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto input_root{ temporary_directory.path() / "runtime-realtime-transcription-cli-test" };
    std::filesystem::create_directories(input_root / "inputs");
    {
        const std::string pcm{ "\x01\x02\x03\x04", 4 };
        std::ofstream audio{ input_root / "inputs" / "speech.pcm", std::ios::binary };
        ASSERT_TRUE(audio.is_open());
        audio.write(pcm.data(), static_cast<std::streamsize>(pcm.size()));
    }
    for (const std::string& backend : { "llama-cpp", "vllm" })
    {
        asio::io_context server_context;
        Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
        acceptor.non_blocking(true);
        const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
        bool received_expected_upgrade{};
        bool received_expected_audio{};
        bool client_closed{};
        std::exception_ptr server_error;
        std::thread server{ [&]
        {
            try
            {
                websocket::stream<beast::tcp_stream> socket{ server_context };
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
                const std::string expected_target{ backend == "llama-cpp"
                    ? "/v1/realtime?intent=transcription&model=realtime-router"
                    : "/v1/realtime" };
                received_expected_upgrade = upgrade_request.target() == expected_target
                    && upgrade_request["Authorization"] == "Bearer realtime-cli-key"
                    && upgrade_request["X-Proxy-Token"] == "realtime-cli";
                socket.accept(upgrade_request);
                const auto send_event = [&socket](const std::string& event)
                {
                    socket.text(true);
                    beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                    socket.write(asio::buffer(event));
                };
                const auto read_event = [&socket](beast::flat_buffer& buffer)
                {
                    beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                    socket.read(buffer);
                    const std::string data{ beast::buffers_to_string(buffer.data()) };
                    buffer.consume(buffer.size());
                    return nlohmann::json::parse(data);
                };
                beast::flat_buffer incoming;
                send_event(backend == "llama-cpp" ? R"({"type":"session.created"})"
                    : R"({"type":"session.created","id":"realtime-session"})");
                const nlohmann::json update = read_event(incoming);
                if (backend == "llama-cpp")
                {
                    received_expected_audio = update.at("type") == "session.update"
                        && update.at("session").at("type") == "transcription"
                        && update.at("session").at("audio").at("input").at("format").at("type") == "audio/pcm"
                        && update.at("session").at("audio").at("input").at("format").at("rate") == 8000;
                    send_event(R"({"type":"session.updated","session":{"audio":{"input":{"format":{"rate":8000}}}}})");
                    const nlohmann::json append = read_event(incoming);
                    const nlohmann::json commit = read_event(incoming);
                    received_expected_audio = received_expected_audio && append.at("type") == "input_audio_buffer.append"
                        && append.at("audio") == "AQIDBA==" && commit == nlohmann::json::object({ { "type", "input_audio_buffer.commit" }, { "final", true } });
                    send_event(R"({"type":"conversation.item.input_audio_transcription.delta","delta":"hello "})");
                    send_event(R"({"type":"conversation.item.input_audio_transcription.completed","transcript":"hello world"})");
                }
                else
                {
                    received_expected_audio = update == nlohmann::json::object({ { "type", "session.update" }, { "model", "realtime-asr" } });
                    const nlohmann::json initial_commit = read_event(incoming);
                    const nlohmann::json append = read_event(incoming);
                    const nlohmann::json final_commit = read_event(incoming);
                    received_expected_audio = received_expected_audio
                        && initial_commit == nlohmann::json::object({ { "type", "input_audio_buffer.commit" } })
                        && append.at("type") == "input_audio_buffer.append" && append.at("audio") == "AQIDBA=="
                        && final_commit == nlohmann::json::object({ { "type", "input_audio_buffer.commit" }, { "final", true } });
                    send_event(R"({"type":"transcription.delta","delta":"hello "})");
                    send_event(R"({"type":"transcription.done","text":"hello world","usage":{"input_tokens":2}})");
                }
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
        std::vector<std::string> arguments{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", backend,
            "--input-audio", "inputs/speech.pcm", "--backend-host", "127.0.0.1", "--backend-port", port,
            "--api-key", "realtime-cli-key", "--http-headers", R"({"X-Proxy-Token":"realtime-cli"})",
            "--path-base", input_root.string(), "--logging-file", "" };
        if (backend == "llama-cpp") arguments.insert(arguments.end(),
            { "--model", "realtime-router", "--llama-cpp-realtime-sample-rate", "8000" });
        else arguments.insert(arguments.end(), { "--model", "realtime-asr" });
        std::vector<char*> argv;
        argv.reserve(arguments.size());
        for (std::string& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };

        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0) << backend;
        server.join();
        if (server_error)
        {
            try { std::rethrow_exception(server_error); }
            catch (const std::exception& error) { FAIL() << backend << " realtime WebSocket loopback server: " << error.what(); }
        }
        EXPECT_TRUE(received_expected_upgrade) << backend;
        EXPECT_TRUE(received_expected_audio) << backend;
        EXPECT_TRUE(client_closed) << backend;
        EXPECT_EQ(cout.str(), "hello \n") << backend;
    }
}

