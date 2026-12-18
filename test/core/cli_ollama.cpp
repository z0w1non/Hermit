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
#include "core/cli_test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ParseCommandLine, rejects_duplicate_dedicated_json_options_as_usage_errors)
{
    CommandLineArgs args{ "hermit.exe", "models", "show", "--backend", "ollama", "--model", "fixture",
        "--ollama-model-info-json", R"({"verbose":false,"verbose":true})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_model_details_and_running_models)
{
    CommandLineArgs show_args{ "Hermit.exe", "models", "show", "--backend", "ollama", "--model", "gemma4",
        "--ollama-model-info-target", "/proxy/ollama/show", "--ollama-model-info-json",
        R"({"verbose":true,"all_manifests":true})", "--http-headers", R"({"X-Proxy-Token":"ollama"})" };
    hermit::Config show_cfg;
    EXPECT_EQ(hermit::command_line::Parse(show_args.argc(), show_args.argv(), show_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(show_cfg.command_mode, hermit::CommandMode::kShowModel);
    EXPECT_EQ(show_cfg.backend_connection.port, "11434");
    EXPECT_EQ(show_cfg.ollama.model_info_target, "/proxy/ollama/show");
    EXPECT_EQ(show_cfg.ollama.model_info_options, R"({"verbose":true,"all_manifests":true})");
    EXPECT_EQ(show_cfg.http_headers, R"({"X-Proxy-Token":"ollama"})");

    CommandLineArgs running_args{ "Hermit.exe", "models", "running", "--backend", "ollama", "--http-headers",
        R"({"X-Proxy-Token":"ollama"})" };
    hermit::Config running_cfg;
    EXPECT_EQ(hermit::command_line::Parse(running_args.argc(), running_args.argv(), running_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(running_cfg.command_mode, hermit::CommandMode::kListRunningModels);
    EXPECT_EQ(running_cfg.ollama.running_models_target, "/api/ps");
    EXPECT_EQ(running_cfg.http_headers, R"({"X-Proxy-Token":"ollama"})");

    CommandLineArgs running_target_args{ "Hermit.exe", "models", "running", "--backend", "ollama",
        "--ollama-running-models-target", "/proxy/ollama/ps" };
    hermit::Config running_target_cfg;
    EXPECT_EQ(hermit::command_line::Parse(running_target_args.argc(), running_target_args.argv(), running_target_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(running_target_cfg.ollama.running_models_target, "/proxy/ollama/ps");

    CommandLineArgs version_args{ "Hermit.exe", "models", "version", "--backend", "ollama", "--http-headers",
        R"({"X-Proxy-Token":"ollama"})" };
    hermit::Config version_cfg;
    EXPECT_EQ(hermit::command_line::Parse(version_args.argc(), version_args.argv(), version_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(version_cfg.command_mode, hermit::CommandMode::kGetOllamaVersion);
    EXPECT_EQ(version_cfg.backend_connection.port, "11434");
    EXPECT_EQ(version_cfg.http_headers, R"({"X-Proxy-Token":"ollama"})");

    CommandLineArgs recommendations_args{ "Hermit.exe", "models", "recommendations", "--backend", "ollama", "--backend-port", "12345",
        "--http-headers", R"({"X-Proxy-Token":"recommendations"})" };
    hermit::Config recommendations_cfg;
    EXPECT_EQ(hermit::command_line::Parse(recommendations_args.argc(), recommendations_args.argv(), recommendations_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(recommendations_cfg.command_mode, hermit::CommandMode::kListOllamaModelRecommendations);
    EXPECT_EQ(recommendations_cfg.backend_connection.port, "12345");
    EXPECT_EQ(recommendations_cfg.http_headers, R"({"X-Proxy-Token":"recommendations"})");
}

TEST(ParseCommandLine, configures_ollama_running_models_target_from_ini)
{
    hermit::Config running_cfg;
    const auto running_options{ hermit::command_line::MakeOptionsDescription(running_cfg, "models", "running", "ollama") };
    boost::program_options::variables_map running_values;
    std::istringstream running_config{ "ollama-running-models-target=/proxy/ollama/ps\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(running_options, running_config, running_values));
    boost::program_options::notify(running_values);
    EXPECT_EQ(running_cfg.ollama.running_models_target, "/proxy/ollama/ps");

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "models", "list", "ollama") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "ollama-running-models-target=/proxy/ollama/ps\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_ollama_cloud_usage_and_balance)
{
    CommandLineArgs usage_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-usage-range", "24h", "--ollama-usage-scope", "team", "--ollama-usage-group-by", "model",
        "--http-headers", R"({"X-Proxy-Token":"usage"})" };
    hermit::Config usage_cfg;
    EXPECT_EQ(hermit::command_line::Parse(usage_args.argc(), usage_args.argv(), usage_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(usage_cfg.command_mode, hermit::CommandMode::kGetOllamaUsage);
    EXPECT_EQ(usage_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(usage_cfg.backend_connection.host, "https://ollama.com");
    EXPECT_EQ(usage_cfg.backend_connection.port, "443");
    EXPECT_EQ(usage_cfg.ollama.usage_range, "24h");
    EXPECT_EQ(usage_cfg.ollama.usage_scope, "team");
    EXPECT_EQ(usage_cfg.ollama.usage_group_by, "model");
    EXPECT_EQ(usage_cfg.http_headers, R"({"X-Proxy-Token":"usage"})");

    CommandLineArgs balance_args{ "Hermit.exe", "balance", "show", "--backend", "ollama", "--api-key", "test-key",
        "--http-headers", R"({"X-Proxy-Token":"balance"})" };
    hermit::Config balance_cfg;
    EXPECT_EQ(hermit::command_line::Parse(balance_args.argc(), balance_args.argv(), balance_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(balance_cfg.command_mode, hermit::CommandMode::kGetOllamaBalance);
    EXPECT_EQ(balance_cfg.backend_connection.host, "https://ollama.com");
    EXPECT_EQ(balance_cfg.backend_connection.port, "443");
    EXPECT_EQ(balance_cfg.http_headers, R"({"X-Proxy-Token":"balance"})");
}

TEST(ParseCommandLine, configures_ollama_usage_range_values_and_ini_scope)
{
    for (const std::string range : { "24h", "7d", "30d" })
    {
        CommandLineArgs args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
            "--ollama-usage-range", range };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << range;
        EXPECT_EQ(cfg.ollama.usage_range, range);
    }

    for (const std::string range : { "", "1d", "90d", "7D" })
    {
        CommandLineArgs args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
            "--ollama-usage-range", range };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << range;
    }

    hermit::Config defaults_cfg;
    CommandLineArgs defaults_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key" };
    ASSERT_EQ(hermit::command_line::Parse(defaults_args.argc(), defaults_args.argv(), defaults_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(defaults_cfg.ollama.usage_range, "7d");

    hermit::Config ini_cfg;
    const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "usage", "show", "ollama") };
    boost::program_options::variables_map ini_values;
    std::istringstream ini_config{ "ollama-usage-range=30d\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(ini_options, ini_config, ini_values));
    boost::program_options::notify(ini_values);
    EXPECT_EQ(ini_cfg.ollama.usage_range, "30d");

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "balance", "show", "ollama") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "ollama-usage-range=30d\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_ollama_usage_scope_values_and_ini_scope)
{
    for (const std::string scope : { "self", "team" })
    {
        CommandLineArgs args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
            "--ollama-usage-scope", scope };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << scope;
        EXPECT_EQ(cfg.ollama.usage_scope, scope);
    }

    for (const std::string scope : { "", "user", "Team" })
    {
        CommandLineArgs args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
            "--ollama-usage-scope", scope };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << scope;
    }

    hermit::Config defaults_cfg;
    CommandLineArgs defaults_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key" };
    ASSERT_EQ(hermit::command_line::Parse(defaults_args.argc(), defaults_args.argv(), defaults_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(defaults_cfg.ollama.usage_scope, "self");

    hermit::Config ini_cfg;
    const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "usage", "show", "ollama") };
    boost::program_options::variables_map ini_values;
    std::istringstream ini_config{ "ollama-usage-scope=team\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(ini_options, ini_config, ini_values));
    boost::program_options::notify(ini_values);
    EXPECT_EQ(ini_cfg.ollama.usage_scope, "team");

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "balance", "show", "ollama") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "ollama-usage-scope=team\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_ollama_usage_group_by_values_and_ini_scope)
{
    CommandLineArgs default_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key" };
    hermit::Config default_cfg;
    ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(default_cfg.ollama.usage_group_by.empty());

    CommandLineArgs model_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-usage-group-by", "model" };
    hermit::Config model_cfg;
    ASSERT_EQ(hermit::command_line::Parse(model_args.argc(), model_args.argv(), model_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(model_cfg.ollama.usage_group_by, "model");

    CommandLineArgs empty_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-usage-group-by", "" };
    hermit::Config empty_cfg;
    ASSERT_EQ(hermit::command_line::Parse(empty_args.argc(), empty_args.argv(), empty_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(empty_cfg.ollama.usage_group_by.empty());

    for (const std::string value : { "name", "provider", "Model" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
            "--ollama-usage-group-by", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    hermit::Config ini_cfg;
    const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "usage", "show", "ollama") };
    boost::program_options::variables_map ini_values;
    std::istringstream ini_config{ "ollama-usage-group-by=model\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(ini_options, ini_config, ini_values));
    boost::program_options::notify(ini_values);
    EXPECT_EQ(ini_cfg.ollama.usage_group_by, "model");

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "balance", "show", "ollama") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "ollama-usage-group-by=model\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, maps_ollama_cloud_usage_cli_options_to_request)
{
    CommandLineArgs args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-usage-range", "24h", "--ollama-usage-scope", "team", "--ollama-usage-group-by", "model",
        "--http-headers", R"({"X-Proxy-Token":"usage-cli"})" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);

    const std::string response_body{ R"({"range":"24h","scope":"team","granularity":"hour","group_by":"model","from":"2026-12-01T02:00:00Z","until":"2026-12-01T02:30:00Z","totals":{"request_count":0,"usage_usd":0,"input_tokens":0,"cached_input_tokens":0,"output_tokens":0,"groups":[]},"buckets":[]})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "ollama.com");
        EXPECT_EQ(request.port, "443");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.target, "/api/usage?range=24h&scope=team&group_by=model");
        EXPECT_EQ(request.options.authorization, "Bearer test-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "usage-cli");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };

    EXPECT_EQ(hermit::llm::GetOllamaUsage(cfg, executor), response_body);
}

TEST(ParseCommandLine, configures_textgen_billing_usage)
{
    CommandLineArgs args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui", "--backend-port", "5100",
        "--text-generation-webui-usage-start-date", "2026-11-01", "--text-generation-webui-usage-end-date", "2026-11-28" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetTgBillingUsage);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5100");
    EXPECT_EQ(cfg.tg.billing_start_date, "2026-11-01");
    EXPECT_EQ(cfg.tg.billing_end_date, "2026-11-28");

    CommandLineArgs default_args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui" };
    hermit::Config default_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(default_cfg.backend_connection.port, "5000");

    for (const std::string invalid_date : { "2026-2-01", "2026/02/01", "2026-02-30", "0000-01-01" })
    {
        CommandLineArgs invalid_start_args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui",
            "--text-generation-webui-usage-start-date", invalid_date };
        hermit::Config invalid_start_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_start_args.argc(), invalid_start_args.argv(), invalid_start_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << invalid_date;

        CommandLineArgs invalid_end_args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui",
            "--text-generation-webui-usage-end-date", invalid_date };
        hermit::Config invalid_end_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_end_args.argc(), invalid_end_args.argv(), invalid_end_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << invalid_date;
    }

    CommandLineArgs invalid_args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui", "--ollama-usage-range", "30d" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_backend_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
        "--text-generation-webui-usage-start-date", "2026-11-01" };
    hermit::Config invalid_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_backend_args.argc(), invalid_backend_args.argv(), invalid_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_local_cloud_status)
{
    CommandLineArgs args{ "Hermit.exe", "cloud", "status", "--backend", "ollama", "--http-headers",
        R"({"X-Proxy-Token":"cloud-status"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetOllamaCloudStatus);
    EXPECT_EQ(cfg.llm.backend_name, "ollama");
    EXPECT_EQ(cfg.backend_connection.port, "11434");
    EXPECT_TRUE(cfg.backend_connection.api_key.empty());
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"cloud-status"})");
}

TEST(ParseCommandLine, configures_ollama_account_operations)
{
    CommandLineArgs show_args{ "Hermit.exe", "account", "show", "--backend", "ollama" };
    hermit::Config show_cfg;
    EXPECT_EQ(hermit::command_line::Parse(show_args.argc(), show_args.argv(), show_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(show_cfg.command_mode, hermit::CommandMode::kGetOllamaAccount);
    EXPECT_EQ(show_cfg.backend_connection.port, "11434");

    CommandLineArgs signout_args{ "Hermit.exe", "account", "signout", "--backend", "ollama" };
    hermit::Config signout_cfg;
    EXPECT_EQ(hermit::command_line::Parse(signout_args.argc(), signout_args.argv(), signout_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(signout_cfg.command_mode, hermit::CommandMode::kSignoutOllamaAccount);

    CommandLineArgs disconnect_args{ "Hermit.exe", "account", "disconnect", "--backend", "ollama",
        "--ollama-account-encoded-key", "key/with reserved" };
    hermit::Config disconnect_cfg;
    EXPECT_EQ(hermit::command_line::Parse(disconnect_args.argc(), disconnect_args.argv(), disconnect_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(disconnect_cfg.command_mode, hermit::CommandMode::kDisconnectOllamaAccount);
    EXPECT_EQ(disconnect_cfg.ollama.account_encoded_key, "key/with reserved");
    EXPECT_EQ(disconnect_cfg.backend_connection.port, "11434");

    CommandLineArgs missing_key_args{ "Hermit.exe", "account", "disconnect", "--backend", "ollama" };
    hermit::Config missing_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_key_args.argc(), missing_key_args.argv(), missing_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_args{ "Hermit.exe", "account", "show", "--backend", "text-generation-webui" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_blob_operations)
{
    const std::string digest{ "sha256:" + std::string(64, 'a') };
    CommandLineArgs exists_args{ "Hermit.exe", "blobs", "exists", "--backend", "ollama", "--ollama-blob-digest", digest };
    hermit::Config exists_cfg;
    EXPECT_EQ(hermit::command_line::Parse(exists_args.argc(), exists_args.argv(), exists_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(exists_cfg.command_mode, hermit::CommandMode::kCheckOllamaBlob);
    EXPECT_EQ(exists_cfg.backend_connection.port, "11434");

    CommandLineArgs create_args{ "Hermit.exe", "blobs", "create", "--backend", "ollama", "--ollama-blob-digest", digest,
        "--request-body-file", "weights.bin" };
    hermit::Config create_cfg;
    EXPECT_EQ(hermit::command_line::Parse(create_args.argc(), create_args.argv(), create_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(create_cfg.command_mode, hermit::CommandMode::kCreateOllamaBlob);
    EXPECT_EQ(create_cfg.llm.api_body_file, "weights.bin");

    CommandLineArgs invalid_digest_args{ "Hermit.exe", "blobs", "exists", "--backend", "ollama", "--ollama-blob-digest", "sha256:../escape" };
    hermit::Config invalid_digest_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_digest_args.argc(), invalid_digest_args.argv(), invalid_digest_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    const std::string upper_digest{ "sha256:" + std::string(64, 'A') };
    CommandLineArgs upper_digest_args{ "Hermit.exe", "blobs", "exists", "--backend", "ollama", "--ollama-blob-digest", upper_digest };
    hermit::Config upper_digest_cfg;
    EXPECT_EQ(hermit::command_line::Parse(upper_digest_args.argc(), upper_digest_args.argv(), upper_digest_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_digest_args{ "Hermit.exe", "blobs", "exists", "--backend", "ollama" };
    hermit::Config missing_digest_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_digest_args.argc(), missing_digest_args.argv(), missing_digest_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_body_args{ "Hermit.exe", "blobs", "create", "--backend", "ollama", "--ollama-blob-digest", digest };
    hermit::Config missing_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_body_args.argc(), missing_body_args.argv(), missing_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body_on_exists_args{ "Hermit.exe", "blobs", "exists", "--backend", "ollama", "--ollama-blob-digest", digest,
        "--request-body-file", "weights.bin" };
    hermit::Config body_on_exists_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body_on_exists_args.argc(), body_on_exists_args.argv(), body_on_exists_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body_on_models_list_args{ "Hermit.exe", "models", "list", "--backend", "ollama", "--request-body-file", "weights.bin" };
    hermit::Config body_on_models_list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body_on_models_list_args.argc(), body_on_models_list_args.argv(), body_on_models_list_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_blob_digest_from_ini)
{
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "blobs", "exists", "ollama") };
    boost::program_options::variables_map values;
    const std::string digest{ "sha256:" + std::string(64, 'a') };
    std::istringstream config{ "ollama-blob-digest=" + digest + "\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.ollama.blob_digest, digest);

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "blobs", "create", "ollama") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_config;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_config, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_TRUE(defaults_cfg.ollama.blob_digest.empty());

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "models", "list", "ollama") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "ollama-blob-digest=" + digest + "\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_ollama_hosted_web_search_and_fetch)
{
    CommandLineArgs search_args{ "Hermit.exe", "web", "search", "--backend", "ollama", "--api-key", "test-key",
        "--query", "latest Ollama release", "--ollama-web-max-results", "8", "--http-headers", R"({"X-Proxy":"web"})" };
    hermit::Config search_cfg;
    EXPECT_EQ(hermit::command_line::Parse(search_args.argc(), search_args.argv(), search_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(search_cfg.command_mode, hermit::CommandMode::kSearchOllamaWeb);
    EXPECT_EQ(search_cfg.llm.web_query, "latest Ollama release");
    EXPECT_EQ(search_cfg.ollama.web_max_results, 8);
    EXPECT_EQ(search_cfg.http_headers, R"({"X-Proxy":"web"})");
    EXPECT_EQ(search_cfg.backend_connection.host, "https://ollama.com");

    CommandLineArgs fetch_args{ "Hermit.exe", "web", "fetch", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-web-url", "https://ollama.com" };
    hermit::Config fetch_cfg;
    EXPECT_EQ(hermit::command_line::Parse(fetch_args.argc(), fetch_args.argv(), fetch_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(fetch_cfg.command_mode, hermit::CommandMode::kFetchOllamaWeb);
    EXPECT_EQ(fetch_cfg.ollama.web_url, "https://ollama.com");

    for (const std::string& url : { "not-a-url", "ftp://example.com", "https:///missing-host", "//example.com" })
    {
        CommandLineArgs invalid_fetch_args{ "Hermit.exe", "web", "fetch", "--backend", "ollama", "--api-key", "test-key",
            "--ollama-web-url", url };
        hermit::Config invalid_fetch_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_fetch_args.argc(), invalid_fetch_args.argv(), invalid_fetch_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << url;
    }

    CommandLineArgs local_search_args{ "Hermit.exe", "web", "search", "--backend", "ollama", "--ollama-web-target", "local",
        "--query", "latest Ollama release" };
    hermit::Config local_search_cfg;
    EXPECT_EQ(hermit::command_line::Parse(local_search_args.argc(), local_search_args.argv(), local_search_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(local_search_cfg.backend_connection.host, "http://localhost");
    EXPECT_EQ(local_search_cfg.backend_connection.port, "11434");
    EXPECT_EQ(local_search_cfg.ollama.web_target, "local");

    CommandLineArgs local_fetch_args{ "Hermit.exe", "web", "fetch", "--backend", "ollama", "--ollama-web-target", "local",
        "--ollama-web-url", "https://ollama.com" };
    hermit::Config local_fetch_cfg;
    EXPECT_EQ(hermit::command_line::Parse(local_fetch_args.argc(), local_fetch_args.argv(), local_fetch_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(local_fetch_cfg.backend_connection.host, "http://localhost");
    EXPECT_EQ(local_fetch_cfg.backend_connection.port, "11434");

    CommandLineArgs hosted_search_without_key{ "Hermit.exe", "web", "search", "--backend", "ollama",
        "--query", "latest Ollama release" };
    hermit::Config hosted_search_without_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(hosted_search_without_key.argc(), hosted_search_without_key.argv(),
        hosted_search_without_key_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs hosted_search_insecure_host{ "Hermit.exe", "web", "search", "--backend", "ollama",
        "--api-key", "test-key", "--backend-host", "http://ollama.com", "--query", "latest Ollama release" };
    hermit::Config hosted_search_insecure_host_cfg;
    EXPECT_EQ(hermit::command_line::Parse(hosted_search_insecure_host.argc(), hosted_search_insecure_host.argv(),
        hosted_search_insecure_host_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs local_search_with_key{ "Hermit.exe", "web", "search", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-web-target", "local", "--query", "latest Ollama release" };
    hermit::Config local_search_with_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(local_search_with_key.argc(), local_search_with_key.argv(),
        local_search_with_key_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_search_target{ "Hermit.exe", "web", "search", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-web-target", "remote", "--query", "latest Ollama release" };
    hermit::Config invalid_search_target_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_search_target.argc(), invalid_search_target.argv(),
        invalid_search_target_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_web_target_from_ini)
{
    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "web", "search", "ollama") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_config;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_config, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_EQ(defaults_cfg.ollama.web_target, "hosted");

    hermit::Config local_cfg;
    const auto local_options{ hermit::command_line::MakeOptionsDescription(local_cfg, "web", "fetch", "ollama") };
    boost::program_options::variables_map local_values;
    std::istringstream local_config{ "ollama-web-target=local\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(local_options, local_config, local_values));
    boost::program_options::notify(local_values);
    EXPECT_EQ(local_cfg.ollama.web_target, "local");

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "account", "show", "ollama") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "ollama-web-target=local\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_ollama_web_max_results_values_and_ini_scope)
{
    for (const int count : { 1, 5, 10 })
    {
        CommandLineArgs args{ "Hermit.exe", "web", "search", "--backend", "ollama", "--api-key", "test-key",
            "--query", "models", "--ollama-web-max-results", std::to_string(count) };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << count;
        EXPECT_EQ(cfg.ollama.web_max_results, count);
    }

    for (const std::string count : { "0", "11", "-1", "many" })
    {
        CommandLineArgs args{ "Hermit.exe", "web", "search", "--backend", "ollama", "--api-key", "test-key",
            "--query", "models", "--ollama-web-max-results", count };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << count;
    }

    hermit::Config defaults_cfg;
    CommandLineArgs defaults_args{ "Hermit.exe", "web", "search", "--backend", "ollama", "--api-key", "test-key",
        "--query", "models" };
    ASSERT_EQ(hermit::command_line::Parse(defaults_args.argc(), defaults_args.argv(), defaults_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(defaults_cfg.ollama.web_max_results, 5);

    hermit::Config ini_cfg;
    const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "web", "search", "ollama") };
    boost::program_options::variables_map ini_values;
    std::istringstream ini_config{ "ollama-web-max-results=10\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(ini_options, ini_config, ini_values));
    boost::program_options::notify(ini_values);
    EXPECT_EQ(ini_cfg.ollama.web_max_results, 10);

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "web", "fetch", "ollama") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "ollama-web-max-results=10\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_ollama_web_url_from_ini_and_requires_it_for_fetch)
{
    CommandLineArgs missing_args{ "Hermit.exe", "web", "fetch", "--backend", "ollama", "--api-key", "test-key" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_args.argc(), missing_args.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config ini_cfg;
    const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "web", "fetch", "ollama") };
    boost::program_options::variables_map ini_values;
    std::istringstream ini_config{ "ollama-web-url=https://example.com/article\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(ini_options, ini_config, ini_values));
    boost::program_options::notify(ini_values);
    EXPECT_EQ(ini_cfg.ollama.web_url, "https://example.com/article");

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "web", "fetch", "ollama") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_config;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_config, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_TRUE(defaults_cfg.ollama.web_url.empty());

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "web", "search", "ollama") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "ollama-web-url=https://example.com/article\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, maps_ollama_hosted_web_cli_options_to_requests)
{
    CommandLineArgs search_args{ "Hermit.exe", "web", "search", "--backend", "ollama", "--api-key", "web-key",
        "--query", "latest model news", "--ollama-web-max-results", "8", "--http-headers",
        R"({"X-Proxy-Token":"hosted-web"})" };
    hermit::Config search_cfg;
    ASSERT_EQ(hermit::command_line::Parse(search_args.argc(), search_args.argv(), search_cfg),
        hermit::command_line::ParseResult::kSuccess);
    const std::string search_response{ R"({"results":[{"title":"Models","url":"https://example.com","content":"News"}]})" };
    const hermit::public_api::HttpExecutor search_executor{ [&search_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "ollama.com");
        EXPECT_EQ(request.port, "443");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.target, "/api/web_search");
        EXPECT_EQ(request.options.authorization, "Bearer web-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "hosted-web");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("query"), "latest model news");
        EXPECT_EQ(body.at("max_results"), 8);
        return hermit::public_api::HttpResponseData{ 200, search_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SearchOllamaWeb(search_cfg, search_executor), search_response);

    CommandLineArgs fetch_args{ "Hermit.exe", "web", "fetch", "--backend", "ollama", "--api-key", "web-key",
        "--ollama-web-url", "https://example.com/article", "--http-headers", R"({"X-Proxy-Token":"hosted-web"})" };
    hermit::Config fetch_cfg;
    ASSERT_EQ(hermit::command_line::Parse(fetch_args.argc(), fetch_args.argv(), fetch_cfg),
        hermit::command_line::ParseResult::kSuccess);
    const std::string fetch_response{ R"({"title":"Article","content":"Readable body","links":["https://example.com/next"]})" };
    const hermit::public_api::HttpExecutor fetch_executor{ [&fetch_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "ollama.com");
        EXPECT_EQ(request.port, "443");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.target, "/api/web_fetch");
        EXPECT_EQ(request.options.authorization, "Bearer web-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "hosted-web");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("url"), "https://example.com/article");
        return hermit::public_api::HttpResponseData{ 200, fetch_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::FetchOllamaWeb(fetch_cfg, fetch_executor), fetch_response);
}

TEST(ParseCommandLine, configures_ollama_model_lifecycle_commands)
{
    for (const std::string& action : std::vector<std::string>{ "create", "copy", "delete", "pull", "push" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "ollama", "--model-action-json", "{}",
            "--http-headers", R"({"X-Proxy-Token":"ollama"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageOllamaModel) << action;
        EXPECT_EQ(cfg.llm.model_action, action) << action;
        EXPECT_EQ(cfg.backend_connection.port, "11434") << action;
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"ollama"})") << action;
        if (action == "pull" || action == "push") EXPECT_TRUE(cfg.ollama.model_action_target.empty());
    }

    for (const std::string& action : std::vector<std::string>{ "create", "copy", "delete" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "ollama", "--model-action-json", "{}",
            "--ollama-model-action-target", "/custom" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << action;
    }
    for (const std::string& action : std::vector<std::string>{ "pull", "push" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "ollama", "--model-action-json", "{}",
            "--ollama-model-action-target", "/custom" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.ollama.model_action_target, "/custom") << action;
    }

    CommandLineArgs wrong_backend_args{ "Hermit.exe", "models", "pull", "--backend", "koboldcpp", "--model-action-json", "{}",
        "--ollama-model-action-target", "/custom" };
    hermit::Config wrong_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend_args.argc(), wrong_backend_args.argv(), wrong_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_model_action_target_from_ini)
{
    for (const std::string& action : std::vector<std::string>{ "pull", "push" })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "models", action, "ollama") };
        boost::program_options::variables_map values;
        std::istringstream config{ "ollama-model-action-target=/proxy/ollama/" + action + "\n" };
        ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << action;
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.ollama.model_action_target, "/proxy/ollama/" + action) << action;
    }

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "models", "delete", "ollama") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "ollama-model-action-target=/proxy/ollama/pull\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);

    hermit::Config wrong_backend_cfg;
    const auto wrong_backend_options{ hermit::command_line::MakeOptionsDescription(wrong_backend_cfg, "models", "pull", "koboldcpp") };
    boost::program_options::variables_map wrong_backend_values;
    std::istringstream wrong_backend_config{ "ollama-model-action-target=/proxy/ollama/pull\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_backend_options, wrong_backend_config, wrong_backend_values),
        boost::program_options::unknown_option);
}


