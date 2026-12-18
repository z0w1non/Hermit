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
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ExceptionSafeMain, help)
{
    CommandLineArgs args{ "Hermit.exe", "--help" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    int result{};
    EXPECT_NO_THROW({
        result = hermit::ExceptionSafeMain(args.argc(), args.argv());
        });
    EXPECT_EQ(result, 0);
}

TEST(ExceptionSafeMain, help_short)
{
    CommandLineArgs args{ "Hermit.exe", "-h" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    int result{};
    EXPECT_NO_THROW({
        result = hermit::ExceptionSafeMain(args.argc(), args.argv());
        });
    EXPECT_EQ(result, 0);
}

TEST(ExceptionSafeMain, configures_log_sinks_and_severity_from_cli)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-cli-log-file-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    struct ResetLog
    {
        ~ResetLog() { hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kInfo); }
    } reset_log;

    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/health");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"ok":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "GET", "--http-path", "/health", "--path-base", output_root.string(),
        "--logging-file", "logs/hermit", "--logging-console", "--variable", "logging_probe=enabled" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    const ScopedOstreamRedirect console{ std::cerr };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();

    std::ifstream log_file{ output_root / "logs" / "hermit.txt" };
    ASSERT_TRUE(log_file.is_open());
    const std::string log_contents{ std::istreambuf_iterator<char>{ log_file }, std::istreambuf_iterator<char>{} };
    EXPECT_NE(log_contents.find("Variable configured"), std::string::npos);
    EXPECT_NE(console.str().find("Variable configured"), std::string::npos);
    EXPECT_NE(cout.str().find(R"({"ok":true})"), std::string::npos);
    const std::size_t console_size_before_warning{ console.str().size() };

    LoopbackHttpServer warning_server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/health");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"ok":true})";
        return response;
    } };
    CommandLineArgs warning_args{ "Hermit.exe", "backend-api", "request", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", warning_server.port(), "--http-method", "GET", "--http-path", "/health", "--path-base", output_root.string(),
        "--logging-file", "logs/warning", "--logging-level", "warning", "--logging-console", "--variable", "filtered_probe=hidden" };
    EXPECT_EQ(hermit::ExceptionSafeMain(warning_args.argc(), warning_args.argv()), 0);
    warning_server.Finish();

    std::ifstream warning_log_file{ output_root / "logs" / "warning.txt" };
    ASSERT_TRUE(warning_log_file.is_open());
    const std::string warning_log_contents{ std::istreambuf_iterator<char>{ warning_log_file }, std::istreambuf_iterator<char>{} };
    EXPECT_EQ(warning_log_contents.find("Variable configured"), std::string::npos);
    EXPECT_EQ(console.str().substr(console_size_before_warning).find("Variable configured"), std::string::npos);
}

TEST(ExceptionSafeMain, saves_vllm_generated_text_to_output_file)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-text-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json; charset=UTF-8");
        EXPECT_EQ(request["X-Proxy-Token"], "generation-options");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (body.value("echo", false))
        {
            const std::string prompt{ body.at("prompt").get<std::string>() };
            response.body() = prompt == "integration prompt"
                ? R"({"usage":{"prompt_tokens":2}})"
                : R"({"usage":{"prompt_tokens":4}})";
        }
        else
        {
            EXPECT_EQ(body.at("prompt"), "integration prompt");
            EXPECT_EQ(body.at("max_tokens"), 12);
            EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.25);
            EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.8);
            EXPECT_EQ(body.at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
            EXPECT_EQ(body.at("seed"), 42);
            EXPECT_DOUBLE_EQ(body.at("frequency_penalty").get<double>(), 0.3);
            EXPECT_DOUBLE_EQ(body.at("presence_penalty").get<double>(), -0.2);
            response.body() = R"({"choices":[{"text":"generated answer"}]})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--prompt", "integration prompt", "--output-file", "answers/result.txt",
        "--max-tokens", "12", "--temperature", "0.25", "--top-p", "0.8", "--stop-sequence", "END", "<DONE>",
        "--seed", "42", "--frequency-penalty", "0.3", "--presence-penalty", "-0.2",
        "--http-headers", R"({"X-Proxy-Token":"generation-options"})", "--min-completion-tokens", "1",
        "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 3U);
    const std::filesystem::path output_path{ output_root / "answers" / "result.txt" };
    std::ifstream output{ output_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << output_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "generated answer");
}

TEST(ExceptionSafeMain, maps_lmstudio_shared_generation_options_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-lmstudio-generation-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json; charset=UTF-8");
        EXPECT_EQ(request["X-Proxy-Token"], "lmstudio-generation");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (body.value("echo", false))
        {
            const std::string prompt{ body.at("prompt").get<std::string>() };
            response.body() = prompt == "integration prompt"
                ? R"({"usage":{"prompt_tokens":2}})"
                : R"({"usage":{"prompt_tokens":4}})";
        }
        else
        {
            EXPECT_EQ(body.at("prompt"), "integration prompt");
            EXPECT_EQ(body.at("max_tokens"), 12);
            EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.25);
            EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.8);
            EXPECT_EQ(body.at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
            EXPECT_EQ(body.at("seed"), 42);
            EXPECT_DOUBLE_EQ(body.at("frequency_penalty").get<double>(), 0.3);
            EXPECT_DOUBLE_EQ(body.at("presence_penalty").get<double>(), -0.2);
            response.body() = R"({"choices":[{"text":"generated answer"}]})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--completions-target", "/v1/completions", "--prompt", "integration prompt",
        "--output-file", "answers/result.txt", "--max-tokens", "12", "--temperature", "0.25", "--top-p", "0.8",
        "--stop-sequence", "END", "<DONE>", "--seed", "42", "--frequency-penalty", "0.3", "--presence-penalty", "-0.2",
        "--http-headers", R"({"X-Proxy-Token":"lmstudio-generation"})", "--min-completion-tokens", "1",
        "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 3U);
    const std::filesystem::path output_path{ output_root / "answers" / "result.txt" };
    std::ifstream output{ output_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << output_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "generated answer");
}

TEST(ExceptionSafeMain, maps_lmstudio_native_chat_options_to_cli_request)
{
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/v1/chat");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-native-key");
        EXPECT_EQ(request["X-Proxy-Token"], "native-chat");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-model");
        EXPECT_EQ(body.at("input"), "hello");
        EXPECT_EQ(body.at("previous_response_id"), "resp-old");
        EXPECT_TRUE(body.at("vendor_extension").get<bool>());
        EXPECT_EQ(body.at("max_output_tokens"), 96);
        EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.2);
        EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.8);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"model_instance_id":"selected-model","output":[{"type":"message","content":"hello"}],"stats":{"input_tokens":1,"total_output_tokens":2,"reasoning_output_tokens":0,"tokens_per_second":3.5,"time_to_first_token_seconds":0.25}})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "native-chat", "create", "--backend", "lm-studio",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "lm-native-key",
        "--request-json", R"({"model":"original-model","input":"hello","previous_response_id":"resp-old","vendor_extension":true})",
        "--model", "selected-model", "--max-tokens", "96", "--temperature", "0.2", "--top-p", "0.8",
        "--http-headers", R"({"X-Proxy-Token":"native-chat"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
}

TEST(ExceptionSafeMain, saves_llama_cpp_shared_generation_to_output_file)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-llama-cpp-shared-generation-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json; charset=UTF-8");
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
            response.body() = R"({"choices":[{"text":"llama.cpp answer"}]})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--completions-target", "/v1/completions", "--prompt", "hello", "--max-tokens", "12",
        "--min-completion-tokens", "1", "--http-headers", R"({"X-Proxy-Token":"llama-generation-output"})",
        "--output-file", "answers/result.txt", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "answers" / "result.txt", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "llama.cpp answer");
}

TEST(ExceptionSafeMain, maps_llama_cpp_completion_create_options_to_cli_request)
{
    const nlohmann::json response_body{ { "choices", nlohmann::json::array({ nlohmann::json{ { "text", "completion" } } }) } };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-completion-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-completion");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "model-id");
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_EQ(body.at("max_tokens"), 123);
        EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.25);
        EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.8);
        EXPECT_DOUBLE_EQ(body.at("presence_penalty").get<double>(), -0.4);
        EXPECT_EQ(body.at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
        EXPECT_EQ(body.at("vendor_extension").at("keep"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "completions", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"model":"model-id","prompt":"hello","vendor_extension":{"keep":true}})", "--max-tokens", "123",
        "--temperature", "0.25", "--top-p", "0.8", "--presence-penalty", "-0.4", "--stop-sequence", "END", "<DONE>",
        "--api-key", "llama-completion-key", "--http-headers", R"({"X-Proxy-Token":"llama-completion"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");

    LoopbackHttpServer alias_server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-completion-alias-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-completion-alias");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("prompt"), "alias prompt");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs alias_args{ "Hermit.exe", "completion", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", alias_server.port(), "--http-path", "/completions", "--request-json", R"({"prompt":"alias prompt"})",
        "--api-key", "llama-completion-alias-key", "--http-headers", R"({"X-Proxy-Token":"llama-completion-alias"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect alias_cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(alias_args.argc(), alias_args.argv()), 0);
    alias_server.Finish();
    EXPECT_EQ(alias_cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_openai_completion_options_to_cli_request)
{
    const std::string response_body{ R"({"id":"cmpl_vllm_cli","object":"text_completion","choices":[{"text":"answer","index":0,"finish_reason":"stop"}],"usage":{"prompt_tokens":2,"completion_tokens":1,"total_tokens":3}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-completions-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-completions-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-vllm-model");
        EXPECT_EQ(body.at("prompt"), "hello from Hermit");
        EXPECT_EQ(body.at("max_tokens"), 32);
        EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.35);
        EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.85);
        EXPECT_EQ(body.at("stop"), nlohmann::json::array({ "END" }));
        EXPECT_EQ(body.at("vendor_extension"), "preserved");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "completions", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"model":"request-model","prompt":"hello from Hermit","vendor_extension":"preserved"})",
        "--model", "selected-vllm-model", "--max-tokens", "32", "--temperature", "0.35", "--top-p", "0.85",
        "--stop-sequence", "END", "--api-key", "vllm-completions-key", "--http-headers",
        R"({"X-Proxy-Token":"vllm-completions-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, streams_vllm_openai_completions_from_cli)
{
    const std::string events{
        "data: {\"id\":\"cmpl_stream\",\"object\":\"text_completion\",\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n"
        "data: {\"id\":\"cmpl_stream\",\"object\":\"text_completion\",\"choices\":[{\"index\":0,\"text\":\"\",\"finish_reason\":\"stop\"}]}\n\n"
        "data: [DONE]\n\n" };
    LoopbackHttpServer server{ [&events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-stream-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-vllm-stream-model");
        EXPECT_EQ(body.at("prompt"), "stream through Hermit");
        EXPECT_EQ(body.at("temperature"), 0.2);
        EXPECT_TRUE(body.at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "completions", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", R"({"prompt":"stream through Hermit","stream":true})",
        "--model", "selected-vllm-stream-model", "--temperature", "0.2", "--api-key", "vllm-stream-key",
        "--http-headers", R"({"X-Proxy-Token":"vllm-stream-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), events);
}

TEST(ExceptionSafeMain, maps_vllm_chat_completion_options_to_cli_request)
{
    const std::string response_body{ R"({"id":"chatcmpl_vllm_cli","object":"chat.completion","choices":[{"index":0,"message":{"role":"assistant","content":"answer"},"finish_reason":"stop"}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-chat-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-chat-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-chat-model");
        EXPECT_EQ(body.at("messages"), nlohmann::json::array({ nlohmann::json{ {"role", "user"}, {"content", "hello"} } }));
        EXPECT_EQ(body.at("max_completion_tokens"), 24);
        EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.3);
        EXPECT_EQ(body.at("tools").size(), 1U);
        EXPECT_EQ(body.at("vendor_extension"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"messages":[{"role":"user","content":"hello"}],"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object"}}}],"vendor_extension":true})",
        "--model", "selected-chat-model", "--max-tokens", "24", "--temperature", "0.3", "--api-key", "vllm-chat-key",
        "--http-headers", R"({"X-Proxy-Token":"vllm-chat-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, streams_vllm_chat_completions_from_cli)
{
    const std::string events{
        "data: {\"id\":\"chatcmpl_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n"
        "data: {\"id\":\"chatcmpl_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n"
        "data: {\"id\":\"chatcmpl_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
        "data: [DONE]\n\n" };
    LoopbackHttpServer server{ [&events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-chat-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-chat-stream-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "chat-stream-model");
        EXPECT_EQ(body.at("messages").size(), 1U);
        EXPECT_TRUE(body.at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"model":"chat-stream-model","messages":[{"role":"user","content":"stream this"}],"stream":true})",
        "--api-key", "vllm-chat-stream-key", "--http-headers", R"({"X-Proxy-Token":"vllm-chat-stream-cli"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), events);
}

TEST(ExceptionSafeMain, maps_vllm_token_generation_to_cli_request)
{
    const std::string response_body{ R"({"request_id":"req-cli","output_mode":"tokens","choices":[{"index":0,"token_ids":[42,43],"finish_reason":"length","stop_reason":null}],"usage":{"completion_tokens":2}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/inference/v1/generate");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-token-generation-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-token-generation-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("token_ids"), nlohmann::json::array({ 151644, 872, 198 }));
        EXPECT_EQ(body.at("sampling_params").at("max_tokens"), 16);
        EXPECT_DOUBLE_EQ(body.at("sampling_params").at("temperature").get<double>(), 0.2);
        EXPECT_EQ(body.at("output_mode"), "tokens");
        EXPECT_EQ(body.at("vendor_extension").at("keep"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "token-generation", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"token_ids":[151644,872,198],"sampling_params":{"max_tokens":16,"temperature":0.2},"output_mode":"tokens","vendor_extension":{"keep":true}})",
        "--api-key", "vllm-token-generation-key", "--http-headers", R"({"X-Proxy-Token":"vllm-token-generation-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, streams_vllm_token_generation_from_cli)
{
    const std::string events{
        "data: {\"output_mode\":\"tokens\",\"choices\":[{\"index\":0,\"token_ids\":[42],\"finish_reason\":null}]}\r\n\r\n"
        "data: {\"output_mode\":\"tokens\",\"choices\":[],\"usage\":{\"completion_tokens\":2}}\r\n\r\n"
        "data: {\"output_mode\":\"tokens\",\"choices\":[{\"index\":0,\"token_ids\":[43],\"finish_reason\":\"length\"}]}\r\n\r\n"
        "data: [DONE]\r\n\r\n" };
    LoopbackHttpServer server{ [&events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/inference/v1/generate");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-token-generation-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-token-generation-stream");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("token_ids"), nlohmann::json::array({ 1, 2 }));
        EXPECT_TRUE(body.at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "token-generation", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"token_ids":[1,2],"sampling_params":{"max_tokens":2},"output_mode":"tokens","stream":true})",
        "--api-key", "vllm-token-generation-stream-key", "--http-headers",
        R"({"X-Proxy-Token":"vllm-token-generation-stream"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), events);
}

TEST(ExceptionSafeMain, maps_vllm_cohere_chat_to_cli_request)
{
    const std::string response_body{ R"({"id":"cohere-chat-cli","finish_reason":"COMPLETE","message":{"role":"assistant","content":[{"type":"text","text":"hello back"}]},"usage":{"billed_units":{"input_tokens":2,"output_tokens":2}},"logprobs":[]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/cohere/v2/chat");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-cohere-chat-key");
        EXPECT_EQ(request["x-client-name"], "Hermit CLI");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-cohere-model");
        EXPECT_EQ(body.at("messages").at(0).at("content").at(0).at("text"), "hello from CLI");
        EXPECT_EQ(body.at("documents"), nlohmann::json::array({ "reference text" }));
        EXPECT_FALSE(body.at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "cohere-chat", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "selected-cohere-model", "--request-json",
        R"({"model":"body-cohere-model","messages":[{"role":"user","content":[{"type":"text","text":"hello from CLI"}]}],"documents":["reference text"],"stream":false})",
        "--api-key", "vllm-cohere-chat-key", "--http-headers", R"({"x-client-name":"Hermit CLI"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, streams_vllm_cohere_chat_from_cli)
{
    const std::string events{
        "data: {\"type\":\"message-start\",\"id\":\"cohere-stream-cli\"}\n\n"
        "data: {\"type\":\"content-start\",\"index\":0}\n\n"
        "data: {\"type\":\"content-delta\",\"index\":0,\"delta\":{\"message\":{\"content\":{\"text\":\"hello\"}}}}\n\n"
        "data: {\"type\":\"content-end\",\"index\":0}\n\n"
        "data: {\"type\":\"message-end\",\"delta\":{\"finish_reason\":\"COMPLETE\"}}\n\n" };
    LoopbackHttpServer server{ [&events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/cohere/v2/chat");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-cohere-stream-key");
        EXPECT_EQ(request["x-client-name"], "Hermit stream");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "cohere-stream-model");
        EXPECT_TRUE(body.at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "cohere-chat", "stream", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "cohere-stream-model", "--request-json",
        R"({"model":"body-cohere-model","messages":[{"role":"user","content":"stream hello"}],"stream":true})",
        "--api-key", "vllm-cohere-stream-key", "--http-headers", R"({"x-client-name":"Hermit stream"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), events);
}

TEST(ExceptionSafeMain, maps_ollama_chat_completion_create_to_cli_request)
{
    const nlohmann::json request_body = nlohmann::json::parse(
        R"({"model":"qwen3","messages":[{"role":"user","content":"hello"}],"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object"}}}],"tool_choice":"auto","stream":false})");
    const std::string response_body{
        R"({"id":"chatcmpl_ollama_cli","object":"chat.completion","choices":[{"index":0,"message":{"role":"assistant","content":"answer"},"finish_reason":"stop"}]})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-chat-completions-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-chat-completions");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--api-key", "ollama-chat-completions-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-chat-completions"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, streams_ollama_chat_completions_from_cli)
{
    const std::string events{
        "data: {\"id\":\"chatcmpl_ollama_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n"
        "data: {\"id\":\"chatcmpl_ollama_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n"
        "data: {\"id\":\"chatcmpl_ollama_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
        "data: [DONE]\n\n" };
    LoopbackHttpServer server{ [&events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-chat-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-chat-stream");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "qwen3");
        EXPECT_EQ(body.at("messages").size(), 1U);
        EXPECT_TRUE(body.at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"model":"qwen3","messages":[{"role":"user","content":"hello"}],"stream":true})",
        "--api-key", "ollama-chat-stream-key", "--http-headers", R"({"X-Proxy-Token":"ollama-chat-stream"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), events);
}

TEST(ExceptionSafeMain, maps_llama_cpp_native_completion_options_to_cli_request)
{
    const nlohmann::json request_body = nlohmann::json::parse(
        R"({"prompt":["Say hello",[12,34]],"n_predict":12,"temperature":0.2,"top_p":0.8,"stream":false,"return_tokens":true,"cache_prompt":true,"vendor_extension":{"keep":true}})");
    const nlohmann::json response_body = nlohmann::json::parse(
        R"({"content":"native answer","timings":{"prompt_n":3,"predicted_n":2}})");
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/completion");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-native-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-native-completion");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "completion", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--api-key", "llama-native-key",
        "--http-headers", R"({"X-Proxy-Token":"llama-native-completion"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, streams_llama_cpp_native_completion_options_from_cli)
{
    const nlohmann::json request_body = nlohmann::json::parse(
        R"({"prompt":"complete this","n_predict":12,"temperature":0.2,"top_p":0.8,"stream":true,"return_tokens":true,"vendor_extension":{"keep":true}})");
    const std::string response_body{ "data: {\"content\":\"native\",\"stop\":false}\n\n"
        "data: {\"content\":\" completion\",\"stop\":true}\n\n" };
    LoopbackHttpServer server{ [&request_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/completion");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-native-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-native-stream");
        EXPECT_EQ(request["X-Conversation-Id"], "native-conversation-1");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
        response.body() = "data: {\"content\":\"native\",\"stop\":false}\n\n"
            "data: {\"content\":\" completion\",\"stop\":true}\n\n";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "completion", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--llama-cpp-conversation-id", "native-conversation-1",
        "--api-key", "llama-native-stream-key", "--http-headers", R"({"X-Proxy-Token":"llama-native-stream"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body);
}

TEST(ExceptionSafeMain, maps_koboldcpp_openai_text_create_options_to_cli_requests)
{
    using Json = nlohmann::json;
    struct TestCase
    {
        std::string command;
        std::string path;
        Json request_body;
        Json expected_body;
        Json response_body;
    };
    const Json completion_request{
        { "model", "body-model" }, { "prompt", "complete this" }, { "temperature", 0.1 },
        { "vendor_extension", { { "keep", true } } }
    };
    const Json chat_request{
        { "model", "body-model" }, { "messages", Json::array({ Json{ { "role", "user" }, { "content", "hello" } } }) },
        { "tools", Json::array({ Json{ { "type", "function" }, { "function", { { "name", "lookup" } } } } }) },
        { "vendor_extension", { { "keep", true } } }
    };
    const auto with_shared_overrides = [](Json body)
    {
        body["model"] = "selected-model";
        body["max_tokens"] = 23;
        body["temperature"] = 0.25;
        body["top_p"] = 0.8;
        body["seed"] = 42;
        body["presence_penalty"] = -0.2;
        body["stop"] = Json::array({ "END", "<DONE>" });
        return body;
    };
    std::vector<TestCase> cases;
    for (const std::string& path : { "/v1/completions", "/v1/completion", "/completions" })
    {
        cases.push_back({ "completions", path, completion_request, with_shared_overrides(completion_request),
            Json{ { "id", "completion" }, { "object", "text_completion" }, { "choices", Json::array({ Json{ { "index", 0 }, { "text", "answer" } } }) } } });
    }
    for (const std::string& path : { "/v1/chat/completions", "/chat/completions" })
    {
        cases.push_back({ "chat-completions", path, chat_request, with_shared_overrides(chat_request),
            Json{ { "id", "chat" }, { "object", "chat.completion" }, { "choices", Json::array({ Json{ { "index", 0 },
                { "message", { { "role", "assistant" }, { "content", "answer" } } } } }) } } });
    }

    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), test_case.path);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-openai-key");
            EXPECT_EQ(request["X-Proxy-Token"], "kobold-openai-create");
            EXPECT_EQ(Json::parse(request.body()), test_case.expected_body);
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body.dump();
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", test_case.command, "create", "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-path", test_case.path,
            "--request-json", test_case.request_body.dump(), "--model", "selected-model", "--max-tokens", "23",
            "--temperature", "0.25", "--top-p", "0.8", "--seed", "42", "--presence-penalty", "-0.2",
            "--stop-sequence", "END", "<DONE>", "--api-key", "kobold-openai-key",
            "--http-headers", R"({"X-Proxy-Token":"kobold-openai-create"})", "--logging-file", "" };
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.path;
        server.Finish();
        expected_output += test_case.response_body.dump() + "\n";
    }
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, streams_koboldcpp_chat_completions_from_cli)
{
    const nlohmann::json request_body{
        { "model", "streaming-model" },
        { "messages", nlohmann::json::array({ nlohmann::json{
            { "role", "user" },
            { "content", nlohmann::json::array({
                nlohmann::json{ { "type", "text" }, { "text", "Describe this clip." } },
                nlohmann::json{ { "type", "image_url" }, { "image_url", { { "url", "data:image/png;base64,aW1hZ2U=" } } } },
                nlohmann::json{ { "type", "input_audio" }, { "input_audio", { { "data", "YXVkaW8=" } } } } }) }
        } }) },
        { "stream", true }
    };
    const std::string events{
        "data: {\"id\":\"chatcmpl_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n"
        "data: {\"id\":\"chatcmpl_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"A cat\"},\"finish_reason\":null}]}\n\n"
        "data: {\"id\":\"chatcmpl_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
        "data: [DONE]\n\n"
    };
    LoopbackHttpServer server{ [&request_body, &events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-chat-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-chat-stream");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "create", "--backend", "koboldcpp",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--request-json", request_body.dump(),
        "--api-key", "kobold-chat-stream-key", "--http-headers", R"({"X-Proxy-Token":"kobold-chat-stream"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), events);
}

TEST(ExceptionSafeMain, maps_llama_cpp_chat_completion_count_token_routes_to_cli_requests)
{
    const std::string response_body{ R"({"object":"response.input_tokens","input_tokens":7})" };
    for (const auto& [path_option, expected_target] : std::vector<std::pair<std::string, std::string>>{
        { "", "/v1/chat/completions/input_tokens" },
        { "/chat/completions/input_tokens", "/chat/completions/input_tokens" } })
    {
        LoopbackHttpServer server{ [&response_body, &expected_target](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), expected_target);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-token-count-key");
            EXPECT_EQ(request["X-Proxy-Token"], "chat-count");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("model"), "local-model");
            EXPECT_EQ(body.at("messages").size(), 1);
            if (body.at("messages").size() == 1)
            {
                EXPECT_EQ(body.at("messages").at(0).at("role"), "user");
                EXPECT_EQ(body.at("messages").at(0).at("content"), "hello");
            }
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "chat-completions", "count-tokens", "--backend", "llama-cpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--request-json",
            R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})",
            "--api-key", "llama-token-count-key", "--http-headers", R"({"X-Proxy-Token":"chat-count"})" };
        if (!path_option.empty())
        {
            arguments.insert(arguments.end(), { "--http-path", path_option });
        }
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), response_body + "\n");
    }
}

TEST(ExceptionSafeMain, maps_llama_cpp_responses_count_token_routes_to_cli_requests)
{
    const std::string response_body{ R"({"object":"response.input_tokens","input_tokens":11})" };
    for (const auto& [path_option, expected_target] : std::vector<std::pair<std::string, std::string>>{
        { "", "/v1/responses/input_tokens" }, { "/responses/input_tokens", "/responses/input_tokens" } })
    {
        LoopbackHttpServer server{ [&response_body, &expected_target](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), expected_target);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-response-count-key");
            EXPECT_EQ(request["X-Proxy-Token"], "response-count");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("model"), "local-model");
            EXPECT_EQ(body.at("input"), "hello");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "responses", "count-tokens", "--backend", "llama-cpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--request-json",
            R"({"model":"local-model","input":"hello"})", "--api-key", "llama-response-count-key",
            "--http-headers", R"({"X-Proxy-Token":"response-count"})" };
        if (!path_option.empty()) arguments.insert(arguments.end(), { "--http-path", path_option });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), response_body + "\n");
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_responses_routes_to_cli_requests)
{
    const nlohmann::json request_body{ { "model", "koboldcpp/model" }, { "input", "hello" },
        { "vendor_extension", { { "keep", true } } } };
    const std::string response_body{
        R"({"id":"resp-kobold","object":"response","status":"completed","output":[{"type":"message"}]})" };
    struct Route { std::string target; bool explicit_path; };
    const std::vector<Route> routes{ { "/v1/responses", false }, { "/responses", true } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    for (const Route& route : routes)
    {
        LoopbackHttpServer server{ [&route, &request_body, &response_body](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), route.target);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-responses-key");
            EXPECT_EQ(request["X-Proxy-Token"], "kobold-responses");
            EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "responses", "create", "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--request-json", request_body.dump(),
            "--api-key", "kobold-responses-key", "--http-headers", R"({"X-Proxy-Token":"kobold-responses"})",
            "--logging-file", "" };
        if (route.explicit_path)
        {
            arguments.insert(arguments.end() - 2, { "--http-path", route.target });
        }
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route.target;
        server.Finish();
    }
    EXPECT_EQ(cout.str(), response_body + "\n" + response_body + "\n");
}

TEST(ExceptionSafeMain, streams_koboldcpp_responses_to_cli_sse)
{
    const std::string events{ "event: response.created\ndata: {\"type\":\"response.created\"}\n\n"
        "event: response.output_text.delta\ndata: {\"type\":\"response.output_text.delta\",\"delta\":\"hello\"}\n\n"
        "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" };
    LoopbackHttpServer server{ [&events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/responses");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-responses-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-responses-stream");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "koboldcpp/model");
        EXPECT_EQ(body.at("input"), "hello from CLI");
        EXPECT_TRUE(body.at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-path", "/responses", "--request-json",
        R"({"model":"koboldcpp/model","input":"hello from CLI","stream":true})",
        "--api-key", "kobold-responses-stream-key", "--http-headers", R"({"X-Proxy-Token":"kobold-responses-stream"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), events);
}

TEST(ExceptionSafeMain, maps_ollama_responses_create_to_cli_request)
{
    const nlohmann::json request_body = nlohmann::json::parse(
        R"({"model":"qwen3:8b","input":"weather in Tokyo","tools":[{"type":"function","name":"get_weather","parameters":{"type":"object","properties":{"city":{"type":"string"}}}}],"truncation":"disabled","stream":false,"vendor_extension":{"keep":true}})");
    const std::string response_body{
        R"({"id":"resp-ollama-cli","object":"response","status":"completed","output":[{"type":"function_call","name":"get_weather","arguments":"{\"city\":\"Tokyo\"}"}]})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/responses");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-responses-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-responses");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--api-key", "ollama-responses-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-responses"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, streams_ollama_responses_to_cli_sse)
{
    const std::string events{ "event: response.created\ndata: {\"type\":\"response.created\"}\n\n"
        "event: response.output_text.delta\ndata: {\"type\":\"response.output_text.delta\",\"delta\":\"hello\"}\n\n"
        "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" };
    LoopbackHttpServer server{ [&events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/responses");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-responses-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-responses-stream");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "qwen3:8b");
        EXPECT_EQ(body.at("input"), "hello from CLI");
        EXPECT_EQ(body.at("truncation"), "disabled");
        EXPECT_TRUE(body.at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"model":"qwen3:8b","input":"hello from CLI","truncation":"disabled","stream":true})",
        "--api-key", "ollama-responses-stream-key", "--http-headers", R"({"X-Proxy-Token":"ollama-responses-stream"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), events);
}

TEST(ExceptionSafeMain, maps_ollama_responses_compaction_to_cli_request)
{
    const nlohmann::json request_body = nlohmann::json::parse(
        R"({"model":"qwen3:8b","input":"compact this conversation","tools":[],"truncation":"disabled"})");
    const std::string response_body{
        R"({"id":"resp_compact_cli","object":"response.compaction","created_at":1730000000,"output":[{"type":"compaction","encrypted_content":"{\"type\":\"ollama_compaction\",\"version\":1,\"summary\":\"hello\"}"}],"usage":{"input_tokens":12,"output_tokens":4,"total_tokens":16}})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/responses/compact");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-compact-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-compact");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "responses", "compact", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--api-key", "ollama-compact-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-compact"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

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
    const std::filesystem::path input_root{ std::filesystem::current_path() / "runtime-realtime-transcription-cli-test" };
    std::filesystem::remove_all(input_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ input_root };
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

TEST(ExceptionSafeMain, maps_ollama_account_options_to_cli_requests)
{
    struct Case
    {
        std::string action;
        boost::beast::http::status status;
        std::string response_body;
    };
    const std::vector<Case> cases{
        { "show", boost::beast::http::status::ok,
            R"({"id":"550e8400-e29b-41d4-a716-446655440000","email":"redacted","name":"Example User","bio":"Profile","avatarurl":"/avatar","firstname":"Example","lastname":"User","plan":"pro"})" },
        { "show", boost::beast::http::status::unauthorized,
            R"({"error":"unauthorized","signin_url":"https://ollama.com/connect?name=loopback&key=signin"})" },
        { "signout", boost::beast::http::status::ok, "null" },
        { "signout", boost::beast::http::status::ok, "" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), test_case.action == "show" ? "/api/me" : "/api/signout");
            EXPECT_TRUE(request.body().empty());
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            LoopbackHttpServer::Response response{ test_case.status, 11 };
            if (!test_case.response_body.empty()) response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "account", test_case.action, "--backend", "ollama", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_ollama_account_disconnect_option_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::delete_);
        EXPECT_EQ(request.target(), "/api/user/keys/key%2Fwith%20reserved");
        EXPECT_TRUE(request.body().empty());
        EXPECT_FALSE(request[boost::beast::http::field::authorization].size());
        EXPECT_TRUE(request["X-Proxy-Token"].empty());
        return LoopbackHttpServer::Response{ boost::beast::http::status::no_content, 11 };
    } };
    CommandLineArgs args{ "Hermit.exe", "account", "disconnect", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--ollama-account-encoded-key", "key/with reserved", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "\n");
}

TEST(ExceptionSafeMain, maps_ollama_blob_options_to_cli_requests)
{
    const std::string digest{ "sha256:" + std::string(64, 'a') };
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-ollama-blobs-cli-test" };
    std::filesystem::remove_all(output_root);
    std::filesystem::create_directories(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    {
        std::ofstream payload{ output_root / "payload.bin", std::ios::binary };
        ASSERT_TRUE(payload.is_open());
        payload << "blob-payload";
    }

    struct Case
    {
        std::string action;
        boost::beast::http::status response_status;
        std::string expected_output;
    };
    const std::vector<Case> cases{
        { "exists", boost::beast::http::status::ok, "{\"exists\":true}\n" },
        { "exists", boost::beast::http::status::not_found, "{\"exists\":false}\n" },
        { "create", boost::beast::http::status::created, "created\n" },
        { "create", boost::beast::http::status::ok, "exists\n" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&digest, &test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.target(), "/api/blobs/" + digest);
            EXPECT_FALSE(request[boost::beast::http::field::authorization].size());
            EXPECT_EQ(request["X-Proxy-Token"], "ollama-blob");
            if (test_case.action == "exists")
            {
                EXPECT_EQ(request.method(), boost::beast::http::verb::head);
                EXPECT_TRUE(request.body().empty());
            }
            else
            {
                EXPECT_EQ(request.method(), boost::beast::http::verb::post);
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/octet-stream");
                EXPECT_EQ(request.body(), "blob-payload");
            }
            return LoopbackHttpServer::Response{ test_case.response_status, 11 };
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "blobs", test_case.action, "--backend", "ollama",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--ollama-blob-digest", digest,
            "--http-headers", R"({"X-Proxy-Token":"ollama-blob"})", "--path-base", output_root.string(), "--logging-file", "" };
        if (test_case.action == "create") arguments.insert(arguments.end() - 2, { "--request-body-file", "payload.bin" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.expected_output) << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_ollama_openai_model_list_api_key_to_cli_request)
{
    const nlohmann::json response_body{ { "object", "list" }, { "data", nlohmann::json::array({ nlohmann::json{
        { "id", "gemma4:latest" }, { "object", "model" }, { "created", 1765152000 }, { "owned_by", "library" } } }) } };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-openai-model-list-key");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "ollama-openai-model-list-key", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_health_methods_to_cli_requests)
{
    LoopbackHttpServer get_server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-health");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = "Ollama is running";
        return response;
    } };
    CommandLineArgs get_args{ "Hermit.exe", "health", "check", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", get_server.port(), "--http-headers", R"({"X-Proxy-Token":"ollama-health"})", "--logging-file", "" };
    {
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(get_args.argc(), get_args.argv()), 0);
        get_server.Finish();
        EXPECT_NE(cout.str().find("Ollama is running"), std::string::npos);
    }

    LoopbackHttpServer head_server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::head);
        EXPECT_EQ(request.target(), "/");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-health");
        EXPECT_TRUE(request.body().empty());
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    CommandLineArgs head_args{ "Hermit.exe", "health", "check", "--backend", "ollama", "--http-method", "HEAD",
        "--backend-host", "127.0.0.1", "--backend-port", head_server.port(),
        "--http-headers", R"({"X-Proxy-Token":"ollama-health"})", "--logging-file", "" };
    {
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(head_args.argc(), head_args.argv()), 0);
        head_server.Finish();
        EXPECT_EQ(cout.str(), "\n");
    }
}

TEST(ExceptionSafeMain, maps_ollama_openai_model_detail_to_cli_request)
{
    const nlohmann::json response_body{ { "id", "publisher/model name" }, { "object", "model" },
        { "created", 1765152000 }, { "owned_by", "publisher" } };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models/publisher%2Fmodel%20name");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-openai-model-detail-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-openai-model-detail");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "openai-show", "--backend", "ollama", "--model", "publisher/model name",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "ollama-openai-model-detail-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-openai-model-detail"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_version_to_cli_request)
{
    const std::string response_body{ R"({"version":"0.7.0"})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/version");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-version");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "version", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"ollama-version"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_model_recommendations_to_cli_request)
{
    const std::string response_body{
        R"({"recommendations":[{"model":"qwen3:8b","description":"General assistant","context_length":32768,"max_output_tokens":8192,"vram_bytes":8589934592,"required_plan":"pro","thinking":{"values":[false,true,"high"],"default":true}}],"mappings":{"codex":{"model":"qwen3-coder:30b","required_plan":"pro"}}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/experimental/model-recommendations");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-recommendations-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-recommendations");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "recommendations", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "ollama-recommendations-key", "--http-headers",
        R"({"X-Proxy-Token":"ollama-recommendations"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_cloud_status_to_cli_request)
{
    const std::string response_body{ R"({"cloud":{"disabled":false,"source":"both"}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/status");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-cloud-status");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "cloud", "status", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"ollama-cloud-status"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_model_list_api_key_to_cli_request)
{
    const nlohmann::json response_body{ { "models", nlohmann::json::array({ nlohmann::json{
        { "name", "gemma4:latest" }, { "model", "gemma4:latest" }, { "digest", "sha256:abc" },
        { "size", 1024 }, { "modified_at", "2026-12-08T00:00:00Z" }, { "details", nlohmann::json::object() } } }) } };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/tags");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-model-list-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-model-list");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "ollama-model-list-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-model-list"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_model_action_options_to_cli_requests)
{
    struct Case
    {
        std::string action;
        boost::beast::http::verb method;
        std::string target;
        std::string body;
    };
    const std::vector<Case> cases{
        { "create", boost::beast::http::verb::post, "/api/create",
            R"({"model":"new-model","from":"base","files":{"model.gguf":"sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"stream":false})" },
        { "copy", boost::beast::http::verb::post, "/api/copy", R"({"source":"base","destination":"backup"})" },
        { "delete", boost::beast::http::verb::delete_, "/api/delete", R"({"model":"old-model"})" },
        { "pull", boost::beast::http::verb::post, "/api/pull", R"({"model":"library/model","stream":false})" },
        { "push", boost::beast::http::verb::post, "/api/push", R"({"model":"account/model","stream":false})" },
        { "pull", boost::beast::http::verb::post, "/proxy/ollama/pull", R"({"model":"library/model","stream":false})" },
        { "push", boost::beast::http::verb::post, "/proxy/ollama/push", R"({"model":"account/model","stream":false})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method) << test_case.action;
            EXPECT_EQ(request.target(), test_case.target) << test_case.action;
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-model-token") << test_case.action;
            EXPECT_EQ(request["X-Proxy-Token"], "ollama-model-lifecycle") << test_case.action;
            EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body)) << test_case.action;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"status":"success"})";
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "models", test_case.action, "--backend", "ollama",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--model-action-json", test_case.body,
            "--api-key", "ollama-model-token", "--http-headers", R"({"X-Proxy-Token":"ollama-model-lifecycle"})",
            "--logging-file", "" };
        if ((test_case.action == "pull" && test_case.target != "/api/pull")
            || (test_case.action == "push" && test_case.target != "/api/push"))
            arguments.insert(arguments.end() - 2, { "--ollama-model-action-target", test_case.target });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), "{\"status\":\"success\"}\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_ollama_local_web_options_to_cli_requests)
{
    struct Case
    {
        std::string action;
        std::string target;
        std::string body;
        std::string response_body;
    };
    const std::vector<Case> cases{
        { "search", "/api/experimental/web_search", R"({"query":"local model tools","max_results":2})",
            R"({"results":[{"title":"Local docs","url":"https://example.com","content":"available"}]})" },
        { "fetch", "/api/experimental/web_fetch", R"({"url":"https://example.com/docs"})",
            R"({"title":"Local docs","content":"available","links":["https://example.com"]})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post) << test_case.action;
            EXPECT_EQ(request.target(), test_case.target) << test_case.action;
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json") << test_case.action;
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty()) << test_case.action;
            EXPECT_EQ(request["X-Proxy-Token"], "ollama-local-web") << test_case.action;
            EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body)) << test_case.action;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "web", test_case.action, "--backend", "ollama",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--ollama-web-target", "local",
            "--http-headers", R"({"X-Proxy-Token":"ollama-local-web"})", "--logging-file", "" };
        if (test_case.action == "search")
            arguments.insert(arguments.end() - 2, { "--query", "local model tools", "--ollama-web-max-results", "2" });
        else arguments.insert(arguments.end() - 2, { "--ollama-web-url", "https://example.com/docs" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_web_search_to_cli_request)
{
    const std::string response_body{ R"([{"title":"Release","url":"https://example.test","snippet":"Details"}])" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/extra/websearch");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-web-key");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-web-search");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json({ { "q", "latest release" } }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "web", "search", "--backend", "koboldcpp", "--query", "latest release",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "kobold-web-key",
        "--http-headers", R"({"X-Proxy-Token":"kobold-web-search"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_local_cloud_proxy_routes_api_key_to_cli_requests)
{
    struct Case
    {
        std::string path;
        std::string response_body;
        std::string proxy_token;
    };
    const std::vector<Case> cases{
        { "/api/balance", R"({"included":{"session":{"remaining_percent":75}}})", "ollama-local-balance" },
        { "/api/usage?range=24h&scope=team", R"({"range":"24h","scope":"team"})", "ollama-local-usage" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), test_case.path);
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-local-cloud-key");
            EXPECT_EQ(request["X-Proxy-Token"], test_case.proxy_token);
            EXPECT_TRUE(request.body().empty());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "ollama", "--http-method", "GET",
            "--http-path", test_case.path, "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--api-key", "ollama-local-cloud-key", "--http-headers", "{\"X-Proxy-Token\":\"" + test_case.proxy_token
                + "\"}", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.path;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.path;
    }
}

TEST(ExceptionSafeMain, maps_ollama_running_models_target_to_cli_request)
{
    const std::string response_body{
        R"({"models":[{"name":"gemma4","model":"gemma4","digest":"sha256:abc","size":10,"details":{},"expires_at":"2025-10-03T23:34:03Z","size_vram":8,"context_length":4096}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/proxy/ollama/running?source=inventory-test");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-running-token");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-running-models");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "running", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--ollama-running-models-target", "/proxy/ollama/running?source=inventory-test",
        "--api-key", "ollama-running-token", "--http-headers", R"({"X-Proxy-Token":"ollama-running-models"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, validates_ollama_running_models_response_for_custom_target)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/proxy/ollama/ps");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"unexpected":[]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "running", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--ollama-running-models-target", "/proxy/ollama/ps", "--logging-file", "" };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 1);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_koboldcpp_ollama_compatible_model_actions_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string target;
        boost::beast::http::verb method;
        std::string request_body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "show", "/api/show", boost::beast::http::verb::post, R"({"model":"kobold-model"})", R"({})" },
        { "running", "/api/ps", boost::beast::http::verb::get, {}, R"({"models":[]})" },
        { "ollama-version", "/api/version", boost::beast::http::verb::get, {}, R"({"version":"0.7.0"})" }
    };

    for (const TestCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            EXPECT_EQ(request["X-Proxy-Token"], "kobold-model-api");
            EXPECT_EQ(request.body(), test_case.request_body);
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };

        std::vector<std::string> arguments{ "Hermit.exe", "models", test_case.action, "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-headers",
            R"({"X-Proxy-Token":"kobold-model-api"})", "--logging-file", "" };
        if (test_case.action == "show")
        {
            arguments.insert(arguments.begin() + 3, { "--model", "kobold-model" });
        }
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_ollama_native_generation_options_to_cli_request)
{
    const std::string response_body{ R"({"model":"selected-model","created_at":"2026-12-07T00:00:00Z","response":"generated","done":true,"prompt_eval_count":2,"eval_count":1})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/generate");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-cli-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-native-generation");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-model");
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_FALSE(body.at("stream").get<bool>());
        EXPECT_EQ(body.at("keep_alive"), "5m");
        EXPECT_EQ(body.at("options").at("num_predict"), 123);
        EXPECT_DOUBLE_EQ(body.at("options").at("temperature").get<double>(), 0.25);
        EXPECT_DOUBLE_EQ(body.at("options").at("top_p").get<double>(), 0.8);
        EXPECT_EQ(body.at("options").at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
        EXPECT_DOUBLE_EQ(body.at("options").at("frequency_penalty").get<double>(), 0.3);
        EXPECT_DOUBLE_EQ(body.at("options").at("presence_penalty").get<double>(), -0.2);
        EXPECT_EQ(body.at("options").at("num_ctx"), 4096);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "native-generate", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"model":"base-model","prompt":"hello","stream":false,"options":{"num_ctx":4096,"temperature":0.9},"keep_alive":"5m"})",
        "--model", "selected-model", "--max-tokens", "123", "--temperature", "0.25", "--top-p", "0.8",
        "--stop-sequence", "END", "<DONE>", "--frequency-penalty", "0.3", "--presence-penalty", "-0.2",
        "--api-key", "ollama-cli-key", "--http-headers", R"({"X-Proxy-Token":"ollama-native-generation"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_native_chat_options_to_cli_request)
{
    const nlohmann::json response_body = nlohmann::json::parse(
        R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","message":{"role":"assistant","content":"","tool_calls":[{"function":{"name":"lookup","arguments":{"query":"Hermit"}}}]},"done":true,"prompt_eval_count":5,"eval_count":2})");
    const nlohmann::json request_body = nlohmann::json::parse(
        R"({"model":"body-model","messages":[{"role":"user","content":"find Hermit"}],"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object","properties":{"query":{"type":"string"}},"required":["query"]}}}],"stream":false,"keep_alive":"5m","options":{"num_ctx":4096,"temperature":0.9},"vendor_extension":{"keep":true}})");
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/chat");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-chat-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-native-chat");
        nlohmann::json expected_body = request_body;
        expected_body["model"] = "selected-model";
        expected_body["options"]["num_predict"] = 123;
        expected_body["options"]["temperature"] = 0.25;
        expected_body["options"]["top_p"] = 0.8;
        expected_body["options"]["stop"] = nlohmann::json::array({ "END", "<DONE>" });
        expected_body["options"]["frequency_penalty"] = 0.3;
        expected_body["options"]["presence_penalty"] = -0.2;
        EXPECT_EQ(nlohmann::json::parse(request.body()), expected_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "native-chat", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--model", "selected-model",
        "--max-tokens", "123", "--temperature", "0.25", "--top-p", "0.8", "--stop-sequence", "END", "<DONE>",
        "--frequency-penalty", "0.3", "--presence-penalty", "-0.2", "--api-key", "ollama-chat-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-native-chat"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, streams_ollama_native_chat_options_from_cli)
{
    const std::string response_body{
        R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","message":{"role":"assistant","content":"Hi"},"done":false})" "\n"
        R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","message":{"role":"assistant","content":""},"done":true,"done_reason":"stop","total_duration":10,"prompt_eval_count":1,"eval_count":1})" "\n" };
    const nlohmann::json request_body = nlohmann::json::parse(
        R"({"model":"body-model","messages":[{"role":"user","content":"hello"}],"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object"}}}],"stream":true,"keep_alive":"5m","options":{"num_ctx":4096,"temperature":0.9},"vendor_extension":{"keep":true}})");
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/chat");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-chat-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-native-chat-stream");
        nlohmann::json expected_body = request_body;
        expected_body["model"] = "selected-model";
        expected_body["options"]["num_predict"] = 32;
        expected_body["options"]["temperature"] = 0.25;
        expected_body["options"]["top_p"] = 0.8;
        expected_body["options"]["stop"] = nlohmann::json::array({ "END" });
        expected_body["options"]["frequency_penalty"] = 0.3;
        expected_body["options"]["presence_penalty"] = -0.2;
        EXPECT_EQ(nlohmann::json::parse(request.body()), expected_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/x-ndjson");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "native-chat", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--model", "selected-model",
        "--max-tokens", "32", "--temperature", "0.25", "--top-p", "0.8", "--stop-sequence", "END",
        "--frequency-penalty", "0.3", "--presence-penalty", "-0.2", "--api-key", "ollama-chat-stream-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-native-chat-stream"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body);
}

TEST(ExceptionSafeMain, maps_koboldcpp_ollama_compatible_native_commands_to_cli_requests)
{
    LoopbackHttpServer generate_server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/generate");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-native");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-model");
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_EQ(body.at("keep_alive"), "5m");
        EXPECT_TRUE(body.at("vendor_extension").at("keep").get<bool>());
        EXPECT_FALSE(body.at("stream").get<bool>());
        EXPECT_EQ(body.at("options").at("num_predict"), 48);
        EXPECT_DOUBLE_EQ(body.at("options").at("temperature").get<double>(), 0.2);
        EXPECT_DOUBLE_EQ(body.at("options").at("top_p").get<double>(), 0.7);
        EXPECT_FALSE(body.at("options").contains("frequency_penalty"));
        EXPECT_DOUBLE_EQ(body.at("options").at("presence_penalty").get<double>(), -0.1);
        EXPECT_EQ(body.at("options").at("num_ctx"), 4096);
        EXPECT_EQ(body.at("options").at("stop"), nlohmann::json::array({ "END" }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","response":"generated","done":true})";
        return response;
    } };
    CommandLineArgs generate_args{ "Hermit.exe", "native-generate", "create", "--backend", "koboldcpp",
        "--backend-host", "127.0.0.1", "--backend-port", generate_server.port(), "--api-key", "kobold-password",
        "--http-headers", R"({"X-Proxy-Token":"kobold-native"})", "--request-json",
        R"({"model":"body-model","prompt":"hello","stream":false,"keep_alive":"5m","options":{"num_ctx":4096},"vendor_extension":{"keep":true}})",
        "--model", "selected-model", "--max-tokens", "48",
        "--temperature", "0.2", "--top-p", "0.7", "--presence-penalty", "-0.1",
        "--stop-sequence", "END", "--logging-file", "" };
    {
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(generate_args.argc(), generate_args.argv()), 0);
        EXPECT_NE(cout.str().find("generated"), std::string::npos);
    }
    generate_server.Finish();

    LoopbackHttpServer chat_server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/chat");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-native");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-model");
        EXPECT_EQ(body.at("messages").size(), 1U);
        EXPECT_EQ(body.at("tools").size(), 1U);
        EXPECT_TRUE(body.at("vendor_extension").at("keep").get<bool>());
        EXPECT_FALSE(body.at("stream").get<bool>());
        EXPECT_EQ(body.at("options").at("num_predict"), 32);
        EXPECT_DOUBLE_EQ(body.at("options").at("temperature").get<double>(), 0.3);
        EXPECT_DOUBLE_EQ(body.at("options").at("top_p").get<double>(), 0.9);
        EXPECT_EQ(body.at("options").at("num_ctx"), 8192);
        EXPECT_EQ(body.at("options").at("stop"), nlohmann::json::array({ "END" }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","message":{"role":"assistant","content":"chat"},"done":true})";
        return response;
    } };
    CommandLineArgs chat_args{ "Hermit.exe", "native-chat", "create", "--backend", "koboldcpp",
        "--backend-host", "127.0.0.1", "--backend-port", chat_server.port(), "--api-key", "kobold-password",
        "--http-headers", R"({"X-Proxy-Token":"kobold-native"})", "--request-json",
        R"({"model":"body-model","messages":[{"role":"user","content":"hello"}],"stream":false,"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object"}}}],"options":{"num_ctx":8192},"vendor_extension":{"keep":true}})",
        "--model", "selected-model",
        "--max-tokens", "32", "--temperature", "0.3", "--top-p", "0.9", "--stop-sequence", "END", "--logging-file", "" };
    {
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(chat_args.argc(), chat_args.argv()), 0);
        EXPECT_NE(cout.str().find("chat"), std::string::npos);
    }
    chat_server.Finish();
}

TEST(ExceptionSafeMain, maps_text_generation_webui_health_check_to_cli_request)
{
    const std::string response_body{ R"({"status":"ok"})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/internal/health");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-health-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-health");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "tg-health-key", "--http-headers", R"({"X-Proxy-Token":"tg-health"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_textgen_root_options_request_to_cli)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::options);
        EXPECT_EQ(request.target(), "/");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-options-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-options");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"("OK")";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "OPTIONS", "--http-path", "/", "--api-key", "textgen-options-key",
        "--http-headers", R"({"X-Proxy-Token":"textgen-options"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), R"("OK")" "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_audio_transcription_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-textgen-audio-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);
    const std::string audio_data{ "RIFF\0WAVE", 9 };
    {
        std::ofstream audio_file{ output_root / "speech.wav", std::ios::binary };
        ASSERT_TRUE(audio_file.is_open());
        audio_file.write(audio_data.data(), static_cast<std::streamsize>(audio_data.size()));
    }

    const std::string response_body{ R"({"text":"recognized words"})" };
    LoopbackHttpServer server{ [&audio_data, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/transcriptions");
        EXPECT_TRUE(std::string{ request[boost::beast::http::field::content_type] }.starts_with("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-audio-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-audio");
        EXPECT_NE(request.body().find("name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav"), std::string::npos);
        EXPECT_NE(request.body().find(audio_data), std::string::npos);
        EXPECT_NE(request.body().find("name=\"model\"\r\n\r\ntiny\r\n"), std::string::npos);
        EXPECT_NE(request.body().find("name=\"language\"\r\n\r\nja\r\n"), std::string::npos);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "transcribe", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--input-audio", "speech.wav", "--request-json", R"({"language":"ja"})",
        "--api-key", "textgen-audio-key", "--http-headers", R"({"X-Proxy-Token":"textgen-audio"})",
        "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_model_info_to_cli_request)
{
    const std::string response_body{ R"({"model_name":"ExampleModel","lora_names":["style-a","style-b"]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/internal/model/info");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-model-info-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-model-info");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "info", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "tg-model-info-key", "--http-headers", R"({"X-Proxy-Token":"tg-model-info"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_textgen_anthropic_messages_to_cli_request)
{
    const nlohmann::json request_body{
        { "max_tokens", 64 },
        { "system", "Be concise." },
        { "messages", nlohmann::json::array({
            nlohmann::json{ { "role", "user" }, { "content", "hello" } }
        }) },
        { "metadata", nlohmann::json{ { "user_id", "cli-user" } } }
    };
    const std::string response_body{
        R"({"id":"msg_cli_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":3,"output_tokens":1}})"
    };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/messages");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["x-api-key"], "textgen-anthropic-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-anthropic");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "textgen-anthropic-key", "--request-json", request_body.dump(),
        "--http-headers", R"({"X-Proxy-Token":"textgen-anthropic"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_textgen_chat_completions_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-chat-completions-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-chat-completions");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-model");
        EXPECT_EQ(body.at("messages"), nlohmann::json::array({ nlohmann::json{ { "role", "user" }, { "content", "hello" } } }));
        EXPECT_EQ(body.at("max_tokens"), 32);
        EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.4);
        EXPECT_TRUE(body.at("tool_choice").is_string());
        EXPECT_EQ(body.at("custom_extension"), "preserved");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"id":"chatcmpl_textgen_cli","object":"chat.completion","choices":[{"index":0,"message":{"role":"assistant","content":"hello"},"finish_reason":"stop"}]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "create", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "textgen-chat-completions-key", "--request-json",
        R"({"model":"original-model","messages":[{"role":"user","content":"hello"}],"tool_choice":"auto","custom_extension":"preserved"})",
        "--model", "selected-model", "--max-tokens", "32", "--temperature", "0.4", "--http-headers",
        R"({"X-Proxy-Token":"textgen-chat-completions"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_NE(cout.str().find("chatcmpl_textgen_cli"), std::string::npos);
}

TEST(ExceptionSafeMain, maps_textgen_openai_model_commands_to_cli_requests)
{
    struct Case
    {
        std::string command;
        std::string model;
        std::string target;
        std::string response_body;
    };
    const std::vector<Case> cases{
        { "openai-list", "", "/v1/models",
            R"({"object":"list","data":[{"id":"publisher/model","object":"model","created":1735689600,"owned_by":"publisher"}]})" },
        { "openai-show", "publisher/model", "/v1/models/publisher%2Fmodel",
            R"({"id":"publisher/model","object":"model","created":1735689600,"owned_by":"publisher"})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_TRUE(request.body().empty());
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-model-key");
            EXPECT_EQ(request["X-Proxy-Token"], "textgen-models");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> argv{ "Hermit.exe", "models", test_case.command, "--backend", "text-generation-webui",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "textgen-model-key",
            "--http-headers", R"({"X-Proxy-Token":"textgen-models"})", "--logging-file", "" };
        if (!test_case.model.empty()) argv.insert(argv.end() - 2, { "--model", test_case.model });
        CommandLineArgs args{ argv };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.command;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.command;
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_openai_model_list_to_cli_request)
{
    const std::string response_body{
        R"({"object":"list","data":[{"id":"koboldcpp/model.gguf","object":"model"}]})"
    };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-model-list");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "koboldcpp",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--http-headers", R"({"X-Proxy-Token":"kobold-model-list"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_generation_stop_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/internal/stop-generation");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-stop-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-stop");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"("OK")";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generation", "stop", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "tg-stop-key", "--http-headers", R"({"X-Proxy-Token":"tg-stop"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), R"("OK")" "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_chat_prompt_to_cli_request)
{
    const nlohmann::json request_body{
        { "messages", nlohmann::json::array({
            nlohmann::json{ { "role", "system" }, { "content", "Be concise." } },
            nlohmann::json{ { "role", "user" }, { "content", "hello" } }
        }) },
        { "max_new_tokens", 24 },
        { "custom_extension", true }
    };
    const std::string response_body{ R"({"prompt":"formatted prompt"})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/internal/chat-prompt");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-chat-prompt-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-chat-prompt");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "chat-prompt", "create", "--backend", "text-generation-webui", "--request-json", request_body.dump(),
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "tg-chat-prompt-key",
        "--http-headers", R"({"X-Proxy-Token":"tg-chat-prompt"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_logits_to_cli_request)
{
    const std::string response_body{ R"({"logits":{"hello":-0.25,"world":1.5}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/internal/logits");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-logits-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-logits");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_EQ(body.at("temperature"), 0.7);
        EXPECT_EQ(body.at("top_k"), 20);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "logits", "get", "--backend", "text-generation-webui", "--request-json",
        R"({"prompt":"hello","temperature":0.7,"top_k":20})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--api-key", "tg-logits-key", "--http-headers", R"({"X-Proxy-Token":"tg-logits"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_health_check_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/ping");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "health");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"status":"available"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"health"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), R"({"status":"available"})" "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_generation_check_methods_to_cli_requests)
{
    struct TestCase
    {
        boost::beast::http::verb method;
        std::string body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { boost::beast::http::verb::get, "", R"({"results":[]})" },
        { boost::beast::http::verb::post, R"({"genkey":"request-42"})", R"({"results":[{"text":"partial"}]})" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), test_case.method);
        EXPECT_EQ(request.target(), "/api/extra/generate/check");
        EXPECT_EQ(request.body(), test_case.body);
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-generation-key");
        EXPECT_EQ(request["X-Proxy-Token"], "generation-check-cli");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generation", "check", "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "kobold-generation-key",
            "--http-headers", R"({"X-Proxy-Token":"generation-check-cli"})" };
        if (!test_case.body.empty()) arguments.insert(arguments.end(), { "--request-json", test_case.body });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

