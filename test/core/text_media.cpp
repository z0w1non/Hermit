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
#include "lru_impl.hpp"
#include "log.hpp"
#include "media_config.hpp"
#include "parser.hpp"
#include "runtime.hpp"
#include "sd_gradio_api_internal.hpp"
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ExceptionSafeMain, maps_koboldcpp_abort_and_logprob_actions_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        boost::beast::http::verb method;
        std::string body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "abort", boost::beast::http::verb::post, R"({"genkey":"request-42"})", R"({"success":"true","done":"true"})" },
        { "logprobs", boost::beast::http::verb::get, "", R"({"logprobs":null})" },
        { "logprobs", boost::beast::http::verb::post, R"({"genkey":"request-42"})", R"({"logprobs":{"tokens":["hello"]}})" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), test_case.method);
        EXPECT_EQ(request.target(), test_case.action == "abort" ? "/api/extra/abort" : "/api/extra/last_logprobs");
        EXPECT_EQ(request.body(), test_case.body);
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-generation-key");
        EXPECT_EQ(request["X-Proxy-Token"], "generation-actions-cli");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generation", test_case.action, "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "kobold-generation-key",
            "--http-headers", R"({"X-Proxy-Token":"generation-actions-cli"})" };
        if (!test_case.body.empty()) arguments.insert(arguments.end(), { "--request-json", test_case.body });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, streams_koboldcpp_ollama_compatible_native_generate_records)
{
    const std::string response_body{
        "{\"model\":\"model\",\"created_at\":\"2026-12-09T00:00:00Z\",\"response\":\"first\",\"done\":false}\n"
        "{\"model\":\"model\",\"created_at\":\"2026-12-09T00:00:00Z\",\"response\":\"second\",\"done\":true,\"prompt_eval_count\":1,\"eval_count\":2}\n" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/generate");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-password");
        EXPECT_TRUE(nlohmann::json::parse(request.body()).at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/x-ndjson");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "native-generate", "create", "--backend", "koboldcpp",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "kobold-password",
        "--request-json", R"({"model":"model","prompt":"hello","stream":true})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body);
}

TEST(ExceptionSafeMain, streams_koboldcpp_ollama_compatible_native_chat_records)
{
    const nlohmann::json request_body{
        { "model", "selected-model" },
        { "messages", nlohmann::json::array({ nlohmann::json{
            { "role", "user" }, { "content", "Say hello." }
        } }) },
        { "tools", nlohmann::json::array({ nlohmann::json{
            { "type", "function" }, { "function", { { "name", "lookup" }, { "parameters", { { "type", "object" } } } } }
        } }) },
        { "stream", true },
        { "keep_alive", "5m" },
        { "options", { { "num_ctx", 4096 }, { "temperature", 0.2 } } },
        { "vendor_extension", { { "keep", true } } }
    };
    const std::string response_body{
        R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","message":{"role":"assistant","content":"Hello"},"done":false})" "\n"
        R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","message":{"role":"assistant","content":""},"done":true,"done_reason":"stop","prompt_eval_count":1,"eval_count":1})" "\n"
    };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/chat");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-native-chat-stream");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/x-ndjson");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "native-chat", "create", "--backend", "koboldcpp",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "kobold-password",
        "--http-headers", R"({"X-Proxy-Token":"kobold-native-chat-stream"})", "--request-json", request_body.dump(),
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body);
}

TEST(ExceptionSafeMain, streams_koboldcpp_native_generation_request_to_cli)
{
    const std::string response_body{ "event: message\ndata: {\"token\":\"hello\",\"finish_reason\":null}\n\n"
        "event: message\ndata: {\"token\":\"\",\"finish_reason\":\"length\"}\n\n" };
    const nlohmann::json request_body{ { "prompt", "hello" }, { "max_length", 24 }, { "temperature", 0.35 },
        { "top_p", 0.8 }, { "sampler_seed", 9 }, { "sampler_order", nlohmann::json::array({ 0, 1, 2, 3, 4, 5 }) },
        { "vendor_extension", { { "retain", true } } } };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/extra/generate/stream");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-stream-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-stream");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generation", "stream", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--api-key", "kobold-stream-password",
        "--http-headers", R"({"X-Proxy-Token":"kobold-stream"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body);
}

TEST(ExceptionSafeMain, saves_ollama_shared_generation_to_output_file)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-ollama-shared-generation-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json; charset=UTF-8");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-completions-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-completions");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (body.value("echo", false))
            response.body() = body.at("prompt") == "hello"
                ? R"({"usage":{"prompt_tokens":1}})"
                : R"({"usage":{"prompt_tokens":2}})";
        else
        {
            EXPECT_EQ(body.at("prompt"), "hello");
            EXPECT_EQ(body.at("max_tokens"), 12);
            EXPECT_FALSE(body.at("stream").get<bool>());
            EXPECT_EQ(body.at("seed"), 42);
            EXPECT_EQ(body.at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
            EXPECT_DOUBLE_EQ(body.at("frequency_penalty").get<double>(), 0.3);
            EXPECT_DOUBLE_EQ(body.at("presence_penalty").get<double>(), -0.2);
            response.body() = R"({"choices":[{"text":"ollama answer"}]})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--completions-target", "/v1/completions", "--prompt", "hello", "--max-tokens", "12", "--seed", "42",
        "--stop-sequence", "END", "<DONE>", "--frequency-penalty", "0.3", "--presence-penalty", "-0.2",
        "--api-key", "ollama-completions-key", "--http-headers", R"({"X-Proxy-Token":"ollama-completions"})",
        "--min-completion-tokens", "1",
        "--output-file", "answers/result.txt", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "answers" / "result.txt", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "ollama answer");
}

TEST(ExceptionSafeMain, maps_ollama_native_generation_seed_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-ollama-native-seed-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    std::size_t token_count_requests{};
    std::size_t generation_requests{};
    LoopbackHttpServer server{ [&token_count_requests, &generation_requests](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/generate");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-native-seed");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("options").at("seed"), 42);
        EXPECT_EQ(body.at("options").at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
        EXPECT_DOUBLE_EQ(body.at("options").at("frequency_penalty").get<double>(), 0.3);
        EXPECT_DOUBLE_EQ(body.at("options").at("presence_penalty").get<double>(), -0.2);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        if (body.at("options").at("num_predict") == 0)
        {
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json; charset=UTF-8");
            EXPECT_FALSE(body.at("stream").get<bool>());
            response.set(boost::beast::http::field::content_type, "application/json");
            ++token_count_requests;
            EXPECT_EQ(body.at("options").at("num_ctx"), 8192);
            EXPECT_EQ(body.at("options").at("num_batch"), 512);
            EXPECT_EQ(body.at("options").at("num_gpu"), -1);
            EXPECT_EQ(body.at("options").at("main_gpu"), 1);
            EXPECT_FALSE(body.at("options").at("use_mmap").get<bool>());
            EXPECT_EQ(body.at("options").at("num_thread"), 0);
            EXPECT_FALSE(body.at("options").contains("num_keep"));
            EXPECT_FALSE(body.at("options").contains("draft_num_predict"));
            EXPECT_FALSE(body.at("options").contains("top_k"));
            EXPECT_FALSE(body.at("options").contains("min_p"));
            EXPECT_FALSE(body.at("options").contains("typical_p"));
            EXPECT_FALSE(body.at("options").contains("repeat_last_n"));
            EXPECT_FALSE(body.at("options").contains("repeat_penalty"));
            response.body() = body.at("prompt") == "hello" ? R"({"prompt_eval_count":1})" : R"({"prompt_eval_count":2})";
        }
        else
        {
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_FALSE(body.contains("stream"));
            response.set(boost::beast::http::field::content_type, "application/x-ndjson");
            ++generation_requests;
            EXPECT_EQ(body.at("prompt"), "hello");
            EXPECT_EQ(body.at("options").at("num_predict"), 12);
            EXPECT_EQ(body.at("options").at("num_ctx"), 8192);
            EXPECT_EQ(body.at("options").at("num_batch"), 512);
            EXPECT_EQ(body.at("options").at("num_gpu"), -1);
            EXPECT_EQ(body.at("options").at("main_gpu"), 1);
            EXPECT_FALSE(body.at("options").at("use_mmap").get<bool>());
            EXPECT_EQ(body.at("options").at("num_thread"), 0);
            EXPECT_EQ(body.at("options").at("num_keep"), -1);
            EXPECT_EQ(body.at("options").at("draft_num_predict"), 4);
            EXPECT_EQ(body.at("options").at("top_k"), 40);
            EXPECT_DOUBLE_EQ(body.at("options").at("min_p").get<double>(), 0.05);
            EXPECT_DOUBLE_EQ(body.at("options").at("typical_p").get<double>(), 0.65);
            EXPECT_EQ(body.at("options").at("repeat_last_n"), 32);
            EXPECT_DOUBLE_EQ(body.at("options").at("repeat_penalty").get<double>(), 1.1);
            response.body() = R"({"model":"test","created_at":"now","response":"native answer","done":true})" "\n";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--prompt", "hello", "--max-tokens", "12", "--seed", "42",
        "--ollama-num-ctx", "8192", "--ollama-num-batch", "512", "--ollama-num-gpu", "-1",
        "--ollama-main-gpu", "1", "--ollama-use-mmap=false", "--ollama-num-thread", "0",
        "--ollama-num-keep", "-1", "--ollama-draft-num-predict", "4",
        "--stop-sequence", "END", "<DONE>", "--frequency-penalty", "0.3", "--presence-penalty", "-0.2",
        "--top-k", "40", "--min-p", "0.05", "--typical-p", "0.65", "--ollama-repeat-last-n", "32",
        "--ollama-repeat-penalty", "1.1",
        "--http-headers", R"({"X-Proxy-Token":"ollama-native-seed"})", "--min-completion-tokens", "1",
        "--max-completion-iterations", "1",
        "--output-file", "answer.txt", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_GT(token_count_requests, 0U);
    EXPECT_EQ(generation_requests, 1U);
    std::ifstream output{ output_root / "answer.txt", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "native answer");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_native_options_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-textgen-native-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::size_t token_count_requests{};
    std::size_t generation_requests{};
    LoopbackHttpServer server{ [&token_count_requests, &generation_requests](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json; charset=UTF-8");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-options");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request.target() == "/v1/internal/token-count")
        {
            ++token_count_requests;
            const std::string text{ body.at("text").get<std::string>() };
            response.body() = text == "prompt" ? R"({"length":1})" : R"({"length":2})";
        }
        else
        {
            ++generation_requests;
            EXPECT_EQ(request.target(), "/v1/completions");
            EXPECT_EQ(body.at("prompt"), "prompt");
            EXPECT_EQ(body.at("max_tokens"), 16);
            EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.65);
            EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.82);
            EXPECT_EQ(body.at("seed"), 42);
            EXPECT_EQ(body.at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
            EXPECT_DOUBLE_EQ(body.at("frequency_penalty").get<double>(), 0.3);
            EXPECT_DOUBLE_EQ(body.at("presence_penalty").get<double>(), -0.2);
            EXPECT_DOUBLE_EQ(body.at("repetition_penalty").get<double>(), 1.2);
            EXPECT_EQ(body.at("repetition_penalty_range"), 32);
            EXPECT_EQ(body.at("top_k"), 40);
            EXPECT_DOUBLE_EQ(body.at("tfs").get<double>(), 0.8);
            EXPECT_DOUBLE_EQ(body.at("top_a").get<double>(), 0.4);
            EXPECT_DOUBLE_EQ(body.at("top_n_sigma").get<double>(), 0.6);
            EXPECT_DOUBLE_EQ(body.at("dynatemp_exponent").get<double>(), 1.4);
            EXPECT_DOUBLE_EQ(body.at("smoothing_factor").get<double>(), 0.3);
            EXPECT_DOUBLE_EQ(body.at("min_p").get<double>(), 0.12);
            EXPECT_DOUBLE_EQ(body.at("typical_p").get<double>(), 0.9);
            EXPECT_DOUBLE_EQ(body.at("xtc_threshold").get<double>(), 0.5);
            EXPECT_DOUBLE_EQ(body.at("xtc_probability").get<double>(), 0.25);
            EXPECT_DOUBLE_EQ(body.at("dry_multiplier").get<double>(), 0.9);
            EXPECT_EQ(body.at("dry_allowed_length"), 4);
            EXPECT_DOUBLE_EQ(body.at("dry_base").get<double>(), 1.8);
            EXPECT_TRUE(body.at("dry_sequence_breakers").is_string());
            EXPECT_EQ(nlohmann::json::parse(body.at("dry_sequence_breakers").get<std::string>()),
                nlohmann::json::array({ "STOP", "END" }));
            EXPECT_TRUE(body.at("ban_eos_token").get<bool>());
            EXPECT_DOUBLE_EQ(body.at("guidance_scale").get<double>(), 1.3);
            EXPECT_TRUE(body.at("echo").get<bool>());
            EXPECT_EQ(body.at("logprobs"), 2);
            EXPECT_EQ(body.at("n"), 1);
            EXPECT_EQ(body.at("suffix"), "suffix");
            EXPECT_DOUBLE_EQ(body.at("dynatemp_low").get<double>(), 0.7);
            EXPECT_DOUBLE_EQ(body.at("dynatemp_high").get<double>(), 1.3);
            EXPECT_DOUBLE_EQ(body.at("smoothing_curve").get<double>(), 2.5);
            EXPECT_DOUBLE_EQ(body.at("epsilon_cutoff").get<double>(), 0.0003);
            EXPECT_DOUBLE_EQ(body.at("eta_cutoff").get<double>(), 0.0005);
            EXPECT_DOUBLE_EQ(body.at("encoder_repetition_penalty").get<double>(), 1.1);
            EXPECT_EQ(body.at("no_repeat_ngram_size"), 3);
            EXPECT_DOUBLE_EQ(body.at("penalty_alpha").get<double>(), 0.6);
            EXPECT_EQ(body.at("prompt_lookup_num_tokens"), 4);
            EXPECT_FALSE(body.at("do_sample").get<bool>());
            EXPECT_TRUE(body.at("dynamic_temperature").get<bool>());
            EXPECT_TRUE(body.at("temperature_last").get<bool>());
            EXPECT_TRUE(body.at("auto_max_new_tokens").get<bool>());
            EXPECT_TRUE(body.at("add_bos_token").get<bool>());
            EXPECT_FALSE(body.at("skip_special_tokens").get<bool>());
            EXPECT_TRUE(body.at("static_cache").get<bool>());
            EXPECT_EQ(body.at("truncation_length"), 2048);
            EXPECT_EQ(body.at("sampler_priority"), nlohmann::json::array({ "top_p", "temperature" }));
            EXPECT_EQ(body.at("custom_token_bans"), "forbidden");
            EXPECT_EQ(body.at("grammar_string"), "root ::= \"ok\"");
            response.body() = R"({"choices":[{"text":"answer"}]})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--prompt", "prompt", "--output-file", "answers/result.txt", "--max-tokens", "16", "--seed", "42",
        "--temperature", "0.65", "--top-p", "0.82", "--top-k", "40", "--tail-free-sampling", "0.8", "--top-a", "0.4",
        "--top-n-sigma", "0.6", "--repetition-penalty", "1.2", "--repetition-penalty-range", "32",
        "--dynamic-temperature-exponent", "1.4", "--smoothing-factor", "0.3", "--min-p", "0.12", "--typical-p", "0.9",
        "--xtc-threshold", "0.5", "--xtc-probability", "0.25", "--dry-multiplier", "0.9", "--dry-allowed-length", "4",
        "--dry-base", "1.8", "--dry-sequence-breakers", "STOP", "END", "--ban-end-of-sequence-token", "--guidance-scale", "1.3",
        "--stop-sequence", "END", "<DONE>", "--frequency-penalty", "0.3", "--presence-penalty", "-0.2",
        "--text-generation-webui-echo", "--text-generation-webui-logprobs", "2", "--text-generation-webui-response-count", "1",
        "--text-generation-webui-suffix", "suffix", "--text-generation-webui-dynamic-temperature-low", "0.7",
        "--text-generation-webui-dynamic-temperature-high", "1.3", "--text-generation-webui-sampling-enabled", "false",
        "--text-generation-webui-smoothing-curve", "2.5", "--text-generation-webui-epsilon-cutoff", "0.0003",
        "--text-generation-webui-eta-cutoff", "0.0005", "--text-generation-webui-encoder-repetition-penalty", "1.1",
        "--text-generation-webui-no-repeat-ngram-size", "3", "--text-generation-webui-penalty-alpha", "0.6",
        "--text-generation-webui-prompt-lookup-token-count", "4",
        "--text-generation-webui-dynamic-temperature", "--text-generation-webui-temperature-last",
        "--text-generation-webui-auto-max-new-tokens", "--text-generation-webui-add-bos-token",
        "--text-generation-webui-static-cache", "--text-generation-webui-truncation-length", "2048",
        "--text-generation-webui-skip-special-tokens", "false", "--text-generation-webui-sampler-priority", "top_p", "temperature",
        "--text-generation-webui-custom-token-bans", "forbidden", "--text-generation-webui-grammar-string", "root ::= \"ok\"",
        "--api-key", "textgen-key", "--http-headers", R"({"X-Proxy-Token":"textgen-options"})", "--min-completion-tokens", "1",
        "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(token_count_requests, 3U);
    EXPECT_EQ(generation_requests, 1U);
    const std::filesystem::path output_path{ output_root / "answers" / "result.txt" };
    std::ifstream output{ output_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << output_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "answer");
}

TEST(ExceptionSafeMain, streams_text_generation_webui_completions_from_cli)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-textgen-stream-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);
    std::size_t token_count_requests{};
    std::size_t stream_requests{};
    LoopbackHttpServer server{ [&token_count_requests, &stream_requests](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-stream");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        if (request.target() == "/custom-token-count")
        {
            ++token_count_requests;
            const nlohmann::json body = nlohmann::json::parse(request.body());
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = body.at("text") == "prompt" ? R"({"length":1})" : R"({"length":2})";
            return response;
        }

        ++stream_requests;
        EXPECT_EQ(request.target(), "/v1/completions");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_TRUE(body.at("stream").get<bool>());
        EXPECT_FALSE(body.contains("n"));
        EXPECT_EQ(body.at("prompt"), "prompt<prefix>");
        EXPECT_EQ(body.at("max_tokens"), 8);
        response.set(boost::beast::http::field::content_type, "text/event-stream");
        response.body() = "data: {\"id\":\"cmpl-1\",\"object\":\"text_completion\",\"created\":1,\"model\":\"loaded\","
            "\"choices\":[{\"text\":\"<think>hidden</think>```snippet.py\\nprint('answer')\\n```\",\"index\":0,\"finish_reason\":\"stop\"}]}\n\n"
            "data: [DONE]\n\n";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--prompt", "{{label}}",
        "--variable", "label=prompt",
        "--max-tokens", "8", "--text-generation-webui-stream",
        "--token-count-target", "/custom-token-count",
        "--api-key", "textgen-stream-key", "--http-headers", R"({"X-Proxy-Token":"textgen-stream"})",
        "--generation-prefix", "<prefix>", "--generation-suffix", "<suffix>",
        "--strip-section-start", "<think>", "--strip-section-end", "</think>",
        "--min-completion-tokens", "1", "--max-completion-iterations", "1", "--output-file", "answer.txt",
        "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_GT(token_count_requests, 0U);
    EXPECT_EQ(stream_requests, 1U);
    std::ifstream output{ output_root / "answer.txt", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    const std::string generated{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} };
    EXPECT_EQ(generated, "<prefix>```snippet.py\r\nprint('answer')\r\n```<suffix>");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_chat_options_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-textgen-chat-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-chat-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-chat-options");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("max_tokens"), 16);
        EXPECT_EQ(body.at("seed"), 42);
        EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.65);
        EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.82);
        EXPECT_EQ(body.at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
        EXPECT_DOUBLE_EQ(body.at("frequency_penalty").get<double>(), 0.3);
        EXPECT_DOUBLE_EQ(body.at("presence_penalty").get<double>(), -0.2);
        EXPECT_DOUBLE_EQ(body.at("tfs").get<double>(), 0.8);
        EXPECT_DOUBLE_EQ(body.at("top_a").get<double>(), 0.4);
        EXPECT_EQ(body.at("top_k"), 40);
        EXPECT_DOUBLE_EQ(body.at("top_n_sigma").get<double>(), 0.6);
        EXPECT_DOUBLE_EQ(body.at("repetition_penalty").get<double>(), 1.2);
        EXPECT_EQ(body.at("repetition_penalty_range"), 32);
        EXPECT_DOUBLE_EQ(body.at("dynatemp_exponent").get<double>(), 1.4);
        EXPECT_DOUBLE_EQ(body.at("smoothing_factor").get<double>(), 0.3);
        EXPECT_DOUBLE_EQ(body.at("min_p").get<double>(), 0.12);
        EXPECT_DOUBLE_EQ(body.at("typical_p").get<double>(), 0.9);
        EXPECT_DOUBLE_EQ(body.at("xtc_threshold").get<double>(), 0.5);
        EXPECT_DOUBLE_EQ(body.at("xtc_probability").get<double>(), 0.25);
        EXPECT_DOUBLE_EQ(body.at("dry_multiplier").get<double>(), 0.9);
        EXPECT_EQ(body.at("dry_allowed_length"), 4);
        EXPECT_DOUBLE_EQ(body.at("dry_base").get<double>(), 1.8);
        EXPECT_EQ(nlohmann::json::parse(body.at("dry_sequence_breakers").get<std::string>()),
            nlohmann::json::array({ "STOP", "END" }));
        EXPECT_TRUE(body.at("ban_eos_token").get<bool>());
        EXPECT_DOUBLE_EQ(body.at("guidance_scale").get<double>(), 1.3);
        EXPECT_DOUBLE_EQ(body.at("dynatemp_low").get<double>(), 0.7);
        EXPECT_DOUBLE_EQ(body.at("dynatemp_high").get<double>(), 1.3);
        EXPECT_DOUBLE_EQ(body.at("smoothing_curve").get<double>(), 2.5);
        EXPECT_DOUBLE_EQ(body.at("epsilon_cutoff").get<double>(), 0.0003);
        EXPECT_DOUBLE_EQ(body.at("eta_cutoff").get<double>(), 0.0005);
        EXPECT_DOUBLE_EQ(body.at("encoder_repetition_penalty").get<double>(), 1.1);
        EXPECT_EQ(body.at("no_repeat_ngram_size"), 3);
        EXPECT_DOUBLE_EQ(body.at("penalty_alpha").get<double>(), 0.6);
        EXPECT_EQ(body.at("prompt_lookup_num_tokens"), 4);
        EXPECT_FALSE(body.at("do_sample").get<bool>());
        EXPECT_TRUE(body.at("dynamic_temperature").get<bool>());
        EXPECT_TRUE(body.at("temperature_last").get<bool>());
        EXPECT_TRUE(body.at("auto_max_new_tokens").get<bool>());
        EXPECT_TRUE(body.at("add_bos_token").get<bool>());
        EXPECT_FALSE(body.at("skip_special_tokens").get<bool>());
        EXPECT_TRUE(body.at("static_cache").get<bool>());
        EXPECT_EQ(body.at("truncation_length"), 2048);
        EXPECT_EQ(body.at("sampler_priority"), nlohmann::json::array({ "top_p", "temperature" }));
        EXPECT_EQ(body.at("custom_token_bans"), "forbidden");
        EXPECT_EQ(body.at("grammar_string"), "root ::= \"ok\"");
        EXPECT_EQ(body.at("negative_prompt"), "avoid this");
        EXPECT_EQ(body.at("messages").at(0).at("role"), "user");
        EXPECT_EQ(body.at("messages").at(0).at("content").at(0).at("text"), "hello");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"choices":[{"message":{"content":"answer"}}]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--generation-mode", "chat-completions", "--prompt", "hello",
        "--max-tokens", "16", "--seed", "42", "--temperature", "0.65", "--top-p", "0.82", "--stop-sequence", "END", "<DONE>",
        "--frequency-penalty", "0.3", "--presence-penalty", "-0.2", "--tail-free-sampling", "0.8", "--top-a", "0.4",
        "--top-k", "40", "--top-n-sigma", "0.6", "--repetition-penalty", "1.2", "--repetition-penalty-range", "32",
        "--dynamic-temperature-exponent", "1.4", "--smoothing-factor", "0.3", "--min-p", "0.12", "--typical-p", "0.9",
        "--xtc-threshold", "0.5",
        "--xtc-probability", "0.25", "--dry-multiplier", "0.9", "--dry-allowed-length", "4", "--dry-base", "1.8",
        "--dry-sequence-breakers", "STOP", "END", "--ban-end-of-sequence-token", "--guidance-scale", "1.3",
        "--text-generation-webui-dynamic-temperature-low", "0.7", "--text-generation-webui-dynamic-temperature-high", "1.3",
        "--text-generation-webui-sampling-enabled", "false", "--text-generation-webui-smoothing-curve", "2.5",
        "--text-generation-webui-epsilon-cutoff", "0.0003", "--text-generation-webui-eta-cutoff", "0.0005",
        "--text-generation-webui-encoder-repetition-penalty", "1.1", "--text-generation-webui-no-repeat-ngram-size", "3",
        "--text-generation-webui-penalty-alpha", "0.6", "--text-generation-webui-prompt-lookup-token-count", "4",
        "--text-generation-webui-dynamic-temperature",
        "--text-generation-webui-temperature-last", "--text-generation-webui-auto-max-new-tokens", "--text-generation-webui-add-bos-token",
        "--text-generation-webui-skip-special-tokens", "false", "--text-generation-webui-static-cache",
        "--text-generation-webui-truncation-length", "2048", "--text-generation-webui-sampler-priority", "top_p", "temperature",
        "--text-generation-webui-custom-token-bans", "forbidden", "--text-generation-webui-grammar-string", "root ::= \"ok\"",
        "--text-generation-webui-negative-prompt", "avoid this", "--api-key", "textgen-chat-key",
        "--http-headers", R"({"X-Proxy-Token":"textgen-chat-options"})", "--chat-file", "chat.json",
        "--output-file", "answer.txt", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    const std::filesystem::path output_path{ output_root / "answer.txt" };
    std::ifstream output{ output_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << output_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "answer");
}

TEST(ExceptionSafeMain, maps_shared_multimodal_image_to_chat_requests_for_all_text_backends)
{
    const std::vector<std::string> backends{
        "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama"
    };
    for (const std::string& backend : backends)
    {
        const std::string chat_target{ backend == "ollama" ? "/v1/chat/completions" : "/custom/chat-completions" };
        const std::filesystem::path output_root{ std::filesystem::current_path() / ("runtime-shared-image-" + backend + "-test") };
        std::filesystem::remove_all(output_root);
        std::filesystem::create_directories(output_root);
        struct Cleanup
        {
            std::filesystem::path path;
            ~Cleanup() { std::filesystem::remove_all(path); }
        } cleanup{ output_root };
        {
            std::ofstream image{ output_root / "input.png", std::ios::binary };
            ASSERT_TRUE(image.is_open());
            image << "png-bytes";
        }
        {
            std::ofstream prompt{ output_root / "prompt.txt", std::ios::binary };
            ASSERT_TRUE(prompt.is_open());
            prompt << "{{iteration}}|{{N}}|{{label}}";
        }
        {
            std::ofstream chat{ output_root / "chat-history.txt", std::ios::binary };
            ASSERT_TRUE(chat.is_open());
            chat << R"([{"role":"system","content":"seeded history"}])";
        }
        std::size_t request_count{};
        LoopbackHttpServer server{ [&backend, &chat_target, &request_count](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post) << backend;
            EXPECT_EQ(request.target(), chat_target) << backend;
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer shared-image-key") << backend;
            EXPECT_EQ(request["X-Proxy-Token"], "shared-image-options") << backend;
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("seed"), 42) << backend;
            if (backend == "koboldcpp") EXPECT_EQ(body.at("sampler_seed"), 42);
            EXPECT_EQ(body.at("messages").size(), request_count == 0U ? 2U : 4U) << backend;
            EXPECT_EQ(body.at("messages").at(0).at("content"), "seeded history") << backend;
            if (request_count > 0U)
                EXPECT_EQ(body.at("messages").at(2).at("content"), "image described\n```snippet.py\nprint('image')\n```") << backend;
            const nlohmann::json& content{ body.at("messages").back().at("content") };
            EXPECT_EQ(content.at(0).at("text"), request_count == 0U ? "1||known" : "2||known") << backend;
            ++request_count;
            EXPECT_EQ(content.at(1).at("type"), "image_url") << backend;
            EXPECT_EQ(content.at(1).at("image_url").at("url"), "data:image/png;base64,cG5nLWJ5dGVz") << backend;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"choices":[{"message":{"content":"<think>hidden</think>image described\n```snippet.py\nprint('image')\n```"}}]})";
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", backend, "--iteration-count", "2", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--generation-mode", "chat-completions", "--prompt-file", "prompt.txt",
            "--variable", "label=known",
            "--input-image", "input.png", "--seed", "42", "--chat-completions-target", chat_target,
            "--api-key", "shared-image-key", "--http-headers", R"({"X-Proxy-Token":"shared-image-options"})",
            "--strip-section-start", "<think>", "--strip-section-end", "</think>",
            "--chat-file", "chat-history", "--output-file", "answer.txt", "--path-base", output_root.string(), "--logging-file", "" };
        if (backend == "koboldcpp") arguments.insert(arguments.end(), {
            "--koboldcpp-max-context-length", "8192", "--max-tokens", "16" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << backend;
        server.Finish();
        EXPECT_EQ(request_count, 2U) << backend;
        const std::filesystem::path output_path{ output_root / "answer.txt" };
        std::ifstream output{ output_path, std::ios::binary };
        ASSERT_TRUE(output.is_open()) << backend << ": " << output_path;
        const std::string extracted_markdown{ "image described\r\n```snippet.py\r\nprint('image')\r\n```" };
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
            extracted_markdown + extracted_markdown) << backend;
    }
}

TEST(ExceptionSafeMain, maps_shared_multimodal_audio_to_chat_requests_for_supported_text_backends)
{
    const std::vector<std::string> backends{ "koboldcpp", "llama-cpp", "ollama", "vllm" };
    for (const std::string& backend : backends)
    {
        const std::filesystem::path output_root{ std::filesystem::current_path() / ("runtime-shared-audio-" + backend + "-test") };
        std::filesystem::remove_all(output_root);
        std::filesystem::create_directories(output_root);
        struct Cleanup
        {
            std::filesystem::path path;
            ~Cleanup() { std::filesystem::remove_all(path); }
        } cleanup{ output_root };
        {
            std::ofstream audio{ output_root / "input.wav", std::ios::binary };
            ASSERT_TRUE(audio.is_open());
            audio.write("\x01\x02\x03\x04", 4);
        }
        LoopbackHttpServer server{ [&backend](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post) << backend;
            EXPECT_EQ(request.target(), "/v1/chat/completions") << backend;
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer shared-audio-key") << backend;
            EXPECT_EQ(request["X-Proxy-Token"], "shared-audio-options") << backend;
            const nlohmann::json body = nlohmann::json::parse(request.body());
            const nlohmann::json& content{ body.at("messages").at(0).at("content") };
            EXPECT_EQ(content.at(0).at("text"), "transcribe audio") << backend;
            EXPECT_EQ(content.at(1).at("type"), "input_audio") << backend;
            const nlohmann::json& input_audio{ content.at(1).at("input_audio") };
            EXPECT_EQ(input_audio.at("data"), "AQIDBA==") << backend;
            if (backend == "vllm") EXPECT_EQ(input_audio.at("format"), "wav");
            else EXPECT_FALSE(input_audio.contains("format")) << backend;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"choices":[{"message":{"content":"audio transcribed"}}]})";
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", backend, "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--generation-mode", "chat-completions", "--prompt", "transcribe audio",
            "--input-audio", "input.wav", "--chat-completions-target", "/v1/chat/completions",
            "--api-key", "shared-audio-key", "--http-headers", R"({"X-Proxy-Token":"shared-audio-options"})",
            "--chat-file", "chat.json", "--output-file", "answer.txt", "--path-base", output_root.string(), "--logging-file", "" };
        if (backend == "koboldcpp") arguments.insert(arguments.end(), {
            "--koboldcpp-max-context-length", "8192", "--max-tokens", "16" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << backend;
        server.Finish();
        const std::filesystem::path output_path{ output_root / "answer.txt" };
        std::ifstream output{ output_path, std::ios::binary };
        ASSERT_TRUE(output.is_open()) << backend << ": " << output_path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "audio transcribed") << backend;
    }
}

TEST(ExceptionSafeMain, maps_shared_multimodal_video_to_chat_requests_for_supported_text_backends)
{
    const std::vector<std::string> backends{ "llama-cpp", "vllm" };
    for (const std::string& backend : backends)
    {
        const std::filesystem::path output_root{ std::filesystem::current_path() / ("runtime-shared-video-" + backend + "-test") };
        std::filesystem::remove_all(output_root);
        std::filesystem::create_directories(output_root);
        struct Cleanup
        {
            std::filesystem::path path;
            ~Cleanup() { std::filesystem::remove_all(path); }
        } cleanup{ output_root };
        {
            std::ofstream video{ output_root / "input.mp4", std::ios::binary };
            ASSERT_TRUE(video.is_open());
            video << "video-bytes";
        }
        LoopbackHttpServer server{ [&backend](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post) << backend;
            EXPECT_EQ(request.target(), "/v1/chat/completions") << backend;
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer shared-video-key") << backend;
            EXPECT_EQ(request["X-Proxy-Token"], "shared-video-options") << backend;
            const nlohmann::json body = nlohmann::json::parse(request.body());
            const nlohmann::json& content{ body.at("messages").at(0).at("content") };
            EXPECT_EQ(content.at(0).at("text"), "describe clip") << backend;
            if (backend == "vllm")
            {
                EXPECT_EQ(content.at(1), nlohmann::json({ { "type", "video_url" },
                    { "video_url", { { "url", "data:video/mp4;base64,dmlkZW8tYnl0ZXM=" } } } }));
            }
            else
            {
                EXPECT_EQ(content.at(1), nlohmann::json({ { "type", "input_video" },
                    { "input_video", { { "data", "dmlkZW8tYnl0ZXM=" } } } }));
            }
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"choices":[{"message":{"content":"clip described"}}]})";
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--generation-mode", "chat-completions", "--prompt", "describe clip",
            "--input-video", "input.mp4", "--chat-completions-target", "/v1/chat/completions",
            "--api-key", "shared-video-key", "--http-headers", R"({"X-Proxy-Token":"shared-video-options"})",
            "--chat-file", "chat.json", "--output-file", "answer.txt", "--path-base", output_root.string(), "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << backend;
        server.Finish();
        const std::filesystem::path output_path{ output_root / "answer.txt" };
        std::ifstream output{ output_path, std::ios::binary };
        ASSERT_TRUE(output.is_open()) << backend << ": " << output_path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "clip described") << backend;
    }
}

TEST(ExceptionSafeMain, combines_supported_chat_media_in_backend_wire_formats)
{
    for (const std::string backend : { "llama-cpp", "vllm", "koboldcpp", "ollama" })
    {
        const auto root = std::filesystem::current_path() / ("runtime-combined-media-" + backend + "-test");
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        struct Cleanup
        {
            std::filesystem::path path;
            ~Cleanup() { std::filesystem::remove_all(path); }
        } cleanup{ root };
        const std::string audio_name{ backend == "vllm" ? "audio.WAV" : "audio.wav" };
        const std::string video_name{ backend == "vllm" ? "video.WEBM" : "video.mp4" };
        for (const auto& name : { std::string{ "image.png" }, audio_name, video_name })
        {
            std::ofstream file{ root / name, std::ios::binary };
            ASSERT_TRUE(file.is_open());
            file << "sample";
        }
        const bool video{ backend == "llama-cpp" || backend == "vllm" };
        LoopbackHttpServer server{ [&backend, video](const LoopbackHttpServer::Request& request)
        {
            const auto body = nlohmann::json::parse(request.body());
            const auto& content = body.at("messages").at(0).at("content");
            EXPECT_EQ(content.size(), video ? 4U : 3U) << backend;
            if (content.size() != (video ? 4U : 3U))
            {
                LoopbackHttpServer::Response response{ boost::beast::http::status::bad_request, 11 };
                return response;
            }
            EXPECT_EQ(content.at(0).at("text"), "describe");
            EXPECT_EQ(content.at(1).at("type"), "image_url") << backend;
            EXPECT_EQ(content.at(1).at("image_url").at("url"), "data:image/png;base64,c2FtcGxl") << backend;
            EXPECT_EQ(content.at(2).at("type"), "input_audio") << backend;
            const auto& audio = content.at(2).at("input_audio");
            EXPECT_EQ(audio.at("data"), "c2FtcGxl") << backend;
            if (backend == "vllm") EXPECT_EQ(audio.at("format"), "wav");
            else EXPECT_FALSE(audio.contains("format")) << backend;
            if (video && backend == "vllm")
            {
                EXPECT_EQ(content.at(3).at("type"), "video_url");
                EXPECT_EQ(content.at(3).at("video_url").at("url"), "data:video/webm;base64,c2FtcGxl");
            }
            else if (video)
            {
                EXPECT_EQ(content.at(3).at("type"), "input_video");
                EXPECT_EQ(content.at(3).at("input_video").at("data"), "c2FtcGxl");
            }
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"choices":[{"message":{"content":"combined"}}]})";
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", backend, "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--generation-mode", "chat-completions", "--prompt", "describe",
            "--input-image", "image.png", "--input-audio", audio_name,
            "--chat-file", "chat.json", "--output-file", "answer.txt", "--path-base", root.string(), "--logging-file", "" };
        if (video) arguments.insert(arguments.end(), { "--input-video", video_name });
        if (backend == "koboldcpp") arguments.insert(arguments.end(), {
            "--koboldcpp-max-context-length", "8192", "--max-tokens", "16" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << backend;
        server.Finish();
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_model_info_to_cli_request)
{
    const std::string response_body{ R"({"result":"koboldcpp/loaded-model.gguf"})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/v1/model");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-model-info-key");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-model-info");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "model", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "kobold-model-info-key", "--http-headers", R"({"X-Proxy-Token":"kobold-model-info"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_model_info_actions_to_cli_requests)
{
    struct Action
    {
        std::string name;
        std::string target;
    };
    const std::vector<Action> actions{
        { "info", "/api/extra/version" },
        { "max-length", "/api/v1/config/max_length" },
        { "max-context-length", "/api/v1/config/max_context_length" },
        { "soft-prompt", "/api/v1/config/soft_prompt" },
        { "soft-prompts-list", "/api/v1/config/soft_prompts_list" },
        { "version", "/api/v1/info/version" },
        { "true-max-context-length", "/api/extra/true_max_context_length" },
        { "performance", "/api/extra/perf" },
        { "preloadstory", "/api/extra/preloadstory" }
    };
    const std::string response_body{ R"({"ok":true})" };
    for (const Action& action : actions)
    {
        LoopbackHttpServer server{ [&action, &response_body](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get) << action.name;
            EXPECT_EQ(request.target(), action.target) << action.name;
            EXPECT_TRUE(request.body().empty()) << action.name;
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty()) << action.name;
            EXPECT_EQ(request["X-Proxy-Token"], "kobold-model-info-actions") << action.name;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "models", action.name, "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(),
            "--http-headers", R"({"X-Proxy-Token":"kobold-model-info-actions"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << action.name;
        server.Finish();
        EXPECT_EQ(cout.str(), response_body + "\n") << action.name;
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_native_generation_options_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-native-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::size_t token_count_requests{};
    std::size_t generation_requests{};
    LoopbackHttpServer server{ [&token_count_requests, &generation_requests](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json; charset=UTF-8");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-options");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request.target() == "/api/extra/tokencount")
        {
            ++token_count_requests;
            const std::string prompt{ body.at("prompt").get<std::string>() };
            response.body() = prompt == "prompt" ? R"({"value":1})" : R"({"value":2})";
        }
        else
        {
            ++generation_requests;
            EXPECT_EQ(request.target(), "/api/v1/generate");
            EXPECT_EQ(body.at("prompt"), "prompt");
            EXPECT_EQ(body.at("max_length"), 16);
            EXPECT_EQ(body.at("max_context_length"), 8192);
            EXPECT_EQ(body.at("sampler_seed"), 42);
            EXPECT_DOUBLE_EQ(body.at("presence_penalty").get<double>(), -0.2);
            EXPECT_DOUBLE_EQ(body.at("tfs").get<double>(), 0.75);
            EXPECT_DOUBLE_EQ(body.at("top_a").get<double>(), 0.4);
            EXPECT_DOUBLE_EQ(body.at("top_k").get<double>(), 40.0);
            EXPECT_DOUBLE_EQ(body.at("min_p").get<double>(), 0.12);
            EXPECT_DOUBLE_EQ(body.at("typical").get<double>(), 0.9);
            EXPECT_DOUBLE_EQ(body.at("nsigma").get<double>(), 0.6);
            EXPECT_DOUBLE_EQ(body.at("rep_pen").get<double>(), 1.2);
            EXPECT_EQ(body.at("rep_pen_range"), 32);
            EXPECT_DOUBLE_EQ(body.at("dynatemp_exponent").get<double>(), 1.4);
            EXPECT_DOUBLE_EQ(body.at("smoothing_factor").get<double>(), 0.3);
            EXPECT_EQ(body.at("mirostat"), 2);
            EXPECT_DOUBLE_EQ(body.at("mirostat_tau").get<double>(), 4.5);
            EXPECT_DOUBLE_EQ(body.at("mirostat_eta").get<double>(), 0.2);
            EXPECT_DOUBLE_EQ(body.at("dry_multiplier").get<double>(), 0.9);
            EXPECT_EQ(body.at("dry_allowed_length"), 4);
            EXPECT_DOUBLE_EQ(body.at("dry_base").get<double>(), 1.8);
            EXPECT_EQ(body.at("dry_sequence_breakers"), nlohmann::json::array({ "STOP", "END" }));
            EXPECT_DOUBLE_EQ(body.at("xtc_threshold").get<double>(), 0.5);
            EXPECT_DOUBLE_EQ(body.at("xtc_probability").get<double>(), 0.25);
            EXPECT_TRUE(body.at("use_default_badwordsids").get<bool>());
            EXPECT_FALSE(body.contains("frequency_penalty"));
            EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.25);
            EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.8);
            EXPECT_EQ(body.at("stop_sequence"), nlohmann::json::array({ "END" }));
            EXPECT_EQ(body.at("sampler_order"), nlohmann::json::array({ 0, 1, 2, 3, 4, 5 }));
            EXPECT_DOUBLE_EQ(body.at("dynatemp_range").get<double>(), 0.4);
            EXPECT_EQ(body.at("genkey"), "gen-42");
            EXPECT_EQ(body.at("grammar"), "root ::= \"hello\"");
            EXPECT_TRUE(body.at("grammar_retain_state").get<bool>());
            EXPECT_FALSE(body.at("trim_stop").get<bool>());
            EXPECT_TRUE(body.at("render_special").get<bool>());
            EXPECT_TRUE(body.at("bypass_eos").get<bool>());
            EXPECT_EQ(body.at("banned_tokens"), nlohmann::json::array({ "bad word", "forbidden" }));
            EXPECT_EQ(body.at("dry_penalty_last_n"), 12);
            EXPECT_TRUE(body.at("logprobs").get<bool>());
            EXPECT_EQ(body.at("memory"), "memory context");
            EXPECT_TRUE(body.at("replace_instruct_placeholders").get<bool>());
            response.body() = R"({"results":[{"text":"answer"}]})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--prompt", "prompt", "--output-file", "answers/result.txt", "--max-tokens", "16", "--seed", "42", "--temperature", "0.25", "--top-p", "0.8",
        "--stop-sequence", "END", "--presence-penalty", "-0.2", "--koboldcpp-max-context-length", "8192", "--koboldcpp-memory", "memory context",
        "--tail-free-sampling", "0.75", "--top-a", "0.4", "--top-k", "40", "--min-p", "0.12", "--typical-p", "0.9",
        "--top-n-sigma", "0.6", "--repetition-penalty", "1.2", "--repetition-penalty-range", "32",
        "--dynamic-temperature-exponent", "1.4", "--smoothing-factor", "0.3", "--mirostat-mode", "2",
        "--mirostat-tau", "4.5", "--mirostat-eta", "0.2", "--dry-multiplier", "0.9", "--dry-allowed-length", "4",
        "--dry-base", "1.8", "--dry-sequence-breakers", "STOP", "END", "--xtc-threshold", "0.5", "--xtc-probability", "0.25",
        "--ban-end-of-sequence-token",
        "--koboldcpp-replace-instruct-placeholders", "--koboldcpp-sampler-order", "0", "1", "2", "3", "4", "5",
        "--koboldcpp-dynamic-temperature-range", "0.4", "--koboldcpp-genkey", "gen-42", "--koboldcpp-grammar", "root ::= \"hello\"",
        "--koboldcpp-grammar-retain-state", "--koboldcpp-trim-stop=false", "--koboldcpp-render-special", "--koboldcpp-bypass-eos",
        "--koboldcpp-banned-tokens", "bad word", "forbidden", "--koboldcpp-dry-penalty-last-n", "12", "--koboldcpp-logprobs",
        "--http-headers", R"({"X-Proxy-Token":"kobold-options"})",
        "--min-completion-tokens", "1", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "answer");
    EXPECT_EQ(generation_requests, 1U);
    EXPECT_GT(token_count_requests, 0U);
    const std::filesystem::path output_path{ output_root / "answers" / "result.txt" };
    std::ifstream output{ output_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << output_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "answer");
}

TEST(ExceptionSafeMain, discovers_koboldcpp_context_length_before_generation_when_unspecified)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-context-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::size_t token_count_requests{};
    bool discovered_context{};
    LoopbackHttpServer server{ [&token_count_requests, &discovered_context](const LoopbackHttpServer::Request& request)
    {
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request.method() == boost::beast::http::verb::get)
        {
            EXPECT_EQ(request.target(), "/api/v1/config/max_context_length");
            discovered_context = true;
            response.body() = R"({"value":12288})";
        }
        else if (request.target() == "/api/extra/tokencount")
        {
            ++token_count_requests;
            const nlohmann::json body = nlohmann::json::parse(request.body());
            response.body() = body.at("prompt") == "prompt" ? R"({"value":1})" : R"({"value":2})";
        }
        else
        {
            EXPECT_TRUE(discovered_context) << "context must be discovered before generation";
            EXPECT_EQ(request.target(), "/api/v1/generate");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("max_context_length"), 12288);
            EXPECT_EQ(body.at("prompt"), "prompt");
            response.body() = R"({"results":[{"text":"answer"}]})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--prompt", "prompt", "--output-file", "answer.txt", "--max-tokens", "8",
        "--min-completion-tokens", "1", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_TRUE(discovered_context);
    EXPECT_EQ(token_count_requests, 3U);
    std::ifstream output{ output_root / "answer.txt", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "answer");
}

TEST(ExceptionSafeMain, maps_koboldcpp_chat_images_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-chat-images-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-image-key");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-image-options");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        const nlohmann::json& content{ body.at("messages").at(0).at("content") };
        EXPECT_EQ(content.size(), 2U);
        if (content.size() == 2U)
        {
            EXPECT_EQ(content.at(0), nlohmann::json({ { "type", "text" }, { "text", "look" } }));
            EXPECT_EQ(content.at(1), nlohmann::json({
                { "type", "image_url" },
                { "image_url", { { "url", "data:image/png;base64,iVBORw0KGgo=" } } }
            }));
        }
        EXPECT_FALSE(body.contains("images"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"choices":[{"message":{"content":"answer"}}]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--generation-mode", "chat-completions", "--prompt", "look",
        "--koboldcpp-max-context-length", "8192", "--koboldcpp-images", "iVBORw0KGgo=", "--api-key", "kobold-image-key",
        "--max-tokens", "16",
        "--http-headers", R"({"X-Proxy-Token":"kobold-image-options"})", "--chat-file", "chat.json",
        "--output-file", "answer.txt", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    const std::filesystem::path output_path{ output_root / "answer.txt" };
    std::ifstream output{ output_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << output_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "answer");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_moderations_to_cli_request)
{
    const std::string response_body{ R"({"id":"modr-1","results":[{"flagged":false,"categories":{"violence":false},"category_scores":{"violence":0.0}},{"flagged":true,"categories":{"violence":true},"category_scores":{"violence":0.91}}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/moderations");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-moderation-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-moderation-proxy");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::parse(R"({"input":["first phrase","second phrase"],"model":"omni-moderation-latest"})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "moderations", "create", "--backend", "text-generation-webui",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "tg-moderation-key",
        "--http-headers", R"({"X-Proxy-Token":"tg-moderation-proxy"})",
        "--request-json", R"({"input":["first phrase","second phrase"],"model":"omni-moderation-latest"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_image_generation_to_cli_request)
{
    const std::string response_body{ R"({"created":1701234567,"data":[{"b64_json":"aW1hZ2U="}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/images/generations");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-image-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-image-proxy");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::parse(R"({"prompt":"blue square","size":"512x512","n":2})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "text-generation-webui",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "tg-image-key",
        "--http-headers", R"({"X-Proxy-Token":"tg-image-proxy"})",
        "--request-json", R"({"prompt":"blue square","size":"512x512","n":2})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, saves_vllm_generated_images_with_numbered_format_extensions)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-image-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };

    const std::string response_body{ R"({"created":1701234567,"data":[{"b64_json":"/9j/4A=="},{"b64_json":"/9j/4A=="}]})" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/images/generations");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "Qwen/Qwen-Image");
        EXPECT_EQ(body.at("n"), 2);
        EXPECT_EQ(body.at("output_format"), "jpeg");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "Qwen/Qwen-Image", "--request-json",
        R"({"prompt":"portrait","n":2,"output_format":"jpeg"})", "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "renders/portrait.png" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);

    for (const std::string_view filename : { "portrait-1.jpg", "portrait-2.jpg" })
    {
        const std::filesystem::path image_path{ output_root / "renders" / filename };
        std::ifstream image{ image_path, std::ios::binary };
        ASSERT_TRUE(image.is_open()) << image_path;
        const std::string bytes{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} };
        EXPECT_EQ(bytes, (std::string{ "\xFF\xD8\xFF\xE0", 4 }));
    }
}

TEST(ExceptionSafeMain, maps_stable_diffusion_generation_options_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-stable-diffusion-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    {
        std::ofstream prompt{ output_root / "inputs" / "prompt.txt" };
        ASSERT_TRUE(prompt.is_open());
        prompt << "a blue square";
        std::ofstream negative_prompt{ output_root / "inputs" / "negative.txt" };
        ASSERT_TRUE(negative_prompt.is_open());
        negative_prompt << "blurry";
    }
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/txt2img");
        EXPECT_EQ(request["X-Proxy-Token"], "sd-webui");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("prompt"), "a blue square");
        EXPECT_EQ(body.at("negative_prompt"), "blurry");
        EXPECT_EQ(body.at("styles"), (nlohmann::json::array({ "cinematic", "soft light" })));
        EXPECT_EQ(body.at("cfg_scale"), 7.5);
        EXPECT_EQ(body.at("steps"), 23);
        EXPECT_EQ(body.at("width"), 640);
        EXPECT_EQ(body.at("height"), 768);
        EXPECT_EQ(body.at("seed"), 1234);
        EXPECT_EQ(body.at("seed_resize_from_h"), 480);
        EXPECT_EQ(body.at("seed_resize_from_w"), 360);
        EXPECT_EQ(body.at("subseed"), 2345);
        EXPECT_EQ(body.at("subseed_strength"), 0.35);
        EXPECT_EQ(body.at("scheduler"), "Karras");
        EXPECT_EQ(body.at("batch_size"), 2);
        EXPECT_EQ(body.at("n_iter"), 3);
        EXPECT_EQ(body.at("s_min_uncond"), 1);
        EXPECT_EQ(body.at("s_churn"), 1);
        EXPECT_EQ(body.at("s_tmax"), 40);
        EXPECT_EQ(body.at("s_tmin"), 2);
        EXPECT_EQ(body.at("s_noise"), 2);
        EXPECT_EQ(body.at("restore_faces"), true);
        EXPECT_EQ(body.at("tiling"), true);
        EXPECT_EQ(body.at("eta"), 0);
        EXPECT_EQ(body.at("denoising_strength"), 0.42);
        EXPECT_EQ(body.at("override_settings"), (nlohmann::json{ { "sd_model_checkpoint", "test-model.safetensors" } }));
        EXPECT_EQ(body.at("override_settings_restore_afterwards"), false);
        EXPECT_EQ(body.at("refiner_checkpoint"), "refiner.safetensors");
        EXPECT_EQ(body.at("refiner_switch_at"), 0.65);
        EXPECT_EQ(body.at("disable_extra_networks"), true);
        EXPECT_EQ(body.at("force_task_id"), "forced-txt2img-task");
        EXPECT_EQ(body.at("sampler_index"), "Euler");
        EXPECT_EQ(body.at("script_name"), "custom script");
        EXPECT_EQ(body.at("script_args"), (nlohmann::json::array({ "arg", 3 })));
        EXPECT_EQ(body.at("save_images"), true);
        EXPECT_EQ(body.at("send_images"), true);
        EXPECT_EQ(body.at("infotext"), "coverage metadata");
        EXPECT_EQ(body.at("enable_hr"), true);
        EXPECT_EQ(body.at("hr_scale"), 2.0);
        EXPECT_EQ(body.at("hr_upscaler"), "Latent");
        EXPECT_EQ(body.at("hr_second_pass_steps"), 12);
        EXPECT_EQ(body.at("hr_resize_x"), 1000);
        EXPECT_EQ(body.at("hr_resize_y"), 900);
        EXPECT_EQ(body.at("custom_extension_field"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"images":["aW1hZ2U="]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-webui-prompt-file", "inputs/prompt.txt",
        "--stable-diffusion-webui-negative-prompt-file", "inputs/negative.txt", "--stable-diffusion-webui-styles", "cinematic",
        "--stable-diffusion-webui-styles", "soft light", "--stable-diffusion-webui-subseed", "2345",
        "--stable-diffusion-webui-subseed-strength", "0.35", "--stable-diffusion-webui-scheduler", "Karras",
        "--stable-diffusion-webui-seed-resize-from-height", "480", "--stable-diffusion-webui-seed-resize-from-width", "360",
        "--stable-diffusion-webui-batch-size", "2", "--stable-diffusion-webui-iteration-count", "3",
        "--stable-diffusion-webui-negative-guidance-minimum-sigma", "1", "--stable-diffusion-webui-sigma-churn", "1",
        "--stable-diffusion-webui-sigma-maximum", "40", "--stable-diffusion-webui-sigma-minimum", "2",
        "--stable-diffusion-webui-sigma-noise", "2",
        "--stable-diffusion-webui-restore-faces", "--stable-diffusion-webui-tiling", "--stable-diffusion-webui-eta", "0", "--stable-diffusion-webui-denoising-strength",
        "0.42", "--stable-diffusion-webui-override-settings", R"({"sd_model_checkpoint":"test-model.safetensors"})",
        "--stable-diffusion-webui-override-settings-restore-afterwards", "false", "--stable-diffusion-webui-refiner-checkpoint",
        "refiner.safetensors", "--stable-diffusion-webui-refiner-switch-fraction", "0.65", "--stable-diffusion-webui-disable-extra-networks",
        "--stable-diffusion-webui-sampler-index", "Euler",
        "--stable-diffusion-webui-script-name", "custom script", "--stable-diffusion-webui-script-args", R"(["arg",3])",
        "--stable-diffusion-webui-save-images", "--stable-diffusion-webui-send-images", "--stable-diffusion-webui-infotext", "coverage metadata", "--guidance-scale", "7.5",
        "--stable-diffusion-webui-steps", "23",
        "--stable-diffusion-webui-width", "640", "--stable-diffusion-webui-height", "768",
        "--stable-diffusion-webui-enable-high-resolution",
        "--stable-diffusion-webui-high-resolution-scale", "2", "--stable-diffusion-webui-high-resolution-upscaler", "Latent",
        "--stable-diffusion-webui-high-resolution-second-pass-steps", "12", "--stable-diffusion-webui-high-resolution-resize-width", "1000",
        "--stable-diffusion-webui-high-resolution-resize-height", "900",
        "--stable-diffusion-webui-force-task-id", "forced-txt2img-task",
        "--seed", "1234", "--stable-diffusion-webui-generation-options",
        R"({"custom_extension_field":true})", "--http-headers", R"({"X-Proxy-Token":"sd-webui"})",
        "--path-base", output_root.string(), "--logging-file", "", "--stable-diffusion-webui-output-file", "renders/result.png" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "result.png", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "image");
}

TEST(ExceptionSafeMain, maps_stable_diffusion_adetailer_options_to_cli_request)
{
    const auto output_root = std::filesystem::current_path() / "runtime-stable-diffusion-adetailer-test";
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("alwayson_scripts").at("ADetailer").at("args"),
            (nlohmann::json::array({ true, false, nlohmann::json{ { "ad_model", "person_yolov8n.pt" }, { "ad_prompt", "face detail" },
                { "ad_negative_prompt", "blurred face" } } })));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"images":["aW1hZ2U="]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-webui-prompt", "subject", "--stable-diffusion-webui-negative-prompt", "clear",
        "--stable-diffusion-webui-adetailer-enable", "--stable-diffusion-webui-adetailer-model", "person_yolov8n.pt",
        "--stable-diffusion-webui-adetailer-prompt", "face detail", "--stable-diffusion-webui-adetailer-negative-prompt", "blurred face",
        "--stable-diffusion-webui-output-file", "image.png", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream image{ output_root / "image.png", std::ios::binary };
    ASSERT_TRUE(image.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} }), "image");
}

TEST(ExceptionSafeMain, rejects_conflicting_stable_diffusion_script_options)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-abg-remover-enable",
        "--stable-diffusion-webui-prompt", "subject", "--stable-diffusion-webui-negative-prompt", "clear",
        "--stable-diffusion-webui-script-name", "custom script", "--logging-file", "" };
    EXPECT_NE(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
}

TEST(ExceptionSafeMain, maps_stable_diffusion_abg_remover_to_cli_request)
{
    const auto output_root = std::filesystem::current_path() / "runtime-stable-diffusion-abg-remover-test";
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("script_name"), "abg remover");
        EXPECT_EQ(body.at("script_args"), (nlohmann::json::array({ false, false, false, "#000000", false })));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"images":["aW1hZ2U="]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-webui-prompt", "subject", "--stable-diffusion-webui-negative-prompt", "clear",
        "--stable-diffusion-webui-abg-remover-enable",
        "--stable-diffusion-webui-output-file", "image.png", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream image{ output_root / "image.png", std::ios::binary };
    ASSERT_TRUE(image.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} }), "image");
}

TEST(ExceptionSafeMain, maps_style_bert_vits2_generation_options_to_cli_request)
{
    const auto output_root = std::filesystem::current_path() / "runtime-style-bert-vits2-generation-test";
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    {
        std::ofstream prompt{ output_root / "inputs" / "voice.txt" };
        ASSERT_TRUE(prompt.is_open());
        prompt << "speaker phrase";
    }
    const std::string wav{ "RIFFxxxxWAVE" };
    LoopbackHttpServer server{ [&wav](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_TRUE(request.body().empty());
        const std::string target{ request.target() };
        EXPECT_THAT(target, testing::StartsWith("/voice?"));
        EXPECT_THAT(target, testing::HasSubstr("text=speaker+phrase"));
        EXPECT_THAT(target, testing::HasSubstr("encoding=utf-8"));
        EXPECT_THAT(target, testing::HasSubstr("sdp_ratio=0.35"));
        EXPECT_THAT(target, testing::HasSubstr("noise=0.7"));
        EXPECT_THAT(target, testing::HasSubstr("noisew=0.9"));
        EXPECT_THAT(target, testing::HasSubstr("length=1.25"));
        EXPECT_THAT(target, testing::HasSubstr("language=JP"));
        EXPECT_THAT(target, testing::HasSubstr("auto_split=false"));
        EXPECT_THAT(target, testing::HasSubstr("split_interval=0.25"));
        EXPECT_THAT(target, testing::HasSubstr("model_name=voice+model"));
        EXPECT_THAT(target, testing::HasSubstr("speaker_name=speaker+one"));
        EXPECT_THAT(target, testing::HasSubstr("assist_text=blue+sky"));
        EXPECT_THAT(target, testing::HasSubstr("assist_text_weight=0.6"));
        EXPECT_THAT(target, testing::HasSubstr("style=calm"));
        EXPECT_THAT(target, testing::HasSubstr("style_weight=1.4"));
        EXPECT_THAT(target, testing::HasSubstr("reference_audio_path=refs/reference.wav"));
        EXPECT_EQ(request["X-Proxy-Token"], "sb-generation");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = wav;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-host", "127.0.0.1",
        "--style-bert-vits2-port", server.port(), "--style-bert-vits2-target", "/voice", "--style-bert-vits2-text-file", "inputs/voice.txt",
        "--style-bert-vits2-encoding", "utf-8", "--style-bert-vits2-model-name", "voice model", "--style-bert-vits2-speaker-name", "speaker one",
        "--style-bert-vits2-stochastic-duration-predictor-ratio", "0.35", "--style-bert-vits2-noise", "0.7",
        "--style-bert-vits2-stochastic-duration-predictor-noise-scale", "0.9", "--style-bert-vits2-length", "1.25",
        "--style-bert-vits2-language", "JP", "--style-bert-vits2-auto-split", "false", "--style-bert-vits2-split-interval", "0.25",
        "--style-bert-vits2-assist-text", "blue sky", "--style-bert-vits2-assist-text-weight", "0.6",
        "--style-bert-vits2-style", "calm", "--style-bert-vits2-style-weight", "1.4", "--style-bert-vits2-reference-audio-path",
        "refs/reference.wav", "--http-headers", R"({"X-Proxy-Token":"sb-generation"})", "--path-base", output_root.string(),
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::filesystem::path output_path;
    for (const auto& entry : std::filesystem::directory_iterator{ output_root })
    {
        if (entry.path().extension() != ".wav") continue;
        EXPECT_TRUE(output_path.empty());
        output_path = entry.path();
    }
    ASSERT_FALSE(output_path.empty());
    const std::string output_stem{ output_path.stem().string() };
    ASSERT_EQ(output_stem.size(), 14U);
    for (const char character : output_stem) EXPECT_TRUE(character >= '0' && character <= '9');
    std::ifstream output{ output_path, std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), wav);
}

TEST(ExceptionSafeMain, prefers_style_bert_vits2_inline_text_over_text_file)
{
    const auto output_root = std::filesystem::current_path() / "runtime-style-bert-vits2-inline-text-test";
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    const std::string wav{ "RIFFxxxxWAVE" };
    LoopbackHttpServer server{ [&wav](const LoopbackHttpServer::Request& request)
    {
        const std::string target{ request.target() };
        EXPECT_THAT(target, testing::StartsWith("/voice?"));
        EXPECT_THAT(target, testing::HasSubstr("text=inline+voice"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = wav;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-host", "127.0.0.1",
        "--style-bert-vits2-port", server.port(), "--style-bert-vits2-text", "inline voice", "--style-bert-vits2-text-file",
        "missing-input-file", "--style-bert-vits2-output-file", "output/speech.wav", "--path-base", output_root.string(),
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "output" / "speech.wav", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), wav);
}

TEST(ExceptionSafeMain, maps_text_generation_webui_tokenization_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string target;
        std::string request_body;
        std::string response_body;
    };
    const std::vector<TestCase> test_cases{
        { "encode", "/v1/internal/encode", R"({"text":"hello"})", R"({"tokens":[101,102],"length":2})" },
        { "decode", "/v1/internal/decode", R"({"tokens":[101,102]})", R"({"text":"hello"})" }
    };
    for (const TestCase& test_case : test_cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post) << test_case.action;
            EXPECT_EQ(request.target(), test_case.target) << test_case.action;
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json") << test_case.action;
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-token") << test_case.action;
            EXPECT_EQ(request["X-Proxy-Token"], "textgen-tokenize") << test_case.action;
            EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.request_body)) << test_case.action;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "tokenize", test_case.action, "--backend", "text-generation-webui",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "textgen-token",
            "--http-headers", R"({"X-Proxy-Token":"textgen-tokenize"})", "--logging-file", "" };
        if (test_case.action == "encode") arguments.insert(arguments.end() - 2, { "--prompt", "hello" });
        else arguments.insert(arguments.end() - 2, { "--token-ids", "101", "102" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_supported_backend_tokenization_options_to_cli_requests)
{
    struct TestCase
    {
        std::string backend;
        std::string action;
        std::string target;
        std::string request_body;
        std::string response_body;
        bool use_api_key;
        bool use_model;
    };
    const std::vector<TestCase> test_cases{
        { "koboldcpp", "encode", "/api/extra/tokenize", R"({"prompt":"hello","use_cache":false})",
            R"({"value":2,"tokens":[1,2]})", true, false },
        { "koboldcpp", "decode", "/api/extra/custom-detokenize", R"({"ids":[1,2]})",
            R"({"result":"hello","success":true})", true, false },
        { "llama-cpp", "encode", "/custom-tokenize", R"({"content":"hello","add_special":true,"parse_special":true,"with_pieces":true})",
              R"({"tokens":[{"id":1,"piece":"hello"},{"id":2,"piece":[195,161]}]})", true, false },
        { "llama-cpp", "decode", "/custom-detokenize", R"({"tokens":[1,2]})", R"({"content":"hello"})", true, false },
        { "vllm", "encode", "/custom-tokenize", R"({"prompt":"hello","model":"served-model","return_token_strs":true})",
            R"({"count":2,"max_model_len":4096,"tokens":[1,2],"token_strs":["hello"," world"]})", false, true },
        { "vllm", "decode", "/custom-detokenize", R"({"tokens":[1,2],"model":"served-model"})",
            R"({"prompt":"hello"})", false, true }
    };

    for (const TestCase& test_case : test_cases)
    {
        const std::string proxy_token{ test_case.backend + "-tokenize" };
        const std::string api_key{ test_case.backend + "-api-key" };
        const std::string test_name{ test_case.backend + " " + test_case.action };
        LoopbackHttpServer server{ [&test_case, &proxy_token, &api_key](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post) << test_case.backend << ' ' << test_case.action;
            EXPECT_EQ(request.target(), test_case.target) << test_case.backend << ' ' << test_case.action;
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json") << test_case.backend << ' ' << test_case.action;
            EXPECT_EQ(request["X-Proxy-Token"], proxy_token) << test_case.backend << ' ' << test_case.action;
            if (test_case.use_api_key)
                EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer " + api_key) << test_case.backend << ' ' << test_case.action;
            else
                EXPECT_TRUE(request[boost::beast::http::field::authorization].empty()) << test_case.backend << ' ' << test_case.action;
            EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.request_body))
                << test_case.backend << ' ' << test_case.action;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "tokenize", test_case.action, "--backend", test_case.backend,
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-headers",
            "{\"X-Proxy-Token\":\"" + proxy_token + "\"}", "--logging-file", "" };
        if (test_case.use_api_key) arguments.insert(arguments.end() - 2, { "--api-key", api_key });
        if (test_case.use_model) arguments.insert(arguments.end() - 2, { "--model", "served-model" });
        if (test_case.action == "encode")
        {
            arguments.insert(arguments.end() - 2, { "--prompt", "hello", "--tokenize-target", test_case.target });
            const std::string tokenize_json{ test_case.backend == "koboldcpp" ? R"({"use_cache":false})"
                : test_case.backend == "llama-cpp" ? R"({"add_special":true,"parse_special":true,"with_pieces":true})"
                    : R"({"return_token_strs":true})" };
            arguments.insert(arguments.end() - 2, { "--tokenize-json", tokenize_json });
        }
        else
        {
            arguments.insert(arguments.end() - 2, { "--token-ids", "1", "2", "--detokenize-target", test_case.target });
        }
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_name;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_name;
    }
}

TEST(ExceptionSafeMain, maps_text_generation_webui_model_and_lora_lists_to_cli_requests)
{
    struct TestCase
    {
        std::string command;
        std::string target;
        std::string proxy_token;
        std::string response_body;
    };
    const std::vector<TestCase> test_cases{
        { "models", "/v1/internal/model/list", "model-list", R"({"model_names":["model-a","model-b"]})" },
        { "loras", "/v1/internal/lora/list", "lora-list", R"({"lora_names":["style-a","style-b"]})" }
    };
    for (const TestCase& test_case : test_cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get) << test_case.command;
            EXPECT_EQ(request.target(), test_case.target) << test_case.command;
            EXPECT_TRUE(request.body().empty()) << test_case.command;
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer admin-token") << test_case.command;
            EXPECT_EQ(request["X-Proxy-Token"], test_case.proxy_token) << test_case.command;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", test_case.command, "list", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--text-generation-webui-admin-key", "admin-token", "--api-key", "regular-token",
            "--http-headers", "{\"X-Proxy-Token\":\"" + test_case.proxy_token + "\"}", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.command;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.command;
    }
}

TEST(ExceptionSafeMain, maps_text_generation_webui_admin_key_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/internal/model/load");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer admin-token");
        EXPECT_EQ(request["X-Proxy-Token"], "admin-cli");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model_name"), "ExampleModel");
        EXPECT_EQ(body.at("args").at("n_gpu_layers"), 8);
        EXPECT_EQ(body.at("instruction_template"), "ChatML");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"("OK")";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "load", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--text-generation-webui-admin-key", "admin-token", "--api-key", "regular-token",
        "--http-headers", R"({"X-Proxy-Token":"admin-cli"})", "--model-action-json",
        R"({"model_name":"ExampleModel","args":{"n_gpu_layers":8},"instruction_template":"ChatML"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "\"OK\"\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_lora_admin_key_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/internal/lora/load");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer admin-token");
        EXPECT_EQ(request["X-Proxy-Token"], "lora-admin-cli");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("lora_names"), nlohmann::json::array({ "style-a", "style-b" }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"("OK")";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "loras", "load", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--text-generation-webui-admin-key", "admin-token", "--api-key", "regular-token",
        "--http-headers", R"({"X-Proxy-Token":"lora-admin-cli"})", "--model-action-json",
        R"({"lora_names":["style-a","style-b"]})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "\"OK\"\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_admin_unload_keys_to_cli_requests)
{
    struct Case
    {
        std::string command;
        std::string target;
        std::string proxy_token;
    };
    for (const Case& test_case : { Case{ "models", "/v1/internal/model/unload", "model-unload" },
             Case{ "loras", "/v1/internal/lora/unload", "lora-unload" } })
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer admin-token");
            EXPECT_EQ(request["X-Proxy-Token"], test_case.proxy_token);
            EXPECT_TRUE(request.body().empty());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"("OK")";
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", test_case.command, "unload", "--backend", "text-generation-webui",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--text-generation-webui-admin-key", "admin-token",
            "--api-key", "regular-token", "--http-headers", "{\"X-Proxy-Token\":\"" + test_case.proxy_token + "\"}",
            "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };

        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.command;
        server.Finish();
        EXPECT_EQ(cout.str(), "\"OK\"\n") << test_case.command;
    }
}

TEST(ExceptionSafeMain, maps_text_generation_webui_billing_dates_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/billing/usage?start_date=2026-11-01&end_date=2026-11-28");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer billing-token");
        EXPECT_EQ(request["X-Proxy-Token"], "billing-cli");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"total_usage":0})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "billing-token", "--http-headers", R"({"X-Proxy-Token":"billing-cli"})",
        "--text-generation-webui-usage-start-date", "2026-11-01", "--text-generation-webui-usage-end-date", "2026-11-28",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "{\"total_usage\":0}\n");
}

TEST(ExceptionSafeMain, maps_stable_diffusion_gradio_invocation_to_cli_requests)
{
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request["Cookie"], "access-token-unsecure=gradio-invocation");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request_count == 1)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/webui/config");
            response.body() = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[],"queue":false}]})";
        }
        else
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/webui/api/predict/");
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            const nlohmann::json payload = nlohmann::json::parse(request.body());
            EXPECT_EQ(payload.at("data"), nlohmann::json::array({ "hello" }));
            EXPECT_EQ(payload.at("fn_index"), 0);
            EXPECT_TRUE(payload.at("session_hash").is_string());
            EXPECT_EQ(payload.at("session_hash").get<std::string>().size(), 32U);
            response.body() = R"({"data":["result"]})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-gradio-function-index", "0",
        "--stable-diffusion-api-options", R"(["hello"])", "--stable-diffusion-api-gradio-path-prefix", "/webui/",
        "--http-headers", R"({"Cookie":"access-token-unsecure=gradio-invocation"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 2U);
    EXPECT_EQ(nlohmann::json::parse(cout.str()).at("data"), nlohmann::json::array({ "result" }));
}

TEST(ExceptionSafeMain, uploads_stable_diffusion_gradio_file_input_through_cli)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-gradio-upload-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    {
        std::ofstream input{ output_root / "inputs" / "input.png", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input << "GRADIO-INPUT";
    }
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request["Cookie"], "access-token-unsecure=gradio-upload");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request_count == 1)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/config");
            response.body() = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[7],"outputs":[],"queue":false}],"components":[{"id":7,"type":"file","serializer":"FileSerializable"}]})";
        }
        else if (request_count == 2)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/upload");
            EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary=----HermitGradio"));
            EXPECT_THAT(request.body(), testing::HasSubstr("filename=\"input.png\""));
            EXPECT_THAT(request.body(), testing::HasSubstr("GRADIO-INPUT"));
            response.body() = R"(["/tmp/gradio/uploaded.png"])";
        }
        else
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/api/predict/");
            const nlohmann::json payload = nlohmann::json::parse(request.body());
            EXPECT_EQ(payload.at("data").at(0), nlohmann::json({ { "is_file", true }, { "name", "/tmp/gradio/uploaded.png" },
                { "orig_name", "input.png" }, { "data", nullptr } }));
            EXPECT_EQ(payload.at("fn_index"), 0);
            EXPECT_EQ(payload.at("session_hash").get<std::string>().size(), 32U);
            response.body() = R"({"data":["done"]})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-gradio-function-index", "0",
        "--stable-diffusion-api-options", "[null]", "--stable-diffusion-api-gradio-files", R"({"0":"inputs/input.png"})",
        "--http-headers", R"({"Cookie":"access-token-unsecure=gradio-upload"})", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 3U);
    EXPECT_EQ(nlohmann::json::parse(cout.str()).at("data"), nlohmann::json::array({ "done" }));
}

TEST(ExceptionSafeMain, maps_stable_diffusion_modern_gradio_call_to_cli_sse)
{
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request["Cookie"], "access-token-unsecure=modern-gradio");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        if (request_count == 1)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/mounted/call/predict");
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            const nlohmann::json payload = nlohmann::json::parse(request.body());
            EXPECT_EQ(payload.at("data"), nlohmann::json::array({ "hello", 7 }));
            EXPECT_EQ(payload.at("session_hash"), "shared-session");
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"event_id":"event-123"})";
        }
        else
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/mounted/call/predict/event-123");
            EXPECT_TRUE(request.body().empty());
            response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
            response.body() = "event: generating\r\ndata: [\"partial\"]\r\n\r\nevent: complete\ndata: [\"done\",42]\n\n";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-call", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-gradio-api-name", "predict",
        "--stable-diffusion-api-options", R"(["hello",7])", "--stable-diffusion-api-gradio-session-hash", "shared-session",
        "--stable-diffusion-api-gradio-path-prefix", "/mounted/", "--http-headers",
        R"({"Cookie":"access-token-unsecure=modern-gradio"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 2U);
    EXPECT_EQ(nlohmann::json::parse(cout.str()), nlohmann::json::array({ "done", 42 }));
}

TEST(gradio_contract, does_not_save_or_delete_files_after_failed_modern_call)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_gradio_output_dir = "renders";
    const auto inputs = nlohmann::json::array({ nlohmann::json{ { "path", "input.png" } } });
    for (const std::string failure : { "upload", "submission", "status", "late-event", "transport" })
    {
        std::vector<std::string> requests;
        std::size_t saves{}, deliveries{};
        const hermit::filesystem::FileReader reader{ [](const auto&, std::ios_base::openmode)
        {
            return std::string{ "input" };
        } };
        const hermit::public_api::HttpExecutor http{ [&](const hermit::public_api::HttpRequestData& request)
        {
            requests.push_back(request.target);
            if (request.target == "/gradio_api/upload")
                return hermit::public_api::HttpResponseData{ 200,
                    failure == "upload" ? R"(["/tmp/uploaded.png","/tmp/extra.png"])" : R"(["/tmp/uploaded.png"])", "application/json" };
            if (request.target == "/call/predict")
            {
                EXPECT_EQ(nlohmann::json::parse(request.body).at("data").at(0).at("path"), "/tmp/uploaded.png");
                return hermit::public_api::HttpResponseData{ failure == "submission" ? 503 : 200,
                    R"({"event_id":"event-1"})", "application/json" };
            }
            ADD_FAILURE() << "Unexpected file request or cleanup";
            return hermit::public_api::HttpResponseData{ 500 };
        } };
        const hermit::public_api::HttpStreamExecutor stream{ [&](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            requests.push_back(request.target);
            EXPECT_TRUE(handler("event: complete\ndata: [{\"path\":\"/tmp/result.png\",\"url\":\"/gradio_api/file=/tmp/result.png\","
                "\"meta\":{\"_type\":\"gradio.FileData\"}}]\n\n"));
            if (failure == "late-event") handler("event: error\ndata: failure\n\n");
            if (failure == "transport") throw std::runtime_error{ "injected disconnect" };
            return hermit::public_api::HttpStreamResponseData{ failure == "status" ? 503 : 200, "text/event-stream" };
        } };
        const hermit::public_api::WebsocketMessageHandler handler{ [&](const auto&) { ++deliveries; return true; } };
        const hermit::public_api::BinaryStorage storage{ [&](std::string_view, std::string_view) { ++saves; } };
        EXPECT_THROW(hermit::sd::internal::CallModernGradioApi(cfg, http, stream, handler, reader, storage, inputs, ""),
            std::exception);
        EXPECT_EQ(requests.size(), failure == "upload" ? 1U : failure == "submission" ? 2U : 3U) << failure;
        EXPECT_EQ(saves, 0U);
        EXPECT_EQ(deliveries, 0U);
    }
}

TEST(gradio_contract, validates_all_file_references_before_fetching_or_saving)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_gradio_output_dir = "renders";
    for (const auto& invalid : {
        nlohmann::json{ { "path", "/tmp/../secret" }, { "url", "/gradio_api/file=/tmp/../secret" } },
        nlohmann::json{ { "path", "/tmp/second.png" }, { "url", "/unknown/file=/tmp/second.png" } },
        nlohmann::json{ { "path", "/tmp/second.png" } } })
    {
        std::size_t fetches{}, saves{}, deliveries{};
        const hermit::public_api::HttpExecutor http{ [&](const hermit::public_api::HttpRequestData& request)
        {
            if (request.target == "/call/predict")
                return hermit::public_api::HttpResponseData{ 200, R"({"event_id":"event-1"})", "application/json" };
            ++fetches;
            return hermit::public_api::HttpResponseData{ 200, "bytes", "image/png" };
        } };
        auto second = invalid;
        second["meta"] = { { "_type", "gradio.FileData" } };
        const nlohmann::json first{ { "path", "/tmp/first.png" }, { "url", "/gradio_api/file=/tmp/first.png" },
            { "meta", { { "_type", "gradio.FileData" } } } };
        const std::string event{ "event: complete\ndata: " + nlohmann::json::array({ first, second }).dump() + "\n\n" };
        const hermit::public_api::HttpStreamExecutor stream{ [&](const auto&, const auto& handler)
        {
            handler(event);
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::WebsocketMessageHandler handler{ [&](const auto&) { ++deliveries; return true; } };
        const hermit::public_api::BinaryStorage storage{ [&](std::string_view, std::string_view) { ++saves; } };
        EXPECT_THROW(hermit::sd::internal::CallModernGradioApi(cfg, http, stream, handler, {}, storage,
            nlohmann::json::array(), ""), std::invalid_argument);
        EXPECT_EQ(fetches, 0U);
        EXPECT_EQ(saves, 0U);
        EXPECT_EQ(deliveries, 0U);
    }
}

TEST(gradio_contract, stops_fetching_after_storage_failure)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_gradio_output_dir = "renders";
    std::vector<std::string> requests, writes;
    std::size_t deliveries{};
    const hermit::public_api::HttpExecutor http{ [&](const hermit::public_api::HttpRequestData& request)
    {
        requests.push_back(request.target);
        if (request.target == "/call/predict")
            return hermit::public_api::HttpResponseData{ 200, R"({"event_id":"event-1"})", "application/json" };
        return hermit::public_api::HttpResponseData{ 200, "bytes", "image/png" };
    } };
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto& handler)
    {
        handler(R"(event: complete
data: [{"path":"/tmp/one.png","url":"/file=/tmp/one.png","meta":{"_type":"gradio.FileData"}},{"path":"/tmp/two.png","url":"/file=/tmp/two.png","meta":{"_type":"gradio.FileData"}},{"path":"/tmp/three.png","url":"/file=/tmp/three.png","meta":{"_type":"gradio.FileData"}}]

)");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [&](const auto&) { ++deliveries; return true; } };
    const hermit::public_api::BinaryStorage storage{ [&](std::string_view path, std::string_view bytes)
    {
        EXPECT_EQ(bytes, "bytes");
        writes.emplace_back(path);
        if (writes.size() == 2U) throw std::runtime_error{ "injected write failure" };
    } };
    EXPECT_THROW(hermit::sd::internal::CallModernGradioApi(cfg, http, stream, handler, {}, storage,
        nlohmann::json::array(), ""), std::runtime_error);
    EXPECT_EQ(requests, (std::vector<std::string>{ "/call/predict", "/file=/tmp/one.png", "/file=/tmp/two.png" }));
        EXPECT_EQ(writes, (std::vector<std::string>{ "renders/gradio-output-0.bin", "renders/gradio-output-1.bin" }));
    EXPECT_EQ(deliveries, 0U);
}

TEST(gradio_contract, rejects_invalid_local_paths_before_reading_or_uploading)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    for (const std::string invalid : { std::string{}, std::string{ "bad\0path", 8 }, std::string{ "bad\nname.png" } })
    {
        std::size_t reads{}, requests{}, streams{};
        const hermit::filesystem::FileReader reader{ [&](const auto&, std::ios_base::openmode)
        {
            ++reads;
            return std::string{ "input" };
        } };
        const hermit::public_api::HttpExecutor http{ [&](const auto&)
        {
            ++requests;
            return hermit::public_api::HttpResponseData{ 500 };
        } };
        const hermit::public_api::HttpStreamExecutor stream{ [&](const auto&, const auto&)
        {
            ++streams;
            return hermit::public_api::HttpStreamResponseData{ 500 };
        } };
        const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { return true; } };
        const auto inputs = nlohmann::json::array({ nlohmann::json{ { "path", "valid.png" } },
            nlohmann::json{ { "path", invalid } } });
        EXPECT_THROW(hermit::sd::internal::CallModernGradioApi(cfg, http, stream, handler, reader, {}, inputs, ""),
            std::invalid_argument);
        EXPECT_EQ(reads, 0U);
        EXPECT_EQ(requests, 0U);
        EXPECT_EQ(streams, 0U);
    }
}

TEST(ExceptionSafeMain, maps_stable_diffusion_modern_gradio_files_to_cli_upload_and_output)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-modern-gradio-files-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    {
        const std::string bytes{ "INPUTPNG" };
        std::ofstream input{ output_root / "inputs" / "input.png", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request["Cookie"], "access-token-unsecure=modern-gradio-files");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        if (request_count == 1)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/mounted/gradio_api/upload");
            EXPECT_TRUE(request[boost::beast::http::field::content_type].starts_with("multipart/form-data; boundary="));
            EXPECT_NE(request.body().find("filename=\"input.png\""), std::string::npos);
            EXPECT_NE(request.body().find("INPUTPNG"), std::string::npos);
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"(["/tmp/gradio/uploaded.png"])";
        }
        else if (request_count == 2)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/mounted/call/predict");
            const nlohmann::json payload = nlohmann::json::parse(request.body());
            EXPECT_EQ(payload.at("data"), nlohmann::json::array({ nlohmann::json{ { "path", "/tmp/gradio/uploaded.png" } } }));
            EXPECT_EQ(payload.at("session_hash"), "shared-session");
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"event_id":"event-files"})";
        }
        else if (request_count == 3)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/mounted/call/predict/event-files");
            response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
            response.body() = "event: complete\ndata: [{\"path\":\"/tmp/gradio/result.png\",\"url\":\"https://gradio.example.test/mounted/gradio_api/file=/tmp/gradio/result.png\",\"orig_name\":\"result.png\",\"meta\":{\"_type\":\"gradio.FileData\"}}]\n\n";
        }
        else
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/mounted/gradio_api/file=/tmp/gradio/result.png");
            response.body() = "OUTPUTPNG";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-call", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-gradio-api-name", "predict",
        "--stable-diffusion-api-options", "[null]", "--stable-diffusion-api-gradio-files", R"({"0":"inputs/input.png"})",
        "--stable-diffusion-api-gradio-session-hash", "shared-session", "--stable-diffusion-api-gradio-path-prefix", "/mounted/",
        "--stable-diffusion-api-gradio-output-dir", "renders", "--http-headers", R"({"Cookie":"access-token-unsecure=modern-gradio-files"})",
        "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 4U);
    EXPECT_EQ(nlohmann::json::parse(cout.str()), nlohmann::json::array({ "renders/gradio-output-0.png" }));
    std::ifstream output{ output_root / "renders" / "gradio-output-0.png", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "OUTPUTPNG");
}

TEST(ExceptionSafeMain, saves_stable_diffusion_gradio_streamed_file_from_cli)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-modern-gradio-stream-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);
    std::size_t request_count{};
    const std::string streamed_bytes{ "\x00\x01audio\xff", 8 };
    LoopbackHttpServer server{ [&request_count, &streamed_bytes](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request["Cookie"], "access-token-unsecure=gradio-stream");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        if (request_count == 1)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/config");
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[],"outputs":[7],"queue":false}],"components":[{"id":7,"type":"file","serializer":"FileSerializable"}]})";
        }
        else if (request_count == 2)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/api/predict/");
            const nlohmann::json payload = nlohmann::json::parse(request.body());
            EXPECT_EQ(payload.at("data"), nlohmann::json::array());
            EXPECT_EQ(payload.at("fn_index"), 0);
            EXPECT_EQ(payload.at("session_hash"), "shared-session");
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"data":[{"is_stream":true,"name":"shared-session/0/7","orig_name":"audio.wav"}]})";
        }
        else
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/stream/shared-session/0/7");
            response.set(boost::beast::http::field::content_type, "application/octet-stream");
            response.body() = streamed_bytes;
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-options", "[]",
        "--stable-diffusion-api-gradio-function-index", "0",
        "--stable-diffusion-api-gradio-session-hash", "shared-session", "--stable-diffusion-api-gradio-output-dir", "renders",
        "--http-headers", R"({"Cookie":"access-token-unsecure=gradio-stream"})", "--path-base", output_root.string(),
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 3U);
    EXPECT_EQ(nlohmann::json::parse(cout.str()).at("data"), nlohmann::json::array({ "renders/gradio-output-0.wav" }));
    std::ifstream output{ output_root / "renders" / "gradio-output-0.wav", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), streamed_bytes);
}

TEST(ExceptionSafeMain, maps_stable_diffusion_gradio_status_routes_to_cli_requests)
{
    struct Case
    {
        std::string action;
        std::string target;
        std::string response;
    };
    const std::vector<Case> cases{
        { "gradio-queue-status", "/webui/queue/status",
            R"({"msg":"estimation","queue_size":2,"avg_event_process_time":1.5,"avg_event_concurrent_process_time":0.75,"rank_eta":2.25,"queue_eta":1.5})" },
        { "gradio-startup-events", "/webui/startup-events", "true" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_EQ(request["Cookie"], "access-token-unsecure=gradio-status");
            EXPECT_TRUE(request.body().empty());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", test_case.action, "--stable-diffusion-webui-host", "127.0.0.1",
            "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-gradio-path-prefix", "/webui/",
            "--http-headers", R"({"Cookie":"access-token-unsecure=gradio-status"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };

        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(nlohmann::json::parse(cout.str()), nlohmann::json::parse(test_case.response)) << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_stable_diffusion_gradio_info_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/webui/info?serialize=false");
        EXPECT_EQ(request["Cookie"], "access-token-unsecure=gradio-session");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"named_endpoints":{"/predict":{"parameters":[],"returns":[]}},"unnamed_endpoints":{"1":{"parameters":[],"returns":[]}}})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-info", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-gradio-path-prefix", "/webui/",
        "--stable-diffusion-api-options", R"({"serialize":false})", "--http-headers",
        R"({"Cookie":"access-token-unsecure=gradio-session"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(nlohmann::json::parse(cout.str()).at("named_endpoints").at("/predict").at("returns"), nlohmann::json::array());
}

TEST(ExceptionSafeMain, maps_stable_diffusion_gradio_reset_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/webui/reset");
        EXPECT_EQ(request["Cookie"], "access-token-unsecure=gradio-session");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::object({ { "session_hash", "shared-session" }, { "fn_index", 3 } }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"success":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-reset", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-gradio-path-prefix", "/webui/",
        "--stable-diffusion-api-options", R"({"session_hash":"shared-session","fn_index":3})", "--http-headers",
        R"({"Cookie":"access-token-unsecure=gradio-session"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(nlohmann::json::parse(cout.str()).at("success"), true);
}

TEST(ExceptionSafeMain, maps_stable_diffusion_options_set_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/options");
        EXPECT_EQ(request["X-Proxy-Token"], "sd-options");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()), (nlohmann::json{ { "sd_model_checkpoint", "fixture-model" }, { "eta_noise_seed_delta", 23 } }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"status":"updated"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "options-set", "--stable-diffusion-webui-host", "127.0.0.1", "--stable-diffusion-webui-port", server.port(),
        "--stable-diffusion-api-options", R"({"sd_model_checkpoint":"fixture-model","eta_noise_seed_delta":23})",
        "--http-headers", R"({"X-Proxy-Token":"sd-options"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "{\"status\":\"updated\"}\n");
}

TEST(ExceptionSafeMain, maps_stable_diffusion_training_options_to_cli_requests)
{
    const std::vector<std::pair<std::string, std::string>> cases
    {
        { "create-embedding", "/sdapi/v1/create/embedding" },
        { "create-hypernetwork", "/sdapi/v1/create/hypernetwork" },
        { "train-embedding", "/sdapi/v1/train/embedding" },
        { "train-hypernetwork", "/sdapi/v1/train/hypernetwork" },
    };
    for (const auto& [action, target] : cases)
    {
        LoopbackHttpServer server{ [target](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), target);
            EXPECT_EQ(request["X-Proxy-Token"], "sd-training");
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(nlohmann::json::parse(request.body()), (nlohmann::json{ { "opaque", "pass-through" } }));
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"result":"accepted"})";
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", action, "--stable-diffusion-webui-host", "127.0.0.1", "--stable-diffusion-webui-port", server.port(),
            "--stable-diffusion-api-options", R"({"opaque":"pass-through"})", "--http-headers", R"({"X-Proxy-Token":"sd-training"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << action;
        server.Finish();
        EXPECT_EQ(cout.str(), "{\"result\":\"accepted\"}\n") << action;
    }
}

TEST(ExceptionSafeMain, maps_stable_diffusion_image_api_options_to_cli_requests)
{
    const std::vector<std::tuple<std::string, std::string, std::string>> cases
    {
        { "interrogate", "/sdapi/v1/interrogate", R"({"image":"aW1hZ2U=","model":"clip"})" },
        { "extra-single-image", "/sdapi/v1/extra-single-image", R"({"image":"aW1hZ2U=","upscaling_resize":2})" },
        { "extra-batch-images", "/sdapi/v1/extra-batch-images", R"({"imageList":[{"data":"aW1hZ2U=","name":"input.png"}]})" },
        { "png-info", "/sdapi/v1/png-info", R"({"image":"aW1hZ2U="})" },
    };
    for (const auto& [action, target, options] : cases)
    {
        LoopbackHttpServer server{ [target, options](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), target);
            EXPECT_EQ(request["X-Proxy-Token"], "sd-image-api");
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(options));
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"result":"accepted"})";
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", action, "--stable-diffusion-webui-host", "127.0.0.1", "--stable-diffusion-webui-port", server.port(),
            "--stable-diffusion-api-options", options, "--http-headers", R"({"X-Proxy-Token":"sd-image-api"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << action;
        server.Finish();
        EXPECT_EQ(cout.str(), "{\"result\":\"accepted\"}\n") << action;
    }
}

TEST(ExceptionSafeMain, maps_stable_diffusion_fixed_api_actions_to_cli_requests)
{
    using HttpMethod = boost::beast::http::verb;
    struct ActionCase
    {
        std::string action;
        HttpMethod method;
        std::string target;
    };
    const std::vector<ActionCase> actions{
        { "routes", HttpMethod::get, "/openapi.json" },
        { "pending-tasks", HttpMethod::get, "/internal/pending-tasks" },
        { "quicksettings-hint", HttpMethod::get, "/internal/quicksettings-hint" },
        { "ping", HttpMethod::get, "/internal/ping" },
        { "profile-startup", HttpMethod::get, "/internal/profile-startup" },
        { "sysinfo", HttpMethod::get, "/internal/sysinfo" },
        { "sysinfo-download", HttpMethod::get, "/internal/sysinfo-download" },
        { "options", HttpMethod::get, "/sdapi/v1/options" },
        { "cmd-flags", HttpMethod::get, "/sdapi/v1/cmd-flags" },
        { "samplers", HttpMethod::get, "/sdapi/v1/samplers" },
        { "schedulers", HttpMethod::get, "/sdapi/v1/schedulers" },
        { "upscalers", HttpMethod::get, "/sdapi/v1/upscalers" },
        { "latent-upscale-modes", HttpMethod::get, "/sdapi/v1/latent-upscale-modes" },
        { "stable-diffusion-webui-models", HttpMethod::get, "/sdapi/v1/stable-diffusion-webui-models" },
        { "stable-diffusion-webui-vae", HttpMethod::get, "/sdapi/v1/stable-diffusion-webui-vae" },
        { "hypernetworks", HttpMethod::get, "/sdapi/v1/hypernetworks" },
        { "face-restorers", HttpMethod::get, "/sdapi/v1/face-restorers" },
        { "realesrgan-models", HttpMethod::get, "/sdapi/v1/realesrgan-models" },
        { "prompt-styles", HttpMethod::get, "/sdapi/v1/prompt-styles" },
        { "embeddings", HttpMethod::get, "/sdapi/v1/embeddings" },
        { "memory", HttpMethod::get, "/sdapi/v1/memory" },
        { "scripts", HttpMethod::get, "/sdapi/v1/scripts" },
        { "script-info", HttpMethod::get, "/sdapi/v1/script-info" },
        { "extensions", HttpMethod::get, "/sdapi/v1/extensions" },
        { "interrupt", HttpMethod::post, "/sdapi/v1/interrupt" },
        { "skip", HttpMethod::post, "/sdapi/v1/skip" },
        { "refresh-embeddings", HttpMethod::post, "/sdapi/v1/refresh-embeddings" },
        { "refresh-checkpoints", HttpMethod::post, "/sdapi/v1/refresh-checkpoints" },
        { "refresh-vae", HttpMethod::post, "/sdapi/v1/refresh-vae" },
        { "unload-checkpoint", HttpMethod::post, "/sdapi/v1/unload-checkpoint" },
        { "reload-checkpoint", HttpMethod::post, "/sdapi/v1/reload-checkpoint" },
        { "server-kill", HttpMethod::post, "/sdapi/v1/server-kill" },
        { "server-restart", HttpMethod::post, "/sdapi/v1/server-restart" },
        { "server-stop", HttpMethod::post, "/sdapi/v1/server-stop" },
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&actions, &request_index](const LoopbackHttpServer::Request& request)
    {
        if (request_index >= actions.size())
        {
            ADD_FAILURE() << "Received an unexpected extra Stable Diffusion API request";
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        }
        const ActionCase& action{ actions[request_index++] };
        EXPECT_EQ(request.method(), action.method) << action.action;
        EXPECT_EQ(request.target(), action.target) << action.action;
        EXPECT_TRUE(request.body().empty()) << action.action;
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = "{}";
        return response;
    } };
    for (const ActionCase& action : actions)
    {
        CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", action.action, "--stable-diffusion-webui-host", "127.0.0.1",
            "--stable-diffusion-webui-port", server.port(), "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << action.action;
        EXPECT_EQ(cout.str(), action.action == "sysinfo-download" ? "{}" : "{}\n") << action.action;
    }
    server.Finish();
    EXPECT_EQ(request_index, actions.size());
}

TEST(ExceptionSafeMain, maps_stable_diffusion_generic_request_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::patch);
        EXPECT_EQ(request.target(), "/extension/custom?mode=fast");
        EXPECT_EQ(request["X-Request-Token"], "generic-sd-api");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()), (nlohmann::json{ { "enabled", true }, { "steps", 11 } }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.set("X-Fixture-Result", "patched");
        response.body() = R"({"extension":"accepted"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-method", "PATCH", "--stable-diffusion-api-path",
        "/extension/custom?mode=fast", "--stable-diffusion-api-options", R"({"enabled":true,"steps":11})",
        "--http-headers", R"({"X-Request-Token":"generic-sd-api"})", "--stable-diffusion-api-show-response-headers", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    const ScopedOstreamRedirect cerr{ boost::nowide::cerr };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "{\"extension\":\"accepted\"}\n");
    EXPECT_THAT(cerr.str(), testing::HasSubstr("X-Fixture-Result: patched"));
}

TEST(ExceptionSafeMain, forwards_stable_diffusion_gradio_token_route_through_generic_cli)
{
    const std::string response_body{ R"({"access_token":"fixture-token"})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/token");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Proxy-Token"], "gradio-token-route");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-method", "GET", "--stable-diffusion-api-path", "/token",
        "--http-headers", R"({"X-Proxy-Token":"gradio-token-route"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, forwards_stable_diffusion_gradio_session_routes_through_generic_cli)
{
    struct Route
    {
        std::string path;
        std::string response_body;
    };
    const std::vector<Route> routes{
        { "/user", R"({"username":"fixture-user"})" },
        { "/login_check", R"({"login_check":true})" },
        { "/app_id", R"({"app_id":"fixture-app"})" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&routes, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, routes.size());
        if (request_index >= routes.size()) return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const Route& route = routes[request_index++];
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), route.path);
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Proxy-Token"], "gradio-session-routes");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = route.response_body;
        return response;
    } };
    for (const Route& route : routes)
    {
        CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-webui-host", "127.0.0.1",
            "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-method", "GET", "--stable-diffusion-api-path",
            route.path, "--http-headers", R"({"X-Proxy-Token":"gradio-session-routes"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route.path;
        EXPECT_EQ(cout.str(), route.response_body + "\n") << route.path;
    }
    server.Finish();
    EXPECT_EQ(request_index, routes.size());
}

TEST(ExceptionSafeMain, forwards_stable_diffusion_gradio_login_form_and_cookie_through_generic_cli)
{
    const auto request_body_path = std::filesystem::current_path() / "runtime-stable-diffusion-gradio-login-body.txt";
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove(path); }
    } cleanup{ request_body_path };
    {
        std::ofstream request_body{ request_body_path, std::ios::binary };
        ASSERT_TRUE(request_body.is_open());
        request_body << "username=fixture-user&password=fixture-password";
    }
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/login");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/x-www-form-urlencoded");
        EXPECT_EQ(request["X-Proxy-Token"], "gradio-login-route");
        EXPECT_EQ(request.body(), "username=fixture-user&password=fixture-password");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.set(boost::beast::http::field::set_cookie, "fixture_session=accepted; Path=/; HttpOnly");
        response.body() = R"({"success":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-method", "POST", "--stable-diffusion-api-path", "/login",
        "--stable-diffusion-api-body-file", request_body_path.string(), "--stable-diffusion-api-content-type",
        "application/x-www-form-urlencoded", "--http-headers", R"({"X-Proxy-Token":"gradio-login-route"})",
        "--stable-diffusion-api-show-response-headers", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    const ScopedOstreamRedirect cerr{ boost::nowide::cerr };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "{\"success\":true}\n");
    EXPECT_THAT(cerr.str(), testing::HasSubstr("Set-Cookie: fixture_session=accepted; Path=/; HttpOnly"));
}

TEST(ExceptionSafeMain, downloads_stable_diffusion_gradio_file_through_generic_cli)
{
    const std::string image_body{ "\x89PNG\r\n\x1a\n\0fixture", 16 };
    LoopbackHttpServer server{ [&image_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/file=outputs/example%20image.png");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Proxy-Token"], "gradio-file-route");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "image/png");
        response.body() = image_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-method", "GET", "--stable-diffusion-api-path",
        "/file=outputs/example%20image.png", "--http-headers", R"({"X-Proxy-Token":"gradio-file-route"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), image_body);
}

TEST(ExceptionSafeMain, forwards_stable_diffusion_gradio_webui_asset_through_generic_cli)
{
    const std::string asset_body{ "window.fixtureAsset = true;" };
    LoopbackHttpServer server{ [&asset_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/webui-assets/app.bundle.js");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Proxy-Token"], "gradio-asset-route");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/javascript");
        response.body() = asset_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-method", "GET", "--stable-diffusion-api-path",
        "/webui-assets/app.bundle.js", "--http-headers", R"({"X-Proxy-Token":"gradio-asset-route"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), asset_body + "\n");
}

TEST(ExceptionSafeMain, maps_stable_diffusion_fastapi_documentation_routes_to_generic_cli)
{
    struct Route
    {
        std::string path;
        std::string content_type;
        std::string response_body;
    };
    const std::vector<Route> routes{
        { "/docs", "text/html; charset=utf-8", "<!doctype html><title>Swagger UI</title>" },
        { "/redoc", "text/html; charset=utf-8", "<!doctype html><title>ReDoc</title>" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&routes, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, routes.size());
        if (request_index >= routes.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const Route& route{ routes[request_index++] };
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), route.path);
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Docs-Token"], "sd-fastapi-docs");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, route.content_type);
        response.body() = route.response_body;
        return response;
    } };
    for (const Route& route : routes)
    {
        CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-webui-host", "127.0.0.1",
            "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-method", "GET",
            "--stable-diffusion-api-path", route.path, "--http-headers", R"({"X-Docs-Token":"sd-fastapi-docs"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route.path;
        EXPECT_EQ(cout.str(), route.response_body + "\n") << route.path;
    }
    server.Finish();
    EXPECT_EQ(request_index, routes.size());
}

TEST(ExceptionSafeMain, maps_stable_diffusion_websocket_options_to_cli_frames)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    const std::filesystem::path input_root{ std::filesystem::current_path() / "runtime-stable-diffusion-websocket-test" };
    std::filesystem::remove_all(input_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ input_root };
    std::filesystem::create_directories(input_root / "inputs");
    {
        std::ofstream binary{ input_root / "inputs" / "frame.bin", std::ios::binary };
        ASSERT_TRUE(binary.is_open());
        binary.write("\x00\xFF" "frame", 7);
    }
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    acceptor.non_blocking(true);
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_handshake{};
    bool received_expected_text{};
    bool received_expected_binary{};
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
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
            received_expected_handshake = upgrade_request.target() == "/queue/join?session_hash=abc"
                && upgrade_request["X-Proxy-Token"] == "sd-websocket";
            socket.accept(upgrade_request);

            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_text = !socket.got_binary()
                && nlohmann::json::parse(beast::buffers_to_string(incoming.data()))
                    == nlohmann::json::object({ { "fn_index", 0 }, { "session_hash", "abc" } });
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_binary = socket.got_binary()
                && beast::buffers_to_string(incoming.data()) == std::string{ "\x00\xFF" "frame", 7 };

            socket.text(true);
            const std::string text_response{ R"({"msg":"process_completed"})" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(text_response));
            socket.binary(true);
            const std::string binary_response{ "\x01\x02", 2 };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(binary_response));
            incoming.consume(incoming.size());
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
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "websocket", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", port, "--stable-diffusion-api-path", "/queue/join?session_hash=abc",
        "--stable-diffusion-api-websocket-send", R"({"fn_index":0,"session_hash":"abc"})",
        "--stable-diffusion-api-websocket-send-binary-file", "inputs/frame.bin",
        "--stable-diffusion-api-websocket-receive-count", "2", "--http-headers", R"({"X-Proxy-Token":"sd-websocket"})",
        "--path-base", input_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "Stable Diffusion WebUI WebSocket loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_handshake);
    EXPECT_TRUE(received_expected_text);
    EXPECT_TRUE(received_expected_binary);
    EXPECT_TRUE(client_closed);
    EXPECT_THAT(cout.str(), testing::HasSubstr(R"({"msg":"process_completed"})"));
    EXPECT_THAT(cout.str(), testing::HasSubstr(R"({"data":"AQI=","type":"binary"})"));
}

TEST(ExceptionSafeMain, calls_queued_stable_diffusion_gradio_function_through_cli_websocket)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = beast::websocket;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    acceptor.non_blocking(true);
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_config{};
    bool received_handshake{};
    bool received_hash{};
    bool received_data{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            const auto accept_socket{ [&](Tcp::socket& socket)
            {
                boost::system::error_code accept_error;
                for (unsigned int attempt{}; attempt < 500U; ++attempt)
                {
                    acceptor.accept(socket, accept_error);
                    if (!accept_error) return;
                    if (accept_error != asio::error::would_block && accept_error != asio::error::try_again)
                        throw boost::system::system_error{ accept_error };
                    std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
                }
                throw boost::system::system_error{ accept_error };
            } };
            Tcp::socket http_socket{ server_context };
            accept_socket(http_socket);
            beast::flat_buffer http_buffer;
            beast::http::request<beast::http::string_body> config_request;
            beast::http::read(http_socket, http_buffer, config_request);
            received_config = config_request.method() == beast::http::verb::get && config_request.target() == "/config"
                && config_request["Cookie"] == "access-token-unsecure=queued-gradio";
            beast::http::response<beast::http::string_body> config_response{ beast::http::status::ok, 11 };
            config_response.set(beast::http::field::content_type, "application/json");
            config_response.body() = R"({"version":"3.41.2","enable_queue":true,"dependencies":[{"backend_fn":true,"inputs":[],"outputs":[],"queue":true}]})";
            config_response.prepare_payload();
            config_response.keep_alive(false);
            beast::http::write(http_socket, config_response);

            websocket::stream<beast::tcp_stream> socket{ server_context };
            accept_socket(beast::get_lowest_layer(socket).socket());
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_handshake = upgrade_request.target() == "/queue/join"
                && upgrade_request["Cookie"] == "access-token-unsecure=queued-gradio"
                && upgrade_request["X-Proxy-Token"] == "queued-gradio-cli";
            socket.accept(upgrade_request);

            beast::flat_buffer incoming;
            socket.text(true);
            const std::string send_hash_message{ R"({"msg":"send_hash"})" };
            socket.write(asio::buffer(send_hash_message));
            socket.read(incoming);
            received_hash = !socket.got_binary()
                && nlohmann::json::parse(beast::buffers_to_string(incoming.data()))
                    == nlohmann::json({ { "fn_index", 0 }, { "session_hash", "shared-session" } });
            incoming.consume(incoming.size());
            const std::string send_data_message{ R"({"msg":"send_data"})" };
            socket.write(asio::buffer(send_data_message));
            socket.read(incoming);
            const nlohmann::json sent_data = nlohmann::json::parse(beast::buffers_to_string(incoming.data()));
            received_data = !socket.got_binary() && sent_data.at("data") == nlohmann::json::array({ "queued input" })
                && sent_data.at("fn_index") == 0 && sent_data.at("session_hash") == "shared-session";
            const std::string completed_message{ R"({"msg":"process_completed","success":true,"output":{"data":["queued result"]}})" };
            socket.write(asio::buffer(completed_message));
            incoming.consume(incoming.size());
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            if (close_error && close_error != websocket::error::closed && close_error != asio::error::connection_reset)
                throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", port, "--stable-diffusion-api-options", R"(["queued input"])" ,
        "--stable-diffusion-api-gradio-function-index", "0", "--stable-diffusion-api-gradio-session-hash", "shared-session",
        "--http-headers", R"({"Cookie":"access-token-unsecure=queued-gradio","X-Proxy-Token":"queued-gradio-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "Queued Gradio loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_config);
    EXPECT_TRUE(received_handshake);
    EXPECT_TRUE(received_hash);
    EXPECT_TRUE(received_data);
    std::istringstream event_stream{ cout.str() };
    std::vector<nlohmann::json> received_events;
    for (std::string line; std::getline(event_stream, line);)
        received_events.push_back(nlohmann::json::parse(line));
    ASSERT_EQ(received_events.size(), 3U);
    EXPECT_EQ(received_events.at(0).at("msg"), "send_hash");
    EXPECT_EQ(received_events.at(1).at("msg"), "send_data");
    EXPECT_EQ(received_events.at(2).at("msg"), "process_completed");
    EXPECT_EQ(received_events.at(2).at("output").at("data"), nlohmann::json::array({ "queued result" }));
}

TEST(ExceptionSafeMain, maps_stable_diffusion_progress_options_to_cli_requests)
{
    struct Case
    {
        std::string action;
        boost::beast::http::verb method;
        std::string target;
        std::string options;
        std::string body;
        std::string response;
    };
    const std::vector<Case> cases{
        { "progress", boost::beast::http::verb::get, "/sdapi/v1/progress?skip_current_image=true",
            R"({"skip_current_image":true})", "", R"({"progress":0.5})" },
        { "internal-progress", boost::beast::http::verb::post, "/internal/progress",
            R"({"id_task":"task-1","id_live_preview":-1})", R"({"id_task":"task-1","id_live_preview":-1})", R"({"progress":0.25})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_EQ(request["X-Progress-Token"], "sd-progress");
            if (test_case.body.empty()) EXPECT_EQ(request.body(), "");
            else EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body));
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", test_case.action, "--stable-diffusion-webui-host", "127.0.0.1",
            "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-api-options", test_case.options,
            "--http-headers", R"({"X-Progress-Token":"sd-progress"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, lists_vllm_omni_voices_from_cli)
{
    const std::string response_body{ R"({"voices":["default","narrator"],"uploaded_voices":[{"name":"custom_voice","consent":"consent-1","created_at":1738660000,"file_size":12,"mime_type":"audio/wav"}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/audio/voices");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-voices-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-voices-cli");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "voices", "list", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "vllm-voices-key", "--http-headers",
        R"({"X-Proxy-Token":"vllm-voices-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_omni_voice_upload_options_to_cli_requests)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-omni-voice-upload-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    {
        std::ofstream audio{ output_root / "inputs" / "sample.wav", std::ios::binary };
        ASSERT_TRUE(audio.is_open());
        audio << "AUDIO-SAMPLE";
    }
    int request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer loopback-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-voice");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request_count++ == 0)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/v1/audio/voices");
            response.body() = R"({"voices":["default"],"uploaded_voices":[{"name":"custom_voice","consent":"consent-1","created_at":1738660000,"file_size":5,"mime_type":"audio/wav"}]})";
            return response;
        }
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/voices");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"audio_sample\"; filename=\"sample.wav\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("Content-Type: audio/wav\r\n\r\nAUDIO-SAMPLE\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"name\"\r\n\r\ncustom_voice\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"consent\"\r\n\r\nconsent-1\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"ref_text\"\r\n\r\nhello there\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"speaker_description\"\r\n\r\nwarm voice\r\n"));
        response.body() = R"({"success":true,"voice":{"name":"custom_voice","consent":"consent-1","created_at":1738660001,"file_size":12,"mime_type":"audio/wav"}})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "voices", "upload", "--backend", "vllm", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--api-key", "loopback-key", "--http-headers", R"({"X-Proxy-Token":"vllm-voice"})", "--input-audio", "inputs/sample.wav",
        "--voice-name", "custom_voice", "--consent-record-id", "consent-1", "--voice-reference-text", "hello there",
        "--voice-description", "warm voice", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 2);
    EXPECT_EQ(nlohmann::json::parse(cout.str()).at("voice").at("name"), "custom_voice");
}

TEST(ExceptionSafeMain, maps_vllm_omni_voice_delete_name_to_cli_requests)
{
    int request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer loopback-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-voice-delete");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request_count++ == 0)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/v1/audio/voices");
            response.body() = R"({"voices":["default"],"uploaded_voices":[{"name":"custom.voice-1","consent":"consent-1","created_at":1738660000,"file_size":5,"mime_type":"audio/wav"}]})";
            return response;
        }
        EXPECT_EQ(request.method(), boost::beast::http::verb::delete_);
        EXPECT_EQ(request.target(), "/v1/audio/voices/custom.voice-1");
        response.body() = R"({"success":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "voices", "delete", "--backend", "vllm", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--api-key", "loopback-key", "--http-headers", R"({"X-Proxy-Token":"vllm-voice-delete"})", "--voice-name", "custom.voice-1", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 2);
    EXPECT_EQ(cout.str(), "{\"success\":true}\n");
}

TEST(ExceptionSafeMain, maps_vllm_omni_video_upload_options_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-omni-video-upload-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    for (const auto& [filename, contents] : std::vector<std::pair<std::string, std::string>>{
        { "still.png", "STILL-IMAGE" }, { "guide.mp4", "GUIDE-VIDEO" } })
    {
        std::ofstream file{ output_root / "inputs" / filename, std::ios::binary };
        ASSERT_TRUE(file.is_open());
        file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    }
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/videos");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer video-loopback-key");
        EXPECT_EQ(request["X-Proxy-Token"], "video-proxy");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"prompt\"\r\n\r\ncinematic lake"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"model\"\r\n\r\nvideo-model"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"num_frames\"\r\n\r\n80"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"input_reference\"; filename=\"still.png\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("\r\n\r\nSTILL-IMAGE\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"guide_files\"; filename=\"guide.mp4\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("\r\n\r\nGUIDE-VIDEO\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"extra_params\"\r\n\r\n{\"seed\":42}"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::accepted, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"id":"video-123","object":"video","status":"queued","created_at":1793201902})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "create", "--backend", "vllm", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--api-key", "video-loopback-key", "--http-headers", R"({"X-Proxy-Token":"video-proxy"})", "--model", "video-model",
        "--request-json", R"({"prompt":"cinematic lake","num_frames":80,"extra_params":{"seed":42}})",
        "--video-upload", "input_reference=inputs/still.png", "--video-upload", "guide_files=inputs/guide.mp4",
        "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(nlohmann::json::parse(cout.str()).at("status"), "queued");
}

TEST(ExceptionSafeMain, maps_vllm_omni_video_segmentation_to_cli_request)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-vllm-omni-video-segmentation-test" };
    std::filesystem::remove_all(root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ root };
    std::filesystem::create_directories(root / "inputs");
    {
        std::ofstream video{ root / "inputs" / "walk.mp4", std::ios::binary };
        ASSERT_TRUE(video.is_open());
        video.write("VIDEO-FRAME-DATA", 16);
    }
    std::string mask_mp4(12U, 'x');
    mask_mp4.replace(4U, 4U, "ftyp");
    const nlohmann::json response_body{
        { "created", 1793201902 }, { "model", "facebook/sam3" }, { "width", 10 }, { "height", 8 }, { "num_frames", 2 }, { "fps", 24.0 },
        { "objects", nlohmann::json::array({ nlohmann::json{ { "id", 3 }, { "prompt", "person" },
            { "mask_video", hermit::string_utils::Base64Encode(mask_mp4) } } }) },
        { "frames", nlohmann::json::array({ nlohmann::json{ { "frame_index", 0 }, { "instances", nlohmann::json::array({
            nlohmann::json{ { "id", 3 }, { "score", 0.93 }, { "box", nlohmann::json::array({ 1, 1, 5, 7 }) },
                { "mask", nlohmann::json{ { "size", nlohmann::json::array({ 8, 10 }) }, { "counts", nlohmann::json::array({ 20, 60 }) } } } } }) } },
            nlohmann::json{ { "frame_index", 1 }, { "instances", nlohmann::json::array() } } }) }
    };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/videos/segmentations");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer video-segmentation-key");
        EXPECT_EQ(request["X-Proxy-Token"], "video-segmentation");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"video\"; filename=\"walk.mp4\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("\r\n\r\nVIDEO-FRAME-DATA\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"prompt\"\r\n\r\nperson"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"prompts\"\r\n\r\n[\"bicycle\",\"car\"]"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"mask_video\"\r\n\r\ntrue"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"model\"\r\n\r\nfacebook/sam3"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "segment", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "video-segmentation-key", "--http-headers",
        R"({"X-Proxy-Token":"video-segmentation"})", "--input-video", "inputs/walk.mp4", "--model", "facebook/sam3",
        "--request-json", R"({"prompt":"person","prompts":["bicycle","car"],"mask_video":true})",
        "--path-base", root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(nlohmann::json::parse(cout.str()), response_body);
}

TEST(ExceptionSafeMain, maps_vllm_omni_video_depth_to_cli_request_and_output_files)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-vllm-omni-video-depth-test" };
    std::filesystem::remove_all(root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ root };
    std::filesystem::create_directories(root / "inputs");
    {
        std::ofstream video{ root / "inputs" / "walk.mp4", std::ios::binary };
        ASSERT_TRUE(video.is_open());
        video.write("VIDEO-INPUT-DATA", 16);
    }
    std::string video_result(12U, 'v');
    video_result.replace(4U, 4U, "ftyp");
    const std::string depth_result{ "PK\003\004npz" };
    nlohmann::json response_body{
        { "created", 1 }, { "model", "depth-anything/DA3-LARGE-1.1" }, { "width", 8 }, { "height", 6 },
        { "num_frames", 2 }, { "fps", 12.0 }, { "frame_indices", nlohmann::json::array({ 0, 2 }) },
        { "metric", false }, { "inverse", false }, { "depth_min", 0.1 }, { "depth_max", 2.0 },
        { "video", hermit::string_utils::Base64Encode(video_result) },
        { "depth", hermit::string_utils::Base64Encode(depth_result) },
        { "cameras", nlohmann::json{ { "convention", "opencv_world_to_camera" },
            { "intrinsics", nlohmann::json::array({ nlohmann::json::array({ nlohmann::json::array({ 1, 0, 4 }),
                nlohmann::json::array({ 0, 1, 3 }), nlohmann::json::array({ 0, 0, 1 }) }),
                nlohmann::json::array({ nlohmann::json::array({ 1, 0, 4 }), nlohmann::json::array({ 0, 1, 3 }),
                    nlohmann::json::array({ 0, 0, 1 }) }) }) },
            { "extrinsics", nlohmann::json::array({ nlohmann::json::array({ nlohmann::json::array({ 1, 0, 0, 0 }),
                nlohmann::json::array({ 0, 1, 0, 0 }), nlohmann::json::array({ 0, 0, 1, 0 }) }),
                nlohmann::json::array({ nlohmann::json::array({ 1, 0, 0, 0 }), nlohmann::json::array({ 0, 1, 0, 0 }),
                    nlohmann::json::array({ 0, 0, 1, 0 }) }) }) } } }
    };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/videos/depth");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer video-depth-key");
        EXPECT_EQ(request["X-Proxy-Token"], "video-depth");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"video\"; filename=\"walk.mp4\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("\r\n\r\nVIDEO-INPUT-DATA\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"input_size\"\r\n\r\n518"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"max_res\"\r\n\r\n-1"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"frame_stride\"\r\n\r\n2"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"colormap\"\r\n\r\ninferno"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"return_depth\"\r\n\r\ntrue"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"model\"\r\n\r\ndepth-anything/DA3-LARGE-1.1"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "depth", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "video-depth-key", "--http-headers",
        R"({"X-Proxy-Token":"video-depth"})", "--input-video", "inputs/walk.mp4", "--model", "depth-anything/DA3-LARGE-1.1",
        "--request-json", R"({"input_size":518,"max_res":-1,"frame_stride":2,"colormap":"inferno","return_depth":true})",
        "--output-file", "outputs/depth-result", "--path-base", root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream video_file{ root / "outputs" / "depth-result.mp4", std::ios::binary };
    ASSERT_TRUE(video_file.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ video_file }, std::istreambuf_iterator<char>{} }), video_result);
    std::ifstream depth_file{ root / "outputs" / "depth-result.npz", std::ios::binary };
    ASSERT_TRUE(depth_file.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ depth_file }, std::istreambuf_iterator<char>{} }), depth_result);
    nlohmann::json expected_metadata = response_body;
    expected_metadata.erase("video");
    expected_metadata.erase("depth");
    expected_metadata["video_file"] = "outputs/depth-result.mp4";
    expected_metadata["depth_file"] = "outputs/depth-result.npz";
    EXPECT_EQ(nlohmann::json::parse(cout.str()), expected_metadata);
}

TEST(ExceptionSafeMain, maps_vllm_omni_video_bodies_to_cli_request_and_vertices_file)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-vllm-omni-video-bodies-test" };
    std::filesystem::remove_all(root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ root };
    std::filesystem::create_directories(root / "inputs");
    const std::string video_data{ "VIDEO-INPUT-DATA" };
    const std::string frames_data{ R"([{"frame_index":0,"instances":[{"id":7,"box":[1,2,8,9]}]}])" };
    const std::string intrinsics_data{ R"([[[1000,0,320],[0,1000,240],[0,0,1]]])" };
    for (const auto& [filename, contents] : std::vector<std::pair<std::string, std::string>>{
        { "walk.mp4", video_data }, { "frames.json", frames_data }, { "intrinsics.json", intrinsics_data } })
    {
        std::ofstream input{ root / "inputs" / filename, std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    }
    const auto zeros = [](std::size_t count)
    {
        nlohmann::json values = nlohmann::json::array();
        for (std::size_t index{}; index < count; ++index) values.push_back(0.0);
        return values;
    };
    nlohmann::json keypoint_names = nlohmann::json::array();
    nlohmann::json keypoints_3d = nlohmann::json::array();
    nlohmann::json keypoints_2d = nlohmann::json::array();
    for (std::size_t index{}; index < 70U; ++index)
    {
        keypoint_names.push_back("keypoint_" + std::to_string(index));
        keypoints_3d.push_back(zeros(3U));
        keypoints_2d.push_back(zeros(2U));
    }
    const std::string vertices_data{ "PK\003\004npz" };
    nlohmann::json body_instance = nlohmann::json::object();
    body_instance["id"] = 7;
    body_instance["box"] = nlohmann::json::array({ 1, 2, 8, 9 });
    body_instance["focal_length"] = 1000.0;
    body_instance["camera_translation"] = zeros(3U);
    body_instance["keypoints_3d"] = std::move(keypoints_3d);
    body_instance["keypoints_2d"] = std::move(keypoints_2d);
    body_instance["global_rotation"] = zeros(3U);
    body_instance["body_pose"] = zeros(133U);
    body_instance["hand_pose"] = zeros(108U);
    body_instance["shape"] = zeros(45U);
    body_instance["scale"] = zeros(28U);
    nlohmann::json frame = nlohmann::json::object();
    frame["frame_index"] = 0;
    frame["bodies"] = nlohmann::json::array({ std::move(body_instance) });
    nlohmann::json response_body = nlohmann::json::object();
    response_body["created"] = 1;
    response_body["model"] = "facebook/sam-3d-body-dinov3";
    response_body["width"] = 640;
    response_body["height"] = 480;
    response_body["num_frames"] = 1;
    response_body["fps"] = 24.0;
    response_body["keypoint_names"] = std::move(keypoint_names);
    response_body["skeleton"] = nlohmann::json::array({ nlohmann::json::array({ 0, 1 }) });
    response_body["convention"] = "opencv";
    response_body["frames"] = nlohmann::json::array({ std::move(frame) });
    response_body["vertices"] = hermit::string_utils::Base64Encode(vertices_data);
    LoopbackHttpServer server{ [&response_body, &video_data, &frames_data, &intrinsics_data](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/videos/bodies");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer video-bodies-key");
        EXPECT_EQ(request["X-Proxy-Token"], "video-bodies");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"video\"; filename=\"walk.mp4\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("\r\n\r\n" + video_data + "\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"frames\"; filename=\"frames.json\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("\r\n\r\n" + frames_data + "\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"intrinsics\"; filename=\"intrinsics.json\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("\r\n\r\n" + intrinsics_data + "\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"use_masks\"\r\n\r\nfalse"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"return_vertices\"\r\n\r\ntrue"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"model\"\r\n\r\nfacebook/sam-3d-body-dinov3"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "bodies", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "video-bodies-key", "--http-headers",
        R"({"X-Proxy-Token":"video-bodies"})", "--input-video", "inputs/walk.mp4",
        "--video-frames-file", "inputs/frames.json", "--video-intrinsics-file", "inputs/intrinsics.json",
        "--model", "facebook/sam-3d-body-dinov3", "--request-json", R"({"return_vertices":true,"use_masks":false})",
        "--output-file", "outputs/body-result", "--path-base", root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream vertices_file{ root / "outputs" / "body-result.npz", std::ios::binary };
    ASSERT_TRUE(vertices_file.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ vertices_file }, std::istreambuf_iterator<char>{} }), vertices_data);
    response_body.erase("vertices");
    response_body["vertices_file"] = "outputs/body-result.npz";
    EXPECT_EQ(nlohmann::json::parse(cout.str()), response_body);
}
