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
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto output_root{ temporary_directory.path() / "runtime-cli-log-file-test" };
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
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto output_root{ temporary_directory.path() / "runtime-vllm-text-output-test" };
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
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto output_root{ temporary_directory.path() / "runtime-lmstudio-generation-options-test" };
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

TEST(ExceptionSafeMain, maps_vllm_response_access_to_cli_requests)
{
    std::size_t count{};
    LoopbackHttpServer server{ [&](const LoopbackHttpServer::Request& request)
    {
        const bool cancel{ count++ == 1 };
        EXPECT_EQ(request.method(), cancel ? boost::beast::http::verb::post : boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), cancel ? "/v1/responses/resp_123/cancel" : "/v1/responses/resp_123");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer fixture");
        EXPECT_EQ(request["X-Proxy-Token"], "fixture");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"id":"resp_123","status":"cancelled","output":[]})";
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    for (const auto* action : { "get", "cancel" })
    {
        CommandLineArgs args{ "Hermit.exe", "responses", action, "--backend", "vllm",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "fixture",
            "--request-json", R"({"response_id":"resp_123"})", "--http-headers",
            R"({"X-Proxy-Token":"fixture"})", "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    }
    server.Finish();
    EXPECT_EQ(count, 2U);
}

TEST(ExceptionSafeMain, saves_llama_cpp_shared_generation_to_output_file)
{
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto output_root{ temporary_directory.path() / "runtime-llama-cpp-shared-generation-output-test" };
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
        EXPECT_EQ(body.at("model"), "selected");
        EXPECT_EQ(body.at("vendor_extension").at("keep"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "token-generation", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"token_ids":[151644,872,198],"sampling_params":{"max_tokens":16,"temperature":0.2},"output_mode":"tokens","vendor_extension":{"keep":true}})",
        "--model", "selected",
        "--api-key", "vllm-token-generation-key", "--http-headers", R"({"X-Proxy-Token":"vllm-token-generation-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, streams_vllm_token_generation_from_cli)
{
    const std::string events{
        "data: {\"output_mode\":\"tokens\",\"usage\":null,\"choices\":[{\"index\":0,\"token_ids\":[42],\"finish_reason\":null}]}\r\n\r\n"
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

