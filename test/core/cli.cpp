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
#include <string_view>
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
#include "cli/request_json_input_internal.hpp"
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

TEST(RequestJsonInput, validates_and_edits_without_exposing_values)
{
    hermit::Config cfg;
    cfg.llm.api_json_file = "-";
    cfg.llm.api_merge_patch = R"({"nested":{"removed":null,"added":2}})";
    cfg.llm.api_json_sets = { R"(/nested/items/0="changed")" };
    cfg.llm.api_json_inspect = "preview";
    std::istringstream input{ R"({"nested":{"removed":1,"items":["secret"]}})" };
    ASSERT_TRUE(hermit::command_line::detail::PrepareRequestJson(cfg, input));
    const auto document = nlohmann::json::parse(cfg.llm.api_options);
    EXPECT_FALSE(document["nested"].contains("removed"));
    EXPECT_EQ(document["nested"]["added"], 2);
    EXPECT_EQ(document["nested"]["items"][0], "changed");
    EXPECT_EQ(hermit::command_line::detail::InspectRequestJson(cfg).find("changed"), std::string::npos);
}

TEST(RequestJsonInput, preserves_question_and_criteria_order_when_editing)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"questions":{"z":{"type":"noul"},"a":{"type":"choice","criteria":{"zebra":null,"apple":null}}}})";
    cfg.llm.api_json_sets = { R"(/questions/a/instructions="Choose")" };
    std::istringstream input;
    ASSERT_TRUE(hermit::command_line::detail::PrepareRequestJson(cfg, input));
    const auto document = nlohmann::ordered_json::parse(cfg.llm.api_options);
    EXPECT_EQ(document.at("questions").begin().key(), "z");
    EXPECT_EQ(document.at("questions").at("a").at("criteria").begin().key(), "zebra");
}

TEST(RequestJsonInput, rejects_duplicate_keys_conflicts_and_invalid_pointers)
{
    for (const std::string& source : { R"({"a":1,"a":2})", R"({"a":{"b":1,"b":2}})",
        R"({"n":18446744073709551616})", "{broken" })
    {
        hermit::Config cfg;
        cfg.llm.api_options = source;
        std::istringstream input;
        EXPECT_FALSE(hermit::command_line::detail::PrepareRequestJson(cfg, input));
    }
    hermit::Config conflict;
    conflict.llm.api_options = "{}";
    conflict.llm.api_json_file = "-";
    std::istringstream input{ "{}" };
    EXPECT_FALSE(hermit::command_line::detail::PrepareRequestJson(conflict, input));
    hermit::Config pointer;
    pointer.llm.api_options = "{}";
    pointer.llm.api_json_sets = { "/missing/child=1" };
    EXPECT_FALSE(hermit::command_line::detail::PrepareRequestJson(pointer, input));
}

TEST(RequestJsonInput, applies_patch_before_ordered_pointer_edits)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"a/b":{"~key":[1,2]},"removed":true,"keep":9})";
    cfg.llm.api_merge_patch = R"({"a/b":{"~key":[3,4]},"removed":null,"added":{"value":1}})";
    cfg.llm.api_json_sets = { R"(/a~1b/~0key/0=5)", R"(/added/value=null)", R"(/a~1b/~0key/0=6)" };
    std::istringstream input;
    ASSERT_TRUE(hermit::command_line::detail::PrepareRequestJson(cfg, input));
    const auto result = nlohmann::json::parse(cfg.llm.api_options);
    EXPECT_EQ(result.at("a/b").at("~key"), (nlohmann::json::array({ 6, 4 })));
    EXPECT_FALSE(result.contains("removed"));
    EXPECT_EQ(result.at("keep"), 9);
    EXPECT_TRUE(result.at("added").at("value").is_null());
}

TEST(RequestJsonInput, rejects_invalid_edits_without_committing_partial_changes)
{
    const std::string source{ R"({"items":[1],"object":{}})" };
    for (const std::string& invalid : { "items/0=2", "/items/-=2", "/items/01=2", "/items/1=2",
        "/object/~2=2", "/missing/value=2", "/items/0=", "=2", R"(/object/x={"k":1,"k":2})" })
    {
        hermit::Config cfg;
        cfg.llm.api_options = source;
        cfg.llm.api_merge_patch = R"({"added":true})";
        cfg.llm.api_json_sets = { "/object/ok=1", invalid };
        std::istringstream input;
        EXPECT_FALSE(hermit::command_line::detail::PrepareRequestJson(cfg, input)) << invalid;
        EXPECT_EQ(cfg.llm.api_options, source);
    }
}

TEST(RequestJsonInput, configures_json_options_on_supported_operations)
{
    hermit::Config cfg;
    auto options = hermit::command_line::MakeOptionsDescription(cfg, "backend-api", "request", "ollama");
    EXPECT_NE(options.find_nothrow("request-json-file", false), nullptr);
    std::istringstream input{ "{}" };
    EXPECT_TRUE(hermit::command_line::detail::PrepareRequestJson(cfg, input));
    // Parsing stdin is covered by the injected stream test above.
    CommandLineArgs file_args{ "hermit", "backend-api", "request", "--backend", "ollama", "--http-path", "/test",
        "--request-json", "{}", "--request-merge-patch", "{}", "--request-set", "/key=1",
        "--request-inspect", "preview", "--config", "" };
    EXPECT_EQ(hermit::command_line::Parse(file_args.argc(), file_args.argv(), cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(nlohmann::json::parse(cfg.llm.api_options)["key"], 1);
    EXPECT_EQ(cfg.llm.api_json_inspect, "preview");
    CommandLineArgs invalid_scope{ "hermit", "models", "list", "--backend", "ollama",
        "--request-json-file", "input.json", "--config", "" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_scope.argc(), invalid_scope.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(RequestJsonInput, records_only_option_origins_for_inspection)
{
    CommandLineArgs args{ "hermit", "embeddings", "create", "--backend", "ollama", "--model", "private-model",
        "--prompt", "private-prompt", "--request-inspect", "wire", "--config", "" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_NE(std::find(cfg.explicit_option_origins.begin(), cfg.explicit_option_origins.end(),
        std::pair<std::string, std::string>{ "model", "cli" }), cfg.explicit_option_origins.end());
    for (const auto& [name, source] : cfg.explicit_option_origins)
    {
        EXPECT_EQ(source, "cli");
        EXPECT_NE(name, "private-model");
        EXPECT_NE(name, "private-prompt");
    }
}

TEST(RequestJsonInput, reports_generation_input_sources_without_values)
{
    for (const auto& [arguments, kind, origin] : std::vector<std::tuple<std::vector<std::string>, std::string, std::string>>{
        { { "hermit", "generate", "--backend", "ollama", "--request-inspect", "sources", "--config", "" }, "file", "default" },
        { { "hermit", "generate", "--backend", "ollama", "--prompt-file", "private-file", "--request-inspect", "sources", "--config", "" }, "file", "cli" },
        { { "hermit", "generate", "--backend", "ollama", "--prompt", "private-prompt", "--request-inspect", "sources", "--config", "" }, "inline", "cli" } })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        const auto report = hermit::command_line::detail::InspectGenerationSources(cfg);
        const auto source = nlohmann::json::parse(report).at("input_sources").at("prompt");
        EXPECT_EQ(source.at("kind"), kind);
        EXPECT_EQ(source.at("origin"), origin);
        EXPECT_EQ(report.find("private-"), std::string::npos);
    }
}

TEST(RequestJsonInput, reports_ini_and_cli_precedence_without_values)
{
    const hermit::test::ScopedTempDirectory directory;
    const auto path{ directory.path() / "config.ini" };
    {
        std::ofstream file{ path };
        file << "backend=ollama\nprompt-file=private-file\ntemperature=0.3\ntop-p=0.7\n";
    }
    CommandLineArgs args{ "hermit", "generate", "--config", path.string(), "--prompt-file", "private-override",
        "--temperature", "0.8", "--request-inspect", "sources" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    const auto report = hermit::command_line::detail::InspectGenerationSources(cfg);
    const auto data = nlohmann::json::parse(report);
    EXPECT_EQ(data.at("input_sources").at("prompt").at("origin"), "cli");
    EXPECT_EQ(data.at("common_option_sources").at("temperature"), "cli");
    EXPECT_EQ(data.at("common_option_sources").at("top-p"), "ini");
    EXPECT_EQ(data.at("common_option_sources").at("max-tokens"), "unspecified");
    EXPECT_EQ(report.find("private-"), std::string::npos);
}

TEST(RequestJsonInput, reports_media_generation_input_sources)
{
    for (const auto& [backend, option, report_key] : std::vector<std::tuple<std::string, std::string, std::string>>{
        { "stable-diffusion-webui", "--stable-diffusion-webui-prompt", "prompt" },
        { "style-bert-vits2", "--style-bert-vits2-text", "text" },
        { "comfyui", "--comfyui-prompt", "prompt" } })
    {
        CommandLineArgs args{ "hermit", "generate", "--backend", backend, option, "private-input",
            "--request-inspect", "sources", "--config", "" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        const auto report = hermit::command_line::detail::InspectGenerationSources(cfg);
        const auto data = nlohmann::json::parse(report);
        EXPECT_EQ(data.at("input_sources").at(report_key).at("kind"), "inline");
        EXPECT_EQ(data.at("input_sources").at(report_key).at("origin"), "cli");
        EXPECT_EQ(report.find("private-input"), std::string::npos);
    }
}

TEST(RequestJsonInput, reports_json_and_typed_option_precedence)
{
    CommandLineArgs args{ "hermit", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--request-json", R"({"temperature":0.2,"top_p":0.4})", "--temperature", "0.8",
        "--request-inspect", "sources", "--config", "" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    const auto report = nlohmann::json::parse(hermit::command_line::detail::InspectGenerationSources(cfg));
    EXPECT_EQ(report.at("common_option_sources").at("temperature"), "cli");
    EXPECT_EQ(report.at("common_option_sources").at("top-p"), "request-json");
    EXPECT_EQ(report.at("common_option_sources").at("max-tokens"), "unspecified");
}

TEST(ParseCommandLine, guides_registered_but_inapplicable_options)
{
    CommandLineArgs args{ "hermit", "generate", "--backend", "ollama", "--koboldcpp-memory", "private-value", "--config", "" };
    const ScopedOstreamRedirect error{ boost::nowide::cerr };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    EXPECT_THAT(error.str(), testing::HasSubstr("--koboldcpp-memory"));
    EXPECT_THAT(error.str(), testing::HasSubstr("--help"));
    EXPECT_EQ(error.str().find("private-value"), std::string::npos);
}

TEST(RequestJsonInput, guides_conflicting_input_sources)
{
    CommandLineArgs args{ "hermit", "backend-api", "request", "--backend", "ollama", "--http-path", "/fixture",
        "--request-json", "{}", "--request-json-file", "private-file", "--config", "" };
    const ScopedOstreamRedirect error{ boost::nowide::cerr };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    EXPECT_THAT(error.str(), testing::HasSubstr("--request-json-file"));
    EXPECT_THAT(error.str(), testing::HasSubstr("一方"));
    EXPECT_EQ(error.str().find("private-file"), std::string::npos);
}

TEST(RequestJsonInput, inspection_templates_and_schema_omit_values)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"prompt":"private","n":42,"flags":[true]})";
    cfg.llm.api_json_inspect = "template";
    const auto template_json = nlohmann::json::parse(hermit::command_line::detail::InspectRequestJson(cfg));
    EXPECT_EQ(template_json["prompt"], "");
    EXPECT_EQ(template_json["n"], 0);
    EXPECT_TRUE(template_json["flags"].empty());
    cfg.llm.api_json_inspect = "schema";
    const auto schema = nlohmann::json::parse(hermit::command_line::detail::InspectRequestJson(cfg));
    EXPECT_EQ(schema["properties"]["n"]["type"], "integer");
    EXPECT_EQ(schema.dump().find("private"), std::string::npos);
    cfg.llm.api_json_inspect = "validate";
    EXPECT_EQ(nlohmann::json::parse(hermit::command_line::detail::InspectRequestJson(cfg))["valid"], true);
}

TEST(RequestJsonInput, file_and_inline_inputs_are_equivalent)
{
    const auto path = std::filesystem::current_path() / "request-json-input-test.json";
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::error_code error; std::filesystem::remove(path, error); }
    } cleanup{ path };
    {
        std::ofstream file{ path, std::ios::binary };
        ASSERT_TRUE(file.is_open());
        file << R"({"value":[1,null,18446744073709551615]})";
    }
    hermit::Config file_cfg;
    file_cfg.base_path = path.parent_path().string();
    file_cfg.llm.api_json_file = path.filename().string();
    hermit::Config inline_cfg;
    inline_cfg.llm.api_options = R"({"value":[1,null,18446744073709551615]})";
    std::istringstream input;
    ASSERT_TRUE(hermit::command_line::detail::PrepareRequestJson(file_cfg, input));
    ASSERT_TRUE(hermit::command_line::detail::PrepareRequestJson(inline_cfg, input));
    EXPECT_EQ(nlohmann::json::parse(file_cfg.llm.api_options), nlohmann::json::parse(inline_cfg.llm.api_options));
}

TEST(RequestJsonInput, accepts_exact_stream_limit_and_rejects_one_extra_byte)
{
    constexpr std::size_t limit{ 16U * 1024U * 1024U };
    std::string input_text{ "{}" };
    input_text.resize(limit, ' ');
    hermit::Config accepted;
    accepted.llm.api_json_file = "-";
    std::istringstream input{ input_text };
    ASSERT_TRUE(hermit::command_line::detail::PrepareRequestJson(accepted, input));
    EXPECT_EQ(nlohmann::json::parse(accepted.llm.api_options), nlohmann::json::object());
    input_text.push_back(' ');
    hermit::Config rejected;
    rejected.llm.api_json_file = "-";
    std::istringstream oversized{ input_text };
    EXPECT_FALSE(hermit::command_line::detail::PrepareRequestJson(rejected, oversized));
}

TEST(RequestJsonInput, rejects_oversized_stream_and_invalid_edits)
{
    hermit::Config cfg;
    cfg.llm.api_json_file = "-";
    std::istringstream oversized{ std::string(16 * 1024 * 1024 + 1, ' ') };
    EXPECT_FALSE(hermit::command_line::detail::PrepareRequestJson(cfg, oversized));
    for (const std::string& assignment : { "bad", "/missing/child=1", "/items/1=2", "/items/0=invalid" })
    {
        hermit::Config edited;
        edited.llm.api_options = R"({"items":[0]})";
        edited.llm.api_json_sets = { assignment };
        std::istringstream input;
        EXPECT_FALSE(hermit::command_line::detail::PrepareRequestJson(edited, input));
        EXPECT_EQ(edited.llm.api_options, R"({"items":[0]})");
    }
}

TEST(ParseCommandLine, configures_global_macro_toggle_from_cli_and_ini)
{
    CommandLineArgs disabled_cli{ "Hermit.exe", "generate", "--backend", "ollama", "--macros-enabled", "false", "--config", "" };
    hermit::Config disabled_cli_cfg;
    EXPECT_EQ(hermit::command_line::Parse(disabled_cli.argc(), disabled_cli.argv(), disabled_cli_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(disabled_cli_cfg.macros_enabled);

    const std::filesystem::path config_path{ std::filesystem::current_path() / "macro-toggle-test.ini" };
    {
        std::ofstream config_file{ config_path };
        ASSERT_TRUE(config_file.is_open());
        config_file << "macros-enabled=false\n";
    }
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove(path); }
    } cleanup{ config_path };

    CommandLineArgs disabled_ini{ "Hermit.exe", "generate", "--backend", "ollama", "--config", config_path.string() };
    hermit::Config disabled_ini_cfg;
    EXPECT_EQ(hermit::command_line::Parse(disabled_ini.argc(), disabled_ini.argv(), disabled_ini_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(disabled_ini_cfg.macros_enabled);

    CommandLineArgs defaults{ "Hermit.exe", "generate", "--backend", "ollama", "--config", "" };
    hermit::Config defaults_cfg;
    EXPECT_EQ(hermit::command_line::Parse(defaults.argc(), defaults.argv(), defaults_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(defaults_cfg.macros_enabled);
}

TEST(ExceptionSafeMain, disables_log_sinks_when_log_file_path_is_empty)
{
    struct ResetLog
    {
        ~ResetLog() { hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kInfo); }
    } reset_log;
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama", "--config", "", "--logging-file", "" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    const ScopedOstreamRedirect console{ std::cout };
    hermit::command_line::AfterParse(cfg);
    HERMIT_LOG(info) << "empty_log_path_probe";

    EXPECT_TRUE(console.str().empty());
}

TEST(ExceptionSafeMain, returns_usage_status_for_invalid_command_line)
{
    constexpr std::string_view sentinel{ "unsupported-backend-secret" };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", std::string{ sentinel }, "--config", "" };
    const ScopedOstreamRedirect stderr_capture{ boost::nowide::cerr };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 2);
    EXPECT_EQ(stderr_capture.str().find(sentinel), std::string::npos);
}

TEST(ExceptionSafeMain, does_not_echo_unknown_commands_or_option_assignments)
{
    constexpr std::string_view sentinel{ "private-input-sentinel" };
    for (const auto& arguments : std::vector<std::vector<std::string>>{
        { "hermit", std::string{ sentinel }, "--config", "" },
        { "hermit", "--unknown-option=" + std::string{ sentinel }, "--config", "" } })
    {
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect stderr_capture{ boost::nowide::cerr };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 2);
        EXPECT_EQ(stderr_capture.str().find(sentinel), std::string::npos);
    }
}

TEST(ExceptionSafeMain, does_not_echo_invalid_option_values)
{
    constexpr std::string_view sentinel{ "invalid-option-secret-sentinel" };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama", "--macros-enabled",
        std::string{ sentinel }, "--config", "" };
    const ScopedOstreamRedirect stderr_capture{ boost::nowide::cerr };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 2);
    EXPECT_EQ(stderr_capture.str().find(sentinel), std::string::npos);
}

TEST(ExceptionSafeMain, classifies_generation_mode_parse_error_as_usage_error)
{
    constexpr std::string_view sentinel{ "invalid-generation-mode-secret" };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama", "--generation-mode", std::string{ sentinel },
        "--config", "" };
    const ScopedOstreamRedirect stderr_capture{ boost::nowide::cerr };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 2);
    EXPECT_EQ(stderr_capture.str(), "Hermit: usage error: Invalid command-line or configuration value.\n");
}

TEST(ExceptionSafeMain, tags_logic_errors_with_internal_exit_status)
{
    try
    {
        hermit::ThrowException(hermit::LogicError{} << hermit::error_info::Description{ "internal test" });
        FAIL() << "Expected LogicError";
    }
    catch (const boost::exception& exception)
    {
        const int* exit_status{ boost::get_error_info<hermit::error_info::FailureExitStatus>(exception) };
        ASSERT_NE(exit_status, nullptr);
        EXPECT_EQ(*exit_status, 70);
    }
}

TEST(ExceptionSafeMain, reports_runtime_error_to_stderr_without_console_logging)
{
    const std::filesystem::path prompt_path{ std::filesystem::current_path()
        / ("missing-prompt-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".txt") };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama", "--prompt-file", prompt_path.string(),
        "--logging-file", "", "--config", "" };
    const ScopedOstreamRedirect console{ boost::nowide::cerr };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 1);
    EXPECT_NE(console.str().find("Hermit: runtime error: Unable to open a required file."), std::string::npos);
    EXPECT_EQ(console.str().find(prompt_path.string()), std::string::npos);
}

TEST(ExceptionSafeMain, redacts_invalid_backend_response)
{
    constexpr std::string_view sentinel{ "server-response-secret-sentinel" };
    LoopbackHttpServer server{ [sentinel](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = std::string{ sentinel };
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "loras", "list", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--logging-file", "", "--config", "" };
    const ScopedOstreamRedirect stderr_capture{ boost::nowide::cerr };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 1);
    server.Finish();
    EXPECT_EQ(stderr_capture.str(), "Hermit: runtime error: Response requires valid JSON with unique keys and at most 128 nesting levels\n");
    EXPECT_EQ(stderr_capture.str().find(sentinel), std::string::npos);
}

TEST(CommandLineAfterParse, falls_back_to_stderr_when_log_file_cannot_be_opened)
{
    struct ResetLog
    {
        ~ResetLog() { hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kInfo); }
    } reset_log;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto log_path{ temporary_directory.path() / "logging-fallback-test.txt" };
    std::filesystem::create_directory(log_path);
    hermit::Config cfg;
    cfg.verbose = false;
    cfg.log_file = log_path.string();
    const ScopedOstreamRedirect console{ boost::nowide::cerr };

    EXPECT_NO_THROW(hermit::command_line::AfterParse(cfg));
    EXPECT_NE(console.str().find("file logging is unavailable"), std::string::npos);
    EXPECT_NE(console.str().find("stderr logging"), std::string::npos);
}

TEST(Log, falls_back_once_when_file_flush_fails)
{
    struct FailingBuffer : std::stringbuf
    {
        int sync() override { return -1; }
    } buffer;
    const ScopedOstreamRedirect console{ std::cerr };
    struct ResetLog
    {
        ~ResetLog() { hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kInfo); }
    } reset_log;
    hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kTrace);
    hermit::log::InitLogFile({}, [&buffer](const std::filesystem::path&)
    {
        return std::make_shared<std::ostream>(&buffer);
    });
    HERMIT_LOG(error) << "First safe event";
    HERMIT_LOG(error) << "Second safe event";
    const std::string output{ console.str() };
    const auto warning{ output.find("file logging is unavailable") };
    ASSERT_NE(warning, std::string::npos);
    EXPECT_EQ(output.find("file logging is unavailable", warning + 1), std::string::npos);
    EXPECT_NE(output.find("Second safe event"), std::string::npos);
}

TEST(Log, does_not_use_default_sink_when_disabled)
{
    const ScopedOstreamRedirect output{ std::cout };
    const ScopedOstreamRedirect errors{ std::cerr };
    hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kTrace);
    HERMIT_LOG(debug) << "Disabled event";
    EXPECT_TRUE(output.str().empty());
    EXPECT_TRUE(errors.str().empty());
    hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kInfo);
}

TEST(RequestJsonInput, reports_location_without_input_content)
{
    hermit::Config cfg;
    cfg.llm.api_options = "{\n  \"secret-sentinel\": !\n}";
    std::istringstream input;
    const ScopedOstreamRedirect console{ boost::nowide::cerr };
    EXPECT_FALSE(hermit::command_line::detail::PrepareRequestJson(cfg, input));
    EXPECT_NE(console.str().find("line 2, byte column"), std::string::npos);
    EXPECT_EQ(console.str().find("secret-sentinel"), std::string::npos);
}

TEST(RequestJsonInput, validates_dedicated_options_with_the_same_integer_and_size_limits)
{
    hermit::Config cfg;
    cfg.llm.embedding_options = R"({"n":18446744073709551615})";
    EXPECT_TRUE(hermit::command_line::detail::ValidateDedicatedJsonOptions(cfg));
    cfg.llm.embedding_options = R"({"n":18446744073709551616})";
    EXPECT_FALSE(hermit::command_line::detail::ValidateDedicatedJsonOptions(cfg));
    cfg.llm.embedding_options = R"({"n":-9223372036854775809})";
    EXPECT_FALSE(hermit::command_line::detail::ValidateDedicatedJsonOptions(cfg));
    cfg.llm.embedding_options = "{}";
    cfg.llm.embedding_options.resize(16U * 1024U * 1024U + 1U, ' ');
    EXPECT_FALSE(hermit::command_line::detail::ValidateDedicatedJsonOptions(cfg));
}

TEST(RequestJsonInput, distinguishes_edit_only_and_inline_sources)
{
    CommandLineArgs edits{ "hermit", "backend-api", "request", "--backend", "ollama", "--http-path", "/test",
        "--request-set", "/key=1", "--request-inspect", "preview", "--config", "" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(edits.argc(), edits.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(std::string_view{ hermit::command_line::detail::RequestJsonSource(cfg) }, "edits");
    EXPECT_EQ(nlohmann::json::parse(hermit::command_line::detail::InspectRequestJson(cfg))["source"], "edits");

    CommandLineArgs inline_args{ "hermit", "backend-api", "request", "--backend", "ollama", "--http-path", "/test",
        "--request-json", "{}", "--request-set", "/key=1", "--request-inspect", "preview", "--config", "" };
    hermit::Config inline_cfg;
    ASSERT_EQ(hermit::command_line::Parse(inline_args.argc(), inline_args.argv(), inline_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(std::string_view{ hermit::command_line::detail::RequestJsonSource(inline_cfg) }, "inline");
}

TEST(RequestJsonInput, identifies_failed_edit_without_disclosing_values)
{
    hermit::Config cfg;
    cfg.llm.api_options = "{}";
    cfg.llm.api_json_sets = { "/ok=1", "/private-key=!" };
    std::istringstream input;
    const ScopedOstreamRedirect console{ boost::nowide::cerr };
    EXPECT_FALSE(hermit::command_line::detail::PrepareRequestJson(cfg, input));
    EXPECT_NE(console.str().find("set 2"), std::string::npos);
    EXPECT_EQ(console.str().find("private-key"), std::string::npos);
    EXPECT_EQ(cfg.llm.api_options, "{}");
}

TEST(RequestJsonInput, rejects_raw_nul_but_accepts_escaped_nul)
{
    hermit::Config cfg;
    cfg.llm.api_options = std::string{ "{}\0trailing", 11 };
    std::istringstream input;
    EXPECT_FALSE(hermit::command_line::detail::PrepareRequestJson(cfg, input));
    cfg.llm.api_options = R"({"value":"\u0000"})";
    EXPECT_TRUE(hermit::command_line::detail::PrepareRequestJson(cfg, input));
}

TEST(CommandLine, does_not_log_user_defined_variable_values)
{
    const std::filesystem::path log_path{ std::filesystem::current_path()
        / ("log-redaction-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".txt") };
    struct RemoveLogFile
    {
        std::filesystem::path path;
        ~RemoveLogFile() { std::filesystem::remove(path); }
    } remove_log_file{ log_path };
    struct ResetLog
    {
        ~ResetLog() { hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kInfo); }
    } reset_log;
    hermit::log::InitLog(false, log_path, hermit::log::SeverityLevel::kTrace);
    hermit::Context context;

    hermit::command_line::ParseUserDefinedVariables({ "credential=secret-sentinel" }, context);
    hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kInfo);
    std::ifstream log_file{ log_path };
    const std::string contents{ std::istreambuf_iterator<char>{ log_file }, std::istreambuf_iterator<char>{} };

    EXPECT_NE(contents.find("Variable configured"), std::string::npos);
    EXPECT_EQ(contents.find("credential"), std::string::npos);
    EXPECT_EQ(contents.find("secret-sentinel"), std::string::npos);
}

TEST(CommandLine, does_not_log_user_supplied_macro_or_variable_names)
{
    const std::filesystem::path log_path{ std::filesystem::current_path()
        / ("log-name-redaction-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".txt") };
    struct RemoveLogFile
    {
        std::filesystem::path path;
        ~RemoveLogFile() { std::filesystem::remove(path); }
    } remove_log_file{ log_path };
    struct ResetLog
    {
        ~ResetLog() { hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kInfo); }
    } reset_log;
    hermit::log::InitLog(false, log_path, hermit::log::SeverityLevel::kTrace);

    hermit::Config cfg;
    hermit::Context context;
    EXPECT_TRUE(hermit::parser::Evaluate("{{macro_name_secret_sentinel()}}", cfg, context).empty());
    EXPECT_THROW(hermit::ValueReferenceToString(hermit::UndefinedVariable{ "variable_name_secret_sentinel" }),
        hermit::MacroException);

    hermit::log::InitLog(false, std::nullopt, hermit::log::SeverityLevel::kInfo);
    std::ifstream log_file{ log_path };
    const std::string contents{ std::istreambuf_iterator<char>{ log_file }, std::istreambuf_iterator<char>{} };
    EXPECT_NE(contents.find("Macro not found"), std::string::npos);
    EXPECT_NE(contents.find("Failed to convert undefined variable to string"), std::string::npos);
    EXPECT_EQ(contents.find("macro_name_secret_sentinel"), std::string::npos);
    EXPECT_EQ(contents.find("variable_name_secret_sentinel"), std::string::npos);
}

TEST(ParseCommandLine, set_verbose)
{
    CommandLineArgs args{ "Hermit.exe", "--logging-console" };
    hermit::Config cfg;
    boost::program_options::options_description od{ hermit::command_line::MakeOptionsDescription(cfg) };
    boost::program_options::variables_map vm;
    hermit::command_line::ParseCommandLine(od, args.argc(), args.argv(), vm);
    boost::program_options::notify(vm);
    EXPECT_EQ(cfg.verbose, true);
}

TEST(ParseCommandLine, configures_logging_options_from_ini)
{
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", "koboldcpp") };
    boost::program_options::variables_map values;
    std::istringstream config_stream{ "logging-console=true\nlogging-file=logs/from-ini\n" };

    hermit::command_line::ParseConfigStream(options, config_stream, values);
    boost::program_options::notify(values);

    EXPECT_TRUE(cfg.verbose);
    EXPECT_EQ(cfg.log_file, "logs/from-ini");
}

TEST(ParseCommandLine, backend_help_uses_canonical_names)
{
    hermit::Config cfg;
    std::ostringstream help;
    help << hermit::command_line::MakeOptionsDescription(cfg);
    const std::string text{ help.str() };
    std::string normalized;
    bool previous_space{};
    for (const char character : text)
    {
        const bool whitespace{ character == ' ' || character == '\t' || character == '\r' || character == '\n' };
        if (!whitespace || !previous_space) normalized.push_back(whitespace ? ' ' : character);
        previous_space = whitespace;
    }

    EXPECT_NE(normalized.find("バックエンド ID: text-generation-webui, koboldcpp, stable-diffusion-webui, style-bert-vits2, comfyui, lm-studio, llama-cpp, vllm, ollama"), std::string::npos);
    EXPECT_EQ(normalized.find("バックエンド ID: tg, kc"), std::string::npos);
}

TEST(ParseCommandLine, shows_command_and_backend_scoped_options_in_help)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--help" };
    hermit::Config cfg;
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kHelp);
    EXPECT_NE(cout.str().find("基本例:"), std::string::npos);
    EXPECT_NE(cout.str().find("text-generation-webui:"), std::string::npos);
    EXPECT_NE(cout.str().find("ollama:"), std::string::npos);
    EXPECT_EQ(cout.str().find("使い方:"), std::string::npos);
    EXPECT_NE(cout.str().find("--text-generation-webui-echo"), std::string::npos);
    EXPECT_EQ(cout.str().find("--koboldcpp-grammar"), std::string::npos);
}

TEST(ParseCommandLine, global_help_retains_command_examples)
{
    CommandLineArgs args{ "Hermit.exe", "--help", "--config", "" };
    hermit::Config cfg;
    const ScopedOstreamRedirect output{ boost::nowide::cout };
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kHelp);
    for (const std::string_view example : { "使い方:", "Hermit comfyui request --comfyui-api-path <path>",
        "prompt-status", "workflow-templates", "i18n", "web-ui" })
        EXPECT_NE(output.str().find(example), std::string::npos) << example;
}

TEST(ParseCommandLine, rejects_legacy_backend_abbreviations)
{
    for (const std::string backend : { "tg", "kc", "lmstudio", "sd", "sd-webui", "sb", "cu", "comfy" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "backend alias: " << backend;
    }
}

TEST(ParseCommandLine, applies_common_defaults_and_values)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--iteration-count", "3", "--network-connect-timeout", "5", "--path-base", "data" };
    hermit::Config cfg;
    const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };

    EXPECT_EQ(result, hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kKc);
    EXPECT_EQ(cfg.number_iterations, 3);
    EXPECT_EQ(cfg.timeout_connect, 5);
    EXPECT_EQ(cfg.base_path, "data");
    EXPECT_EQ(cfg.log_level, hermit::log::SeverityLevel::kInfo);
}

TEST(ParseCommandLine, validates_iteration_count_range)
{
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.number_iterations, 1);
    }

    for (const std::string value : { "0", "-2" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--iteration-count", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << "iteration-count: " << value;
    }

    CommandLineArgs infinite_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--iteration-count", "-1" };
    hermit::Config infinite_cfg;
    EXPECT_EQ(hermit::command_line::Parse(infinite_args.argc(), infinite_args.argv(), infinite_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(infinite_cfg.number_iterations, -1);
}

TEST(ParseCommandLine, validates_max_tokens_as_positive)
{
    CommandLineArgs minimum_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--max-tokens", "1" };
    hermit::Config minimum_cfg;
    EXPECT_EQ(hermit::command_line::Parse(minimum_args.argc(), minimum_args.argv(), minimum_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(minimum_cfg.text_generation.max_tokens, 1);

    for (const std::string value : { "0", "-1" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--max-tokens", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << "max-tokens: " << value;
    }
}

TEST(ParseCommandLine, validates_network_request_timeout_positive_range)
{
    const std::vector<std::pair<std::vector<std::string>, unsigned int>> cases{
        { { "Hermit.exe", "generate", "--backend", "koboldcpp" }, 300U },
        { { "Hermit.exe", "generate", "--backend", "koboldcpp", "--network-request-timeout", "1" }, 1U },
        { { "Hermit.exe", "generate", "--backend", "koboldcpp", "--network-request-timeout", "2147483" }, 2147483U },
        { { "Hermit.exe", "generate", "--backend", "koboldcpp", "--network-request-timeout", "37" }, 37U }
    };

    for (const auto& [arguments, expected_timeout] : cases)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.timeout_request, expected_timeout);
    }

    for (const std::string& value : { "0", "2147484", "-1" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--network-request-timeout", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << value;
    }
}

TEST(ParseCommandLine, validates_network_connect_timeout_positive_range)
{
    const std::vector<std::pair<std::vector<std::string>, unsigned int>> valid_cases{
        { { "Hermit.exe", "generate", "--backend", "koboldcpp" }, 10U },
        { { "Hermit.exe", "generate", "--backend", "koboldcpp", "--network-connect-timeout", "1" }, 1U },
        { { "Hermit.exe", "generate", "--backend", "koboldcpp", "--network-connect-timeout", "2147483" }, 2147483U }
    };
    for (const auto& [arguments, expected_timeout] : valid_cases)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.timeout_connect, expected_timeout);
    }

    for (const std::string& value : { "0", "2147484", "-1" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--network-connect-timeout", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << value;
    }
}

TEST(ParseCommandLine, applies_explicit_logging_level)
{
    const std::vector<std::pair<std::string, hermit::log::SeverityLevel>> levels{
        { "trace", hermit::log::SeverityLevel::kTrace },
        { "debug", hermit::log::SeverityLevel::kDebug },
        { "info", hermit::log::SeverityLevel::kInfo },
        { "warning", hermit::log::SeverityLevel::kWarning },
        { "error", hermit::log::SeverityLevel::kError },
        { "fatal", hermit::log::SeverityLevel::kFatal }
    };
    for (const auto& [level, expected] : levels)
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--prompt", "hello", "--logging-level", level };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << level;
        EXPECT_EQ(cfg.log_level, expected) << level;
    }
}

TEST(ParseCommandLine, loads_scoped_config_under_path_base_and_preserves_cli_precedence)
{
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto config_root{ temporary_directory.path() / "runtime-cli-config-precedence-test" };
    std::filesystem::create_directories(config_root);
    {
        std::ofstream config_file{ config_root / "settings.ini" };
        ASSERT_TRUE(config_file.is_open());
        config_file << "backend=koboldcpp\nbackend-host=config.example\nbackend-port=4321\napi-key=ini-secret\nnetwork-connect-timeout=12\nnetwork-request-timeout=13\nvariable=ini_key=ini=value\n";
    }

    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--backend-host", "cli.example",
        "--backend-port", "1234", "--api-key", "cli-secret",
        "--config", "settings.ini", "--path-base", config_root.string() };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);

    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.host, "cli.example");
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.backend_connection.api_key, "cli-secret");
    EXPECT_EQ(cfg.timeout_connect, 12U);
    EXPECT_EQ(cfg.timeout_request, 13U);
    EXPECT_EQ(cfg.user_defined_variables, (std::vector<std::string>{ "ini_key=ini=value" }));
    hermit::Context ctx;
    hermit::command_line::ParseUserDefinedVariables(cfg.user_defined_variables, ctx);
    ASSERT_NE(ctx.get("ini_key"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*ctx.get("ini_key")), "ini=value");
}

TEST(ParseCommandLine, validates_backend_port_as_ascii_decimal_for_cli_and_ini)
{
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto config_root{ temporary_directory.path() / "runtime-backend-port-validation-test" };
    std::filesystem::create_directories(config_root);

    for (const std::string& port : { "1", "65535" })
    {
        CommandLineArgs cli_args{ "Hermit.exe", "generate", "--backend", "ollama", "--backend-port", port };
        hermit::Config cli_cfg;
        EXPECT_EQ(hermit::command_line::Parse(cli_args.argc(), cli_args.argv(), cli_cfg), hermit::command_line::ParseResult::kSuccess)
            << "CLI " << port;

        {
            std::ofstream config_file{ config_root / "settings.ini", std::ios::trunc };
            ASSERT_TRUE(config_file.is_open());
            config_file << "backend-port=" << port << '\n';
        }
        CommandLineArgs ini_args{ "Hermit.exe", "generate", "--backend", "ollama", "--config", "settings.ini",
            "--path-base", config_root.string() };
        hermit::Config ini_cfg;
        EXPECT_EQ(hermit::command_line::Parse(ini_args.argc(), ini_args.argv(), ini_cfg), hermit::command_line::ParseResult::kSuccess)
            << "INI " << port;
    }

    {
        std::ofstream config_file{ config_root / "settings.ini", std::ios::trunc };
        ASSERT_TRUE(config_file.is_open());
        config_file << "backend-port= 80 \n";
    }
    CommandLineArgs normalized_ini_args{ "Hermit.exe", "generate", "--backend", "ollama", "--config", "settings.ini",
        "--path-base", config_root.string() };
    hermit::Config normalized_ini_cfg;
    EXPECT_EQ(hermit::command_line::Parse(normalized_ini_args.argc(), normalized_ini_args.argv(), normalized_ini_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(normalized_ini_cfg.backend_connection.port, "80");

    for (const std::string& port : { "0", "65536", "http", "-1", "+80", "80x" })
    {
        CommandLineArgs cli_args{ "Hermit.exe", "generate", "--backend", "ollama", "--backend-port", port };
        hermit::Config cli_cfg;
        EXPECT_EQ(hermit::command_line::Parse(cli_args.argc(), cli_args.argv(), cli_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "CLI " << port;

        {
            std::ofstream config_file{ config_root / "settings.ini", std::ios::trunc };
            ASSERT_TRUE(config_file.is_open());
            config_file << "backend-port=" << port << '\n';
        }
        CommandLineArgs ini_args{ "Hermit.exe", "generate", "--backend", "ollama", "--config", "settings.ini",
            "--path-base", config_root.string() };
        hermit::Config ini_cfg;
        EXPECT_EQ(hermit::command_line::Parse(ini_args.argc(), ini_args.argv(), ini_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "INI " << port;
    }

    CommandLineArgs whitespace_cli_args{ "Hermit.exe", "generate", "--backend", "ollama", "--backend-port", " 80" };
    hermit::Config whitespace_cli_cfg;
    EXPECT_EQ(hermit::command_line::Parse(whitespace_cli_args.argc(), whitespace_cli_args.argv(), whitespace_cli_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_xtts_speech)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp", "--http-path", "/tts_to_audio",
        "--request-json", R"({"text":"Hello","speaker_wav":"kobo","language":"en"})", "--http-headers",
        R"({"X-Proxy-Token":"tts"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateKcTts);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.llm.api_path, "/tts_to_audio");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_options, R"({"text":"Hello","speaker_wav":"kobo","language":"en"})");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"tts"})");

    CommandLineArgs unused_password{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp", "--http-path", "/tts_to_audio",
        "--request-json", R"({"text":"Hello"})", "--api-key", "unused-password" };
    hermit::Config unused_password_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unused_password.argc(), unused_password.argv(), unused_password_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    const std::filesystem::path config_path{ std::filesystem::current_path() / "koboldcpp_xtts_api_key_scope_test.ini" };
    {
        std::ofstream config_file{ config_path };
        ASSERT_TRUE(config_file.is_open());
        config_file << "api-key=unused-password\nrequest-json={\"text\":\"Hello\"}\n";
    }
    CommandLineArgs ini_password{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp", "--http-path", "/tts_to_audio",
        "--config", config_path.string() };
    hermit::Config ini_password_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ini_password.argc(), ini_password.argv(), ini_password_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    std::filesystem::remove(config_path);
}

TEST(ParseCommandLine, configures_koboldcpp_openai_compatible_speech)
{
    for (const std::string& path : std::vector<std::string>{ "/v1/audio/speech", "/audio/speech" })
    {
        CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp", "--http-path", path,
            "--request-json", R"({"input":"Hello","voice":"alloy"})", "--http-headers", R"({"X-Proxy-Token":"tts"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateKcTts);
        EXPECT_EQ(cfg.llm.api_path, path);
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"tts"})");
    }
}

TEST(ParseCommandLine, rejects_api_key_for_koboldcpp_public_speaker_list)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "speakers", "--backend", "koboldcpp", "--api-key", "unused-password" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs proxy_headers{ "Hermit.exe", "speech", "speakers", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Proxy-Token":"speakers"})" };
    hermit::Config proxy_headers_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(proxy_headers.argc(), proxy_headers.argv(), proxy_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(proxy_headers_cfg.http_headers, R"({"X-Proxy-Token":"speakers"})");
}

TEST(ParseCommandLine, configures_koboldcpp_speaker_list_route_aliases)
{
    for (const std::string& path : std::vector<std::string>{
        "/api/extra/speakers_list", "/v1/audio/voices", "/audio/voices", "/speakers_list", "/speakers" })
    {
        CommandLineArgs args{ "Hermit.exe", "speech", "speakers", "--backend", "koboldcpp", "--http-path", path,
            "--http-headers", R"({"X-Proxy-Token":"speaker-route"})" };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << path;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListKcSpeakers);
        EXPECT_EQ(cfg.llm.api_path, path);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"speaker-route"})");
    }
}

TEST(ParseCommandLine, configures_koboldcpp_openai_compatible_transcription)
{
    for (const std::string& path : std::vector<std::string>{
        "/api/extra/transcribe", "/v1/audio/transcriptions", "/audio/transcriptions" })
    {
        CommandLineArgs args{ "Hermit.exe", "speech", "transcribe", "--backend", "koboldcpp", "--http-path", path,
            "--input-audio", "speech.wav" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTranscribeKcAudio);
        EXPECT_EQ(cfg.llm.api_path, path);
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    }
}

TEST(ParseCommandLine, configures_koboldcpp_native_json_transcription)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "transcribe", "--backend", "koboldcpp", "--request-json",
        R"({"audio_data":"UklGRg==","language":"ja"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTranscribeKcAudio);
    EXPECT_TRUE(cfg.llm.audio_file.empty());

    CommandLineArgs openai_args{ "Hermit.exe", "speech", "transcribe", "--backend", "koboldcpp",
        "--http-path", "/v1/audio/transcriptions", "--request-json", R"({"audio_data":"UklGRg=="})" };
    hermit::Config openai_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_args.argc(), openai_args.argv(), openai_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_num_ctx_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--ollama-num-ctx", "8192" };
    hermit::Config openai_num_ctx_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_num_ctx_args.argc(), openai_num_ctx_args.argv(), openai_num_ctx_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_music_transcription_audio_input)
{
    CommandLineArgs args{ "Hermit.exe", "music", "transcribe", "--backend", "koboldcpp", "--input-audio", "music.wav" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTranscribeKcMusic);
    EXPECT_EQ(cfg.llm.audio_file, "music.wav");

    CommandLineArgs inapplicable_args{ "Hermit.exe", "music", "prepare", "--backend", "koboldcpp", "--input-audio", "music.wav" };
    hermit::Config inapplicable_cfg;
    EXPECT_EQ(hermit::command_line::Parse(inapplicable_args.argc(), inapplicable_args.argv(), inapplicable_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs json_args{ "Hermit.exe", "music", "transcribe", "--backend", "koboldcpp", "--request-json",
        R"({"audio_data":"UklGRg==","suppress_non_speech":true})" };
    hermit::Config json_cfg;
    EXPECT_EQ(hermit::command_line::Parse(json_args.argc(), json_args.argv(), json_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(json_cfg.llm.audio_file.empty());

    CommandLineArgs missing_input_args{ "Hermit.exe", "music", "transcribe", "--backend", "koboldcpp" };
    hermit::Config missing_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_input_args.argc(), missing_input_args.argv(), missing_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs both_inputs_args{ "Hermit.exe", "music", "transcribe", "--backend", "koboldcpp",
        "--input-audio", "music.wav", "--request-json", R"({"audio_data":"UklGRg=="})" };
    hermit::Config both_inputs_cfg;
    EXPECT_EQ(hermit::command_line::Parse(both_inputs_args.argc(), both_inputs_args.argv(), both_inputs_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_proxy_headers_for_koboldcpp_music_operations)
{
    const std::string headers{ R"({"X-Proxy-Token":"music-api"})" };
    for (const std::string& action : { "prepare", "generate", "transcribe" })
    {
        const std::vector<std::string> arguments{ "Hermit.exe", "music", action, "--backend", "koboldcpp", "--http-headers", headers,
            "--request-json", action == "transcribe" ? R"({"audio_data":"UklGRg=="})" : R"({"caption":"music"})" };
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.http_headers, headers) << action;

        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "music", action, "koboldcpp") };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers=" + headers + "\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << action;
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, headers) << action;
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(unsupported_cfg, "music", "prepare", "ollama") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "http-headers=" + headers + "\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config, unsupported_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_new_local_llm_backends)
{
    const std::vector<std::pair<std::string, std::string>> backends
    {
        { "lm-studio", "1234" },
        { "llama-cpp", "9931" },
        { "vllm", "8000" }
    };

    for (const auto& [name, port] : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", name, "--model", "served-model" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << name;
        EXPECT_TRUE(cfg.tg.openai_compatible) << name;
        EXPECT_EQ(cfg.llm.backend, &cfg.tg) << name;
        EXPECT_EQ(cfg.backend_connection.port, port) << name;
        EXPECT_EQ(cfg.tg.common.model, "served-model") << name;
        EXPECT_EQ(cfg.llm.completions_target, "/v1/completions") << name;
        EXPECT_EQ(cfg.llm.chat_completions_target, "/v1/chat/completions") << name;
        EXPECT_EQ(cfg.llm.token_count_target, "/v1/completions") << name;
        EXPECT_TRUE(cfg.tg.common.stop.empty()) << name;
    }

    CommandLineArgs lmstudio_rest_v0_args{ "Hermit.exe", "generate", "--backend", "lm-studio", "--model", "served-model",
        "--generation-mode", "chat-completions", "--chat-completions-target", "/api/v0/chat/completions" };
    hermit::Config lmstudio_rest_v0_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_rest_v0_args.argc(), lmstudio_rest_v0_args.argv(), lmstudio_rest_v0_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lmstudio_rest_v0_cfg.llm.chat_completions_target, "/api/v0/chat/completions");

    CommandLineArgs lmstudio_rest_v0_completions_args{ "Hermit.exe", "generate", "--backend", "lm-studio", "--model", "served-model",
        "--generation-mode", "completions", "--completions-target", "/api/v0/completions" };
    hermit::Config lmstudio_rest_v0_completions_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_rest_v0_completions_args.argc(), lmstudio_rest_v0_completions_args.argv(), lmstudio_rest_v0_completions_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lmstudio_rest_v0_completions_cfg.llm.completions_target, "/api/v0/completions");

    CommandLineArgs ollama_args{ "Hermit.exe", "generate", "--backend", "ollama", "--model", "llama3.2" };
    hermit::Config ollama;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(ollama.kc.ollama_compatible);
    EXPECT_EQ(ollama.llm.backend, &ollama.kc);
    EXPECT_EQ(ollama.backend_connection.port, "11434");
    EXPECT_EQ(ollama.kc.model, "llama3.2");
    EXPECT_EQ(ollama.llm.completions_target, "/api/generate");
    EXPECT_EQ(ollama.llm.chat_completions_target, "/api/chat");
    EXPECT_EQ(ollama.llm.token_count_target, "/api/generate");

    CommandLineArgs ollama_openai_args{ "Hermit.exe", "generate", "--backend", "ollama", "--model", "llama3.2",
        "--completions-target", "/v1/completions" };
    hermit::Config ollama_openai;
    EXPECT_EQ(hermit::command_line::Parse(ollama_openai_args.argc(), ollama_openai_args.argv(), ollama_openai),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_openai.llm.backend, &ollama_openai.tg);
    EXPECT_TRUE(ollama_openai.tg.openai_compatible);
    EXPECT_EQ(ollama_openai.llm.completions_target, "/v1/completions");
    EXPECT_EQ(ollama_openai.llm.chat_completions_target, "/v1/chat/completions");
    EXPECT_EQ(ollama_openai.llm.token_count_target, "/v1/completions");

    CommandLineArgs ollama_openai_chat_args{ "Hermit.exe", "generate", "--backend", "ollama", "--model", "llama3.2",
        "--chat-completions-target", "/v1/chat/completions" };
    hermit::Config ollama_openai_chat;
    EXPECT_EQ(hermit::command_line::Parse(ollama_openai_chat_args.argc(), ollama_openai_chat_args.argv(), ollama_openai_chat),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_openai_chat.llm.backend, &ollama_openai_chat.tg);
    EXPECT_TRUE(ollama_openai_chat.tg.openai_compatible);
    EXPECT_EQ(ollama_openai_chat.llm.completions_target, "/v1/completions");
    EXPECT_EQ(ollama_openai_chat.llm.chat_completions_target, "/v1/chat/completions");
}

TEST(ParseCommandLine, scopes_ollama_generate_request_json_to_matching_openai_route)
{
    const std::vector<std::vector<std::string>> compatible_cases
    {
        { "--completions-target", "/v1/completions", "--request-json", R"({"suffix":"<end>"})" },
        { "--generation-mode", "chat-completions", "--chat-completions-target", "/v1/chat/completions",
            "--request-json", R"({"response_format":{"type":"json_object"}})" }
    };
    for (const std::vector<std::string>& options : compatible_cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "ollama", "--model", "llama3.2" };
        arguments.insert(arguments.end(), options.begin(), options.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_TRUE(cfg.tg.openai_compatible);
        EXPECT_EQ(cfg.llm.backend, &cfg.tg);
        EXPECT_FALSE(cfg.llm.api_options.empty());
    }

    const std::vector<std::vector<std::string>> incompatible_cases
    {
        { "--request-json", R"({"suffix":"<end>"})" },
        { "--completions-target", "/api/generate", "--chat-completions-target", "/v1/chat/completions",
            "--request-json", R"({"suffix":"<end>"})" }
    };
    for (const std::vector<std::string>& options : incompatible_cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "ollama", "--model", "llama3.2" };
        arguments.insert(arguments.end(), options.begin(), options.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, configures_tg_internal_token_count_endpoint)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.llm.completions_target, "/v1/completions");
    EXPECT_EQ(cfg.llm.token_count_target, "/v1/internal/token-count");
}

TEST(ParseCommandLine, uses_shared_model_for_text_generation_webui)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--model", "served-model" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.tg.common.model, "served-model");

    CommandLineArgs removed_option_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-model", "served-model" };
    hermit::Config removed_option_cfg;
    EXPECT_EQ(hermit::command_line::Parse(removed_option_args.argc(), removed_option_args.argv(), removed_option_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, uses_descriptive_text_generation_webui_count_options)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-response-count", "1",
        "--text-generation-webui-prompt-lookup-token-count", "4" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.tg.completions.n, 1);
    EXPECT_EQ(cfg.tg.common.prompt_lookup_num_tokens, 4);

    for (const auto& args : std::vector<std::vector<std::string>>
        {
            { "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-best-of", "2" },
            { "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-num-best-of", "2" },
            { "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-n", "3" },
            { "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-prompt-lookup-num-tokens", "4" }
        })
    {
        CommandLineArgs removed_option_args{ args };
        hermit::Config removed_option_cfg;
        EXPECT_EQ(hermit::command_line::Parse(removed_option_args.argc(), removed_option_args.argv(), removed_option_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }

    CommandLineArgs multiple_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-response-count", "2" };
    hermit::Config multiple_cfg;
    EXPECT_EQ(hermit::command_line::Parse(multiple_args.argc(), multiple_args.argv(), multiple_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_text_generation_webui_native_options_to_request)
{
    CommandLineArgs defaults{ "Hermit.exe", "generate", "--backend", "text-generation-webui" };
    hermit::Config default_cfg{};
    ASSERT_EQ(hermit::command_line::Parse(defaults.argc(), defaults.argv(), default_cfg), hermit::command_line::ParseResult::kSuccess);
    const nlohmann::json default_request = default_cfg.llm.backend->GetRequestForCompletions(
        "prompt", default_cfg.llm.backend->GetMaxTokens());
    for (const auto* field : { "max_tokens", "auto_max_new_tokens", "suffix", "echo", "n", "logprobs", "model", "user", "preset", "stop", "ban_eos_token" })
    {
        EXPECT_FALSE(default_request.contains(field)) << field;
    }

    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--generation-mode", "completions", "--text-generation-webui-echo", "--text-generation-webui-logprobs", "2",
        "--text-generation-webui-suffix", "suffix",
        "--text-generation-webui-dynamic-temperature-low", "0.7", "--text-generation-webui-dynamic-temperature-high", "1.3",
        "--text-generation-webui-smoothing-curve", "2.5", "--text-generation-webui-epsilon-cutoff", "0.0003",
        "--text-generation-webui-eta-cutoff", "0.0005", "--text-generation-webui-encoder-repetition-penalty", "1.2",
        "--text-generation-webui-no-repeat-ngram-size", "3", "--text-generation-webui-penalty-alpha", "0.6",
        "--text-generation-webui-prompt-lookup-token-count", "4", "--text-generation-webui-max-tokens-per-second", "20",
        "--text-generation-webui-stream",
        "--text-generation-webui-sampling-enabled", "false", "--text-generation-webui-dynamic-temperature",
        "--text-generation-webui-temperature-last", "--text-generation-webui-auto-max-new-tokens",
        "--text-generation-webui-add-bos-token", "--text-generation-webui-skip-special-tokens", "false",
        "--text-generation-webui-static-cache", "--text-generation-webui-truncation-length", "2048",
        "--text-generation-webui-sampler-priority", "top_p", "temperature",
        "--text-generation-webui-custom-token-bans", "forbidden", "--text-generation-webui-grammar-string", "root ::= \"ok\"" };
    hermit::Config cfg{};
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("prompt", cfg.llm.backend->GetMaxTokens());
    EXPECT_TRUE(request.at("echo").get<bool>());
    EXPECT_DOUBLE_EQ(request.at("logprobs").get<double>(), 2.0);
    EXPECT_FALSE(request.contains("n"));
    EXPECT_EQ(request.at("suffix"), "suffix");
    EXPECT_DOUBLE_EQ(request.at("dynatemp_low").get<double>(), 0.7);
    EXPECT_DOUBLE_EQ(request.at("dynatemp_high").get<double>(), 1.3);
    EXPECT_DOUBLE_EQ(request.at("smoothing_curve").get<double>(), 2.5);
    EXPECT_DOUBLE_EQ(request.at("epsilon_cutoff").get<double>(), 0.0003);
    EXPECT_DOUBLE_EQ(request.at("eta_cutoff").get<double>(), 0.0005);
    EXPECT_DOUBLE_EQ(request.at("encoder_repetition_penalty").get<double>(), 1.2);
    EXPECT_EQ(request.at("no_repeat_ngram_size").get<int>(), 3);
    EXPECT_DOUBLE_EQ(request.at("penalty_alpha").get<double>(), 0.6);
    EXPECT_EQ(request.at("prompt_lookup_num_tokens").get<int>(), 4);
    EXPECT_EQ(request.at("max_tokens_second").get<int>(), 20);
    EXPECT_FALSE(request.at("do_sample").get<bool>());
    EXPECT_TRUE(request.at("dynamic_temperature").get<bool>());
    EXPECT_TRUE(request.at("temperature_last").get<bool>());
    EXPECT_TRUE(request.at("auto_max_new_tokens").get<bool>());
    EXPECT_TRUE(request.at("add_bos_token").get<bool>());
    EXPECT_FALSE(request.at("skip_special_tokens").get<bool>());
    EXPECT_TRUE(request.at("static_cache").get<bool>());
    EXPECT_EQ(request.at("truncation_length").get<int>(), 2048);
    EXPECT_EQ(request.at("sampler_priority").get<std::vector<std::string>>(), (std::vector<std::string>{ "top_p", "temperature" }));
    EXPECT_EQ(request.at("custom_token_bans"), "forbidden");
    EXPECT_EQ(request.at("grammar_string"), "root ::= \"ok\"");

    CommandLineArgs chat_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--generation-mode", "chat-completions",
        "--text-generation-webui-negative-prompt", "avoid" };
    hermit::Config chat_cfg{};
    ASSERT_EQ(hermit::command_line::Parse(chat_args.argc(), chat_args.argv(), chat_cfg), hermit::command_line::ParseResult::kSuccess);
    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "prompt"}} });
    const nlohmann::json chat_request = chat_cfg.llm.backend->GetRequestForChatCompletions(messages);
    EXPECT_EQ(chat_request.at("negative_prompt"), "avoid");

    CommandLineArgs count_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-response-count", "1" };
    hermit::Config count_cfg{};
    ASSERT_EQ(hermit::command_line::Parse(count_args.argc(), count_args.argv(), count_cfg), hermit::command_line::ParseResult::kSuccess);
    const nlohmann::json count_request = count_cfg.llm.backend->GetRequestForCompletions(
        "prompt", count_cfg.llm.backend->GetMaxTokens());
    EXPECT_EQ(count_request.at("n"), 1);

    CommandLineArgs stream_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--generation-mode", "completions", "--text-generation-webui-stream" };
    hermit::Config stream_cfg{};
    ASSERT_EQ(hermit::command_line::Parse(stream_args.argc(), stream_args.argv(), stream_cfg), hermit::command_line::ParseResult::kSuccess);
    const nlohmann::json stream_request = stream_cfg.llm.backend->GetRequestForCompletions("prompt", stream_cfg.llm.backend->GetMaxTokens());
    EXPECT_TRUE(stream_request.at("stream").get<bool>());
    EXPECT_FALSE(stream_request.contains("n"));
}

TEST(ParseCommandLine, accepts_one_text_generation_webui_response_with_streaming)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--generation-mode", "completions", "--text-generation-webui-stream", "--text-generation-webui-response-count", "1" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
}

TEST(ParseCommandLine, uses_descriptive_stable_diffusion_iteration_count)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-prompt", "test image", "--stable-diffusion-webui-iteration-count", "2" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.stable_diffusion.common.n_iter, 2);

    CommandLineArgs removed_option_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-prompt", "test image", "--stable-diffusion-webui-n-iter", "2" };
    hermit::Config removed_option_cfg;
    EXPECT_EQ(hermit::command_line::Parse(removed_option_args.argc(), removed_option_args.argv(), removed_option_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_model_list_routes_for_local_llm_backends)
{
    const std::vector<std::tuple<std::string, std::string, std::string>> backends
    {
        { "lm-studio", "1234", "/api/v1/models" },
        { "llama-cpp", "9931", "/v1/models" },
        { "vllm", "8000", "/v1/models" },
        { "ollama", "11434", "/api/tags" },
        { "koboldcpp", "5001", "/api/tags" },
        { "text-generation-webui", "5000", "/v1/internal/model/list" }
    };

    for (const auto& [name, port, target] : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", name };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << name;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListModels) << name;
        EXPECT_EQ(cfg.llm.backend_name, name) << name;
        EXPECT_EQ(cfg.backend_connection.port, port) << name;
        EXPECT_EQ(cfg.llm.models_target, target) << name;
    }

    CommandLineArgs override_args{ "Hermit.exe", "models", "list", "--backend", "ollama", "--backend-port", "12000", "--models-target", "/custom/tags" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.backend_connection.port, "12000");
    EXPECT_EQ(override_cfg.llm.models_target, "/custom/tags");

    CommandLineArgs kobold_public_key{ "Hermit.exe", "models", "list", "--backend", "koboldcpp", "--api-key", "password" };
    hermit::Config kobold_public_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kobold_public_key.argc(), kobold_public_key.argv(), kobold_public_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs kobold_custom_auth{ "Hermit.exe", "models", "list", "--backend", "koboldcpp", "--api-key", "password",
        "--models-target", "/api/v1/model" };
    hermit::Config kobold_custom_auth_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kobold_custom_auth.argc(), kobold_custom_auth.argv(), kobold_custom_auth_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(kobold_custom_auth_cfg.llm.models_target, "/api/v1/model");
    EXPECT_EQ(kobold_custom_auth_cfg.backend_connection.api_key, "password");

    CommandLineArgs kobold_public_query{ "Hermit.exe", "models", "list", "--backend", "koboldcpp", "--api-key", "password",
        "--models-target", "/api/tags?filter=loaded" };
    hermit::Config kobold_public_query_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kobold_public_query.argc(), kobold_public_query.argv(), kobold_public_query_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs tg_args{ "Hermit.exe", "models", "list", "--backend", "text-generation-webui" };
    hermit::Config tg_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_args.argc(), tg_args.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(tg_cfg.tg.admin_api_key.empty());
}

TEST(ParseCommandLine, configures_lmstudio_legacy_rest_v0_model_info)
{
    CommandLineArgs args{ "Hermit.exe", "models", "show", "--backend", "lm-studio", "--model", "publisher/model",
        "--http-headers", R"({"X-Proxy-Token":"lm-model"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kShowModel);
    EXPECT_EQ(cfg.llm.backend_name, "lm-studio");
    EXPECT_EQ(cfg.llm.model, "publisher/model");
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"lm-model"})");

    CommandLineArgs missing_model{ "Hermit.exe", "models", "show", "--backend", "lm-studio" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_textgen_openai_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "text-generation-webui", "--api-key", "api-token" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    EXPECT_EQ(cfg.backend_connection.api_key, "api-token");
}

TEST(ParseCommandLine, configures_proxy_headers_for_model_list_operations)
{
    const std::string headers{ R"({"X-Proxy-Token":"model-list"})" };
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", backend, "--http-headers", headers };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << backend;
        EXPECT_EQ(cfg.http_headers, headers) << backend;
    }
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", backend, "--http-headers", headers };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << backend;
        EXPECT_EQ(cfg.http_headers, headers) << backend;
    }
    for (const std::string& backend : { "text-generation-webui", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", "openai-show", "--backend", backend,
            "--model", "example", "--http-headers", headers };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << backend;
        EXPECT_EQ(cfg.http_headers, headers) << backend;
    }
}

TEST(ParseCommandLine, configures_proxy_headers_for_generate_backends)
{
    const std::string headers{ R"({"X-Proxy-Token":"generate"})" };
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers=" + headers + "\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << backend;
    }
}

TEST(ParseCommandLine, configures_proxy_headers_for_backend_specific_generation_operations)
{
    const std::vector<std::tuple<std::string, std::string, std::string>> operations{
        { "completion", "create", "llama-cpp" }, { "infill", "complete", "llama-cpp" },
        { "chat-control", "reasoning-end", "llama-cpp" },
        { "stream-session", "resume", "llama-cpp" }, { "stream-session", "lookup", "llama-cpp" },
        { "stream-session", "cancel", "llama-cpp" },
        { "generation", "stream", "koboldcpp" }, { "generation", "check", "koboldcpp" },
        { "generation", "abort", "koboldcpp" }, { "generation", "logprobs", "koboldcpp" },
        { "native-generate", "create", "ollama" } };
    for (const auto& [command, action, backend] : operations)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers={\"X-Proxy-Token\":\"generation\"}\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << command << " " << action;
    }

    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generation", "check", "llama-cpp") };
    boost::program_options::variables_map values;
    std::istringstream config{ "http-headers={\"X-Proxy-Token\":\"generation\"}\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_proxy_headers_for_web_search_and_fetch)
{
    const std::string headers{ R"({"X-Proxy-Token":"web-search"})" };
    const std::vector<std::tuple<std::string, std::string, std::string>> operations{
        { "web", "search", "koboldcpp" }, { "web", "search", "ollama" }, { "web", "fetch", "ollama" } };
    for (const auto& [command, action, backend] : operations)
    {
        std::vector<std::string> arguments{ "Hermit.exe", command, action, "--backend", backend,
            "--api-key", "test-key", "--http-headers", headers };
        if (action == "search") arguments.insert(arguments.end(), { "--query", "latest release" });
        else arguments.insert(arguments.end(), { "--ollama-web-url", "https://ollama.com" });
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << command << ' ' << action << ' ' << backend;
        EXPECT_EQ(cfg.http_headers, headers) << command << ' ' << action << ' ' << backend;
    }

    for (const auto& [command, action, backend] : operations)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers=" + headers + "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, headers) << command << ' ' << action << ' ' << backend;
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(unsupported_cfg, "web", "search", "lm-studio") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "http-headers=" + headers + "\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config, unsupported_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_proxy_headers_for_textgen_http_operations)
{
    const std::string headers{ R"({"X-Proxy-Token":"textgen-operation"})" };
    const std::vector<std::pair<std::string, std::string>> operations{
        { "usage", "show" }, { "moderations", "create" }, { "images", "generate" },
        { "models", "info" }, { "models", "load" }, { "models", "unload" },
        { "generation", "stop" }, { "logits", "get" }, { "chat-prompt", "create" },
        { "loras", "list" }, { "loras", "load" }, { "loras", "unload" } };
    for (const auto& [command, action] : operations)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, "text-generation-webui") };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers=" + headers + "\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << command << " " << action;
    }

    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "models", "info", "ollama") };
    boost::program_options::variables_map values;
    std::istringstream config{ "http-headers=" + headers + "\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_textgen_openai_model_detail)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-show", "--backend", "text-generation-webui", "--model", "loaded-model",
        "--api-key", "api-token", "--http-headers", R"({"X-Proxy-Token":"model-detail"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetOpenAiModel);
    EXPECT_EQ(cfg.llm.model, "loaded-model");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    EXPECT_EQ(cfg.backend_connection.api_key, "api-token");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"model-detail"})");

    CommandLineArgs missing_model{ "Hermit.exe", "models", "openai-show", "--backend", "text-generation-webui" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_openai_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "lm-studio", "--api-key", "api-token" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.llm.backend_name, "lm-studio");
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    CommandLineArgs koboldcpp_args{ "Hermit.exe", "messages", "create", "--backend", "koboldcpp", "--api-key", "kobold-token",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config koboldcpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_args.argc(), koboldcpp_args.argv(), koboldcpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(koboldcpp_cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(koboldcpp_cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.backend_connection.api_key, "api-token");
}

TEST(ParseCommandLine, configures_koboldcpp_openai_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "koboldcpp" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    CommandLineArgs with_api_key{ "Hermit.exe", "models", "openai-list", "--backend", "koboldcpp", "--api-key", "password" };
    hermit::Config with_api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(with_api_key.argc(), with_api_key.argv(), with_api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_api_key_for_public_koboldcpp_model_operations)
{
    const std::vector<std::vector<std::string>> arguments{
        { "Hermit.exe", "models", "info", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "max-length", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "max-context-length", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "soft-prompt", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "soft-prompts-list", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "version", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "true-max-context-length", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "performance", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "preloadstory", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "show", "--backend", "koboldcpp", "--model", "example", "--api-key", "password" },
        { "Hermit.exe", "models", "running", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "ollama-version", "--backend", "koboldcpp", "--api-key", "password" }
    };
    for (const auto& values : arguments)
    {
        CommandLineArgs args{ values };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << values[2];
    }

    CommandLineArgs protected_model{ "Hermit.exe", "models", "model", "--backend", "koboldcpp", "--api-key", "password" };
    hermit::Config protected_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(protected_model.argc(), protected_model.argv(), protected_model_cfg),
        hermit::command_line::ParseResult::kSuccess);
}

TEST(ParseCommandLine, configures_koboldcpp_admin_config_reload)
{
    CommandLineArgs args{ "Hermit.exe", "models", "reload-config", "--backend", "koboldcpp", "--koboldcpp-config-filename", "model.kcpps",
        "--model-action-json", R"({"baseconfig":"base.kcpps"})", "--api-key", "admin-password",
        "--http-headers", R"({"X-Proxy-Token":"admin"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kReloadKcConfig);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.kc.config_filename, "model.kcpps");
    EXPECT_EQ(cfg.llm.model_action_options, R"({"baseconfig":"base.kcpps"})");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.backend_connection.api_key, "admin-password");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"admin"})");

    CommandLineArgs missing_filename{ "Hermit.exe", "models", "reload-config", "--backend", "koboldcpp" };
    hermit::Config missing_filename_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_filename.argc(), missing_filename.argv(), missing_filename_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_admin_option_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "admin-list", "--backend", "koboldcpp", "--api-key", "admin-password",
        "--http-headers", R"({"X-Proxy-Token":"admin"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListKcAdminOptions);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.backend_connection.api_key, "admin-password");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"admin"})");

    CommandLineArgs missing_password{ "Hermit.exe", "models", "admin-list", "--backend", "koboldcpp" };
    hermit::Config missing_password_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_password.argc(), missing_password.argv(), missing_password_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_admin_state_operations)
{
    for (const auto& [action, options] : std::vector<std::pair<std::string, std::string>>{
        { "check", "" }, { "save", R"({"slot":0})" }, { "load", R"({"slot":1})" }, { "clear", "" } })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "admin-state", action, "--backend", "koboldcpp",
            "--api-key", "admin-password", "--http-headers", R"({"X-Proxy-Token":"admin"})" };
        if (!options.empty())
        {
            arguments.push_back("--request-json");
            arguments.push_back(options);
        }
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageKcAdminState) << action;
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.llm.api_options, options);
        EXPECT_EQ(cfg.backend_connection.port, "5001");
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"admin"})");
    }

    CommandLineArgs missing_slot{ "Hermit.exe", "admin-state", "save", "--backend", "koboldcpp", "--api-key", "admin-password" };
    hermit::Config missing_slot_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_slot.argc(), missing_slot.argv(), missing_slot_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_password{ "Hermit.exe", "admin-state", "clear", "--backend", "koboldcpp" };
    hermit::Config missing_password_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_password.argc(), missing_password.argv(), missing_password_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs overridden_path{ "Hermit.exe", "admin-state", "check", "--backend", "koboldcpp", "--api-key", "admin-password",
        "--http-path", "/api/admin/save_state" };
    hermit::Config overridden_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(overridden_path.argc(), overridden_path.argv(), overridden_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_openai_model_routes)
{
    CommandLineArgs list_args{ "Hermit.exe", "models", "openai-list", "--backend", "ollama" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(list_cfg.backend_connection.port, "11434");

    CommandLineArgs detail_args{ "Hermit.exe", "models", "openai-show", "--backend", "ollama",
        "--model", "publisher/model", "--http-headers", R"({"X-Proxy-Token":"model-detail"})" };
    hermit::Config detail_cfg;
    EXPECT_EQ(hermit::command_line::Parse(detail_args.argc(), detail_args.argv(), detail_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(detail_cfg.command_mode, hermit::CommandMode::kGetOpenAiModel);
    EXPECT_EQ(detail_cfg.llm.model, "publisher/model");
    EXPECT_EQ(detail_cfg.backend_connection.port, "11434");
    EXPECT_EQ(detail_cfg.http_headers, R"({"X-Proxy-Token":"model-detail"})");

    CommandLineArgs missing_model{ "Hermit.exe", "models", "openai-show", "--backend", "ollama" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_native_generation_sampling)
{
    CommandLineArgs defaults_args{ "Hermit.exe", "generate", "--backend", "ollama", "--prompt", "hello" };
    hermit::Config defaults_cfg;
    ASSERT_EQ(hermit::command_line::Parse(defaults_args.argc(), defaults_args.argv(), defaults_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(defaults_cfg.kc.ollama_generation.num_ctx.has_value());
    EXPECT_FALSE(defaults_cfg.kc.ollama_generation.num_batch.has_value());
    EXPECT_FALSE(defaults_cfg.kc.ollama_generation.num_gpu.has_value());
    EXPECT_FALSE(defaults_cfg.kc.ollama_generation.main_gpu.has_value());
    EXPECT_FALSE(defaults_cfg.kc.ollama_generation.use_mmap.has_value());
    EXPECT_FALSE(defaults_cfg.kc.ollama_generation.num_keep.has_value());
    EXPECT_FALSE(defaults_cfg.kc.ollama_generation.draft_num_predict.has_value());
    EXPECT_FALSE(defaults_cfg.kc.ollama_generation.repeat_penalty.has_value());

    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama",
        "--ollama-num-ctx", "8192", "--ollama-num-batch", "512", "--ollama-num-gpu", "-1",
        "--ollama-main-gpu", "1", "--ollama-use-mmap=false", "--ollama-num-thread", "8",
        "--ollama-num-keep", "-1", "--ollama-draft-num-predict", "4",
        "--top-k", "40", "--min-p", "0.05", "--ollama-repeat-last-n", "32", "--prompt", "hello",
        "--ollama-repeat-penalty", "1.1" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.kc.ollama_generation.num_ctx, 8192);
    EXPECT_EQ(cfg.kc.ollama_generation.num_batch, 512);
    EXPECT_EQ(cfg.kc.ollama_generation.num_gpu, -1);
    EXPECT_EQ(cfg.kc.ollama_generation.main_gpu, 1);
    EXPECT_EQ(cfg.kc.ollama_generation.use_mmap, false);
    EXPECT_EQ(cfg.kc.ollama_generation.num_thread, 8);
    EXPECT_EQ(cfg.kc.ollama_generation.num_keep, -1);
    EXPECT_EQ(cfg.kc.ollama_generation.draft_num_predict, 4);
    EXPECT_EQ(cfg.kc.ollama_generation.top_k, 40);
    EXPECT_DOUBLE_EQ(cfg.kc.ollama_generation.min_p.value(), 0.05);
    EXPECT_EQ(cfg.kc.ollama_generation.repeat_last_n, 32);
    EXPECT_DOUBLE_EQ(cfg.kc.ollama_generation.repeat_penalty.value(), 1.1);

    CommandLineArgs enabled_mmap_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-use-mmap" };
    hermit::Config enabled_mmap_cfg;
    EXPECT_EQ(hermit::command_line::Parse(enabled_mmap_args.argc(), enabled_mmap_args.argv(), enabled_mmap_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(enabled_mmap_cfg.kc.ollama_generation.use_mmap, true);

    CommandLineArgs minimum_context_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-num-ctx", "1" };
    hermit::Config minimum_context_cfg;
    EXPECT_EQ(hermit::command_line::Parse(minimum_context_args.argc(), minimum_context_args.argv(), minimum_context_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(minimum_context_cfg.kc.ollama_generation.num_ctx, 1);

    hermit::Config ini_cfg;
    const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "generate", "", "ollama") };
    boost::program_options::variables_map ini_values;
    std::istringstream ini_stream{ "ollama-num-ctx=4096\nollama-num-batch=512\nollama-num-gpu=0\nollama-main-gpu=0\nollama-use-mmap=true\nollama-num-thread=0\nollama-num-keep=4\nollama-draft-num-predict=4\nollama-repeat-last-n=24\nollama-repeat-penalty=1.25\nmin-p=0.05\ntop-k=24\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(ini_options, ini_stream, ini_values));
    boost::program_options::notify(ini_values);
    EXPECT_EQ(ini_cfg.kc.ollama_generation.num_ctx, 4096);
    EXPECT_EQ(ini_cfg.kc.ollama_generation.num_batch, 512);
    EXPECT_EQ(ini_cfg.kc.ollama_generation.num_gpu, 0);
    EXPECT_EQ(ini_cfg.kc.ollama_generation.main_gpu, 0);
    EXPECT_EQ(ini_cfg.kc.ollama_generation.use_mmap, true);
    EXPECT_EQ(ini_cfg.kc.ollama_generation.num_thread, 0);
    EXPECT_EQ(ini_cfg.kc.ollama_generation.num_keep, 4);
    EXPECT_EQ(ini_cfg.kc.ollama_generation.draft_num_predict, 4);
    EXPECT_EQ(ini_cfg.kc.ollama_generation.repeat_last_n, 24);
    EXPECT_DOUBLE_EQ(ini_cfg.kc.ollama_generation.repeat_penalty.value(), 1.25);
    EXPECT_DOUBLE_EQ(ini_cfg.kc.ollama_generation.min_p.value(), 0.05);
    EXPECT_EQ(ini_cfg.kc.ollama_generation.top_k, 24);

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "models", "list", "ollama") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_stream{ "ollama-num-ctx=4096\nollama-num-batch=512\nollama-num-keep=4\nollama-repeat-last-n=32\nollama-repeat-penalty=1.1\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_stream, wrong_scope_values),
        boost::program_options::unknown_option);

    boost::program_options::variables_map removed_ini_values;
    std::istringstream removed_ini_stream{ "ollama-min-p=0.05\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(ini_options, removed_ini_stream, removed_ini_values),
        boost::program_options::unknown_option);
    boost::program_options::variables_map removed_top_k_ini_values;
    std::istringstream removed_top_k_ini_stream{ "ollama-top-k=40\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(ini_options, removed_top_k_ini_stream, removed_top_k_ini_values),
        boost::program_options::unknown_option);

    for (const auto* removed_option : { "--ollama-mirostat", "--ollama-mirostat-tau",
             "--ollama-mirostat-eta", "--ollama-penalize-newline" })
    {
        CommandLineArgs removed_args{ "Hermit.exe", "generate", "--backend", "ollama", removed_option };
        hermit::Config removed_cfg;
        EXPECT_EQ(hermit::command_line::Parse(removed_args.argc(), removed_args.argv(), removed_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << removed_option;
    }

    CommandLineArgs openai_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--top-k", "40" };
    hermit::Config openai_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_args.argc(), openai_args.argv(), openai_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_min_p_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--min-p", "0.05" };
    hermit::Config openai_min_p_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_min_p_args.argc(), openai_min_p_args.argv(), openai_min_p_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_num_gpu_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--ollama-num-gpu", "0" };
    hermit::Config openai_num_gpu_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_num_gpu_args.argc(), openai_num_gpu_args.argv(), openai_num_gpu_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_main_gpu_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--ollama-main-gpu", "0" };
    hermit::Config openai_main_gpu_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_main_gpu_args.argc(), openai_main_gpu_args.argv(), openai_main_gpu_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_num_batch_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--ollama-num-batch", "512" };
    hermit::Config openai_num_batch_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_num_batch_args.argc(), openai_num_batch_args.argv(), openai_num_batch_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_use_mmap_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--ollama-use-mmap=false" };
    hermit::Config openai_use_mmap_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_use_mmap_args.argc(), openai_use_mmap_args.argv(), openai_use_mmap_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_num_thread_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--ollama-num-thread", "0" };
    hermit::Config openai_num_thread_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_num_thread_args.argc(), openai_num_thread_args.argv(), openai_num_thread_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_typical_p_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--typical-p", "0.65" };
    hermit::Config openai_typical_p_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_typical_p_args.argc(), openai_typical_p_args.argv(), openai_typical_p_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--ollama-top-k", "40" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_num_gpu_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--ollama-num-gpu", "0" };
    hermit::Config unsupported_num_gpu_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_num_gpu_args.argc(), unsupported_num_gpu_args.argv(), unsupported_num_gpu_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_main_gpu_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--ollama-main-gpu", "0" };
    hermit::Config unsupported_main_gpu_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_main_gpu_args.argc(), unsupported_main_gpu_args.argv(), unsupported_main_gpu_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_num_batch_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--ollama-num-batch", "512" };
    hermit::Config unsupported_num_batch_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_num_batch_args.argc(), unsupported_num_batch_args.argv(), unsupported_num_batch_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_use_mmap_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--ollama-use-mmap=false" };
    hermit::Config unsupported_use_mmap_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_use_mmap_args.argc(), unsupported_use_mmap_args.argv(), unsupported_use_mmap_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_num_thread_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--ollama-num-thread", "0" };
    hermit::Config unsupported_num_thread_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_num_thread_args.argc(), unsupported_num_thread_args.argv(), unsupported_num_thread_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_num_keep_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--ollama-num-keep", "-1" };
    hermit::Config openai_num_keep_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_num_keep_args.argc(), openai_num_keep_args.argv(), openai_num_keep_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_num_keep_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--ollama-num-keep", "-1" };
    hermit::Config unsupported_num_keep_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_num_keep_args.argc(), unsupported_num_keep_args.argv(), unsupported_num_keep_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_draft_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--ollama-draft-num-predict", "4" };
    hermit::Config openai_draft_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_draft_args.argc(), openai_draft_args.argv(), openai_draft_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_draft_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--ollama-draft-num-predict", "4" };
    hermit::Config unsupported_draft_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_draft_args.argc(), unsupported_draft_args.argv(), unsupported_draft_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_repeat_last_n_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--ollama-repeat-last-n", "-1" };
    hermit::Config openai_repeat_last_n_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_repeat_last_n_args.argc(), openai_repeat_last_n_args.argv(), openai_repeat_last_n_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_repeat_last_n_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--ollama-repeat-last-n", "-1" };
    hermit::Config unsupported_repeat_last_n_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_repeat_last_n_args.argc(), unsupported_repeat_last_n_args.argv(), unsupported_repeat_last_n_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs openai_repeat_penalty_args{ "Hermit.exe", "generate", "--backend", "ollama", "--completions-target", "/v1/completions",
        "--ollama-repeat-penalty", "1.1" };
    hermit::Config openai_repeat_penalty_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_repeat_penalty_args.argc(), openai_repeat_penalty_args.argv(), openai_repeat_penalty_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_repeat_penalty_args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--ollama-repeat-penalty", "1.1" };
    hermit::Config unsupported_repeat_penalty_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_repeat_penalty_args.argc(), unsupported_repeat_penalty_args.argv(), unsupported_repeat_penalty_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "ollama", "--min-p", "1.1" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs removed_alias_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-min-p", "0.05" };
    hermit::Config removed_alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(removed_alias_args.argc(), removed_alias_args.argv(), removed_alias_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_context_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-num-ctx", "0" };
    hermit::Config invalid_context_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_context_args.argc(), invalid_context_args.argv(), invalid_context_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs negative_context_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-num-ctx", "-1" };
    hermit::Config negative_context_cfg;
    EXPECT_EQ(hermit::command_line::Parse(negative_context_args.argc(), negative_context_args.argv(), negative_context_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    for (const std::string invalid_num_batch : { "0", "-1" })
    {
        CommandLineArgs invalid_num_batch_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-num-batch", invalid_num_batch };
        hermit::Config invalid_num_batch_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_num_batch_args.argc(), invalid_num_batch_args.argv(), invalid_num_batch_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << invalid_num_batch;
    }

    CommandLineArgs invalid_gpu_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-num-gpu", "-2" };
    hermit::Config invalid_gpu_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_gpu_args.argc(), invalid_gpu_args.argv(), invalid_gpu_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    for (const int num_gpu : { 0, 8 })
    {
        CommandLineArgs num_gpu_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-num-gpu", std::to_string(num_gpu) };
        hermit::Config num_gpu_cfg;
        EXPECT_EQ(hermit::command_line::Parse(num_gpu_args.argc(), num_gpu_args.argv(), num_gpu_cfg),
            hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(num_gpu_cfg.kc.ollama_generation.num_gpu, num_gpu);
    }

    CommandLineArgs automatic_thread_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-num-thread", "0" };
    hermit::Config automatic_thread_cfg;
    EXPECT_EQ(hermit::command_line::Parse(automatic_thread_args.argc(), automatic_thread_args.argv(), automatic_thread_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(automatic_thread_cfg.kc.ollama_generation.num_thread, 0);
    CommandLineArgs invalid_thread_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-num-thread", "-1" };
    hermit::Config invalid_thread_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_thread_args.argc(), invalid_thread_args.argv(), invalid_thread_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs zero_keep_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-num-keep", "0" };
    hermit::Config zero_keep_cfg;
    EXPECT_EQ(hermit::command_line::Parse(zero_keep_args.argc(), zero_keep_args.argv(), zero_keep_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(zero_keep_cfg.kc.ollama_generation.num_keep, 0);
    CommandLineArgs invalid_keep_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-num-keep", "-2" };
    hermit::Config invalid_keep_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_keep_args.argc(), invalid_keep_args.argv(), invalid_keep_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs minimum_main_gpu_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-main-gpu", "0" };
    hermit::Config minimum_main_gpu_cfg;
    EXPECT_EQ(hermit::command_line::Parse(minimum_main_gpu_args.argc(), minimum_main_gpu_args.argv(), minimum_main_gpu_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(minimum_main_gpu_cfg.kc.ollama_generation.main_gpu, 0);
    CommandLineArgs invalid_main_gpu_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-main-gpu", "-1" };
    hermit::Config invalid_main_gpu_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_main_gpu_args.argc(), invalid_main_gpu_args.argv(), invalid_main_gpu_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_draft_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-draft-num-predict", "-1" };
    hermit::Config invalid_draft_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_draft_args.argc(), invalid_draft_args.argv(), invalid_draft_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_repeat_last_n_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-repeat-last-n", "-2" };
    hermit::Config invalid_repeat_last_n_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_repeat_last_n_args.argc(), invalid_repeat_last_n_args.argv(), invalid_repeat_last_n_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    for (const std::string invalid_repeat_penalty : { "0", "-0.1", "nan", "inf" })
    {
        CommandLineArgs invalid_repeat_penalty_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-repeat-penalty",
            invalid_repeat_penalty };
        hermit::Config invalid_repeat_penalty_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_repeat_penalty_args.argc(), invalid_repeat_penalty_args.argv(),
            invalid_repeat_penalty_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << invalid_repeat_penalty;
    }
    CommandLineArgs disabled_repeat_last_n_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-repeat-last-n", "0",
        "--prompt", "hello" };
    hermit::Config disabled_repeat_last_n_cfg;
    EXPECT_EQ(hermit::command_line::Parse(disabled_repeat_last_n_args.argc(), disabled_repeat_last_n_args.argv(), disabled_repeat_last_n_cfg),
        hermit::command_line::ParseResult::kSuccess);
    CommandLineArgs context_repeat_last_n_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-repeat-last-n", "-1",
        "--prompt", "hello" };
    hermit::Config context_repeat_last_n_cfg;
    EXPECT_EQ(hermit::command_line::Parse(context_repeat_last_n_args.argc(), context_repeat_last_n_args.argv(), context_repeat_last_n_cfg),
        hermit::command_line::ParseResult::kSuccess);
    CommandLineArgs disabled_draft_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ollama-draft-num-predict", "0" };
    hermit::Config disabled_draft_cfg;
    EXPECT_EQ(hermit::command_line::Parse(disabled_draft_args.argc(), disabled_draft_args.argv(), disabled_draft_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(disabled_draft_cfg.kc.ollama_generation.draft_num_predict, 0);
}

TEST(ParseCommandLine, configures_textgen_embeddings)
{
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "text-generation-webui",
        "--http-headers", R"({"X-Proxy-Token":"embedding"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateEmbeddings);
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    EXPECT_EQ(cfg.llm.embedding_target, "/v1/embeddings");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"embedding"})");

    CommandLineArgs model_args{ "Hermit.exe", "embeddings", "create", "--backend", "text-generation-webui", "--model", "ignored-model" };
    hermit::Config model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(model_args.argc(), model_args.argv(), model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs token_id_args{ "Hermit.exe", "embeddings", "create", "--backend", "text-generation-webui",
        "--embedding-token-ids", "[1,2,3]" };
    hermit::Config token_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(token_id_args.argc(), token_id_args.argv(), token_id_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(token_id_cfg.llm.embedding_token_ids, "[1,2,3]");

    CommandLineArgs vllm_token_id_args{ "Hermit.exe", "embeddings", "create", "--backend", "vllm", "--model", "embed-model",
        "--embedding-token-ids", "[[11,12],[21,22,23]]" };
    hermit::Config vllm_token_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_token_id_args.argc(), vllm_token_id_args.argv(), vllm_token_id_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_token_id_cfg.llm.embedding_token_ids, "[[11,12],[21,22,23]]");
    EXPECT_EQ(vllm_token_id_cfg.llm.embedding_target, "/v1/embeddings");

    CommandLineArgs unsupported_args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama",
        "--model", "nomic-embed-text", "--embedding-token-ids", "[1,2,3]" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs old_option_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-presence-penalty", "0.5" };
    hermit::Config old_option_cfg;
    EXPECT_EQ(hermit::command_line::Parse(old_option_args.argc(), old_option_args.argv(), old_option_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_embedding_token_ids_ini_for_supported_backends)
{
    const std::string token_ids{ "[[11,12],[21,22,23]]" };
    for (const std::string& backend : { "text-generation-webui", "vllm" })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "embeddings", "create", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "embedding-token-ids=" + token_ids + "\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << backend;
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.llm.embedding_token_ids, token_ids) << backend;
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(
        unsupported_cfg, "embeddings", "create", "ollama") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "embedding-token-ids=[1,2]\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config, unsupported_values),
        boost::program_options::unknown_option);
}

struct HelpOptionTest : testing::TestWithParam<const char*> {};

TEST_P(HelpOptionTest, help)
{
    const char* option{ GetParam() };
    CommandLineArgs args{ "Hermit.exe", option };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    hermit::command_line::ParseResult result{};
    hermit::Config cfg;
    EXPECT_NO_THROW({
        result = hermit::command_line::Parse(args.argc(), args.argv(), cfg);
        });
    EXPECT_EQ(result, hermit::command_line::ParseResult::kHelp);

    const std::string cout_output{ cout.str() };
    EXPECT_THAT(cout_output, testing::HasSubstr("使い方:"));
}

INSTANTIATE_TEST_SUITE_P(
    parse,
    HelpOptionTest,
    testing::Values("--help", "-h")
);

TEST(parse, unrecognised_options)
{
    CommandLineArgs args{ "Hermit.exe", "--unrecognised-option" };
    const ScopedOstreamRedirect cerr{ boost::nowide::cerr };

    hermit::command_line::ParseResult result{};
    hermit::Config cfg;
    result = hermit::command_line::Parse(args.argc(), args.argv(), cfg);
    EXPECT_EQ(result, hermit::command_line::ParseResult::kProgramOptionsError);

    const std::string cerr_output{ cerr.str() };
    EXPECT_THAT(cerr_output, testing::HasSubstr("unrecognised option"));
    EXPECT_EQ(cerr_output.find("--unrecognised-option"), std::string::npos);
    EXPECT_THAT(cerr_output, testing::HasSubstr("--help"));
}

TEST(parse, rejects_invalid_backend_modes)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "not-a-backend" };
    const ScopedOstreamRedirect cerr{ boost::nowide::cerr };
    hermit::Config cfg;

    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(parse, rejects_backend_for_png_extract)
{
    CommandLineArgs args{ "Hermit.exe", "png", "extract", "--backend", "vllm" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}
TEST(parse, rejects_legacy_mode_cli_syntax)
{
    for (const std::vector<std::string>& values : {
        std::vector<std::string>{ "Hermit.exe", "--mode", "text-generation-webui" }
    })
    {
        CommandLineArgs args{ values };
        const ScopedOstreamRedirect cerr{ boost::nowide::cerr };
        hermit::Config cfg;
        const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };
        EXPECT_EQ(result, hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(test_exception_safe_main, unrecognised_option)
{
    CommandLineArgs args{ "Hermit.exe", "--unrecognised-option" };
    const ScopedOstreamRedirect cerr{ boost::nowide::cerr };

    int result{};
    EXPECT_NO_THROW({
        result = hermit::ExceptionSafeMain(args.argc(), args.argv());
        });
    EXPECT_NE(result, 0);
}

