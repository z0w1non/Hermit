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

TEST(ParseCommandLine, configures_lmstudio_model_management_commands)
{
    for (const std::string& action : std::vector<std::string>{ "load", "unload", "download", "download-status" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "lm-studio", "--model-action-json", "{}",
            "--http-headers", R"({"X-Proxy-Token":"lm-studio"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageLmStudioModel) << action;
        EXPECT_EQ(cfg.llm.model_action, action) << action;
        EXPECT_EQ(cfg.backend_connection.port, "1234") << action;
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"lm-studio"})") << action;
    }
    CommandLineArgs override_args{ "Hermit.exe", "models", "load", "--backend", "lm-studio", "--backend-port", "4321",
        "--model-action-json", R"({"model":"catalog/model"})" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.backend_connection.port, "4321");
}

TEST(ParseCommandLine, configures_llama_cpp_router_model_management)
{
    for (const std::string& action : std::vector<std::string>{ "load", "unload" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "llama-cpp", "--model", "catalog/model",
            "--http-headers", R"({"X-Proxy-Token":"llama"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageLlamaCppModel);
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.backend_connection.port, "9931");
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"llama"})");
    }
}

TEST(ParseCommandLine, configures_llama_cpp_router_model_download_and_delete)
{
    CommandLineArgs download_args{ "Hermit.exe", "models", "download", "--backend", "llama-cpp",
        "--model-action-json", R"({"model":"ggml-org/model:Q4_K_M","sidecars":["mmproj"]})",
        "--http-headers", R"({"X-Proxy-Token":"llama"})" };
    hermit::Config download_cfg;
    EXPECT_EQ(hermit::command_line::Parse(download_args.argc(), download_args.argv(), download_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(download_cfg.command_mode, hermit::CommandMode::kDownloadLlamaCppModel);
    EXPECT_EQ(download_cfg.backend_connection.port, "9931");
    EXPECT_EQ(download_cfg.http_headers, R"({"X-Proxy-Token":"llama"})");

    CommandLineArgs delete_args{ "Hermit.exe", "models", "delete", "--backend", "llama-cpp", "--model", "catalog/model",
        "--model-action-json", R"({"sidecar":"mmproj"})", "--http-headers", R"({"X-Proxy-Token":"llama"})" };
    hermit::Config delete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(delete_args.argc(), delete_args.argv(), delete_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(delete_cfg.command_mode, hermit::CommandMode::kDeleteLlamaCppModel);
    EXPECT_EQ(delete_cfg.llm.model_action_options, R"({"sidecar":"mmproj"})");
    EXPECT_EQ(delete_cfg.http_headers, R"({"X-Proxy-Token":"llama"})");

    CommandLineArgs unsupported_args{ "Hermit.exe", "models", "load", "--backend", "llama-cpp", "--model", "catalog/model",
        "--model-action-json", R"({"sidecar":"mmproj"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_slot_status)
{
    CommandLineArgs args{ "Hermit.exe", "server", "slots", "--backend", "llama-cpp", "--http-headers", R"({"X-Proxy":"llama"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetLlamaCppSlots);
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_FALSE(cfg.llama_cpp.fail_on_no_slot);
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"llama"})");

    CommandLineArgs strict_args{ "Hermit.exe", "server", "slots", "--backend", "llama-cpp", "--llama-cpp-fail-on-no-slot" };
    hermit::Config strict_cfg;
    EXPECT_EQ(hermit::command_line::Parse(strict_args.argc(), strict_args.argv(), strict_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(strict_cfg.llama_cpp.fail_on_no_slot);

    hermit::Config ini_cfg;
    const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "server", "slots", "llama-cpp") };
    boost::program_options::variables_map ini_values;
    std::istringstream ini_stream{ "llama-cpp-fail-on-no-slot=true\n" };
    hermit::command_line::ParseConfigStream(ini_options, ini_stream, ini_values);
    boost::program_options::notify(ini_values);
    EXPECT_TRUE(ini_cfg.llama_cpp.fail_on_no_slot);

    CommandLineArgs unrelated_args{ "Hermit.exe", "models", "list", "--backend", "llama-cpp", "--llama-cpp-fail-on-no-slot" };
    hermit::Config unrelated_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unrelated_args.argc(), unrelated_args.argv(), unrelated_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_slot_cache_actions)
{
    for (const std::string& action : { "save", "restore", "erase" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "slot-cache", action, "--backend", "llama-cpp", "--llama-cpp-slot-id", "3",
            "--http-headers", R"({"X-Proxy":"llama"})" };
        if (action != "erase") arguments.insert(arguments.end(), { "--llama-cpp-slot-cache-file", "prompt-cache.bin" });
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageLlamaCppSlot);
        EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.llama_cpp.slot_id, 3);
        EXPECT_EQ(cfg.llama_cpp.slot_cache_file, action == "erase" ? "" : "prompt-cache.bin");
        EXPECT_EQ(cfg.backend_connection.port, "9931");
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"llama"})");
    }

    for (const std::string& action : { "save", "restore" })
    {
        hermit::Config ini_cfg;
        const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "slot-cache", action, "llama-cpp") };
        boost::program_options::variables_map ini_values;
        std::istringstream ini_stream{ "llama-cpp-slot-cache-file=prompt-cache.bin\n" };
        hermit::command_line::ParseConfigStream(ini_options, ini_stream, ini_values);
        boost::program_options::notify(ini_values);
        EXPECT_EQ(ini_cfg.llama_cpp.slot_cache_file, "prompt-cache.bin") << action;
    }

    {
        hermit::Config ini_cfg;
        const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "slot-cache", "erase", "llama-cpp") };
        boost::program_options::variables_map ini_values;
        std::istringstream ini_stream{ "llama-cpp-slot-cache-file=prompt-cache.bin\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(ini_options, ini_stream, ini_values), boost::program_options::unknown_option);
    }

    CommandLineArgs zero_id{ "Hermit.exe", "slot-cache", "erase", "--backend", "llama-cpp", "--llama-cpp-slot-id", "0" };
    hermit::Config zero_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(zero_id.argc(), zero_id.argv(), zero_id_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(zero_id_cfg.llama_cpp.slot_id, 0);

    hermit::Config ini_cfg;
    const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "slot-cache", "erase", "llama-cpp") };
    boost::program_options::variables_map ini_values;
    std::istringstream ini_stream{ "llama-cpp-slot-id=0\n" };
    hermit::command_line::ParseConfigStream(ini_options, ini_stream, ini_values);
    boost::program_options::notify(ini_values);
    EXPECT_EQ(ini_cfg.llama_cpp.slot_id, 0);

    CommandLineArgs missing_id{ "Hermit.exe", "slot-cache", "erase", "--backend", "llama-cpp" };
    hermit::Config missing_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_id.argc(), missing_id.argv(), missing_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs negative_id{ "Hermit.exe", "slot-cache", "erase", "--backend", "llama-cpp", "--llama-cpp-slot-id", "-1" };
    hermit::Config negative_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(negative_id.argc(), negative_id.argv(), negative_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_file{ "Hermit.exe", "slot-cache", "save", "--backend", "llama-cpp", "--llama-cpp-slot-id", "0" };
    hermit::Config missing_file_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_file.argc(), missing_file.argv(), missing_file_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs empty_file{ "Hermit.exe", "slot-cache", "restore", "--backend", "llama-cpp", "--llama-cpp-slot-id", "0",
        "--llama-cpp-slot-cache-file", "" };
    hermit::Config empty_file_cfg;
    EXPECT_EQ(hermit::command_line::Parse(empty_file.argc(), empty_file.argv(), empty_file_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs erase_file{ "Hermit.exe", "slot-cache", "erase", "--backend", "llama-cpp", "--llama-cpp-slot-id", "0",
        "--llama-cpp-slot-cache-file", "prompt-cache.bin" };
    hermit::Config erase_file_cfg;
    EXPECT_EQ(hermit::command_line::Parse(erase_file.argc(), erase_file.argv(), erase_file_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "slot-cache", "erase", "--backend", "ollama", "--llama-cpp-slot-id", "0" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_metrics)
{
    CommandLineArgs args{ "Hermit.exe", "server", "metrics", "--backend", "llama-cpp", "--model", "catalog/model",
        "--http-headers", R"({"X-Proxy":"llama"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetLlamaCppMetrics);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.model, "catalog/model");
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"llama"})");

    CommandLineArgs unsupported{ "Hermit.exe", "server", "metrics", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_properties)
{
    CommandLineArgs args{ "Hermit.exe", "server", "properties", "--backend", "llama-cpp", "--model", "catalog/model",
        "--http-headers", R"({"X-Proxy":"llama"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetLlamaCppProperties);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.model, "catalog/model");
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"llama"})");

    CommandLineArgs unsupported_args{ "Hermit.exe", "server", "properties", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_server_properties)
{
    CommandLineArgs args{ "Hermit.exe", "server", "properties", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Proxy-Token":"properties-token"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetKcProperties);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"properties-token"})");

    CommandLineArgs api_key_args{ "Hermit.exe", "server", "properties", "--backend", "koboldcpp", "--api-key", "secret" };
    hermit::Config api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(api_key_args.argc(), api_key_args.argv(), api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body_args{ "Hermit.exe", "server", "properties", "--backend", "koboldcpp", "--request-json", "{}" };
    hermit::Config body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body_args.argc(), body_args.argv(), body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_apply_template)
{
    CommandLineArgs args{ "Hermit.exe", "apply-template", "create", "--backend", "llama-cpp",
        "--request-json", R"({"messages":[{"role":"user","content":"hello"}]})", "--http-headers", R"({"X-Proxy":"llama"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppApplyTemplate);
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"llama"})");
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.backend_connection.port, "9931");

    CommandLineArgs missing_options{ "Hermit.exe", "apply-template", "create", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "apply-template", "create", "--backend", "ollama", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_internal_operations)
{
    const std::vector<std::pair<std::vector<std::string>, hermit::CommandMode>> cases{
        {{ "Hermit.exe", "generation", "stop", "--backend", "text-generation-webui" }, hermit::CommandMode::kStopTgGeneration},
        {{ "Hermit.exe", "logits", "get", "--backend", "text-generation-webui", "--request-json", R"({"prompt":"hello"})" }, hermit::CommandMode::kGetTgLogits},
        {{ "Hermit.exe", "chat-prompt", "create", "--backend", "text-generation-webui", "--request-json", R"({"messages":[{"role":"user","content":"hello"}]})" }, hermit::CommandMode::kCreateTgChatPrompt}
    };
    for (const auto& [arguments, mode] : cases)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, mode);
        EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
        EXPECT_EQ(cfg.backend_connection.port, "5000");
    }
    for (const std::vector<std::string> arguments : {
        std::vector<std::string>{ "Hermit.exe", "logits", "get", "--backend", "text-generation-webui" },
        std::vector<std::string>{ "Hermit.exe", "chat-prompt", "create", "--backend", "text-generation-webui" } })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };
        EXPECT_EQ(result, hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, configures_tg_model_info)
{
    CommandLineArgs args{ "Hermit.exe", "models", "info", "--backend", "text-generation-webui" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetTgModelInfo);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    CommandLineArgs unsupported{ "Hermit.exe", "models", "info", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs misplaced_admin_key{ "Hermit.exe", "models", "info", "--backend", "text-generation-webui",
        "--text-generation-webui-admin-key", "admin-token" };
    hermit::Config misplaced_admin_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(misplaced_admin_key.argc(), misplaced_admin_key.argv(), misplaced_admin_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_model_and_runtime_info)
{
    const std::vector<std::string> actions{
        "info", "model", "max-length", "max-context-length", "soft-prompt", "soft-prompts-list",
        "version", "true-max-context-length", "performance", "preloadstory"
    };
    for (const std::string& action : actions)
    {
        const std::vector<std::string> arguments{ "Hermit.exe", "models", action, "--backend", "koboldcpp",
            "--http-headers", R"({"X-Proxy-Token":"model-info"})" };
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetKcInfo) << action;
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
        EXPECT_EQ(cfg.backend_connection.port, "5001");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"model-info"})");
    }

    CommandLineArgs show_args{ "Hermit.exe", "models", "show", "--backend", "koboldcpp", "--model", "model-name",
        "--http-headers", R"({"X-Proxy-Token":"model-info"})" };
    hermit::Config show_cfg;
    EXPECT_EQ(hermit::command_line::Parse(show_args.argc(), show_args.argv(), show_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(show_cfg.command_mode, hermit::CommandMode::kShowModel);
    EXPECT_EQ(show_cfg.http_headers, R"({"X-Proxy-Token":"model-info"})");
}

TEST(ParseCommandLine, configures_koboldcpp_stream_check_and_abort)
{
    const std::vector<std::string> stream_args{ "Hermit.exe", "generation", "stream", "--backend", "koboldcpp",
        "--request-json", R"({"prompt":"hello","genkey":"request-1"})" };
    CommandLineArgs stream{ stream_args };
    hermit::Config stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream.argc(), stream.argv(), stream_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_cfg.command_mode, hermit::CommandMode::kStreamKcGeneration);
    EXPECT_EQ(stream_cfg.backend_connection.port, "5001");

    CommandLineArgs typed_option_args{ "Hermit.exe", "generation", "stream", "--backend", "koboldcpp",
        "--request-json", R"({"prompt":"hello"})", "--temperature", "0.25" };
    hermit::Config typed_option_cfg;
    EXPECT_EQ(hermit::command_line::Parse(typed_option_args.argc(), typed_option_args.argv(), typed_option_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    for (const std::string action : { "check", "abort", "logprobs" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generation", action, "--backend", "koboldcpp" };
        arguments.emplace_back("--request-json");
        arguments.emplace_back(R"({"genkey":"request-1"})");
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, action == "check" ? hermit::CommandMode::kCheckKcGeneration
            : action == "abort" ? hermit::CommandMode::kAbortKcGeneration : hermit::CommandMode::kGetKcLogprobs);
        EXPECT_EQ(cfg.backend_connection.port, "5001");
    }

    CommandLineArgs abort_without_body{ "Hermit.exe", "generation", "abort", "--backend", "koboldcpp" };
    hermit::Config abort_without_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_without_body.argc(), abort_without_body.argv(), abort_without_body_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_without_body_cfg.command_mode, hermit::CommandMode::kAbortKcGeneration);
    CommandLineArgs abort_empty_object{ "Hermit.exe", "generation", "abort", "--backend", "koboldcpp", "--request-json", "{}" };
    hermit::Config abort_empty_object_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_empty_object.argc(), abort_empty_object.argv(), abort_empty_object_cfg),
        hermit::command_line::ParseResult::kSuccess);

    hermit::Config abort_ini_cfg;
    const auto abort_options{ hermit::command_line::MakeOptionsDescription(abort_ini_cfg, "generation", "abort", "koboldcpp") };
    boost::program_options::variables_map abort_ini_values;
    std::istringstream abort_ini{ R"(request-json={"genkey":"request-1"})" "\n" };
    hermit::command_line::ParseConfigStream(abort_options, abort_ini, abort_ini_values);
    boost::program_options::notify(abort_ini_values);
    EXPECT_EQ(abort_ini_cfg.llm.api_options, R"({"genkey":"request-1"})");

    for (const std::string action : { "check", "logprobs" })
    {
        for (const std::string& body : { R"({"other":"genkey"})", R"({"genkey":""})", R"("genkey")", "{" })
        {
            CommandLineArgs invalid{ "Hermit.exe", "generation", action, "--backend", "koboldcpp", "--request-json", body };
            hermit::Config invalid_cfg;
            EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << action << ' ' << body;
        }
    }

    for (const std::string& body : { R"({"other":"prompt"})", R"("prompt")", "{" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "generation", "stream", "--backend", "koboldcpp", "--request-json", body };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << body;
    }

    for (const std::string& body : { "[]", R"({"genkey":""})", R"({"genkey":null})", "{" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "generation", "abort", "--backend", "koboldcpp", "--request-json", body };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << body;
    }
}

TEST(ParseCommandLine, configures_koboldcpp_cached_image_result)
{
    const std::vector<std::string> arguments{ "Hermit.exe", "images", "cached-result", "--backend", "koboldcpp",
        "--request-json", R"({"genkey":"generation-42"})" };
    CommandLineArgs args{ arguments };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetKcImageResult);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_options, R"({"genkey":"generation-42"})");

    CommandLineArgs missing_options{ "Hermit.exe", "images", "cached-result", "--backend", "koboldcpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    for (const std::string& invalid_body : { R"({"other":"generation-42"})", R"({"genkey":""})",
             R"({"genkey":null})", R"({"genkey":"generation-42","extra":true})", R"("generation-42")", "{" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "images", "cached-result", "--backend", "koboldcpp",
            "--request-json", invalid_body };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << invalid_body;
    }
}

TEST(ParseCommandLine, configures_tg_model_load_and_unload)
{
    CommandLineArgs list_args{ "Hermit.exe", "models", "list", "--backend", "text-generation-webui",
        "--text-generation-webui-admin-key", "list-admin-token" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListModels);
    EXPECT_EQ(list_cfg.tg.admin_api_key, "list-admin-token");

    CommandLineArgs load_args{ "Hermit.exe", "models", "load", "--backend", "text-generation-webui", "--text-generation-webui-admin-key", "admin-token",
        "--model-action-json", R"({"model_name":"ExampleModel"})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageTgModel);
    EXPECT_EQ(load_cfg.llm.model_action, "load");
    EXPECT_EQ(load_cfg.backend_connection.port, "5000");
    EXPECT_EQ(load_cfg.tg.admin_api_key, "admin-token");

    CommandLineArgs unload_args{ "Hermit.exe", "models", "unload", "--backend", "text-generation-webui" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.command_mode, hermit::CommandMode::kManageTgModel);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");

    CommandLineArgs missing_load_options{ "Hermit.exe", "models", "load", "--backend", "text-generation-webui" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_load_options.argc(), missing_load_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_lora_list_load_and_unload)
{
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "text-generation-webui",
        "--text-generation-webui-admin-key", "list-admin-token" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListTgLoras);
    EXPECT_EQ(list_cfg.backend_connection.port, "5000");
    EXPECT_EQ(list_cfg.tg.admin_api_key, "list-admin-token");
    CommandLineArgs load_args{ "Hermit.exe", "loras", "load", "--backend", "text-generation-webui",
        "--model-action-json", R"({"lora_names":["style-a"]})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageTgLoras);
    EXPECT_EQ(load_cfg.llm.model_action, "load");
    CommandLineArgs unload_args{ "Hermit.exe", "loras", "unload", "--backend", "text-generation-webui" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");
}

TEST(ParseCommandLine, configures_vllm_lora_list_load_and_unload)
{
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "vllm", "--api-key", "api-token",
        "--http-headers", R"({"X-Proxy-Token":"lora-list"})" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListVllmLoras);
    EXPECT_EQ(list_cfg.backend_connection.port, "8000");
    EXPECT_EQ(list_cfg.http_headers, R"({"X-Proxy-Token":"lora-list"})");

    CommandLineArgs load_args{ "Hermit.exe", "loras", "load", "--backend", "vllm",
        "--model-action-json", R"({"lora_name":"sql-adapter","lora_path":"C:/models/sql","load_inplace":true})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageVllmLora);
    EXPECT_EQ(load_cfg.llm.model_action, "load");

    CommandLineArgs unload_args{ "Hermit.exe", "loras", "unload", "--backend", "vllm",
        "--model-action-json", R"({"lora_name":"sql-adapter"})" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.command_mode, hermit::CommandMode::kManageVllmLora);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");

    CommandLineArgs sagemaker_load_args{ "Hermit.exe", "loras", "sagemaker-load", "--backend", "vllm",
        "--model-action-json", R"({"lora_name":"sql-adapter","lora_path":"C:/models/sql"})" };
    hermit::Config sagemaker_load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sagemaker_load_args.argc(), sagemaker_load_args.argv(), sagemaker_load_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sagemaker_load_cfg.llm.model_action, "sagemaker-load");

    CommandLineArgs sagemaker_unload_args{ "Hermit.exe", "loras", "sagemaker-unload", "--backend", "vllm",
        "--model-action-json", R"({"lora_name":"sql-adapter"})" };
    hermit::Config sagemaker_unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sagemaker_unload_args.argc(), sagemaker_unload_args.argv(), sagemaker_unload_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sagemaker_unload_cfg.llm.model_action, "sagemaker-unload");

    CommandLineArgs missing_options{ "Hermit.exe", "loras", "load", "--backend", "vllm" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_lora_list_and_set)
{
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "llama-cpp", "--model", "catalog/model" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListLlamaCppLoras);
    EXPECT_EQ(list_cfg.backend_connection.port, "9931");
    EXPECT_EQ(list_cfg.llm.model, "catalog/model");

    CommandLineArgs list_headers_args{ "Hermit.exe", "loras", "list", "--backend", "llama-cpp",
        "--http-headers", R"({"X-Proxy-Token":"llama-lora-list"})" };
    hermit::Config list_headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_headers_args.argc(), list_headers_args.argv(), list_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_headers_cfg.http_headers, R"({"X-Proxy-Token":"llama-lora-list"})");

    CommandLineArgs set_args{ "Hermit.exe", "loras", "set", "--backend", "llama-cpp", "--request-json",
        R"([{"id":0,"scale":0.35}])" };
    hermit::Config set_cfg;
    EXPECT_EQ(hermit::command_line::Parse(set_args.argc(), set_args.argv(), set_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(set_cfg.command_mode, hermit::CommandMode::kSetLlamaCppLoras);
    EXPECT_EQ(set_cfg.llm.api_options, R"([{"id":0,"scale":0.35}])");

    CommandLineArgs set_headers_args{ "Hermit.exe", "loras", "set", "--backend", "llama-cpp", "--request-json",
        R"([{"id":0,"scale":0.35}])", "--http-headers", R"({"X-Proxy-Token":"llama-lora-set"})" };
    hermit::Config set_headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(set_headers_args.argc(), set_headers_args.argv(), set_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(set_headers_cfg.http_headers, R"({"X-Proxy-Token":"llama-lora-set"})");

    CommandLineArgs missing_options{ "Hermit.exe", "loras", "set", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs wrong_action{ "Hermit.exe", "loras", "load", "--backend", "llama-cpp" };
    hermit::Config wrong_action_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_action.argc(), wrong_action.argv(), wrong_action_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_image_lora_list)
{
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "koboldcpp" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListKcImageLoras);
    EXPECT_EQ(list_cfg.backend_connection.port, "5001");

    CommandLineArgs headers_args{ "Hermit.exe", "loras", "list", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Proxy-Token":"secret"})" };
    hermit::Config headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(headers_args.argc(), headers_args.argv(), headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(headers_cfg.http_headers, R"({"X-Proxy-Token":"secret"})");

    CommandLineArgs wrong_action{ "Hermit.exe", "loras", "load", "--backend", "koboldcpp", "--model-action-json", "{}" };
    hermit::Config wrong_action_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_action.argc(), wrong_action.argv(), wrong_action_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs irrelevant_model{ "Hermit.exe", "loras", "list", "--backend", "koboldcpp", "--model", "catalog/model" };
    hermit::Config irrelevant_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(irrelevant_model.argc(), irrelevant_model.argv(), irrelevant_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config list_ini_cfg;
    const auto list_ini_options{ hermit::command_line::MakeOptionsDescription(list_ini_cfg, "loras", "list", "llama-cpp") };
    boost::program_options::variables_map list_ini_values;
    std::istringstream list_ini{ "model=catalog/model\n" };
    hermit::command_line::ParseConfigStream(list_ini_options, list_ini, list_ini_values);
    boost::program_options::notify(list_ini_values);
    EXPECT_EQ(list_ini_cfg.llm.model, "catalog/model");

    hermit::Config kc_list_ini_cfg;
    const auto kc_list_ini_options{ hermit::command_line::MakeOptionsDescription(kc_list_ini_cfg, "loras", "list", "koboldcpp") };
    boost::program_options::variables_map kc_list_ini_values;
    std::istringstream kc_list_ini{ "model=catalog/model\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(kc_list_ini_options, kc_list_ini, kc_list_ini_values),
        boost::program_options::unknown_option);

    CommandLineArgs with_api_key{ "Hermit.exe", "loras", "list", "--backend", "koboldcpp", "--api-key", "unexpected" };
    hermit::Config with_api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(with_api_key.argc(), with_api_key.argv(), with_api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_model_list_for_unsupported_backends)
{
    CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", "stable-diffusion-webui" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}


