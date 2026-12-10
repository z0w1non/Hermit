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
#include "png.hpp"
#include "runtime.hpp"
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "core/cli_test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ParseCommandLine, configures_generic_llm_backend_api_request)
{
    CommandLineArgs lmstudio{ "Hermit.exe", "backend-api", "request", "--backend", "lm-studio",
        "--http-method", "POST", "--http-path", "/v1/responses", "--request-json", R"({"input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio.argc(), lmstudio.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.llm.api_path, "/v1/responses");
    CommandLineArgs style_bert_vits2{ "Hermit.exe", "backend-api", "request", "--backend", "style-bert-vits2",
        "--backend-host", "speech-host", "--backend-port", "5100", "--http-path", "/openapi.json" };
    hermit::Config style_bert_vits2_cfg;
    EXPECT_EQ(hermit::command_line::Parse(style_bert_vits2.argc(), style_bert_vits2.argv(), style_bert_vits2_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(style_bert_vits2_cfg.llm.backend_name, "style-bert-vits2");
    EXPECT_EQ(style_bert_vits2_cfg.backend_connection.host, "speech-host");
    EXPECT_EQ(style_bert_vits2_cfg.backend_connection.port, "5100");
    EXPECT_EQ(style_bert_vits2_cfg.llm.api_path, "/openapi.json");
    CommandLineArgs style_bert_vits2_override{ "Hermit.exe", "backend-api", "request", "--backend", "style-bert-vits2",
        "--backend-host", "explicit-host", "--backend-port", "5200" };
    hermit::Config style_bert_vits2_override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(style_bert_vits2_override.argc(), style_bert_vits2_override.argv(), style_bert_vits2_override_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(style_bert_vits2_override_cfg.backend_connection.host, "explicit-host");
    EXPECT_EQ(style_bert_vits2_override_cfg.backend_connection.port, "5200");
    CommandLineArgs llama_cors_proxy{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp",
        "--http-method", "GET", "--http-path", "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp",
        "--http-headers", R"({"X-Llama-Server-Proxy-Header-Authorization":"Bearer remote-token"})" };
    hermit::Config llama_cors_proxy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_cors_proxy.argc(), llama_cors_proxy.argv(), llama_cors_proxy_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cors_proxy_cfg.llm.api_path, "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp");
    EXPECT_EQ(llama_cors_proxy_cfg.http_headers,
        R"({"X-Llama-Server-Proxy-Header-Authorization":"Bearer remote-token"})");
    CommandLineArgs llama_tool_events{ "Hermit.exe", "backend-api", "stream", "--backend", "llama-cpp",
        "--http-method", "GET", "--http-path", "/tools/tasks/events?conv_ids=chat-1" };
    hermit::Config llama_tool_events_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_tool_events.argc(), llama_tool_events.argv(), llama_tool_events_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_tool_events_cfg.command_mode, hermit::CommandMode::kStreamLlmApi);
    EXPECT_EQ(llama_tool_events_cfg.llm.api_method, "GET");
    EXPECT_EQ(llama_tool_events_cfg.llm.api_path, "/tools/tasks/events?conv_ids=chat-1");
    CommandLineArgs stream_json{ "Hermit.exe", "backend-api", "stream", "--backend", "llama-cpp", "--http-method", "POST",
        "--http-path", "/v1/responses", "--request-json", R"({"model":"local-model","input":"hello"})",
        "--request-content-type", "application/json; charset=utf-8" };
    hermit::Config stream_json_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream_json.argc(), stream_json.argv(), stream_json_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_json_cfg.llm.api_options, R"({"model":"local-model","input":"hello"})");
    EXPECT_EQ(stream_json_cfg.llm.api_content_type, "application/json; charset=utf-8");
    CommandLineArgs llama_server_tools{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp",
        "--http-method", "GET", "--http-path", "/tools" };
    hermit::Config llama_server_tools_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_server_tools.argc(), llama_server_tools.argv(), llama_server_tools_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_server_tools_cfg.backend_connection.port, "9931");
    EXPECT_EQ(llama_server_tools_cfg.llm.api_path, "/tools");
    CommandLineArgs llama{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp" };
    hermit::Config llama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama.argc(), llama.argv(), llama_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cfg.backend_connection.port, "9931");
    CommandLineArgs unsupported{ "Hermit.exe", "backend-api", "request", "--backend", "stable-diffusion-webui" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs koboldcpp{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp", "--http-method", "POST",
        "--http-path", "/api/extra/websearch", "--request-json", R"({"q":"local inference"})" };
    hermit::Config koboldcpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp.argc(), koboldcpp.argv(), koboldcpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(koboldcpp_cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(koboldcpp_cfg.backend_connection.port, "5001");
    EXPECT_EQ(koboldcpp_cfg.llm.api_method, "POST");
    EXPECT_EQ(koboldcpp_cfg.llm.api_path, "/api/extra/websearch");

    CommandLineArgs ollama_codex_proxy{ "Hermit.exe", "backend-api", "request", "--backend", "ollama",
        "--http-method", "POST", "--http-path", "/api/codex/v1/responses",
        "--request-json", R"({"model":"qwen3:8b","input":"hello"})" };
    hermit::Config ollama_codex_proxy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_codex_proxy.argc(), ollama_codex_proxy.argv(), ollama_codex_proxy_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_codex_proxy_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(ollama_codex_proxy_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_codex_proxy_cfg.backend_connection.port, "11434");
    EXPECT_EQ(ollama_codex_proxy_cfg.llm.api_method, "POST");
    EXPECT_EQ(ollama_codex_proxy_cfg.llm.api_path, "/api/codex/v1/responses");

    CommandLineArgs ollama_pprof{ "Hermit.exe", "backend-api", "request", "--backend", "ollama",
        "--http-method", "GET", "--http-path", "/debug/pprof/goroutine?debug=1" };
    hermit::Config ollama_pprof_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_pprof.argc(), ollama_pprof.argv(), ollama_pprof_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_pprof_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(ollama_pprof_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_pprof_cfg.llm.api_method, "GET");
    EXPECT_EQ(ollama_pprof_cfg.llm.api_path, "/debug/pprof/goroutine?debug=1");

    CommandLineArgs koboldcpp_legacy{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp",
        "--http-method", "POST", "--http-path", "/request", "--request-json", R"({"text":"hello","max":32})" };
    hermit::Config koboldcpp_legacy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_legacy.argc(), koboldcpp_legacy.argv(), koboldcpp_legacy_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_legacy_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(koboldcpp_legacy_cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(koboldcpp_legacy_cfg.llm.api_method, "POST");
    EXPECT_EQ(koboldcpp_legacy_cfg.llm.api_path, "/request");
    EXPECT_EQ(nlohmann::json::parse(koboldcpp_legacy_cfg.llm.api_options),
        nlohmann::json({ { "text", "hello" }, { "max", 32 } }));

    CommandLineArgs tg_stream{ "Hermit.exe", "backend-api", "stream", "--backend", "text-generation-webui", "--http-method", "POST",
        "--http-path", "/v1/chat/completions", "--request-json", R"({"model":"loaded","messages":[{"role":"user","content":"hello"}],"stream":true})" };
    hermit::Config tg_stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_stream.argc(), tg_stream.argv(), tg_stream_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_stream_cfg.command_mode, hermit::CommandMode::kStreamLlmApi);
    EXPECT_EQ(tg_stream_cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(tg_stream_cfg.backend_connection.port, "5000");

    CommandLineArgs lowercase_method{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp",
        "--http-method", "post", "--http-path", "/request" };
    hermit::Config lowercase_method_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lowercase_method.argc(), lowercase_method.argv(), lowercase_method_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_method{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp",
        "--http-method", "PROPFIND", "--http-path", "/request" };
    hermit::Config unsupported_method_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_method.argc(), unsupported_method.argv(), unsupported_method_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_mcp)
{
    const std::string request_body{ R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})" };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "mcp", "--backend", "koboldcpp", "--request-json", request_body,
        "--api-key", "server-password", "--http-headers", R"({"X-Proxy-Token":"mcp"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCallKcMcp);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_method, "POST");
    EXPECT_EQ(cfg.llm.api_path, "/mcp");
    EXPECT_EQ(cfg.llm.api_content_type, "application/json");
    EXPECT_EQ(cfg.llm.api_options, request_body);
    EXPECT_EQ(cfg.backend_connection.api_key, "server-password");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"mcp"})");

    CommandLineArgs custom_content_type{ "Hermit.exe", "backend-api", "mcp", "--backend", "koboldcpp",
        "--request-json", request_body, "--request-content-type", "text/plain" };
    hermit::Config custom_content_type_cfg;
    EXPECT_EQ(hermit::command_line::Parse(custom_content_type.argc(), custom_content_type.argv(), custom_content_type_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_backend{ "Hermit.exe", "backend-api", "mcp", "--backend", "vllm", "--request-json", request_body };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_backend.argc(), unsupported_backend.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs overridden_path{ "Hermit.exe", "backend-api", "mcp", "--backend", "koboldcpp", "--http-path", "/other",
        "--request-json", request_body };
    hermit::Config overridden_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(overridden_path.argc(), overridden_path.argv(), overridden_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_body{ "Hermit.exe", "backend-api", "mcp", "--backend", "koboldcpp" };
    hermit::Config missing_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_body.argc(), missing_body.argv(), missing_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_web_search)
{
    CommandLineArgs args{ "Hermit.exe", "web", "search", "--backend", "koboldcpp", "--query", "latest release",
        "--api-key", "server-password", "--http-headers", R"({"X-Proxy":"web"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSearchKcWeb);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.web_query, "latest release");
    EXPECT_EQ(cfg.backend_connection.api_key, "server-password");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"web"})");

    CommandLineArgs missing_query{ "Hermit.exe", "web", "search", "--backend", "koboldcpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_query.argc(), missing_query.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_shared_story_and_server_saves)
{
    const std::vector<std::pair<std::vector<std::string>, std::string>> operations{
        { { "Hermit.exe", "shared-story", "status", "--backend", "koboldcpp" }, "/api/extra/multiplayer/status" },
        { { "Hermit.exe", "shared-story", "status", "--backend", "koboldcpp", "--request-json",
            R"({"sender":"client","senderbusy":false})" }, "/api/extra/multiplayer/status" },
        { { "Hermit.exe", "shared-story", "get", "--backend", "koboldcpp" }, "/api/extra/multiplayer/getstory" },
        { { "Hermit.exe", "shared-story", "set", "--backend", "koboldcpp", "--request-json",
            R"({"full_update":true,"sender":"client","data_format":"kcpp_lzma_b64","data":"eA=="})" },
            "/api/extra/multiplayer/setstory" },
        { { "Hermit.exe", "server-saves", "list", "--backend", "koboldcpp" }, "/api/extra/data/list" },
        { { "Hermit.exe", "server-saves", "load", "--backend", "koboldcpp", "--request-json", R"({"slot":"1"})" },
            "/api/extra/data/load" },
        { { "Hermit.exe", "server-saves", "save", "--backend", "koboldcpp", "--request-json",
            R"({"slot":"1","format":"kcpp_lzma_b64","title":"Story","data":"eA=="})" },
            "/api/extra/data/save" }
    };
    for (const auto& [arguments, expected_path] : operations)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageKcServerFeature);
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
        EXPECT_EQ(cfg.backend_connection.port, "5001");
        EXPECT_EQ(cfg.llm.api_method, "POST");
        EXPECT_EQ(cfg.llm.api_path, expected_path);
        EXPECT_EQ(cfg.llm.api_content_type, "application/json");
    }
    CommandLineArgs missing_body{ "Hermit.exe", "server-saves", "save", "--backend", "koboldcpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_body.argc(), missing_body.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs wrong_backend{ "Hermit.exe", "server-saves", "list", "--backend", "ollama" };
    hermit::Config wrong_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend.argc(), wrong_backend.argv(), wrong_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_backend_api_websocket_handshake)
{
    CommandLineArgs args{ "Hermit.exe", "backend-api", "handshake", "--backend", "koboldcpp", "--http-path", "/ws" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kLlmApiWebSocketHandshake);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_method, "GET");
    EXPECT_EQ(cfg.llm.api_path, "/ws");

    CommandLineArgs post{ "Hermit.exe", "backend-api", "handshake", "--backend", "koboldcpp", "--http-method", "POST" };
    hermit::Config post_cfg;
    EXPECT_EQ(hermit::command_line::Parse(post.argc(), post.argv(), post_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body{ "Hermit.exe", "backend-api", "handshake", "--backend", "koboldcpp", "--request-json", "{}" };
    hermit::Config body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body.argc(), body.argv(), body_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_backend_api_websocket_messages)
{
    CommandLineArgs default_receive{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm", "--http-path", "/v1/realtime" };
    hermit::Config default_receive_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_receive.argc(), default_receive.argv(), default_receive_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(default_receive_cfg.llm.api_websocket_receive_count, 1);

    CommandLineArgs args{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm", "--http-path", "/v1/realtime",
        "--websocket-receive-count", "3", "--websocket-send", R"({"type":"session.update","model":"asr"})",
        R"({"type":"input_audio_buffer.commit","final":true})", "--websocket-send-binary-file", "audio.pcm" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kLlmApiWebSocket);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.api_websocket_receive_count, 3);
    ASSERT_EQ(cfg.llm.api_websocket_messages.size(), 2U);
    ASSERT_EQ(cfg.llm.api_websocket_binary_files.size(), 1U);
    EXPECT_EQ(cfg.llm.api_websocket_binary_files.front(), "audio.pcm");

    {
        hermit::Config ini_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "backend-api", "websocket", "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "websocket-send={\"type\":\"session.update\"}\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
        boost::program_options::notify(values);
        ASSERT_EQ(ini_cfg.llm.api_websocket_messages.size(), 1U);
        EXPECT_EQ(nlohmann::json::parse(ini_cfg.llm.api_websocket_messages.front()).at("type"), "session.update");
    }

    {
        hermit::Config binary_ini_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(binary_ini_cfg, "backend-api", "websocket", "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "websocket-send-binary-file=inputs/audio.bin\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
        boost::program_options::notify(values);
        EXPECT_EQ(binary_ini_cfg.llm.api_websocket_binary_files, (std::vector<std::string>{ "inputs/audio.bin" }));
    }

    {
        hermit::Config receive_ini_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(receive_ini_cfg, "backend-api", "websocket", "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "websocket-receive-count=4\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
        boost::program_options::notify(values);
        EXPECT_EQ(receive_ini_cfg.llm.api_websocket_receive_count, 4);
    }

    for (const std::string& count : { "0", "-1", "2147483648" })
    {
        CommandLineArgs no_receive{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm",
            "--websocket-receive-count", count };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(no_receive.argc(), no_receive.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << count;
    }

    CommandLineArgs body{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm", "--request-json", "{}" };
    hermit::Config body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body.argc(), body.argv(), body_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}


