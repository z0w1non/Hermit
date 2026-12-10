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

TEST(ParseCommandLine, configures_stable_diffusion_api_actions)
{
    for (const std::string& action : std::vector<std::string>{ "progress", "interrupt", "skip", "interrogate", "extra-single-image", "extra-batch-images", "png-info", "options", "options-set", "create-embedding", "create-hypernetwork", "train-embedding", "train-hypernetwork", "memory", "scripts", "script-info", "extensions", "cmd-flags", "samplers", "schedulers", "upscalers", "latent-upscale-modes", "stable-diffusion-webui-models", "stable-diffusion-webui-vae", "hypernetworks", "face-restorers", "realesrgan-models", "prompt-styles", "embeddings", "refresh-embeddings", "refresh-checkpoints", "refresh-vae", "unload-checkpoint", "reload-checkpoint", "server-kill", "server-restart", "server-stop" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "stable-diffusion-api", action,
            "--http-headers", R"({"X-Trace":"trace-1"})" };
        if (action == "interrogate")
        {
            arguments.emplace_back("--stable-diffusion-api-options");
            arguments.emplace_back(R"({"image":"aW1hZ2U=","model":"clip"})");
        }
        else if (action == "extra-single-image" || action == "png-info")
        {
            arguments.emplace_back("--stable-diffusion-api-options");
            arguments.emplace_back(R"({"image":"aW1hZ2U="})");
        }
        else if (action == "extra-batch-images")
        {
            arguments.emplace_back("--stable-diffusion-api-options");
            arguments.emplace_back(R"({"imageList":[{"name":"input.png","data":"aW1hZ2U="}]})");
        }
        else if (action == "options-set")
        {
            arguments.emplace_back("--stable-diffusion-api-options");
            arguments.emplace_back(R"({"samples_save":false})");
        }
        else if (action == "create-embedding" || action == "create-hypernetwork" || action == "train-embedding" || action == "train-hypernetwork")
        {
            arguments.emplace_back("--stable-diffusion-api-options");
            arguments.emplace_back(R"({"opaque":"pass-through"})");
        }
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi) << action;
        EXPECT_EQ(cfg.stable_diffusion.api_action, action) << action;
        EXPECT_EQ(cfg.http_headers, R"({"X-Trace":"trace-1"})") << action;
    }
    CommandLineArgs missing_options{ "Hermit.exe", "stable-diffusion-api", "interrogate" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_request)
{
    for (const std::string method : {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"})
    {
        CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-method", method, "--stable-diffusion-api-path", "/extension/custom", "--stable-diffusion-api-options", R"({"value":1})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestSdApi);
        EXPECT_EQ(cfg.stable_diffusion.api_method, method);
        EXPECT_EQ(cfg.stable_diffusion.api_path, "/extension/custom");
    }
    CommandLineArgs invalid_method{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-method", "TRACE" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method.argc(), invalid_method.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs routes{ "Hermit.exe", "stable-diffusion-api", "routes", "--http-headers", R"({"X-Trace":"trace-1"})" };
    hermit::Config routes_cfg;
    EXPECT_EQ(hermit::command_line::Parse(routes.argc(), routes.argv(), routes_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(routes_cfg.stable_diffusion.api_action, "routes");
    EXPECT_EQ(routes_cfg.http_headers, R"({"X-Trace":"trace-1"})");
    CommandLineArgs invalid_server_action{ "Hermit.exe", "server", "request" };
    hermit::Config server_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_server_action.argc(), invalid_server_action.argv(), server_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs obsolete_sd_headers{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-headers", R"({})" };
    hermit::Config obsolete_sd_cfg;
    EXPECT_EQ(hermit::command_line::Parse(obsolete_sd_headers.argc(), obsolete_sd_headers.argv(), obsolete_sd_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs obsolete_comfy_headers{ "Hermit.exe", "comfyui", "request", "--comfyui-api-headers", R"({})" };
    hermit::Config obsolete_comfy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(obsolete_comfy_headers.argc(), obsolete_comfy_headers.argv(), obsolete_comfy_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs multipart{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-method", "POST", "--stable-diffusion-api-path", "/upload", "--stable-diffusion-api-body-file", "payload.bin", "--stable-diffusion-api-content-type", "multipart/form-data; boundary=test", "--http-headers", R"({"X-Trace":"trace-1"})" };
    hermit::Config multipart_cfg;
    EXPECT_EQ(hermit::command_line::Parse(multipart.argc(), multipart.argv(), multipart_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(multipart_cfg.stable_diffusion.api_body_file, "payload.bin");
    EXPECT_EQ(multipart_cfg.stable_diffusion.api_content_type, "multipart/form-data; boundary=test");
    EXPECT_EQ(multipart_cfg.http_headers, R"({"X-Trace":"trace-1"})");
    CommandLineArgs conflicting_body{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-body-file", "payload.bin", "--stable-diffusion-api-options", "{}" };
    hermit::Config conflicting_cfg;
    EXPECT_EQ(hermit::command_line::Parse(conflicting_body.argc(), conflicting_body.argv(), conflicting_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_stream)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "stream", "--stable-diffusion-api-method", "POST", "--stable-diffusion-api-path", "/events", "--stable-diffusion-api-options", R"({"stream":true})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kStreamSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_method, "POST");
    EXPECT_EQ(cfg.stable_diffusion.api_path, "/events");
    EXPECT_EQ(cfg.stable_diffusion.api_options, R"({"stream":true})");
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_websocket)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "websocket", "--stable-diffusion-api-path", "/queue/join",
        "--stable-diffusion-api-websocket-send", R"({"fn_index":0})", "--stable-diffusion-api-websocket-send-binary-file", "frame.bin",
        "--stable-diffusion-api-websocket-receive-count", "2" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kWebsocketSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_path, "/queue/join");
    EXPECT_EQ(cfg.stable_diffusion.api_websocket_messages, (std::vector<std::string>{ R"({"fn_index":0})" }));
    EXPECT_EQ(cfg.stable_diffusion.api_websocket_binary_files, (std::vector<std::string>{ "frame.bin" }));
    EXPECT_EQ(cfg.stable_diffusion.api_websocket_receive_count, 2);
    CommandLineArgs missing_count{ "Hermit.exe", "stable-diffusion-api", "websocket", "--stable-diffusion-api-path", "/queue/join" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_count.argc(), missing_count.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs abbreviated_option{ "Hermit.exe", "stable-diffusion-api", "websocket", "--stable-diffusion-api-ws-receive-count", "2" };
    hermit::Config abbreviated_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abbreviated_option.argc(), abbreviated_option.argv(), abbreviated_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_call)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-api-gradio-function-index", "3",
        "--stable-diffusion-api-options", R"(["prompt",42])", "--stable-diffusion-api-gradio-session-hash", "shared-session",
        "--stable-diffusion-api-gradio-path-prefix", "/webui", "--stable-diffusion-api-gradio-files", R"({"1":"reference.png"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGradioSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_fn_index, 3);
    EXPECT_EQ(cfg.stable_diffusion.api_options, R"(["prompt",42])");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_session_hash, "shared-session");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_path_prefix, "/webui");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_files, R"({"1":"reference.png"})");

CommandLineArgs named_endpoint{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-api-gradio-api-name", "/predict",
        "--stable-diffusion-api-options", R"(["prompt",42])" };
    hermit::Config named_cfg;
    EXPECT_EQ(hermit::command_line::Parse(named_endpoint.argc(), named_endpoint.argv(), named_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(named_cfg.stable_diffusion.api_gradio_fn_index, -1);
    EXPECT_EQ(named_cfg.stable_diffusion.api_gradio_api_name, "/predict");

    CommandLineArgs conflicting_selectors{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-api-gradio-function-index", "0",
        "--stable-diffusion-api-gradio-api-name", "/predict", "--stable-diffusion-api-options", R"(["prompt"])" };
    hermit::Config conflicting_cfg;
    EXPECT_EQ(hermit::command_line::Parse(conflicting_selectors.argc(), conflicting_selectors.argv(), conflicting_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_inputs{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-api-gradio-function-index", "0", "--stable-diffusion-api-options", "{}" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_inputs.argc(), invalid_inputs.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_info)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-info", "--stable-diffusion-api-options", R"({"serialize":false})",
        "--stable-diffusion-api-gradio-path-prefix", "/webui/" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_action, "gradio-info");
    EXPECT_EQ(cfg.stable_diffusion.api_options, R"({"serialize":false})");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_path_prefix, "/webui/");

    CommandLineArgs invalid_options{ "Hermit.exe", "stable-diffusion-api", "gradio-info", "--stable-diffusion-api-options", R"({"serialize":"false"})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs cookie_headers{ "Hermit.exe", "stable-diffusion-api", "gradio-info", "--http-headers",
        R"({"Cookie":"access-token-unsecure=test-cookie"})" };
    hermit::Config cookie_cfg;
    EXPECT_EQ(hermit::command_line::Parse(cookie_headers.argc(), cookie_headers.argv(), cookie_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cookie_cfg.http_headers, R"({"Cookie":"access-token-unsecure=test-cookie"})");
}

TEST(ParseCommandLine, configures_modern_stable_diffusion_gradio_call)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-call", "--stable-diffusion-api-gradio-api-name", "predict",
        "--stable-diffusion-api-options", R"(["hello",7])", "--stable-diffusion-api-gradio-files", R"({"1":"input.wav"})",
        "--stable-diffusion-api-gradio-session-hash", "shared-session",
        "--stable-diffusion-api-gradio-path-prefix", "/mounted", "--stable-diffusion-api-gradio-output-dir", "saved" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGradioSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_action, "gradio-call");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_api_name, "predict");
    EXPECT_EQ(cfg.stable_diffusion.api_options, R"(["hello",7])");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_files, R"({"1":"input.wav"})");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_output_dir, "saved");

    CommandLineArgs no_api_name{ "Hermit.exe", "stable-diffusion-api", "gradio-call", "--stable-diffusion-api-options", "[]" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(no_api_name.argc(), no_api_name.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs legacy_selector{ "Hermit.exe", "stable-diffusion-api", "gradio-call", "--stable-diffusion-api-gradio-api-name", "predict",
        "--stable-diffusion-api-gradio-function-index", "0", "--stable-diffusion-api-options", "[]" };
    hermit::Config legacy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(legacy_selector.argc(), legacy_selector.argv(), legacy_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_queue_status)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-queue-status", "--stable-diffusion-api-gradio-path-prefix", "/webui/" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_action, "gradio-queue-status");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_path_prefix, "/webui/");

    CommandLineArgs invalid_options{ "Hermit.exe", "stable-diffusion-api", "gradio-queue-status", "--stable-diffusion-api-options", R"({})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs authenticated_status{ "Hermit.exe", "stable-diffusion-api", "gradio-queue-status", "--http-headers",
        R"({"Cookie":"access-token-unsecure=test-cookie"})" };
    hermit::Config authenticated_cfg;
    EXPECT_EQ(hermit::command_line::Parse(authenticated_status.argc(), authenticated_status.argv(), authenticated_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(authenticated_cfg.http_headers, R"({"Cookie":"access-token-unsecure=test-cookie"})");
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_startup_events)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-startup-events", "--stable-diffusion-api-gradio-path-prefix", "/webui/",
        "--http-headers", R"({"Cookie":"access-token-unsecure=test-cookie"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_action, "gradio-startup-events");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_path_prefix, "/webui/");
    EXPECT_EQ(cfg.http_headers, R"({"Cookie":"access-token-unsecure=test-cookie"})");

    CommandLineArgs invalid_options{ "Hermit.exe", "stable-diffusion-api", "gradio-startup-events", "--stable-diffusion-api-options", "{}" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_reset)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-reset", "--stable-diffusion-api-options",
        R"({"session_hash":"shared-session","fn_index":3})", "--stable-diffusion-api-gradio-path-prefix", "/webui" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_action, "gradio-reset");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_path_prefix, "/webui");

    CommandLineArgs invalid_options{ "Hermit.exe", "stable-diffusion-api", "gradio-reset", "--stable-diffusion-api-options",
        R"({"session_hash":"shared-session","fn_index":-1})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_method{ "Hermit.exe", "stable-diffusion-api", "gradio-reset", "--stable-diffusion-api-method", "PUT",
        "--stable-diffusion-api-options", R"({"session_hash":"shared-session","fn_index":3})" };
    hermit::Config invalid_method_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method.argc(), invalid_method.argv(), invalid_method_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_response_header_output)
{
    CommandLineArgs request{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-path", "/login",
        "--stable-diffusion-api-show-response-headers" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(request.argc(), request.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.stable_diffusion.api_show_response_headers);

    CommandLineArgs invalid_action{ "Hermit.exe", "stable-diffusion-api", "gradio-info", "--stable-diffusion-api-show-response-headers" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_action.argc(), invalid_action.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}


