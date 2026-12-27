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
#include "core/cli_test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ParseCommandLine, enforces_portable_temperature_and_top_p_ranges)
{
    const std::vector<std::pair<std::string, std::string>> invalid_values{
        { "-0.01", "below range" }, { "1.01", "above range" }, { "nan", "non-finite" } };
    for (const auto& option : { "--temperature", "--top-p" })
    {
        for (const auto& [value, reason] : invalid_values)
        {
            const std::vector<std::vector<std::string>> cases{
                { "Hermit.exe", "generate", "--backend", "ollama", option, value },
                { "Hermit.exe", "native-chat", "create", "--backend", "lm-studio", "--request-json",
                    R"({"model":"local-model","input":"hello"})", option, value },
                { "Hermit.exe", "chat-completions", "create", "--backend", "vllm", "--request-json",
                    R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})", option, value }
            };
            for (const auto& arguments : cases)
            {
                CommandLineArgs args{ arguments };
                hermit::Config cfg;
                EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
                    << option << " " << value << " (" << reason << ")";
            }
        }

        for (const auto& value : { "0", "1" })
        {
            CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama", option, value };
            hermit::Config cfg;
            EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << option << " boundary " << value;
        }
    }
}
TEST(ParseCommandLine, rejects_temperature_for_anthropic_messages_create)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", backend, "--request-json",
            R"({"model":"messages-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})",
            "--temperature", "0.5" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << backend;
    }
}
TEST(ParseCommandLine, rejects_top_p_for_anthropic_messages_create)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", backend, "--request-json",
            R"({"model":"messages-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})",
            "--top-p", "0.5" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << backend;
    }
}
TEST(ParseCommandLine, enforces_positive_max_tokens_across_text_create_commands)
{
    const std::vector<std::vector<std::string>> operations{
        { "Hermit.exe", "generate", "--backend", "text-generation-webui" },
        { "Hermit.exe", "chat-completions", "create", "--backend", "vllm", "--request-json",
            R"({"model":"model-id","messages":[{"role":"user","content":"hello"}]})" },
        { "Hermit.exe", "responses", "create", "--backend", "ollama", "--request-json",
            R"({"model":"model-id","input":"hello"})" },
        { "Hermit.exe", "native-generate", "create", "--backend", "ollama", "--request-json",
            R"({"model":"model-id","prompt":"hello"})" }
    };

    for (const auto& operation : operations)
    {
        for (const std::string value : { "0", "-1" })
        {
            std::vector<std::string> arguments{ operation };
            arguments.insert(arguments.end(), { "--max-tokens", value });
            CommandLineArgs args{ arguments };
            hermit::Config cfg{};
            EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << value;
        }

        std::vector<std::string> boundary_arguments{ operation };
        boundary_arguments.insert(boundary_arguments.end(), { "--max-tokens", "1" });
        CommandLineArgs boundary_args{ boundary_arguments };
        hermit::Config boundary_cfg{};
        EXPECT_EQ(hermit::command_line::Parse(boundary_args.argc(), boundary_args.argv(), boundary_cfg),
            hermit::command_line::ParseResult::kSuccess);
    }
}
TEST(ParseCommandLine, rejects_generation_options_for_messages_token_counting)
{
    CommandLineArgs args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})",
        "--temperature", "0.2" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}
TEST(ParseCommandLine, rejects_removed_provider_named_native_commands)
{
    const auto expect_removed = [](std::initializer_list<std::string> arguments)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };
        EXPECT_EQ(result, hermit::command_line::ParseResult::kProgramOptionsError);
    };
    expect_removed({ "Hermit.exe", "lm-studio-chat", "create", "--backend", "lm-studio", "--request-json", "{}" });
    expect_removed({ "Hermit.exe", "ollama-chat", "create", "--backend", "ollama", "--request-json", "{}" });
    expect_removed({ "Hermit.exe", "ollama-generate", "create", "--backend", "ollama", "--request-json", "{}" });
}
TEST(ParseCommandLine, configures_lmstudio_decisions_create)
{
    CommandLineArgs args{ "Hermit.exe", "decisions", "create", "--backend", "lm-studio",
        "--http-headers", R"({"X-Proxy-Token":"decision"})",
        "--request-json", R"({"model":"decision-model","input":"hello","questions":[{"type":"predicate","name":"greeting","instructions":"Is this a greeting?"}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioDecision);
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"decision"})");
    CommandLineArgs unsupported{ "Hermit.exe", "decisions", "create", "--backend", "ollama", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs vllm_args{ "Hermit.exe", "decisions", "create", "--backend", "vllm",
        "--http-headers", R"({"X-Proxy-Token":"decision"})",
        "--request-json", R"({"model":"decision-model","input":"hello","questions":[{"type":"predicate","instructions":"is this true?"}]})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateVllmDecision);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.backend_connection.port, "8000");
    EXPECT_EQ(vllm_cfg.http_headers, R"({"X-Proxy-Token":"decision"})");
}

TEST(ParseCommandLine, configures_lmstudio_anthropic_messages_create)
{
    CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", "lm-studio",
        "--request-json", R"({"max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(cfg.llm.backend_name, "lm-studio");
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    CommandLineArgs koboldcpp_args{ "Hermit.exe", "messages", "create", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Client-Name":"Hermit"})",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config koboldcpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_args.argc(), koboldcpp_args.argv(), koboldcpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(koboldcpp_cfg.http_headers, R"({"X-Client-Name":"Hermit"})");
    CommandLineArgs ollama_args{ "Hermit.exe", "messages", "create", "--backend", "ollama",
        "--request-json", R"({"model":"gemma4:31b","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(ollama_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_cfg.backend_connection.port, "11434");
    CommandLineArgs unsupported_count{ "Hermit.exe", "messages", "count-tokens", "--backend", "ollama",
        "--request-json", R"({"model":"gemma4:31b","messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config unsupported_count_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_count.argc(), unsupported_count.argv(), unsupported_count_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs tg_args{ "Hermit.exe", "messages", "create", "--backend", "text-generation-webui", "--api-key", "anthropic-token",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config tg_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_args.argc(), tg_args.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(tg_cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(tg_cfg.backend_connection.port, "5000");

    CommandLineArgs vllm_args{ "Hermit.exe", "messages", "create", "--backend", "vllm", "--api-key", "vllm-token",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.backend_connection.port, "8000");

    CommandLineArgs llama_cpp_args{ "Hermit.exe", "messages", "create", "--backend", "llama-cpp", "--api-key", "llama-token",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config llama_cpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_cpp_args.argc(), llama_cpp_args.argv(), llama_cpp_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cpp_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(llama_cpp_cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(llama_cpp_cfg.backend_connection.port, "9931");
    CommandLineArgs count_tokens_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "vllm",
        "--request-json", R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})",
        "--http-headers", R"({"X-Proxy-Token":"messages-count"})" };
    hermit::Config count_tokens_cfg;
    EXPECT_EQ(hermit::command_line::Parse(count_tokens_args.argc(), count_tokens_args.argv(), count_tokens_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(count_tokens_cfg.command_mode, hermit::CommandMode::kCountAnthropicMessageTokens);
    EXPECT_EQ(count_tokens_cfg.backend_connection.port, "8000");
    EXPECT_EQ(count_tokens_cfg.http_headers, R"({"X-Proxy-Token":"messages-count"})");

    CommandLineArgs llama_count_tokens_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})",
        "--http-headers", R"({"X-Proxy-Token":"messages-count"})" };
    hermit::Config llama_count_tokens_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_count_tokens_args.argc(), llama_count_tokens_args.argv(), llama_count_tokens_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_count_tokens_cfg.command_mode, hermit::CommandMode::kCountAnthropicMessageTokens);
    EXPECT_EQ(llama_count_tokens_cfg.backend_connection.port, "9931");
    EXPECT_EQ(llama_count_tokens_cfg.http_headers, R"({"X-Proxy-Token":"messages-count"})");

    CommandLineArgs unsupported_tg_count{ "Hermit.exe", "messages", "count-tokens", "--backend", "text-generation-webui",
        "--request-json", R"({"model":"m","messages":[]})" };
    hermit::Config unsupported_tg_count_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_tg_count.argc(), unsupported_tg_count.argv(), unsupported_tg_count_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, applies_shared_max_tokens_to_anthropic_messages_requests)
{
    using Json = nlohmann::json;
    const std::vector<std::string> backends{ "text-generation-webui", "koboldcpp", "lm-studio", "vllm", "llama-cpp", "ollama" };
    for (const std::string& backend : backends)
    {
        const std::string request{ R"({"model":"test-model","messages":[{"role":"user","content":"hello"}],"vendor_extension":true})" };
        CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", backend,
            "--request-json", request, "--max-tokens", "96", "--stop-sequence", "END", "<DONE>" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << backend;
        const Json body = Json::parse(cfg.llm.api_options);
        EXPECT_EQ(body.at("max_tokens"), 96) << backend;
        EXPECT_EQ(body.at("stop_sequences"), Json::array({ "END", "<DONE>" })) << backend;
        EXPECT_TRUE(body.at("vendor_extension").get<bool>()) << backend;
    }

    CommandLineArgs temperature_args{ "Hermit.exe", "messages", "create", "--backend", "lm-studio",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})",
        "--temperature", "0.5" };
    hermit::Config temperature_cfg;
    EXPECT_EQ(hermit::command_line::Parse(temperature_args.argc(), temperature_args.argv(), temperature_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs top_p_args{ "Hermit.exe", "messages", "create", "--backend", "lm-studio",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})",
        "--top-p", "0.5" };
    hermit::Config top_p_cfg;
    EXPECT_EQ(hermit::command_line::Parse(top_p_args.argc(), top_p_args.argv(), top_p_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs override_args{ "Hermit.exe", "messages", "create", "--backend", "lm-studio",
        "--request-json", R"({"model":"test-model","max_tokens":12,"messages":[{"role":"user","content":"hello"}]})",
        "--max-tokens", "96" };
    hermit::Config override_cfg;
    ASSERT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(Json::parse(override_cfg.llm.api_options).at("max_tokens"), 96);

    CommandLineArgs count_tokens_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})",
        "--max-tokens", "96" };
    hermit::Config count_tokens_cfg;
    EXPECT_EQ(hermit::command_line::Parse(count_tokens_args.argc(), count_tokens_args.argv(), count_tokens_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs count_tokens_stop_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})",
        "--stop-sequence", "END" };
    hermit::Config count_tokens_stop_cfg;
    EXPECT_EQ(hermit::command_line::Parse(count_tokens_stop_args.argc(), count_tokens_stop_args.argv(), count_tokens_stop_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs chat_control_args{ "Hermit.exe", "chat-control", "reasoning-end", "--backend", "llama-cpp",
        "--request-json", R"({"id":"request-123","action":"reasoning_end"})", "--model", "local-model" };
    hermit::Config chat_control_cfg;
    EXPECT_EQ(hermit::command_line::Parse(chat_control_args.argc(), chat_control_args.argv(), chat_control_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(chat_control_cfg.llm.model, "local-model");
}

TEST(ParseCommandLine, applies_shared_model_to_api_create_requests)
{
    using Json = nlohmann::json;
    const std::vector<std::pair<std::string, std::vector<std::string>>> operations{
        { "completions", { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" } },
        { "chat-completions", { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" } },
        { "responses", { "koboldcpp", "lm-studio", "llama-cpp", "ollama" } },
        { "messages", { "text-generation-webui", "koboldcpp", "lm-studio", "vllm", "llama-cpp", "ollama" } },
        { "native-chat", { "lm-studio", "ollama" } },
        { "native-generate", { "ollama" } },
        { "decisions", { "lm-studio", "vllm" } },
        { "systemone", { "lm-studio", "vllm", "ollama" } },
        { "batch-chat", { "vllm" } },
        { "rerank", { "vllm", "llama-cpp" } },
        { "pooling", { "vllm" } },
        { "classify", { "vllm" } },
        { "score", { "vllm" } },
        { "generative-score", { "vllm" } },
        { "cohere-embed", { "vllm" } },
    };

    for (const auto& [command, backends] : operations)
    {
        for (const std::string& backend : backends)
        {
            const std::string request{ command == "completions"
                ? R"({"model":"body-model","prompt":"hello","vendor_extension":true})"
                : command == "chat-completions"
                    ? R"({"model":"body-model","messages":[{"role":"user","content":"hello"}],"vendor_extension":true})"
                : command == "responses"
                        ? R"({"model":"body-model","input":"hello","vendor_extension":true})"
                    : command == "messages"
                        ? R"({"model":"body-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}],"vendor_extension":true})"
                          : command == "native-generate"
                              ? R"({"prompt":"hello","stream":false,"vendor_extension":true})"
                              : command == "batch-chat"
                                  ? R"({"messages":[[{"role":"user","content":"hello"}]],"vendor_extension":true})"
                                  : command == "cohere-embed"
                                      ? R"({"texts":["hello"],"input_type":"search_query","vendor_extension":true})"
                                      : R"({"model":"body-model","vendor_extension":true})" };
            CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", backend,
                "--model", "cli-model", "--request-json", request };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << command << " / " << backend;
            const Json body = Json::parse(cfg.llm.api_options);
            EXPECT_EQ(body.at("model"), "cli-model") << command << " / " << backend;
            EXPECT_TRUE(body.at("vendor_extension").get<bool>()) << command << " / " << backend;
        }
    }

    CommandLineArgs count_tokens_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"body-model","messages":[{"role":"user","content":"hello"}]})",
        "--model", "cli-model" };
    hermit::Config count_tokens_cfg;
    EXPECT_EQ(hermit::command_line::Parse(count_tokens_args.argc(), count_tokens_args.argv(), count_tokens_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_systemone_create)
{
    CommandLineArgs args{ "Hermit.exe", "systemone", "create", "--backend", "lm-studio",
        "--http-headers", R"({"X-Proxy-Token":"systemone"})",
        "--request-json", R"({"model":"decision-model","state":"hello","questions":{"greeting":{"type":"noul","instructions":"Is this a greeting?"}}})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioSystemone);
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"systemone"})");
    CommandLineArgs ollama_args{ "Hermit.exe", "systemone", "create", "--backend", "ollama",
        "--http-headers", R"({"X-Proxy-Token":"systemone"})",
        "--request-json", R"({"model":"nimble","state":"ticket","questions":{"urgent":{"type":"noul"}}})" };
    hermit::Config ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_cfg.command_mode, hermit::CommandMode::kCreateOllamaSystemOne);
    EXPECT_EQ(ollama_cfg.backend_connection.port, "11434");
    EXPECT_EQ(ollama_cfg.http_headers, R"({"X-Proxy-Token":"systemone"})");
    CommandLineArgs vllm_args{ "Hermit.exe", "systemone", "create", "--backend", "vllm",
        "--http-headers", R"({"X-Proxy-Token":"systemone"})",
        "--request-json", R"({"model":"qwen","state":"ticket","questions":{"urgent":{"type":"noul"}}})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateVllmSystemOne);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.backend_connection.port, "8000");
    EXPECT_EQ(vllm_cfg.http_headers, R"({"X-Proxy-Token":"systemone"})");
}

TEST(ParseCommandLine, configures_llama_cpp_vertex_ai_predict)
{
    CommandLineArgs args{ "Hermit.exe", "vertex-ai", "predict", "--backend", "llama-cpp",
        "--request-json", R"({"instances":[{"@requestFormat":"chatCompletions","messages":[{"role":"user","content":"hello"}]}]})",
        "--request-content-type", "application/json; charset=utf-8", "--http-headers", R"({"X-Proxy-Token":"vertex-ai"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kPredictLlamaCppVertexAi);
    EXPECT_EQ(cfg.llm.api_method, "POST");
    EXPECT_EQ(cfg.llm.api_path, "/predict");
    EXPECT_EQ(cfg.llm.api_content_type, "application/json; charset=utf-8");
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"vertex-ai"})");

    CommandLineArgs invalid_args{ "Hermit.exe", "vertex-ai", "predict", "--backend", "vllm", "--request-json", "{}" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_batch_chat_create)
{
    CommandLineArgs args{ "Hermit.exe", "batch-chat", "create", "--backend", "vllm",
        "--request-json", R"({"model":"m","messages":[[{"role":"user","content":"a"}]]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmBatchChat);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    CommandLineArgs unsupported{ "Hermit.exe", "batch-chat", "create", "--backend", "lm-studio", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_rerank_create)
{
    CommandLineArgs args{ "Hermit.exe", "rerank", "create", "--backend", "vllm",
        "--request-json", R"({"query":"capital of France","documents":["Paris","Brasilia"]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmRerank);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.api_path, "/v1/rerank");
    for (const std::string& path : { "/rerank", "/v1/rerank", "/v2/rerank" })
    {
        CommandLineArgs route_args{ "Hermit.exe", "rerank", "create", "--backend", "vllm", "--http-path", path,
            "--request-json", R"({"query":"q","documents":["d"]})" };
        hermit::Config route_cfg;
        EXPECT_EQ(hermit::command_line::Parse(route_args.argc(), route_args.argv(), route_cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(route_cfg.llm.api_path, path);
    }
    CommandLineArgs invalid_path{ "Hermit.exe", "rerank", "create", "--backend", "vllm", "--http-path", "/v2/embed",
        "--request-json", R"({"query":"q","documents":["d"]})" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "rerank", "create", "--backend", "lm-studio", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_rerank_create)
{
    CommandLineArgs args{ "Hermit.exe", "rerank", "create", "--backend", "llama-cpp",
        "--request-json", R"({"query":"capital of France","documents":["Paris","Brasilia"]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppRerank);
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.llm.api_path, "/reranking");
    for (const std::string& path : { "/reranking", "/rerank", "/v1/rerank", "/v1/reranking" })
    {
        CommandLineArgs route_args{ "Hermit.exe", "rerank", "create", "--backend", "llama-cpp", "--http-path", path,
            "--request-json", R"({"query":"q","texts":["d"]})" };
        hermit::Config route_cfg;
        EXPECT_EQ(hermit::command_line::Parse(route_args.argc(), route_args.argv(), route_cfg),
            hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(route_cfg.llm.api_path, path);
    }
    CommandLineArgs unsupported{ "Hermit.exe", "rerank", "create", "--backend", "lm-studio", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_pooling_and_classification)
{
    CommandLineArgs pooling_args{ "Hermit.exe", "pooling", "create", "--backend", "vllm",
        "--request-json", R"({"input":["first","second"],"task":"token_embed"})" };
    hermit::Config pooling_cfg;
    EXPECT_EQ(hermit::command_line::Parse(pooling_args.argc(), pooling_args.argv(), pooling_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(pooling_cfg.command_mode, hermit::CommandMode::kCreateVllmPooling);
    EXPECT_EQ(pooling_cfg.backend_connection.port, "8000");

    CommandLineArgs classify_args{ "Hermit.exe", "classify", "create", "--backend", "vllm",
        "--request-json", R"({"input":"How was the product?"})" };
    hermit::Config classify_cfg;
    EXPECT_EQ(hermit::command_line::Parse(classify_args.argc(), classify_args.argv(), classify_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(classify_cfg.command_mode, hermit::CommandMode::kCreateVllmClassify);
    EXPECT_EQ(classify_cfg.backend_connection.port, "8000");

    CommandLineArgs unsupported{ "Hermit.exe", "classify", "create", "--backend", "text-generation-webui", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_score_routes)
{
    CommandLineArgs default_route{ "Hermit.exe", "score", "create", "--backend", "vllm",
        "--request-json", R"({"queries":"question","documents":["answer"]})" };
    hermit::Config default_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_route.argc(), default_route.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(default_cfg.command_mode, hermit::CommandMode::kCreateVllmScore);
    EXPECT_EQ(default_cfg.llm.api_path, "/score");

    CommandLineArgs alias_route{ "Hermit.exe", "score", "create", "--backend", "vllm",
        "--http-path", "/v1/score", "--request-json", R"({"queries":"question","documents":["answer"]})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_route.argc(), alias_route.argv(), alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/v1/score");

    CommandLineArgs unsupported_route{ "Hermit.exe", "score", "create", "--backend", "vllm",
        "--http-path", "/v2/score", "--request-json", R"({"queries":"question","documents":["answer"]})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_route.argc(), unsupported_route.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_generative_score)
{
    CommandLineArgs args{ "Hermit.exe", "generative-score", "create", "--backend", "vllm",
        "--request-json", R"({"query":"Is it true?","items":["yes","no"],"label_token_ids":[1,2]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmGenerativeScore);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
}

TEST(ParseCommandLine, configures_vllm_render_and_derender_routes)
{
    for (const std::string path : { "/v1/completions/render", "/v1/chat/completions/render", "/v1/messages/render",
        "/v1/responses/render", "/cohere/v2/chat/render" })
    {
        const std::string body{ path == "/v1/responses/render" ? R"({"model":"m","input":"hello"})"
            : path == "/v1/completions/render" ? R"({"model":"m","prompt":"hello"})"
            : R"({"model":"m","messages":[{"role":"user","content":"hello"}]})" };
        CommandLineArgs args{ "Hermit.exe", "render", "create", "--backend", "vllm", "--http-path", path,
            "--request-json", body, "--model", "override-model" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmRender);
        EXPECT_EQ(cfg.llm.api_path, path);
        EXPECT_EQ(cfg.llm.model, "override-model");
        EXPECT_EQ(cfg.backend_connection.port, "8000");
    }
    for (const std::string path : { "/v1/completions/derender", "/v1/chat/completions/derender" })
    {
        CommandLineArgs args{ "Hermit.exe", "derender", "create", "--backend", "vllm", "--http-path", path,
            "--request-json", R"({"generate_responses":[]})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmDerender);
        EXPECT_EQ(cfg.llm.api_path, path);
    }
    CommandLineArgs unsupported{ "Hermit.exe", "render", "create", "--backend", "vllm", "--http-path", "/render",
        "--request-json", "{}" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_token_generation)
{
    CommandLineArgs args{ "Hermit.exe", "token-generation", "create", "--backend", "vllm", "--request-json",
        R"({"token_ids":[151644,872,198],"sampling_params":{"max_tokens":16}})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmTokenGeneration);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    CommandLineArgs model_args{ "hermit.exe", "token-generation", "create", "--backend", "vllm",
        "--request-json", R"({"token_ids":[1],"sampling_params":{},"model":"old"})", "--model", "selected" };
    EXPECT_EQ(hermit::command_line::Parse(model_args.argc(), model_args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(nlohmann::json::parse(cfg.llm.api_options).at("model"), "selected");
}

TEST(ParseCommandLine, rejects_duplicate_generation_fields_with_typed_overrides)
{
    for (const auto& [command, backend, body] : std::vector<std::tuple<std::string, std::string, std::string>>{
        { "chat-completions", "ollama", R"({"messages":[{"role":"user","content":"hi"}],"options":{"temperature":0,"temperature":1}})" },
        { "responses", "llama-cpp", R"({"input":"hi","temperature":0,"temperat\u0075re":1})" },
        { "messages", "lm-studio", R"({"model":"m","messages":[{"role":"user","content":"hi"}],"max_tokens":1,"max_tokens":2})" } })
    {
        CommandLineArgs args{ "hermit.exe", command, "create", "--backend", backend, "--request-json", body, "--model", "override" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << command << " " << backend;
    }
}

TEST(ParseCommandLine, maps_shared_text_generation_options_across_backends)
{
    const nlohmann::json messages = nlohmann::json::array({ { { "role", "user" }, { "content", "hello" } } });
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello",
            "--max-tokens", "123", "--temperature", "0.25", "--top-p", "0.8" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << "backend: " << backend;

        const nlohmann::json completion_request = cfg.llm.backend->GetRequestForCompletions(
            "hello", cfg.llm.backend->GetMaxTokens());
        const nlohmann::json chat_request = cfg.llm.backend->GetRequestForChatCompletions(messages);

        if (backend == "koboldcpp" || backend == "ollama")
        {
            EXPECT_EQ(cfg.llm.backend, &cfg.kc) << "backend: " << backend;
            EXPECT_EQ(cfg.kc.common.max_length, 123) << "backend: " << backend;
            EXPECT_DOUBLE_EQ(cfg.kc.common.temperature, 0.25) << "backend: " << backend;
            EXPECT_DOUBLE_EQ(cfg.kc.common.top_p, 0.8) << "backend: " << backend;
            if (backend == "ollama")
            {
                for (const nlohmann::json* request : { &completion_request, &chat_request })
                {
                    EXPECT_EQ(request->at("options").at("num_predict"), 123) << "backend: " << backend;
                    EXPECT_DOUBLE_EQ(request->at("options").at("temperature").get<double>(), 0.25) << "backend: " << backend;
                    EXPECT_DOUBLE_EQ(request->at("options").at("top_p").get<double>(), 0.8) << "backend: " << backend;
                }
            }
            else
            {
                EXPECT_EQ(completion_request.at("max_length"), 123) << "backend: " << backend;
                EXPECT_EQ(chat_request.at("max_tokens"), 123) << "backend: " << backend;
                for (const nlohmann::json* request : { &completion_request, &chat_request })
                {
                    EXPECT_DOUBLE_EQ(request->at("temperature").get<double>(), 0.25) << "backend: " << backend;
                    EXPECT_DOUBLE_EQ(request->at("top_p").get<double>(), 0.8) << "backend: " << backend;
                }
            }
        }
        else
        {
            EXPECT_EQ(cfg.llm.backend, &cfg.tg) << "backend: " << backend;
            EXPECT_EQ(cfg.tg.common.max_tokens, 123) << "backend: " << backend;
            EXPECT_DOUBLE_EQ(cfg.tg.common.temperature, 0.25) << "backend: " << backend;
            EXPECT_DOUBLE_EQ(cfg.tg.common.top_p, 0.8) << "backend: " << backend;
            for (const nlohmann::json* request : { &completion_request, &chat_request })
            {
                EXPECT_EQ(request->at("max_tokens"), 123) << "backend: " << backend;
                EXPECT_DOUBLE_EQ(request->at("temperature").get<double>(), 0.25) << "backend: " << backend;
                EXPECT_DOUBLE_EQ(request->at("top_p").get<double>(), 0.8) << "backend: " << backend;
            }
        }
    }

    CommandLineArgs ollama_openai_args{ "Hermit.exe", "generate", "--backend", "ollama", "--prompt", "hello",
        "--chat-completions-target", "/v1/chat/completions", "--max-tokens", "123", "--temperature", "0.25",
        "--top-p", "0.8" };
    hermit::Config ollama_openai_cfg;
    ASSERT_EQ(hermit::command_line::Parse(ollama_openai_args.argc(), ollama_openai_args.argv(), ollama_openai_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_openai_cfg.llm.backend, &ollama_openai_cfg.tg);
    EXPECT_EQ(ollama_openai_cfg.tg.common.max_tokens, 123);
    EXPECT_DOUBLE_EQ(ollama_openai_cfg.tg.common.temperature, 0.25);
    EXPECT_DOUBLE_EQ(ollama_openai_cfg.tg.common.top_p, 0.8);
    const nlohmann::json ollama_openai_request = ollama_openai_cfg.llm.backend->GetRequestForChatCompletions(messages);
    EXPECT_EQ(ollama_openai_request.at("max_tokens"), 123);
    EXPECT_DOUBLE_EQ(ollama_openai_request.at("temperature").get<double>(), 0.25);
    EXPECT_DOUBLE_EQ(ollama_openai_request.at("top_p").get<double>(), 0.8);
}

TEST(ParseCommandLine, applies_shared_generation_options_to_openai_completion_requests)
{
    using Json = nlohmann::json;
    const std::vector<std::string> backends{ "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" };
    for (const std::string command : { "completions", "chat-completions" })
    {
        for (const std::string& backend : backends)
        {
            const Json request = command == "completions"
                ? Json::object({ { "model", "model-id" }, { "prompt", "hello" }, { "max_tokens", 10 },
                    { "temperature", 1.5 }, { "top_p", 0.5 }, { "vendor_extension", Json::object({ { "keep", true } }) } })
                : Json::object({ { "model", "model-id" },
                    { "messages", Json::array({ Json::object({ { "role", "user" }, { "content", "hello" } }) }) },
                    { "max_tokens", 10 }, { "temperature", 1.5 }, { "top_p", 0.5 },
                    { "vendor_extension", Json::object({ { "keep", true } }) } });
            CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", backend, "--request-json", request.dump(),
                "--max-tokens", "123", "--temperature", "0.25", "--top-p", "0.8", "--presence-penalty", "-0.4",
                "--stop-sequence", "END", "<DONE>" };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << command << " backend: " << backend;
            const Json effective_request = Json::parse(cfg.llm.api_options);
            const bool uses_openai_chat_token_limit{ command == "chat-completions" && backend == "vllm" };
            const char* token_limit_field = uses_openai_chat_token_limit ? "max_completion_tokens" : "max_tokens";
            EXPECT_EQ(effective_request.at(token_limit_field), 123) << command << " backend: " << backend;
            if (uses_openai_chat_token_limit) EXPECT_FALSE(effective_request.contains("max_tokens"));
            EXPECT_DOUBLE_EQ(effective_request.at("temperature").get<double>(), 0.25) << command << " backend: " << backend;
            EXPECT_DOUBLE_EQ(effective_request.at("top_p").get<double>(), 0.8) << command << " backend: " << backend;
            EXPECT_DOUBLE_EQ(effective_request.at("presence_penalty").get<double>(), -0.4) << command << " backend: " << backend;
            EXPECT_EQ(effective_request.at("stop"), Json::array({ "END", "<DONE>" })) << command << " backend: " << backend;
            EXPECT_EQ(effective_request.at("vendor_extension"), request.at("vendor_extension"))
                << command << " backend: " << backend;
            const hermit::public_api::HttpExecutor executor{ [&effective_request](const hermit::public_api::HttpRequestData& http_request)
            {
                EXPECT_EQ(http_request.method, hermit::public_api::HttpMethod::kPost);
                EXPECT_EQ(Json::parse(http_request.body), effective_request);
                return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
            } };
            EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, executor).status_code, 200)
                << command << " backend: " << backend;
        }
    }

    CommandLineArgs args{ "Hermit.exe", "completions", "create", "--backend", "llama-cpp",
        "--request-json", R"({"model":"model-id","prompt":"hello","temperature":1.25,"vendor_extension":{"keep":true}})" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    const Json unchanged_request = Json::parse(cfg.llm.api_options);
    EXPECT_EQ(unchanged_request.at("temperature"), 1.25);
    EXPECT_EQ(unchanged_request.at("vendor_extension").at("keep"), true);
    EXPECT_FALSE(unchanged_request.contains("max_tokens"));
    EXPECT_FALSE(unchanged_request.contains("top_p"));
    EXPECT_FALSE(unchanged_request.contains("presence_penalty"));

    const std::string conflicting_limits{ R"({"model":"m","messages":[{"role":"user","content":"hi"}],"max_tokens":10,"max_completion_tokens":20})" };
    CommandLineArgs conflicting{ "hermit.exe", "chat-completions", "create", "--backend", "vllm",
        "--request-json", conflicting_limits };
    hermit::Config conflicting_cfg;
    EXPECT_EQ(hermit::command_line::Parse(conflicting.argc(), conflicting.argv(), conflicting_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs resolved{ "hermit.exe", "chat-completions", "create", "--backend", "vllm",
        "--request-json", conflicting_limits, "--max-tokens", "30" };
    hermit::Config resolved_cfg;
    ASSERT_EQ(hermit::command_line::Parse(resolved.argc(), resolved.argv(), resolved_cfg),
        hermit::command_line::ParseResult::kSuccess);
    const Json resolved_body = Json::parse(resolved_cfg.llm.api_options);
    ASSERT_TRUE(resolved_body.is_object());
    EXPECT_FALSE(resolved_body.contains("max_tokens"));
    ASSERT_TRUE(resolved_body.contains("max_completion_tokens"));
    EXPECT_EQ(resolved_body.at("max_completion_tokens"), 30);

    for (const std::string value : { "-2.01", "2.01", "nan", "inf" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "chat-completions", "create", "--backend", "vllm",
            "--request-json", R"({"messages":[{"role":"user","content":"hello"}]})", "--presence-penalty", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "value: " << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "responses", "create", "--backend", "llama-cpp",
        "--request-json", R"({"input":"hello"})", "--presence-penalty", "0.5" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}
TEST(ParseCommandLine, maps_koboldcpp_instruct_placeholder_option_to_completion_request)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--prompt", "hello",
        "--koboldcpp-replace-instruct-placeholders" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.kc.completions.replace_instruct_placeholders);
    EXPECT_FALSE(cfg.kc.common.use_default_badwordsids);

    const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
    EXPECT_TRUE(request.at("replace_instruct_placeholders").get<bool>());
    EXPECT_FALSE(request.contains("use_default_badwordsids"));
}

TEST(ParseCommandLine, rejects_koboldcpp_options_outside_their_generation_mode)
{
    for (const std::vector<std::string> option : {
        std::vector<std::string>{ "--koboldcpp-memory", "memory" },
        std::vector<std::string>{ "--koboldcpp-replace-instruct-placeholders" } })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "koboldcpp",
            "--generation-mode", "chat-completions", "--prompt", "hello" };
        arguments.insert(arguments.end(), option.begin(), option.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option.front();
    }

    CommandLineArgs image_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--generation-mode", "completions",
        "--prompt", "hello", "--koboldcpp-images", "aW1hZ2U=" };
    hermit::Config image_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(image_args.argc(), image_args.argv(), image_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_invalid_koboldcpp_generation_values)
{
    for (const std::vector<std::string> option : {
        std::vector<std::string>{ "--koboldcpp-max-context-length", "0" },
        std::vector<std::string>{ "--koboldcpp-dynamic-temperature-range", "5.1" },
        std::vector<std::string>{ "--koboldcpp-dynamic-temperature-range", "nan" },
        std::vector<std::string>{ "--koboldcpp-dry-penalty-last-n", "-1" },
        std::vector<std::string>{ "--koboldcpp-sampler-order", "0", "1", "2", "3", "4" },
        std::vector<std::string>{ "--koboldcpp-sampler-order", "0", "1", "2", "3", "4", "4" },
        std::vector<std::string>{ "--koboldcpp-sampler-order", "0", "1", "2", "3", "4", "6" } })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--prompt", "hello" };
        arguments.insert(arguments.end(), option.begin(), option.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option.front();
    }

    CommandLineArgs valid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--prompt", "hello",
        "--koboldcpp-max-context-length", "1", "--koboldcpp-dynamic-temperature-range", "-5",
        "--koboldcpp-dry-penalty-last-n", "0", "--koboldcpp-sampler-order", "5", "4", "3", "2", "1", "0" };
    hermit::Config valid_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(valid_args.argc(), valid_args.argv(), valid_cfg), hermit::command_line::ParseResult::kSuccess);
}

TEST(ParseCommandLine, uses_server_default_for_unspecified_koboldcpp_context_length)
{
    CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--prompt", "hello" };
    hermit::Config default_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(default_cfg.kc.common.max_context_length_explicit);
    EXPECT_EQ(default_cfg.kc.common.max_context_length, 0);

    CommandLineArgs explicit_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--prompt", "hello",
        "--koboldcpp-max-context-length", "8192" };
    hermit::Config explicit_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(explicit_args.argc(), explicit_args.argv(), explicit_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(explicit_cfg.kc.common.max_context_length_explicit);
    EXPECT_EQ(explicit_cfg.kc.common.max_context_length, 8192);
}

TEST(ParseCommandLine, rejects_koboldcpp_completion_only_options_from_ini_in_chat_completions_mode)
{
    const std::filesystem::path config_path{ std::filesystem::current_path() / "koboldcpp_chat_mode_scope_test.ini" };
    {
        std::ofstream config_file{ config_path };
        ASSERT_TRUE(config_file.is_open());
        config_file << "generation-mode=chat-completions\nkoboldcpp-memory=memory\n";
    }

    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--config", config_path.string() };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    std::filesystem::remove(config_path);
}

TEST(ParseCommandLine, rejects_text_generation_webui_options_outside_their_generation_mode)
{
    for (const std::vector<std::string> option : {
        std::vector<std::string>{ "--text-generation-webui-echo" },
        std::vector<std::string>{ "--text-generation-webui-logprobs", "1" },
        std::vector<std::string>{ "--text-generation-webui-response-count", "2" },
        std::vector<std::string>{ "--text-generation-webui-stream" },
        std::vector<std::string>{ "--text-generation-webui-suffix", "suffix" } })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
            "--generation-mode", "chat-completions", "--prompt", "hello" };
        arguments.insert(arguments.end(), option.begin(), option.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option.front();
    }

    CommandLineArgs negative_prompt_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--generation-mode", "completions", "--prompt", "hello", "--text-generation-webui-negative-prompt", "avoid" };
    hermit::Config negative_prompt_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(negative_prompt_args.argc(), negative_prompt_args.argv(), negative_prompt_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_shared_text_generation_inputs_outside_their_mode)
{
    for (const std::vector<std::string> arguments : {
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "chat-completions",
            "--prompt", "hello", "--generation-prefix", "prefix" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "chat-completions",
            "--prompt", "hello", "--generation-suffix", "suffix" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "chat-completions",
            "--prompt", "hello", "--min-completion-tokens", "100" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "chat-completions",
            "--prompt", "hello", "--max-completion-iterations", "3" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "completions",
            "--prompt", "hello", "--min-completion-tokens", "-1" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "completions",
            "--prompt", "hello", "--max-completion-iterations", "-1" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "completions",
            "--prompt", "hello", "--chat-file", "chat.json" }
    })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << arguments.back();
    }

    for (const std::vector<std::string> arguments : {
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "completions",
            "--prompt", "hello", "--generation-prefix", "prefix", "--generation-suffix", "suffix" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "chat-completions",
            "--prompt", "hello", "--chat-file", "chat.json" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "completions",
            "--prompt", "hello", "--max-completion-iterations", "0" }
    })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    }
}

TEST(ParseCommandLine, rejects_shared_text_generation_inputs_outside_their_mode_from_ini)
{
    const std::filesystem::path config_path{ std::filesystem::current_path() / "shared_text_generation_mode_scope_test.ini" };
    for (const std::string config_contents : {
        "generation-mode=chat-completions\ngeneration-prefix=prefix\n",
        "generation-mode=chat-completions\ngeneration-suffix=suffix\n",
        "generation-mode=chat-completions\nmin-completion-tokens=100\n",
        "generation-mode=chat-completions\nmax-completion-iterations=3\n",
        "generation-mode=completions\nmin-completion-tokens=-1\n",
        "generation-mode=completions\nmax-completion-iterations=-1\n",
        "generation-mode=completions\nchat-file=chat.json\n" })
    {
        {
            std::ofstream config_file{ config_path };
            ASSERT_TRUE(config_file.is_open());
            config_file << config_contents;
        }
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--config", config_path.string() };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
    std::filesystem::remove(config_path);

    {
        std::ofstream config_file{ config_path };
        ASSERT_TRUE(config_file.is_open());
        config_file << "generation-mode=completions\nmin-completion-tokens=0\nmax-completion-iterations=0\n";
    }
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--config", config_path.string() };
    hermit::Config cfg{};
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.llm.min_completion_tokens, 0);
    EXPECT_EQ(cfg.llm.max_completion_iterations, 0);
    std::filesystem::remove(config_path);
}

TEST(ParseCommandLine, rejects_negative_style_bert_vits2_model_and_speaker_ids)
{
    for (const std::vector<std::string> arguments : {
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-model-id", "-1" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-speaker-id", "-1" } })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }

    const std::filesystem::path config_path{ std::filesystem::current_path() / "sb_negative_id_test.ini" };
    for (const std::string config_contents : {
        "style-bert-vits2-model-id=-1\n",
        "style-bert-vits2-speaker-id=-1\n" })
    {
        {
            std::ofstream config_file{ config_path };
            ASSERT_TRUE(config_file.is_open());
            config_file << config_contents;
        }
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--config", config_path.string() };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
    std::filesystem::remove(config_path);

    CommandLineArgs zero_ids{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-model-id", "0",
        "--style-bert-vits2-speaker-id", "0" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(zero_ids.argc(), zero_ids.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
}

TEST(ParseCommandLine, rejects_text_generation_webui_mode_specific_options_from_ini)
{
    for (const std::string config_contents : {
        "generation-mode=chat-completions\ntext-generation-webui-response-count=2\n",
        "generation-mode=completions\ntext-generation-webui-response-count=2\n",
        "generation-mode=chat-completions\ntext-generation-webui-stream=true\n",
        "generation-mode=completions\ntext-generation-webui-negative-prompt=avoid\n" })
    {
        const std::filesystem::path config_path{ std::filesystem::current_path() / "text_generation_webui_mode_scope_test.ini" };
        {
            std::ofstream config_file{ config_path };
            ASSERT_TRUE(config_file.is_open());
            config_file << config_contents;
        }

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--config", config_path.string() };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
        std::filesystem::remove(config_path);
    }

    const std::filesystem::path config_path{ std::filesystem::current_path() / "text_generation_webui_mode_scope_test.ini" };
    {
        std::ofstream config_file{ config_path };
        ASSERT_TRUE(config_file.is_open());
        config_file << "generation-mode=completions\ntext-generation-webui-stream=true\ntext-generation-webui-response-count=1\n";
    }
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--config", config_path.string() };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    std::filesystem::remove(config_path);
}

TEST(ParseCommandLine, validates_text_generation_webui_truncation_budget_in_cli_and_ini)
{
    for (const std::vector<std::string>& arguments : {
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--max-tokens", "100",
            "--text-generation-webui-truncation-length", "100" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--max-tokens", "100",
            "--text-generation-webui-truncation-length", "99" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--max-tokens", "600",
            "--text-generation-webui-truncation-length", "600" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--max-tokens", "0",
            "--text-generation-webui-truncation-length", "1" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--max-tokens", "-1",
            "--text-generation-webui-truncation-length", "1" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-auto-max-new-tokens",
            "--text-generation-webui-truncation-length", "1" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-truncation-length", "-1" } })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }

    for (const std::vector<std::string>& arguments : {
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--max-tokens", "100",
            "--text-generation-webui-truncation-length", "101" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--max-tokens", "600",
            "--text-generation-webui-truncation-length", "601" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-auto-max-new-tokens",
            "--text-generation-webui-truncation-length", "2" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-auto-max-new-tokens",
            "--text-generation-webui-truncation-length", "0" } })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    }

    const std::filesystem::path config_path{ std::filesystem::current_path() / "text_generation_webui_truncation_budget_test.ini" };
    for (const std::string& config_contents : {
        "max-tokens=100\ntext-generation-webui-truncation-length=100\n",
        "max-tokens=100\ntext-generation-webui-truncation-length=99\n",
        "max-tokens=600\ntext-generation-webui-truncation-length=600\n",
        "max-tokens=0\ntext-generation-webui-truncation-length=1\n",
        "max-tokens=-1\ntext-generation-webui-truncation-length=1\n",
        "text-generation-webui-auto-max-new-tokens=true\ntext-generation-webui-truncation-length=1\n" })
    {
        {
            std::ofstream config_file{ config_path, std::ios::trunc };
            ASSERT_TRUE(config_file.is_open());
            config_file << config_contents;
        }
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--config", config_path.string() };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << config_contents;
    }

    for (const std::string& config_contents : {
        "max-tokens=100\ntext-generation-webui-truncation-length=101\n",
        "max-tokens=600\ntext-generation-webui-truncation-length=601\n",
        "text-generation-webui-auto-max-new-tokens=true\ntext-generation-webui-truncation-length=2\n",
        "text-generation-webui-auto-max-new-tokens=true\ntext-generation-webui-truncation-length=0\n" })
    {
        {
            std::ofstream config_file{ config_path, std::ios::trunc };
            ASSERT_TRUE(config_file.is_open());
            config_file << config_contents;
        }
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--config", config_path.string() };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << config_contents;
    }
    std::filesystem::remove(config_path);
}

TEST(ParseCommandLine, maps_shared_end_of_sequence_suppression_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        for (const std::string value : { "true", "false" })
        {
            CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
                "--ban-end-of-sequence-token", value, "--prompt", "hello" };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << "backend: " << backend << ", value: " << value;
            const bool expected{ value == "true" };
            const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
            if (backend == "text-generation-webui")
            {
                EXPECT_EQ(cfg.tg.common.ban_eos_token, expected);
                EXPECT_EQ(request.at("ban_eos_token").get<bool>(), expected);
            }
            else
            {
                EXPECT_EQ(cfg.kc.common.use_default_badwordsids, expected);
                EXPECT_EQ(request.at("use_default_badwordsids").get<bool>(), expected);
            }
        }
    }

    for (const std::pair<std::string, std::string> old_option : {
        std::pair<std::string, std::string>{ "text-generation-webui", "--text-generation-webui-ban-eos-token" },
        std::pair<std::string, std::string>{ "koboldcpp", "--koboldcpp-use-default-badwordsids" }
    })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", old_option.first, old_option.second };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << old_option.second;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ban-end-of-sequence-token", "true" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_smoothing_factor_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_value = backend == "text-generation-webui"
            ? default_cfg.tg.common.smoothing_factor : default_cfg.kc.common.smoothing_factor;
        EXPECT_DOUBLE_EQ(default_value, 0.0) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--smoothing-factor", "0.45" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double configured_value = backend == "text-generation-webui"
            ? cfg.tg.common.smoothing_factor : cfg.kc.common.smoothing_factor;
        EXPECT_DOUBLE_EQ(configured_value, 0.45) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(request.at("smoothing_factor").get<double>(), 0.45) << backend;
    }

    for (const auto& [backend, option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-smoothing-factor" },
        { "koboldcpp", "--koboldcpp-smoothing-factor" } })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, option, "0.45" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const std::string value : { "-0.1", "nan" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--smoothing-factor", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--smoothing-factor", "0.45" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_xtc_controls_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_threshold = backend == "text-generation-webui"
            ? default_cfg.tg.common.xtc_threshold : default_cfg.kc.common.xtc_threshold;
        const double default_probability = backend == "text-generation-webui"
            ? default_cfg.tg.common.xtc_probability : default_cfg.kc.common.xtc_probability;
        EXPECT_DOUBLE_EQ(default_threshold, 0.1) << backend;
        EXPECT_DOUBLE_EQ(default_probability, 0.0) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
            "--xtc-threshold", "0.25", "--xtc-probability", "0.75" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double threshold = backend == "text-generation-webui"
            ? cfg.tg.common.xtc_threshold : cfg.kc.common.xtc_threshold;
        const double probability = backend == "text-generation-webui"
            ? cfg.tg.common.xtc_probability : cfg.kc.common.xtc_probability;
        EXPECT_DOUBLE_EQ(threshold, 0.25) << backend;
        EXPECT_DOUBLE_EQ(probability, 0.75) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(request.at("xtc_threshold").get<double>(), 0.25) << backend;
        EXPECT_DOUBLE_EQ(request.at("xtc_probability").get<double>(), 0.75) << backend;
    }

    for (const auto& [backend, option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-xtc-threshold" },
        { "text-generation-webui", "--text-generation-webui-xtc-probability" },
        { "koboldcpp", "--koboldcpp-xtc-threshold" },
        { "koboldcpp", "--koboldcpp-xtc-probability" } })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, option, "0.2" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const std::string option : { "--xtc-threshold", "--xtc-probability" })
    {
        for (const std::string value : { "-0.1", "1.1", "nan" })
        {
            CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", option, value };
            hermit::Config invalid_cfg;
            EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << option << "=" << value;
        }
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--xtc-threshold", "0.2" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_dry_controls_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_multiplier = backend == "text-generation-webui"
            ? default_cfg.tg.common.dry_multiplier : default_cfg.kc.common.dry_multiplier;
        const int default_allowed_length = backend == "text-generation-webui"
            ? default_cfg.tg.common.dry_allowed_length : default_cfg.kc.common.dry_allowed_length;
        const double default_base = backend == "text-generation-webui"
            ? default_cfg.tg.common.dry_base : default_cfg.kc.common.dry_base;
        EXPECT_DOUBLE_EQ(default_multiplier, 0.0) << backend;
        EXPECT_EQ(default_allowed_length, 2) << backend;
        EXPECT_DOUBLE_EQ(default_base, 1.75) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
            "--dry-multiplier", "0.8", "--dry-allowed-length", "4", "--dry-base", "1.9" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double multiplier = backend == "text-generation-webui"
            ? cfg.tg.common.dry_multiplier : cfg.kc.common.dry_multiplier;
        const int allowed_length = backend == "text-generation-webui"
            ? cfg.tg.common.dry_allowed_length : cfg.kc.common.dry_allowed_length;
        const double base = backend == "text-generation-webui"
            ? cfg.tg.common.dry_base : cfg.kc.common.dry_base;
        EXPECT_DOUBLE_EQ(multiplier, 0.8) << backend;
        EXPECT_EQ(allowed_length, 4) << backend;
        EXPECT_DOUBLE_EQ(base, 1.9) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(request.at("dry_multiplier").get<double>(), 0.8) << backend;
        EXPECT_EQ(request.at("dry_allowed_length").get<int>(), 4) << backend;
        EXPECT_DOUBLE_EQ(request.at("dry_base").get<double>(), 1.9) << backend;
    }

    const std::vector<std::pair<std::string, std::string>> old_options{
        { "text-generation-webui", "--text-generation-webui-dry-multiplier" },
        { "text-generation-webui", "--text-generation-webui-dry-allowed-length" },
        { "text-generation-webui", "--text-generation-webui-dry-base" },
        { "koboldcpp", "--koboldcpp-dry-multiplier" },
        { "koboldcpp", "--koboldcpp-dry-allowed-length" },
        { "koboldcpp", "--koboldcpp-dry-base" }
    };
    for (const auto& [backend, option] : old_options)
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, option, "1" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const auto& [option, value] : std::vector<std::pair<std::string, std::string>>{
        { "--dry-multiplier", "-0.1" }, { "--dry-multiplier", "nan" },
        { "--dry-base", "-0.1" }, { "--dry-base", "nan" }, { "--dry-allowed-length", "-1" } })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", option, value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option << "=" << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--dry-multiplier", "0.8" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_dry_sequence_breakers_to_backend_wire_shapes)
{
    const std::vector<std::string> expected_text_generation_webui_defaults{
        "\n", ":", "\"", "*"
    };

    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        if (backend == "text-generation-webui")
        {
            const nlohmann::json default_values = nlohmann::json::parse(default_cfg.tg.common.dry_sequence_breakers);
            EXPECT_EQ(default_values.get<std::vector<std::string>>(), expected_text_generation_webui_defaults);
        }
        else
        {
            EXPECT_TRUE(default_cfg.kc.common.dry_sequence_breakers.empty());
        }

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
            "--dry-sequence-breakers", "\\n", "END" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const std::vector<std::string> expected_values{ "\n", "END" };
        if (backend == "text-generation-webui")
        {
            const nlohmann::json configured_values = nlohmann::json::parse(cfg.tg.common.dry_sequence_breakers);
            EXPECT_EQ(configured_values.get<std::vector<std::string>>(), expected_values);
        }
        else
        {
            EXPECT_EQ(cfg.kc.common.dry_sequence_breakers, expected_values);
        }

        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        if (backend == "text-generation-webui")
        {
            ASSERT_TRUE(request.at("dry_sequence_breakers").is_string());
            const nlohmann::json wire_values = nlohmann::json::parse(request.at("dry_sequence_breakers").get<std::string>());
            EXPECT_EQ(wire_values.get<std::vector<std::string>>(), expected_values);
        }
        else
        {
            ASSERT_TRUE(request.at("dry_sequence_breakers").is_array());
            EXPECT_EQ(request.at("dry_sequence_breakers").get<std::vector<std::string>>(), expected_values);
        }
    }

    for (const auto& [backend, option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-dry-sequence-breakers" },
        { "koboldcpp", "--koboldcpp-dry-sequence-breakers" } })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, option, "END" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama",
        "--dry-sequence-breakers", "END" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_mirostat_parameters_and_preserves_backend_defaults)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_tau = backend == "text-generation-webui"
            ? default_cfg.tg.common.mirostat_tau : default_cfg.kc.common.mirostat_tau;
        const double default_eta = backend == "text-generation-webui"
            ? default_cfg.tg.common.mirostat_eta : default_cfg.kc.common.mirostat_eta;
        EXPECT_DOUBLE_EQ(default_tau, backend == "text-generation-webui" ? 5.0 : 0.0) << backend;
        EXPECT_DOUBLE_EQ(default_eta, backend == "text-generation-webui" ? 0.1 : 0.0) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
            "--mirostat-tau", "8", "--mirostat-eta", "0.05" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double configured_tau = backend == "text-generation-webui"
            ? cfg.tg.common.mirostat_tau : cfg.kc.common.mirostat_tau;
        const double configured_eta = backend == "text-generation-webui"
            ? cfg.tg.common.mirostat_eta : cfg.kc.common.mirostat_eta;
        EXPECT_DOUBLE_EQ(configured_tau, 8.0) << backend;
        EXPECT_DOUBLE_EQ(configured_eta, 0.05) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(request.at("mirostat_tau").get<double>(), 8.0) << backend;
        EXPECT_DOUBLE_EQ(request.at("mirostat_eta").get<double>(), 0.05) << backend;
    }

    for (const auto& [option, value] : std::vector<std::pair<std::string, std::string>>{
        { "--text-generation-webui-mirostat-tau", "8" },
        { "--text-generation-webui-mirostat-eta", "0.05" },
        { "--koboldcpp-mirostat-tau", "8" },
        { "--koboldcpp-mirostat-eta", "0.05" } })
    {
        const std::string backend = option.find("text-generation-webui") != std::string::npos
            ? "text-generation-webui" : "koboldcpp";
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, option, value };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const auto& [option, value] : std::vector<std::pair<std::string, std::string>>{
        { "--mirostat-tau", "-0.1" }, { "--mirostat-eta", "-0.1" },
        { "--mirostat-tau", "nan" }, { "--mirostat-eta", "nan" } })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", option, value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option << "=" << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--mirostat-tau", "8" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, preserves_backend_generation_limit_defaults_until_explicitly_set)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        ASSERT_NE(cfg.llm.backend, nullptr) << backend;
        const nlohmann::json completion = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        const nlohmann::json chat = cfg.llm.backend->GetRequestForChatCompletions(
            nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} }));
        EXPECT_FALSE(completion.contains("max_tokens")) << backend;
        EXPECT_FALSE(chat.contains("max_tokens")) << backend;
        EXPECT_FALSE(completion.contains("max_length")) << backend;
        EXPECT_FALSE(completion.contains("truncation_length")) << backend;
        if (backend == "koboldcpp")
        {
            EXPECT_EQ(cfg.kc.common.sampler_seed, -1);
            EXPECT_FALSE(completion.contains("sampler_seed"));
            EXPECT_FALSE(chat.contains("sampler_seed"));
        }
        else if (backend == "ollama")
        {
            EXPECT_EQ(cfg.kc.common.sampler_seed, -1);
            EXPECT_FALSE(completion.at("options").contains("seed"));
            EXPECT_FALSE(chat.at("options").contains("seed"));
        }
        else
        {
            EXPECT_EQ(cfg.tg.common.seed, -1) << backend;
            EXPECT_FALSE(completion.contains("seed")) << backend;
            EXPECT_FALSE(chat.contains("seed")) << backend;
        }
        if (backend == "ollama")
        {
            EXPECT_FALSE(completion.at("options").contains("num_predict"));
            EXPECT_FALSE(chat.at("options").contains("num_predict"));
            EXPECT_FALSE(completion.at("options").contains("seed"));
            EXPECT_FALSE(chat.at("options").contains("seed"));
        }
        if (backend == "koboldcpp")
        {
            EXPECT_FALSE(completion.contains("sampler_seed"));
            EXPECT_FALSE(chat.contains("sampler_seed"));
            EXPECT_FALSE(completion.contains("use_default_badwordsids"));
            EXPECT_FALSE(chat.contains("use_default_badwordsids"));
        }
        if (backend == "text-generation-webui")
        {
            EXPECT_FALSE(completion.contains("stop"));
        }
        if (backend == "text-generation-webui")
        {
            EXPECT_EQ(cfg.tg.common.truncation_length, 0);
            EXPECT_EQ(cfg.llm.backend->GetMaxTokens(), 512);
        }
    }

    CommandLineArgs explicit_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--prompt", "hello", "--max-tokens", "123" };
    hermit::Config explicit_cfg;
    ASSERT_EQ(hermit::command_line::Parse(explicit_args.argc(), explicit_args.argv(), explicit_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(explicit_cfg.llm.backend->GetRequestForCompletions("hello", 123).at("max_tokens"), 123);
    EXPECT_EQ(explicit_cfg.llm.backend->GetRequestForChatCompletions(
        nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} })).at("max_tokens"), 123);
}

TEST(ParseCommandLine, maps_shared_mirostat_mode_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_value = backend == "text-generation-webui"
            ? default_cfg.tg.common.mirostat_mode : default_cfg.kc.common.mirostat;
        EXPECT_DOUBLE_EQ(default_value, 0.0) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--mirostat-mode", "2" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double configured_value = backend == "text-generation-webui"
            ? cfg.tg.common.mirostat_mode : cfg.kc.common.mirostat;
        EXPECT_DOUBLE_EQ(configured_value, 2.0) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        const std::string api_field = backend == "text-generation-webui" ? "mirostat_mode" : "mirostat";
        EXPECT_EQ(request.at(api_field).get<int>(), 2) << backend;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--mirostat-mode", "2" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    for (const std::string value : { "-1", "3", "1.5" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--mirostat-mode", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }
}

TEST(ParseCommandLine, maps_shared_top_k_across_generation_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "ollama" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello" };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        if (backend == "text-generation-webui") EXPECT_EQ(default_cfg.tg.common.top_k, 0);
        else if (backend == "koboldcpp") EXPECT_DOUBLE_EQ(default_cfg.kc.common.top_k, 0.0);
        else
        {
            EXPECT_FALSE(default_cfg.kc.ollama_generation.top_k.has_value());
            const auto default_request = default_cfg.llm.backend->GetRequestForCompletions("hello", default_cfg.llm.backend->GetMaxTokens());
            EXPECT_FALSE(default_request.at("options").contains("top_k"));
        }

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--top-k", "40", "--prompt", "hello" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        if (backend == "text-generation-webui") EXPECT_EQ(cfg.tg.common.top_k, 40);
        else if (backend == "koboldcpp") EXPECT_DOUBLE_EQ(cfg.kc.common.top_k, 40.0);
        else EXPECT_EQ(cfg.kc.ollama_generation.top_k, 40);
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        const auto& request_options = backend == "ollama" ? request.at("options") : request;
        EXPECT_EQ(request_options.at("top_k").get<int>(), 40) << backend;
    }

    CommandLineArgs explicit_zero_args{ "Hermit.exe", "generate", "--backend", "ollama", "--top-k", "0" };
    hermit::Config explicit_zero_cfg;
    ASSERT_EQ(hermit::command_line::Parse(explicit_zero_args.argc(), explicit_zero_args.argv(), explicit_zero_cfg),
        hermit::command_line::ParseResult::kSuccess);
    ASSERT_TRUE(explicit_zero_cfg.kc.ollama_generation.top_k.has_value());
    EXPECT_EQ(*explicit_zero_cfg.kc.ollama_generation.top_k, 0);
    const auto explicit_zero_request = explicit_zero_cfg.llm.backend->GetRequestForCompletions(
        "hello", explicit_zero_cfg.llm.backend->GetMaxTokens());
    EXPECT_EQ(explicit_zero_request.at("options").at("top_k"), 0);

    for (const auto& [backend, old_option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-top-k" },
        { "koboldcpp", "--koboldcpp-top-k" },
        { "ollama", "--ollama-top-k" } })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, old_option, "40" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << old_option;
    }

    CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--top-k", "-1" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs removed_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-top-k", "40" };
    hermit::Config removed_cfg;
    EXPECT_EQ(hermit::command_line::Parse(removed_args.argc(), removed_args.argv(), removed_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_min_p_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "ollama" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello" };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        if (backend == "ollama")
        {
            EXPECT_FALSE(default_cfg.kc.ollama_generation.min_p.has_value());
            const nlohmann::json default_request = default_cfg.llm.backend->GetRequestForCompletions(
                "hello", default_cfg.llm.backend->GetMaxTokens());
            EXPECT_FALSE(default_request.at("options").contains("min_p"));
        }
        else
        {
            const double default_value = backend == "text-generation-webui"
                ? default_cfg.tg.common.min_p : default_cfg.kc.common.min_p;
            EXPECT_DOUBLE_EQ(default_value, 0.0) << backend;
            const nlohmann::json default_request = default_cfg.llm.backend->GetRequestForCompletions(
                "hello", default_cfg.llm.backend->GetMaxTokens());
            EXPECT_FALSE(default_request.contains("min_p")) << backend;
        }

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--min-p", "0.35", "--prompt", "hello" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        if (backend == "ollama")
        {
            ASSERT_TRUE(cfg.kc.ollama_generation.min_p.has_value());
            EXPECT_DOUBLE_EQ(*cfg.kc.ollama_generation.min_p, 0.35);
            EXPECT_DOUBLE_EQ(request.at("options").at("min_p").get<double>(), 0.35);
        }
        else
        {
            const double configured_value = backend == "text-generation-webui"
                ? cfg.tg.common.min_p : cfg.kc.common.min_p;
            EXPECT_DOUBLE_EQ(configured_value, 0.35) << backend;
            EXPECT_DOUBLE_EQ(request.at("min_p").get<double>(), 0.35) << backend;
        }
    }

    for (const auto& [backend, old_option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-min-p" },
        { "koboldcpp", "--koboldcpp-min-p" } })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, old_option, "0.35" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << old_option;
    }

    for (const std::string value : { "-0.01", "1.01", "nan" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--min-p", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

}

TEST(ParseCommandLine, maps_shared_typical_p_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "ollama" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello" };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << "backend: " << backend;
        if (backend == "text-generation-webui") EXPECT_DOUBLE_EQ(default_cfg.tg.common.typical_p, 1.0);
        else if (backend == "koboldcpp") EXPECT_DOUBLE_EQ(default_cfg.kc.common.typical, 1.0);
        else EXPECT_FALSE(default_cfg.kc.ollama_generation.typical_p.has_value());

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
            "--typical-p", "0.65", "--prompt", "hello" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << "backend: " << backend;
        if (backend == "text-generation-webui")
        {
            EXPECT_DOUBLE_EQ(cfg.tg.common.typical_p, 0.65);
            EXPECT_DOUBLE_EQ(cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens()).at("typical_p"), 0.65);
        }
        else if (backend == "koboldcpp")
        {
            EXPECT_DOUBLE_EQ(cfg.kc.common.typical, 0.65);
            EXPECT_DOUBLE_EQ(cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens()).at("typical"), 0.65);
        }
        else
        {
            ASSERT_TRUE(cfg.kc.ollama_generation.typical_p.has_value());
            EXPECT_DOUBLE_EQ(*cfg.kc.ollama_generation.typical_p, 0.65);
            const auto request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
            EXPECT_DOUBLE_EQ(request.at("options").at("typical_p").get<double>(), 0.65);
        }
    }

    for (const std::pair<std::string, std::string> old_option : {
        std::pair<std::string, std::string>{ "text-generation-webui", "--text-generation-webui-typical-p" },
        std::pair<std::string, std::string>{ "koboldcpp", "--koboldcpp-typical-p" }
    })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", old_option.first,
            old_option.second, "0.65" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << old_option.second;
    }

    for (const std::string backend : { "stable-diffusion-webui" })
    {
        CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", backend, "--typical-p", "0.65" };
        hermit::Config unsupported_cfg;
        EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "backend: " << backend;
    }

    for (const std::string value : { "-0.01", "1.01", "nan" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--typical-p", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "value: " << value;
    }
}

TEST(ParseCommandLine, rejects_text_generation_options_for_non_text_backends)
{
    for (const std::string backend : { "stable-diffusion-webui", "style-bert-vits2", "comfyui" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello",
            "--max-tokens", "123", "--temperature", "0.25", "--top-p", "0.8" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "backend: " << backend;
    }
}

TEST(ParseCommandLine, configures_vllm_cohere_embed)
{
    CommandLineArgs args{ "Hermit.exe", "cohere-embed", "create", "--backend", "vllm",
        "--request-json", R"({"model":"embed-model","texts":["hello"]})", "--model", "override-embed-model" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmCohereEmbed);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.model, "override-embed-model");
    CommandLineArgs unsupported{ "Hermit.exe", "cohere-embed", "create", "--backend", "text-generation-webui", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs proxy_headers{ "Hermit.exe", "cohere-embed", "create", "--backend", "vllm",
        "--request-json", R"({"model":"embed-model","texts":["hello"]})", "--http-headers", R"({"x-client-name":"Hermit"})" };
    hermit::Config proxy_headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(proxy_headers.argc(), proxy_headers.argv(), proxy_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(nlohmann::json::parse(proxy_headers_cfg.http_headers).at("x-client-name"), "Hermit");
}

TEST(ParseCommandLine, configures_vllm_cohere_chat)
{
    CommandLineArgs args{ "Hermit.exe", "cohere-chat", "create", "--backend", "vllm",
        "--request-json", R"({"model":"chat-model","messages":[{"role":"user","content":[{"type":"text","text":"hello"}]}]})",
        "--model", "override-model", "--http-headers", R"({"x-client-name":"Hermit"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmCohereChat);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.model, "override-model");
    EXPECT_EQ(nlohmann::json::parse(cfg.llm.api_options).at("model"), "override-model");
    EXPECT_EQ(nlohmann::json::parse(cfg.llm.api_options).at("messages").size(), 1U);
    EXPECT_EQ(nlohmann::json::parse(cfg.http_headers).at("x-client-name"), "Hermit");

    CommandLineArgs stream_args{ "Hermit.exe", "cohere-chat", "stream", "--backend", "vllm",
        "--request-json", R"({"model":"chat-model","messages":[{"role":"user","content":"hello"}],"stream":true})",
        "--model", "stream-model", "--http-headers", R"({"x-client-name":"Hermit"})" };
    hermit::Config stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream_args.argc(), stream_args.argv(), stream_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_cfg.command_mode, hermit::CommandMode::kStreamVllmCohereChat);
    EXPECT_EQ(stream_cfg.llm.model, "stream-model");

    CommandLineArgs unsupported{ "Hermit.exe", "cohere-chat", "create", "--backend", "ollama", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_moderations_create)
{
    CommandLineArgs args{ "Hermit.exe", "moderations", "create", "--backend", "text-generation-webui",
        "--request-json", R"({"input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateTgModerations);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    CommandLineArgs unsupported{ "Hermit.exe", "moderations", "create", "--backend", "vllm",
        "--request-json", R"({"input":"hello"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_image_generation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "text-generation-webui",
        "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateTgImageGeneration);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    CommandLineArgs vllm_args{ "Hermit.exe", "images", "generate", "--backend", "vllm",
        "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateVllmOmniImageGeneration);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.backend_connection.port, "8000");
}

TEST(ParseCommandLine, configures_koboldcpp_image_generation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--http-headers", R"({"x-proxy-token":"secret"})", "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateKcImageGeneration);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.http_headers, R"({"x-proxy-token":"secret"})");

    CommandLineArgs api_key_args{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--request-json", R"({"prompt":"blue square"})", "--api-key", "unused-password" };
    hermit::Config api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(api_key_args.argc(), api_key_args.argv(), api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs alias{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--http-path", "/images/generations", "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias.argc(), alias.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/images/generations");

    CommandLineArgs a1111{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--http-path", "/sdapi/v1/txt2img", "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config a1111_cfg;
    EXPECT_EQ(hermit::command_line::Parse(a1111.argc(), a1111.argv(), a1111_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(a1111_cfg.llm.api_path, "/sdapi/v1/txt2img");

    CommandLineArgs invalid_path{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--http-path", "/images/edits", "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unused_model{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--request-json", R"({"prompt":"blue square"})", "--model", "unused-model" };
    hermit::Config unused_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unused_model.argc(), unused_model.argv(), unused_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_image_generation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "vllm", "--model", "Qwen/Qwen-Image",
        "--api-key", "omni-token", "--request-json", R"({"prompt":"blue square","n":2})", "--output-file", "images",
        "--http-headers", R"({"X-Proxy-Token":"image-generation"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmOmniImageGeneration);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "Qwen/Qwen-Image");
    EXPECT_EQ(cfg.backend_connection.api_key, "omni-token");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"image-generation"})");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.output_file, "images");

    CommandLineArgs missing_request{ "Hermit.exe", "images", "generate", "--backend", "vllm" };
    hermit::Config missing_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_request.argc(), missing_request.argv(), missing_request_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_image_segmentation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "segment", "--backend", "vllm", "--model", "facebook/sam3",
        "--input-image", "input.png", "--api-key", "omni-token", "--request-json", R"({"prompt":"yellow taxi"})",
        "--http-headers", R"({"X-Proxy-Token":"image-segmentation"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSegmentVllmOmniImage);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "facebook/sam3");
    EXPECT_EQ(cfg.llm.image_file, "input.png");
    EXPECT_EQ(cfg.backend_connection.api_key, "omni-token");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"image-segmentation"})");
    EXPECT_EQ(cfg.backend_connection.port, "8000");

    CommandLineArgs missing_image{ "Hermit.exe", "images", "segment", "--backend", "vllm", "--request-json",
        R"({"prompt":"yellow taxi"})" };
    hermit::Config missing_image_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_image.argc(), missing_image.argv(), missing_image_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_image_edit)
{
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "vllm", "--model", "Qwen/Qwen-Image-Edit-2511",
        "--input-image", "input.png", "--input-mask", "mask.png", "--request-json", R"({"prompt":"make it blue"})",
        "--http-headers", R"({"X-Proxy-Token":"proxy-token"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kEditVllmOmniImage);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "Qwen/Qwen-Image-Edit-2511");
    EXPECT_EQ(cfg.llm.image_file, "input.png");
    EXPECT_EQ(cfg.llm.image_mask_file, "mask.png");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"proxy-token"})");
    EXPECT_EQ(cfg.backend_connection.port, "8000");

    CommandLineArgs missing_request{ "Hermit.exe", "images", "edit", "--backend", "vllm" };
    hermit::Config missing_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_request.argc(), missing_request.argv(), missing_request_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, scopes_output_file_to_generation_and_file_output_operations)
{
    CommandLineArgs ollama_generate{ "Hermit.exe", "generate", "--backend", "ollama", "--output-file", "result.txt" };
    hermit::Config ollama_generate_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_generate.argc(), ollama_generate.argv(), ollama_generate_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_generate_cfg.llm.output_file, "result.txt");

    CommandLineArgs ollama_native_generate{ "Hermit.exe", "native-generate", "create", "--backend", "ollama",
        "--request-json", R"({"model":"model","prompt":"hello"})", "--output-file", "result.txt" };
    hermit::Config ollama_native_generate_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_native_generate.argc(), ollama_native_generate.argv(), ollama_native_generate_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs video_content{ "Hermit.exe", "videos", "content", "--backend", "vllm", "--video-id", "job-1",
        "--output-file", "result" };
    hermit::Config video_content_cfg;
    EXPECT_EQ(hermit::command_line::Parse(video_content.argc(), video_content.argv(), video_content_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(video_content_cfg.llm.output_file, "result");

    CommandLineArgs video_list_with_output{ "Hermit.exe", "videos", "list", "--backend", "vllm", "--output-file", "result" };
    hermit::Config video_list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(video_list_with_output.argc(), video_list_with_output.argv(), video_list_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs image_upscale{ "Hermit.exe", "images", "upscale", "--backend", "koboldcpp", "--input-image", "input.png",
        "--output-file", "result" };
    hermit::Config image_upscale_cfg;
    EXPECT_EQ(hermit::command_line::Parse(image_upscale.argc(), image_upscale.argv(), image_upscale_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(image_upscale_cfg.llm.output_file, "result");

    CommandLineArgs image_options_with_output{ "Hermit.exe", "images", "options", "--backend", "koboldcpp", "--output-file", "result" };
    hermit::Config image_options_cfg;
    EXPECT_EQ(hermit::command_line::Parse(image_options_with_output.argc(), image_options_with_output.argv(), image_options_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config video_content_ini_cfg;
    const auto video_content_ini_options{ hermit::command_line::MakeOptionsDescription(video_content_ini_cfg, "videos", "content", "vllm") };
    boost::program_options::variables_map video_content_ini_values;
    std::istringstream video_content_ini{ "video-id=job-1\noutput-file=from-config\n" };
    hermit::command_line::ParseConfigStream(video_content_ini_options, video_content_ini, video_content_ini_values);
    boost::program_options::notify(video_content_ini_values);
    EXPECT_EQ(video_content_ini_cfg.llm.output_file, "from-config");

    hermit::Config video_list_ini_cfg;
    const auto video_list_ini_options{ hermit::command_line::MakeOptionsDescription(video_list_ini_cfg, "videos", "list", "vllm") };
    boost::program_options::variables_map video_list_ini_values;
    std::istringstream video_list_ini{ "output-file=unexpected\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(video_list_ini_options, video_list_ini, video_list_ini_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_vllm_omni_video_job_lifecycle)
{
    CommandLineArgs create{ "Hermit.exe", "videos", "create", "--backend", "vllm", "--model", "Wan-AI/video-model",
        "--request-json", R"({"prompt":"a film","num_frames":80})", "--video-upload", "input_reference=still.png",
        "--video-upload", "guide_files=guide.mp4", "--api-key", "video-token",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config create_cfg;
    EXPECT_EQ(hermit::command_line::Parse(create.argc(), create.argv(), create_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(create_cfg.command_mode, hermit::CommandMode::kCreateVllmOmniVideo);
    EXPECT_EQ(create_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(create_cfg.llm.model, "Wan-AI/video-model");
    EXPECT_EQ(create_cfg.backend_connection.port, "8000");
    EXPECT_EQ(create_cfg.backend_connection.api_key, "video-token");
    EXPECT_EQ(create_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");
    EXPECT_EQ(create_cfg.vllm_omni_video.upload_files,
        (std::vector<std::string>{ "input_reference=still.png", "guide_files=guide.mp4" }));

    hermit::Config ini_upload_cfg;
    const auto ini_upload_options{ hermit::command_line::MakeOptionsDescription(ini_upload_cfg, "videos", "create", "vllm") };
    boost::program_options::variables_map ini_upload_values;
    std::istringstream ini_upload_stream{ "video-upload=input_reference=still.png\nvideo-upload=guide_files=guide.mp4\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(ini_upload_options, ini_upload_stream, ini_upload_values));
    boost::program_options::notify(ini_upload_values);
    EXPECT_EQ(ini_upload_cfg.vllm_omni_video.upload_files,
        (std::vector<std::string>{ "input_reference=still.png", "guide_files=guide.mp4" }));

    hermit::Config wrong_upload_scope_cfg;
    const auto wrong_upload_scope_options{
        hermit::command_line::MakeOptionsDescription(wrong_upload_scope_cfg, "videos", "show", "vllm") };
    boost::program_options::variables_map wrong_upload_scope_values;
    std::istringstream wrong_upload_scope_stream{ "video-upload=input_reference=still.png\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_upload_scope_options, wrong_upload_scope_stream,
        wrong_upload_scope_values), boost::program_options::unknown_option);

    CommandLineArgs sync{ "Hermit.exe", "videos", "create-sync", "--backend", "vllm", "--request-json",
        R"({"prompt":"a film"})", "--output-file", "clip.mp4", "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config sync_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sync.argc(), sync.argv(), sync_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sync_cfg.command_mode, hermit::CommandMode::kCreateSyncVllmOmniVideo);
    EXPECT_EQ(sync_cfg.llm.output_file, "clip.mp4");
    EXPECT_EQ(sync_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    CommandLineArgs stream{ "Hermit.exe", "videos", "stream", "--backend", "vllm", "--model", "Qwen/Qwen3-Omni",
        "--video-stream-events-file", "video-events.json", "--request-json", R"({"modalities":["text"]})",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream.argc(), stream.argv(), stream_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_cfg.command_mode, hermit::CommandMode::kStreamVllmOmniVideo);
    EXPECT_EQ(stream_cfg.llm.model, "Qwen/Qwen3-Omni");
    EXPECT_EQ(stream_cfg.vllm_omni_video.stream_events_file, "video-events.json");
    EXPECT_EQ(stream_cfg.llm.api_options, R"({"modalities":["text"],"model":"Qwen/Qwen3-Omni"})");
    EXPECT_EQ(stream_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    hermit::Config ini_stream_cfg;
    const auto ini_stream_options{
        hermit::command_line::MakeOptionsDescription(ini_stream_cfg, "videos", "stream", "vllm") };
    boost::program_options::variables_map ini_stream_values;
    std::istringstream ini_stream{ "video-stream-events-file=events.json\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(ini_stream_options, ini_stream, ini_stream_values));
    boost::program_options::notify(ini_stream_values);
    EXPECT_EQ(ini_stream_cfg.vllm_omni_video.stream_events_file, "events.json");

    hermit::Config wrong_ini_stream_scope_cfg;
    const auto wrong_ini_stream_scope_options{
        hermit::command_line::MakeOptionsDescription(wrong_ini_stream_scope_cfg, "videos", "stream-output", "vllm") };
    boost::program_options::variables_map wrong_ini_stream_scope_values;
    std::istringstream wrong_ini_stream_scope{ "video-stream-events-file=events.json\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ini_stream_scope_options, wrong_ini_stream_scope,
        wrong_ini_stream_scope_values), boost::program_options::unknown_option);

    CommandLineArgs stream_without_events{ "Hermit.exe", "videos", "stream", "--backend", "vllm",
        "--request-json", R"({"modalities":["text"]})" };
    hermit::Config stream_without_events_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream_without_events.argc(), stream_without_events.argv(), stream_without_events_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs stream_output{ "Hermit.exe", "videos", "stream-output", "--backend", "vllm", "--model", "Helios-Distilled",
        "--request-json", R"({"prompt":"a quiet lake","width":640,"height":384,"fps":16,"num_frames":99})",
        "--output-file", "streamed.mp4", "--video-output-controls-file", "controls.json",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config stream_output_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream_output.argc(), stream_output.argv(), stream_output_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_output_cfg.command_mode, hermit::CommandMode::kStreamVllmOmniVideoOutput);
    EXPECT_EQ(stream_output_cfg.llm.model, "Helios-Distilled");
    EXPECT_EQ(stream_output_cfg.llm.output_file, "streamed.mp4");
    EXPECT_EQ(stream_output_cfg.vllm_omni_video.output_controls_file, "controls.json");
    EXPECT_EQ(stream_output_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    hermit::Config ini_controls_cfg;
    const auto ini_controls_options{
        hermit::command_line::MakeOptionsDescription(ini_controls_cfg, "videos", "stream-output", "vllm") };
    boost::program_options::variables_map ini_controls_values;
    std::istringstream ini_controls_stream{ "video-output-controls-file=controls.json\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(ini_controls_options, ini_controls_stream,
        ini_controls_values));
    boost::program_options::notify(ini_controls_values);
    EXPECT_EQ(ini_controls_cfg.vllm_omni_video.output_controls_file, "controls.json");

    hermit::Config wrong_ini_controls_scope_cfg;
    const auto wrong_ini_controls_scope_options{
        hermit::command_line::MakeOptionsDescription(wrong_ini_controls_scope_cfg, "videos", "stream", "vllm") };
    boost::program_options::variables_map wrong_ini_controls_scope_values;
    std::istringstream wrong_ini_controls_scope_stream{ "video-output-controls-file=controls.json\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ini_controls_scope_options,
        wrong_ini_controls_scope_stream, wrong_ini_controls_scope_values), boost::program_options::unknown_option);

    CommandLineArgs wrong_controls_scope{ "Hermit.exe", "videos", "stream", "--backend", "vllm",
        "--video-stream-events-file", "events.json", "--video-output-controls-file", "controls.json" };
    hermit::Config wrong_controls_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_controls_scope.argc(), wrong_controls_scope.argv(), wrong_controls_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs stream_output_missing_request{ "Hermit.exe", "videos", "stream-output", "--backend", "vllm" };
    hermit::Config stream_output_missing_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream_output_missing_request.argc(), stream_output_missing_request.argv(), stream_output_missing_request_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs stream_output_without_controls{ "Hermit.exe", "videos", "stream-output", "--backend", "vllm",
        "--request-json", R"({"prompt":"a quiet lake"})", "--output-file", "streamed.mp4" };
    hermit::Config stream_output_without_controls_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream_output_without_controls.argc(), stream_output_without_controls.argv(),
        stream_output_without_controls_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(stream_output_without_controls_cfg.vllm_omni_video.output_controls_file.empty());

    CommandLineArgs download{ "Hermit.exe", "videos", "content", "--backend", "vllm", "--video-id", "video-123",
        "--video-variant", "lidar", "--output-file", "depth.npz", "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config download_cfg;
    EXPECT_EQ(hermit::command_line::Parse(download.argc(), download.argv(), download_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(download_cfg.command_mode, hermit::CommandMode::kDownloadVllmOmniVideo);
    EXPECT_EQ(download_cfg.vllm_omni_video.content_variant, "lidar");
    EXPECT_EQ(download_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    CommandLineArgs default_content{ "Hermit.exe", "videos", "content", "--backend", "vllm", "--video-id", "video-123" };
    hermit::Config default_content_cfg;
    ASSERT_EQ(hermit::command_line::Parse(default_content.argc(), default_content.argv(), default_content_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(default_content_cfg.vllm_omni_video.content_variant, "video");

    CommandLineArgs invalid_content_variant{ "Hermit.exe", "videos", "content", "--backend", "vllm", "--video-id", "video-123",
        "--video-variant", "depth" };
    hermit::Config invalid_content_variant_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_content_variant.argc(), invalid_content_variant.argv(), invalid_content_variant_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs wrong_content_variant_scope{ "Hermit.exe", "videos", "show", "--backend", "vllm", "--video-id", "video-123",
        "--video-variant", "lidar" };
    hermit::Config wrong_content_variant_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_content_variant_scope.argc(), wrong_content_variant_scope.argv(),
        wrong_content_variant_scope_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    for (const std::string& action : { "list", "show", "delete", "segment", "depth", "bodies" })
    {
        hermit::Config scoped_cfg{};
        const auto scoped_options{ hermit::command_line::MakeOptionsDescription(scoped_cfg, "videos", action, "vllm") };
        boost::program_options::variables_map scoped_values;
        std::istringstream scoped_ini{ R"(http-headers={"X-Proxy-Token":"video-token"})" };
        hermit::command_line::ParseConfigStream(scoped_options, scoped_ini, scoped_values);
        boost::program_options::notify(scoped_values);
        EXPECT_EQ(scoped_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})") << action;
    }

    CommandLineArgs missing_video_id{ "Hermit.exe", "videos", "delete", "--backend", "vllm" };
    hermit::Config missing_video_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_video_id.argc(), missing_video_id.argv(), missing_video_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_video_segmentation)
{
    CommandLineArgs args{ "Hermit.exe", "videos", "segment", "--backend", "vllm", "--input-video", "walk.mp4",
        "--model", "facebook/sam3", "--request-json", R"({"prompt":"person","prompts":["bicycle"],"mask_video":true})",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSegmentVllmOmniVideo);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.video_file, "walk.mp4");
    EXPECT_EQ(cfg.llm.model, "facebook/sam3");
    EXPECT_EQ(nlohmann::json::parse(cfg.llm.api_options),
        nlohmann::json::parse(R"({"prompt":"person","prompts":["bicycle"],"mask_video":true,"model":"facebook/sam3"})"));
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    hermit::Config ini_input_cfg;
    const auto ini_input_options{ hermit::command_line::MakeOptionsDescription(ini_input_cfg, "videos", "segment", "vllm") };
    boost::program_options::variables_map ini_input_values;
    std::istringstream ini_input_stream{ "input-video=clip-from-ini.mp4\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(ini_input_options, ini_input_stream, ini_input_values));
    boost::program_options::notify(ini_input_values);
    EXPECT_EQ(ini_input_cfg.llm.video_file, "clip-from-ini.mp4");

    hermit::Config wrong_input_scope_cfg;
    const auto wrong_input_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_input_scope_cfg, "videos", "list", "vllm") };
    boost::program_options::variables_map wrong_input_scope_values;
    std::istringstream wrong_input_scope_stream{ "input-video=not-accepted.mp4\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_input_scope_options, wrong_input_scope_stream,
        wrong_input_scope_values), boost::program_options::unknown_option);

    CommandLineArgs missing_input{ "Hermit.exe", "videos", "segment", "--backend", "vllm",
        "--request-json", R"({"prompt":"person"})" };
    hermit::Config missing_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_input.argc(), missing_input.argv(), missing_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs irrelevant_input{ "Hermit.exe", "videos", "list", "--backend", "vllm", "--input-video", "walk.mp4" };
    hermit::Config irrelevant_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(irrelevant_input.argc(), irrelevant_input.argv(), irrelevant_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_video_depth)
{
    CommandLineArgs args{ "Hermit.exe", "videos", "depth", "--backend", "vllm", "--input-video", "walk.mp4",
        "--model", "depth-anything/DA3-LARGE-1.1", "--output-file", "depth-result",
        "--request-json", R"({"input_size":518,"max_res":-1,"frame_stride":2,"colormap":"inferno","return_depth":true})",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kEstimateVllmOmniVideoDepth);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.video_file, "walk.mp4");
    EXPECT_EQ(cfg.llm.model, "depth-anything/DA3-LARGE-1.1");
    EXPECT_EQ(cfg.llm.output_file, "depth-result");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    CommandLineArgs missing_input{ "Hermit.exe", "videos", "depth", "--backend", "vllm" };
    hermit::Config missing_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_input.argc(), missing_input.argv(), missing_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs output_on_segment{ "Hermit.exe", "videos", "segment", "--backend", "vllm",
        "--input-video", "walk.mp4", "--output-file", "invalid" };
    hermit::Config output_on_segment_cfg;
    EXPECT_EQ(hermit::command_line::Parse(output_on_segment.argc(), output_on_segment.argv(), output_on_segment_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_video_bodies)
{
    CommandLineArgs args{ "Hermit.exe", "videos", "bodies", "--backend", "vllm", "--input-video", "walk.mp4",
        "--video-frames-file", "frames.json", "--video-intrinsics-file", "intrinsics.json",
        "--model", "facebook/sam-3d-body-dinov3", "--output-file", "body-result",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kEstimateVllmOmniVideoBodies);
    EXPECT_EQ(cfg.llm.video_file, "walk.mp4");
    EXPECT_EQ(cfg.vllm_omni_video.frames_file, "frames.json");
    EXPECT_EQ(cfg.vllm_omni_video.intrinsics_file, "intrinsics.json");
    EXPECT_EQ(cfg.llm.model, "facebook/sam-3d-body-dinov3");
    EXPECT_EQ(cfg.llm.output_file, "body-result");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    hermit::Config ini_frames_cfg;
    const auto ini_frames_options{ hermit::command_line::MakeOptionsDescription(ini_frames_cfg, "videos", "bodies", "vllm") };
    boost::program_options::variables_map ini_frames_values;
    std::istringstream ini_frames_stream{ "video-frames-file=frames.json\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(ini_frames_options, ini_frames_stream, ini_frames_values));
    boost::program_options::notify(ini_frames_values);
    EXPECT_EQ(ini_frames_cfg.vllm_omni_video.frames_file, "frames.json");

    hermit::Config ini_intrinsics_cfg;
    const auto ini_intrinsics_options{
        hermit::command_line::MakeOptionsDescription(ini_intrinsics_cfg, "videos", "bodies", "vllm") };
    boost::program_options::variables_map ini_intrinsics_values;
    std::istringstream ini_intrinsics_stream{ "video-intrinsics-file=intrinsics.json\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(ini_intrinsics_options, ini_intrinsics_stream,
        ini_intrinsics_values));
    boost::program_options::notify(ini_intrinsics_values);
    EXPECT_EQ(ini_intrinsics_cfg.vllm_omni_video.intrinsics_file, "intrinsics.json");

    hermit::Config wrong_frames_scope_cfg;
    const auto wrong_frames_scope_options{
        hermit::command_line::MakeOptionsDescription(wrong_frames_scope_cfg, "videos", "segment", "vllm") };
    boost::program_options::variables_map wrong_frames_scope_values;
    std::istringstream wrong_frames_scope_stream{ "video-frames-file=frames.json\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_frames_scope_options, wrong_frames_scope_stream,
        wrong_frames_scope_values), boost::program_options::unknown_option);

    hermit::Config wrong_intrinsics_scope_cfg;
    const auto wrong_intrinsics_scope_options{
        hermit::command_line::MakeOptionsDescription(wrong_intrinsics_scope_cfg, "videos", "segment", "vllm") };
    boost::program_options::variables_map wrong_intrinsics_scope_values;
    std::istringstream wrong_intrinsics_scope_stream{ "video-intrinsics-file=intrinsics.json\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_intrinsics_scope_options, wrong_intrinsics_scope_stream,
        wrong_intrinsics_scope_values), boost::program_options::unknown_option);

    CommandLineArgs missing_frames{ "Hermit.exe", "videos", "bodies", "--backend", "vllm", "--input-video", "walk.mp4" };
    hermit::Config missing_frames_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_frames.argc(), missing_frames.argv(), missing_frames_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(missing_frames_cfg.vllm_omni_video.frames_file.empty());
    EXPECT_TRUE(missing_frames_cfg.vllm_omni_video.intrinsics_file.empty());

}

TEST(ParseCommandLine, configures_koboldcpp_image_edit)
{
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "input.png",
        "--input-images", "reference.jpg", "extra.webp", "--input-mask", "mask.png",
        "--request-json", R"({"prompt":"make it blue"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kEditKcImage);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");

    CommandLineArgs a1111{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "input.png",
        "--http-path", "/sdapi/v1/img2img", "--request-json", R"({"prompt":"make it blue"})" };
    hermit::Config a1111_cfg;
    EXPECT_EQ(hermit::command_line::Parse(a1111.argc(), a1111.argv(), a1111_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(a1111_cfg.llm.api_path, "/sdapi/v1/img2img");
    EXPECT_EQ(cfg.llm.image_file, "input.png");
    EXPECT_EQ(cfg.llm.image_files, (std::vector<std::string>{ "reference.jpg", "extra.webp" }));
    EXPECT_EQ(cfg.llm.image_mask_file, "mask.png");

    CommandLineArgs alias{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "input.png",
        "--http-path", "/images/edits", "--request-json", R"({"prompt":"make it blue"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias.argc(), alias.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/images/edits");

    CommandLineArgs missing_image{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp",
        "--request-json", R"({"prompt":"make it blue"})" };
    hermit::Config missing_image_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_image.argc(), missing_image.argv(), missing_image_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_method{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "input.png",
        "--http-method", "PUT", "--request-json", R"({"prompt":"make it blue"})" };
    hermit::Config invalid_method_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method.argc(), invalid_method.argv(), invalid_method_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_batch_image_upscale_inputs)
{
    CommandLineArgs multiple_images{ "Hermit.exe", "images", "upscale-batch", "--backend", "koboldcpp",
        "--input-images", "first.png", "second.jpg", "--output-file", "upscaled" };
    hermit::Config multiple_images_cfg;
    EXPECT_EQ(hermit::command_line::Parse(multiple_images.argc(), multiple_images.argv(), multiple_images_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(multiple_images_cfg.command_mode, hermit::CommandMode::kUpscaleKcImagesBatch);
    EXPECT_EQ(multiple_images_cfg.llm.backend_name, "koboldcpp");
    EXPECT_TRUE(multiple_images_cfg.llm.image_file.empty());
    EXPECT_EQ(multiple_images_cfg.llm.image_files, (std::vector<std::string>{ "first.png", "second.jpg" }));
    EXPECT_EQ(multiple_images_cfg.llm.output_file, "upscaled");

    CommandLineArgs mixed_images{ "Hermit.exe", "images", "upscale-batch", "--backend", "koboldcpp",
        "--input-image", "first.png", "--input-images", "second.jpg" };
    hermit::Config mixed_images_cfg;
    EXPECT_EQ(hermit::command_line::Parse(mixed_images.argc(), mixed_images.argv(), mixed_images_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(mixed_images_cfg.llm.image_file, "first.png");
    EXPECT_EQ(mixed_images_cfg.llm.image_files, (std::vector<std::string>{ "second.jpg" }));

    CommandLineArgs insufficient_images{ "Hermit.exe", "images", "upscale-batch", "--backend", "koboldcpp",
        "--input-images", "only.png" };
    hermit::Config insufficient_images_cfg;
    EXPECT_EQ(hermit::command_line::Parse(insufficient_images.argc(), insufficient_images.argv(), insufficient_images_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_images{ "Hermit.exe", "images", "upscale-batch", "--backend", "koboldcpp" };
    hermit::Config missing_images_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_images.argc(), missing_images.argv(), missing_images_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_action{ "Hermit.exe", "images", "upscale", "--backend", "koboldcpp",
        "--input-image", "first.png", "--input-images", "second.jpg" };
    hermit::Config unsupported_action_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_action.argc(), unsupported_action.argv(), unsupported_action_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_backend{ "Hermit.exe", "images", "upscale-batch", "--backend", "vllm",
        "--input-images", "first.png", "second.png" };
    hermit::Config unsupported_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_backend.argc(), unsupported_backend.argv(), unsupported_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config batch_ini_cfg;
    const auto batch_ini_options{ hermit::command_line::MakeOptionsDescription(batch_ini_cfg, "images", "upscale-batch", "koboldcpp") };
    boost::program_options::variables_map batch_ini_values;
    std::istringstream batch_ini{ "input-images=first.png\ninput-images=second.jpg\n" };
    hermit::command_line::ParseConfigStream(batch_ini_options, batch_ini, batch_ini_values);
    boost::program_options::notify(batch_ini_values);
    EXPECT_EQ(batch_ini_cfg.llm.image_files, (std::vector<std::string>{ "first.png", "second.jpg" }));

    hermit::Config single_upscale_ini_cfg;
    const auto single_upscale_ini_options{ hermit::command_line::MakeOptionsDescription(single_upscale_ini_cfg, "images", "upscale", "koboldcpp") };
    boost::program_options::variables_map single_upscale_ini_values;
    std::istringstream single_upscale_ini{ "input-images=second.jpg\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(single_upscale_ini_options, single_upscale_ini,
        single_upscale_ini_values), boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_tg_health_check)
{
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "text-generation-webui",
        "--http-headers", R"({"X-Proxy-Token":"health"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckTgHealth);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"health"})");
    CommandLineArgs unsupported{ "Hermit.exe", "health", "check", "--backend", "style-bert-vits2" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_health_check)
{
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "ollama" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckOllamaHealth);
    EXPECT_EQ(cfg.llm.backend_name, "ollama");
    EXPECT_EQ(cfg.backend_connection.port, "11434");
    CommandLineArgs proxy_headers{ "Hermit.exe", "health", "check", "--backend", "ollama",
        "--http-headers", R"({"X-Proxy-Token":"health"})" };
    hermit::Config proxy_headers_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(proxy_headers.argc(), proxy_headers.argv(), proxy_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(proxy_headers_cfg.http_headers, R"({"X-Proxy-Token":"health"})");
    CommandLineArgs unused_api_key{ "Hermit.exe", "health", "check", "--backend", "ollama", "--api-key", "unused-token" };
    hermit::Config unused_api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unused_api_key.argc(), unused_api_key.argv(), unused_api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs head_args{ "Hermit.exe", "health", "check", "--backend", "ollama", "--http-method", "HEAD" };
    hermit::Config head_cfg;
    EXPECT_EQ(hermit::command_line::Parse(head_args.argc(), head_args.argv(), head_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(head_cfg.llm.api_method, "HEAD");
    CommandLineArgs invalid_method_args{ "Hermit.exe", "health", "check", "--backend", "ollama", "--http-method", "POST" };
    hermit::Config invalid_method_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method_args.argc(), invalid_method_args.argv(), invalid_method_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_method_scope{ "Hermit.exe", "health", "check", "--backend", "llama-cpp", "--http-method", "HEAD" };
    hermit::Config unsupported_method_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_method_scope.argc(), unsupported_method_scope.argv(), unsupported_method_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "health", "ready", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_health_check)
{
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Proxy-Token":"health"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckKcHealth);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"health"})");

    CommandLineArgs api_key_args{ "Hermit.exe", "health", "check", "--backend", "koboldcpp", "--api-key", "unused" };
    hermit::Config api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(api_key_args.argc(), api_key_args.argv(), api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, preserves_ollama_server_defaults_for_unset_common_generation_options)
{
    for (const std::vector<std::string> arguments : {
             std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "ollama", "--prompt", "hello" },
             std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "ollama", "--generation-mode", "chat-completions", "--prompt", "hello" },
             std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "ollama", "--prompt", "hello", "--completions-target", "/v1/completions" } })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        if (cfg.tg.openai_compatible)
        {
            EXPECT_FALSE(request.contains("temperature"));
            EXPECT_FALSE(request.contains("top_p"));
            EXPECT_FALSE(request.contains("stop"));
            EXPECT_FALSE(request.contains("seed"));
            EXPECT_FALSE(request.contains("frequency_penalty"));
            EXPECT_FALSE(request.contains("presence_penalty"));
        }
        else
        {
            EXPECT_FALSE(request.at("options").contains("num_predict"));
            EXPECT_FALSE(request.at("options").contains("temperature"));
            EXPECT_FALSE(request.at("options").contains("top_p"));
            EXPECT_FALSE(request.at("options").contains("stop"));
            EXPECT_FALSE(request.at("options").contains("seed"));
            EXPECT_FALSE(request.at("options").contains("frequency_penalty"));
            EXPECT_FALSE(request.at("options").contains("presence_penalty"));
        }
    }

    CommandLineArgs explicit_args{ "Hermit.exe", "generate", "--backend", "ollama", "--prompt", "hello",
        "--temperature", "1", "--top-p", "1", "--max-tokens", "512", "--stop-sequence", "END" };
    hermit::Config explicit_cfg;
    ASSERT_EQ(hermit::command_line::Parse(explicit_args.argc(), explicit_args.argv(), explicit_cfg),
        hermit::command_line::ParseResult::kSuccess);
    const nlohmann::json request = explicit_cfg.llm.backend->GetRequestForCompletions("hello", explicit_cfg.llm.backend->GetMaxTokens());
    EXPECT_EQ(request.at("options").at("num_predict"), 512);
    EXPECT_EQ(request.at("options").at("temperature"), 1.0);
    EXPECT_EQ(request.at("options").at("top_p"), 1.0);
    EXPECT_EQ(request.at("options").at("stop"), nlohmann::json::array({ "END" }));
}

TEST(ParseCommandLine, maps_common_generation_settings_to_openai_and_ollama_wire)
{
    using Json = nlohmann::json;
    const Json messages = Json::array({ { { "role", "user" }, { "content", "hello" } } });
    for (const std::string mode : { "completions", "chat-completions" })
    {
        for (const std::string temperature : { "0", "0.75" })
        {
            Json openai_settings;
            for (const std::string backend : { "vllm", "ollama" })
            {
                CommandLineArgs args{ "hermit.exe", "generate", "--backend", backend, "--prompt", "hello",
                    "--generation-mode", mode, "--temperature", temperature, "--top-p", "0.5",
                    "--max-tokens", "17", "--stop-sequence", "END", "--seed", "123",
                    "--frequency-penalty", temperature, "--presence-penalty", "0" };
                hermit::Config cfg;
                ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
                    hermit::command_line::ParseResult::kSuccess) << backend << "/" << mode;
                const Json request = mode == "completions"
                    ? cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens())
                    : cfg.llm.backend->GetRequestForChatCompletions(messages);
                if (backend == "vllm")
                {
                    openai_settings = Json::object();
                    for (const char* field : { "temperature", "top_p", "max_tokens", "stop", "seed",
                             "frequency_penalty", "presence_penalty" })
                    {
                        const char* wire_field = field;
                        if (mode == "chat-completions" && std::string_view(field) == "max_tokens"
                            && request.contains("max_completion_tokens")) wire_field = "max_completion_tokens";
                        ASSERT_TRUE(request.contains(wire_field)) << wire_field;
                        openai_settings[field] = request.at(wire_field);
                    }
                }
                else
                {
                    ASSERT_TRUE(request.contains("options"));
                    const Json& options = request.at("options");
                    for (const auto& [field, native] : std::vector<std::pair<std::string, std::string>>{
                             { "temperature", "temperature" }, { "top_p", "top_p" },
                             { "max_tokens", "num_predict" }, { "stop", "stop" }, { "seed", "seed" },
                             { "frequency_penalty", "frequency_penalty" }, { "presence_penalty", "presence_penalty" } })
                    {
                        ASSERT_TRUE(options.contains(native)) << native;
                        EXPECT_EQ(openai_settings.at(field), options.at(native)) << mode << "/" << field;
                    }
                }
            }
        }
    }
}

TEST(ParseCommandLine, preserves_generation_option_origins_and_precedence_on_wire)
{
    const std::filesystem::path config_path{ std::filesystem::current_path() / "generation_precedence_test.ini" };
    {
        std::ofstream config_file{ config_path };
        ASSERT_TRUE(config_file.is_open());
        config_file << "temperature=0.75\ntop-p=0.5\nfrequency-penalty=1\npresence-penalty=0.25\nseed=123\n";
    }
    for (const std::string backend : { "vllm", "ollama" })
    {
        CommandLineArgs args{ "hermit.exe", "generate", "--backend", backend, "--prompt", "hello",
            "--config", config_path.string(), "--temperature", "0", "--frequency-penalty", "0" };
        hermit::Config cfg;
        const auto parsed = hermit::command_line::Parse(args.argc(), args.argv(), cfg);
        EXPECT_EQ(parsed, hermit::command_line::ParseResult::kSuccess) << backend;
        if (parsed != hermit::command_line::ParseResult::kSuccess) continue;
        const auto has_origin = [&cfg](const std::string& name, const std::string& origin)
        {
            return std::find(cfg.explicit_option_origins.begin(), cfg.explicit_option_origins.end(),
                std::pair<std::string, std::string>{ name, origin }) != cfg.explicit_option_origins.end();
        };
        EXPECT_TRUE(has_origin("temperature", "cli"));
        EXPECT_TRUE(has_origin("frequency-penalty", "cli"));
        EXPECT_TRUE(has_origin("top-p", "ini"));
        EXPECT_TRUE(has_origin("presence-penalty", "ini"));
        EXPECT_TRUE(has_origin("seed", "ini"));
        const auto request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        const auto& settings = backend == "ollama" ? request.at("options") : request;
        EXPECT_EQ(settings.at("temperature"), 0);
        EXPECT_EQ(settings.at("top_p"), 0.5);
        EXPECT_EQ(settings.at("frequency_penalty"), 0);
        EXPECT_EQ(settings.at("presence_penalty"), 0.25);
        EXPECT_EQ(settings.at("seed"), 123);
    }
    std::filesystem::remove(config_path);
}


