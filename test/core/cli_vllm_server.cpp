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

TEST(ParseCommandLine, configures_vllm_server_version_and_metrics)
{
    for (const std::string action : { "version", "load", "metrics", "kv-event-sources", "tokenizer-info", "info", "ping", "is-scaling-elastic-ep", "fault-tolerance-status", "pause", "resume", "is-paused", "weight-info", "world-size", "is-sleeping", "sleep", "wake-up", "release-kv-cache", "reset-prefix-cache", "reset-mm-cache", "reset-encoder-cache", "checkpoint-prepare", "checkpoint-status", "checkpoint-restore", "start-profile", "stop-profile", "init-weight-transfer", "start-weight-update", "start-draft-weight-update", "update-weights", "finish-weight-update", "set-weight-version", "shutdown-weight-transfer", "abort-requests", "collective-rpc" })
    {
        CommandLineArgs args{ "Hermit.exe", "server", action, "--backend", "vllm", "--http-headers",
            R"({"X-Proxy-Token":"server"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kExecuteVllmServerAction);
        EXPECT_EQ(cfg.llm.backend_name, "vllm");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.backend_connection.port, "8000");
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"server"})");
        if (action == "pause") EXPECT_EQ(cfg.vllm.pause_mode, "abort");
        if (action == "world-size") EXPECT_TRUE(cfg.vllm.world_size_include_dp);
        if (action == "sleep") EXPECT_EQ(cfg.vllm.sleep_level, 1);
        if (action.starts_with("checkpoint-")) EXPECT_EQ(cfg.vllm.checkpoint_mode, "wait");
    }
    CommandLineArgs omni_sleep{ "Hermit.exe", "server", "omni-sleep", "--backend", "vllm", "--request-json",
        R"({"stage_ids":[0,1],"level":2})", "--http-headers", R"({"X-Proxy-Token":"server"})" };
    hermit::Config omni_sleep_cfg;
    EXPECT_EQ(hermit::command_line::Parse(omni_sleep.argc(), omni_sleep.argv(), omni_sleep_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(omni_sleep_cfg.llm.model_action, "omni-sleep");
    EXPECT_EQ(omni_sleep_cfg.llm.api_options, R"({"stage_ids":[0,1],"level":2})");
    EXPECT_EQ(omni_sleep_cfg.http_headers, R"({"X-Proxy-Token":"server"})");
    CommandLineArgs omni_wake_up{ "Hermit.exe", "server", "omni-wake-up", "--backend", "vllm", "--request-json",
        R"({"stage_ids":[0]})", "--http-headers", R"({"X-Proxy-Token":"server"})" };
    hermit::Config omni_wake_up_cfg;
    EXPECT_EQ(hermit::command_line::Parse(omni_wake_up.argc(), omni_wake_up.argv(), omni_wake_up_cfg),
        hermit::command_line::ParseResult::kSuccess);

    for (const std::string request : { "", "[]", R"({"stage_ids":[]})", R"({"stage_ids":[-1],"level":1})",
        R"({"stage_ids":[2147483648],"level":1})",
        R"({"stage_ids":[0],"level":0})", R"({"stage_ids":[0],"level":3})", R"({"stage_ids":[0],"level":1,"extra":true})" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "server", "omni-sleep", "--backend", "vllm", "--request-json", request };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << request;
    }
    CommandLineArgs invalid_wake_up{ "Hermit.exe", "server", "omni-wake-up", "--backend", "vllm", "--request-json",
        R"({"stage_ids":[0],"level":1})" };
    hermit::Config invalid_wake_up_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_wake_up.argc(), invalid_wake_up.argv(), invalid_wake_up_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs wrong_scope{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--request-json", R"({"stage_ids":[0]})" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    const std::vector<std::pair<std::string, std::vector<std::string>>> out_of_scope_options{
        { "vllm-server-pause-mode", { "keep" } },
        { "vllm-server-checkpoint-mode", { "abort" } },
        { "vllm-server-sleep-level", { "2" } },
        { "vllm-server-sleep-mode", { "keep" } },
        { "vllm-server-sleep-reset-connector", { "false" } },
        { "vllm-server-reset-running-requests", {} },
        { "vllm-server-reset-external-cache", {} },
        { "vllm-server-profile-options", { "{}" } },
        { "vllm-server-elastic-ep-options", { "{}" } },
        { "vllm-server-weight-transfer-options", { "{}" } },
        { "vllm-server-collective-rpc-options", { "{}" } },
        { "vllm-server-weight-checker-options", { "{}" } },
        { "vllm-server-wake-up-tags", { "weights" } },
        { "vllm-server-abort-request-ids", { "request-1" } },
        { "vllm-server-world-size-include-data-parallelism", { "false" } }
    };
    for (const auto& [option, values] : out_of_scope_options)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "server", "metrics", "--backend", "vllm", "--" + option };
        arguments.insert(arguments.end(), values.begin(), values.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;

        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", "metrics", "vllm") };
        boost::program_options::variables_map values_map;
        std::ostringstream config_text;
        config_text << option << '=';
        if (values.empty()) config_text << "true";
        else config_text << values.front();
        std::istringstream config_stream{ config_text.str() };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config_stream, values_map),
            boost::program_options::unknown_option) << option;
    }
    CommandLineArgs release_connector{ "Hermit.exe", "server", "release-kv-cache", "--backend", "vllm",
        "--vllm-server-sleep-reset-connector", "false" };
    hermit::Config release_connector_cfg;
    EXPECT_EQ(hermit::command_line::Parse(release_connector.argc(), release_connector.argv(), release_connector_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(release_connector_cfg.vllm.sleep_reset_connector);
    CommandLineArgs checkpoint_abort{ "Hermit.exe", "server", "checkpoint-prepare", "--backend", "vllm", "--vllm-server-checkpoint-mode", "abort" };
    hermit::Config checkpoint_abort_cfg;
    EXPECT_EQ(hermit::command_line::Parse(checkpoint_abort.argc(), checkpoint_abort.argv(), checkpoint_abort_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(checkpoint_abort_cfg.vllm.checkpoint_mode, "abort");
    CommandLineArgs ping_post{ "Hermit.exe", "server", "ping", "--backend", "vllm", "--http-method", "POST" };
    hermit::Config ping_post_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ping_post.argc(), ping_post.argv(), ping_post_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ping_post_cfg.llm.api_method, "POST");
    CommandLineArgs sagemaker_invocations{ "Hermit.exe", "server", "invocations", "--backend", "vllm", "--request-json",
        R"({"prompt":"hello"})", "--http-headers", R"({"X-Proxy-Token":"server"})" };
    hermit::Config sagemaker_invocations_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sagemaker_invocations.argc(), sagemaker_invocations.argv(), sagemaker_invocations_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sagemaker_invocations_cfg.http_headers, R"({"X-Proxy-Token":"server"})");
    CommandLineArgs run_stage{ "Hermit.exe", "server", "run", "--backend", "vllm", "--request-json",
        R"({"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1})", "--http-headers", R"({"X-Proxy-Token":"server"})" };
    hermit::Config run_stage_cfg;
    EXPECT_EQ(hermit::command_line::Parse(run_stage.argc(), run_stage.argv(), run_stage_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(run_stage_cfg.llm.model_action, "run");
    EXPECT_EQ(run_stage_cfg.http_headers, R"({"X-Proxy-Token":"server"})");
    for (const std::string request : { "", "[]", R"({"prompt":"missing stage_input"})",
        R"({"stage_input":[]})", R"({"stage_input":{},"replica_id":-1})", R"({"stage_input":{},"replica_id":1.5})" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "server", "run", "--backend", "vllm", "--request-json", request };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << request;
    }
    CommandLineArgs missing_run_body{ "Hermit.exe", "server", "run", "--backend", "vllm" };
    hermit::Config missing_run_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_run_body.argc(), missing_run_body.argv(), missing_run_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs fault_tolerance_apply{ "Hermit.exe", "server", "fault-tolerance-apply", "--backend", "vllm", "--request-json",
        R"({"instruction":"retry","request_id":"recovery-1"})", "--http-headers", R"({"X-Proxy-Token":"server"})" };
    hermit::Config fault_tolerance_apply_cfg;
    EXPECT_EQ(hermit::command_line::Parse(fault_tolerance_apply.argc(), fault_tolerance_apply.argv(), fault_tolerance_apply_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(fault_tolerance_apply_cfg.llm.model_action, "fault-tolerance-apply");
    EXPECT_EQ(fault_tolerance_apply_cfg.http_headers, R"({"X-Proxy-Token":"server"})");
    CommandLineArgs missing_fault_tolerance_body{ "Hermit.exe", "server", "fault-tolerance-apply", "--backend", "vllm" };
    hermit::Config missing_fault_tolerance_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_fault_tolerance_body.argc(), missing_fault_tolerance_body.argv(), missing_fault_tolerance_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs elastic_ep_scale{ "Hermit.exe", "server", "scale-elastic-ep", "--backend", "vllm",
        "--vllm-server-elastic-ep-options", R"({"new_data_parallel_size":4})" };
    hermit::Config elastic_ep_scale_cfg;
    EXPECT_EQ(hermit::command_line::Parse(elastic_ep_scale.argc(), elastic_ep_scale.argv(), elastic_ep_scale_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(elastic_ep_scale_cfg.vllm.elastic_ep_options, R"({"new_data_parallel_size":4})");
    CommandLineArgs weight_checker{ "Hermit.exe", "server", "weight-checker", "--backend", "vllm",
        "--vllm-server-weight-checker-options", R"({"action":"checksum"})" };
    hermit::Config weight_checker_cfg;
    EXPECT_EQ(hermit::command_line::Parse(weight_checker.argc(), weight_checker.argv(), weight_checker_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(weight_checker_cfg.vllm.weight_checker_options, R"({"action":"checksum"})");
    CommandLineArgs keep_pause{ "Hermit.exe", "server", "pause", "--backend", "vllm", "--vllm-server-pause-mode", "keep" };
    hermit::Config keep_pause_cfg;
    EXPECT_EQ(hermit::command_line::Parse(keep_pause.argc(), keep_pause.argv(), keep_pause_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(keep_pause_cfg.vllm.pause_mode, "keep");
    CommandLineArgs exclude_dp{ "Hermit.exe", "server", "world-size", "--backend", "vllm", "--vllm-server-world-size-include-data-parallelism", "false" };
    hermit::Config exclude_dp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(exclude_dp.argc(), exclude_dp.argv(), exclude_dp_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(exclude_dp_cfg.vllm.world_size_include_dp);
    CommandLineArgs level_two_sleep{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--vllm-server-sleep-level", "2",
        "--vllm-server-sleep-mode", "keep", "--vllm-server-sleep-reset-connector", "false" };
    hermit::Config level_two_sleep_cfg;
    EXPECT_EQ(hermit::command_line::Parse(level_two_sleep.argc(), level_two_sleep.argv(), level_two_sleep_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(level_two_sleep_cfg.vllm.sleep_level, 2);
    EXPECT_EQ(level_two_sleep_cfg.vllm.sleep_mode, "keep");
    EXPECT_FALSE(level_two_sleep_cfg.vllm.sleep_reset_connector);
    CommandLineArgs partial_wake{ "Hermit.exe", "server", "wake-up", "--backend", "vllm", "--vllm-server-wake-up-tags", "weights", "kv_cache" };
    hermit::Config partial_wake_cfg;
    EXPECT_EQ(hermit::command_line::Parse(partial_wake.argc(), partial_wake.argv(), partial_wake_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(partial_wake_cfg.vllm.wake_up_tags, (std::vector<std::string>{ "weights", "kv_cache" }));
    CommandLineArgs reset_cache{ "Hermit.exe", "server", "reset-prefix-cache", "--backend", "vllm",
        "--vllm-server-reset-running-requests", "--vllm-server-reset-external-cache" };
    hermit::Config reset_cache_cfg;
    EXPECT_EQ(hermit::command_line::Parse(reset_cache.argc(), reset_cache.argv(), reset_cache_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(reset_cache_cfg.vllm.reset_running_requests);
    EXPECT_TRUE(reset_cache_cfg.vllm.reset_external_cache);
    CommandLineArgs profile{ "Hermit.exe", "server", "start-profile", "--backend", "vllm",
        "--vllm-server-profile-options", R"({"profiler_kwargs":{"with_stack":true}})" };
    hermit::Config profile_cfg;
    EXPECT_EQ(hermit::command_line::Parse(profile.argc(), profile.argv(), profile_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(profile_cfg.vllm.profile_options, R"({"profiler_kwargs":{"with_stack":true}})");
    CommandLineArgs transfer{ "Hermit.exe", "server", "update-weights", "--backend", "vllm",
        "--vllm-server-weight-transfer-options", R"({"update_info":{}})" };
    hermit::Config transfer_cfg;
    EXPECT_EQ(hermit::command_line::Parse(transfer.argc(), transfer.argv(), transfer_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(transfer_cfg.vllm.weight_transfer_options, R"({"update_info":{}})");
    CommandLineArgs collective_rpc{ "Hermit.exe", "server", "collective-rpc", "--backend", "vllm", "--vllm-server-collective-rpc-options",
        R"({"method":"get_cache_block_count","args":[],"kwargs":{}})" };
    hermit::Config collective_rpc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(collective_rpc.argc(), collective_rpc.argv(), collective_rpc_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(collective_rpc_cfg.vllm.collective_rpc_options, R"({"method":"get_cache_block_count","args":[],"kwargs":{}})");
    CommandLineArgs abort_ids{ "Hermit.exe", "server", "abort-requests", "--backend", "vllm", "--vllm-server-abort-request-ids", "req-1", "req-2" };
    hermit::Config abort_ids_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_ids.argc(), abort_ids.argv(), abort_ids_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_ids_cfg.vllm.abort_request_ids, (std::vector<std::string>{ "req-1", "req-2" }));
    CommandLineArgs abort_token_ids{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--api-key", "test-token", "--vllm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_ids_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_ids.argc(), abort_token_ids.argv(), abort_token_ids_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_token_ids_cfg.llm.model_action, "abort-token-requests");
    CommandLineArgs abort_token_alias{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--http-path", "/abort_requests", "--vllm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_alias.argc(), abort_token_alias.argv(), abort_token_alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_token_alias_cfg.llm.api_path, "/abort_requests");
    CommandLineArgs abort_token_alias_with_key{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--http-path", "/abort_requests", "--api-key", "unused-token", "--vllm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_alias_with_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_alias_with_key.argc(), abort_token_alias_with_key.argv(), abort_token_alias_with_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs abort_token_invalid_path{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--http-path", "/abort_requests/extra", "--vllm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_invalid_path.argc(), abort_token_invalid_path.argv(), abort_token_invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs abort_token_without_ids{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm" };
    hermit::Config abort_token_without_ids_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_without_ids.argc(), abort_token_without_ids.argv(), abort_token_without_ids_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs abort_token_empty_id{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--vllm-server-abort-request-ids", "" };
    hermit::Config abort_token_empty_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_empty_id.argc(), abort_token_empty_id.argv(), abort_token_empty_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_pause_mode{ "Hermit.exe", "server", "pause", "--backend", "vllm", "--vllm-server-pause-mode", "discard" };
    hermit::Config invalid_pause_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_pause_mode.argc(), invalid_pause_mode.argv(), invalid_pause_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_sleep_level{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--vllm-server-sleep-level", "3" };
    hermit::Config invalid_sleep_level_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_sleep_level.argc(), invalid_sleep_level.argv(), invalid_sleep_level_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_wake_tag{ "Hermit.exe", "server", "wake-up", "--backend", "vllm", "--vllm-server-wake-up-tags", "unknown" };
    hermit::Config invalid_wake_tag_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_wake_tag.argc(), invalid_wake_tag.argv(), invalid_wake_tag_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "server", "metrics", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_invalid_vllm_server_sleep_mode)
{
    CommandLineArgs args{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--vllm-server-sleep-mode", "discard" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_server_info_format)
{
    for (const std::string format : { "json", "text", "invalid" })
    {
        CommandLineArgs args{ "Hermit.exe", "server", "info", "--backend", "vllm", "--vllm-server-info-format", format };
        hermit::Config cfg{};
        const auto result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };
        EXPECT_EQ(result, format == "invalid" ? hermit::command_line::ParseResult::kProgramOptionsError
            : hermit::command_line::ParseResult::kSuccess);
        if (format != "invalid") EXPECT_EQ(cfg.vllm.server_info_format, format);
    }
}

TEST(ParseCommandLine, configures_vllm_server_pause_mode_from_ini)
{
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", "pause", "vllm") };
    boost::program_options::variables_map values;
    std::istringstream config{ "vllm-server-pause-mode=wait\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.vllm.pause_mode, "wait");

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "server", "pause", "vllm") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_config;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_config, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_EQ(defaults_cfg.vllm.pause_mode, "abort");

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "server", "resume", "vllm") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "vllm-server-pause-mode=keep\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_vllm_server_sleep_level_from_ini)
{
    CommandLineArgs zero_level_args{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--vllm-server-sleep-level", "0" };
    hermit::Config zero_level_cfg;
    EXPECT_EQ(hermit::command_line::Parse(zero_level_args.argc(), zero_level_args.argv(), zero_level_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(zero_level_cfg.vllm.sleep_level, 0);

    CommandLineArgs negative_level_args{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--vllm-server-sleep-level", "-1" };
    hermit::Config negative_level_cfg;
    EXPECT_EQ(hermit::command_line::Parse(negative_level_args.argc(), negative_level_args.argv(), negative_level_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", "sleep", "vllm") };
    boost::program_options::variables_map values;
    std::istringstream config{ "vllm-server-sleep-level=2\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.vllm.sleep_level, 2);

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "server", "sleep", "vllm") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_config;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_config, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_EQ(defaults_cfg.vllm.sleep_level, 1);

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "server", "wake-up", "vllm") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "vllm-server-sleep-level=2\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_vllm_server_sleep_mode_from_ini)
{
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", "sleep", "vllm") };
    boost::program_options::variables_map values;
    std::istringstream config{ "vllm-server-sleep-mode=keep\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.vllm.sleep_mode, "keep");

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "server", "sleep", "vllm") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_config;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_config, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_EQ(defaults_cfg.vllm.sleep_mode, "abort");

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "server", "wake-up", "vllm") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "vllm-server-sleep-mode=wait\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_vllm_server_sleep_reset_connector_for_supported_actions)
{
    for (const std::string action : { "sleep", "release-kv-cache" })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", action, "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "vllm-server-sleep-reset-connector=false\n" };
        ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << action;
        boost::program_options::notify(values);
        EXPECT_FALSE(cfg.vllm.sleep_reset_connector) << action;

        hermit::Config defaults_cfg;
        const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "server", action, "vllm") };
        boost::program_options::variables_map defaults_values;
        std::istringstream empty_config;
        ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_config, defaults_values)) << action;
        boost::program_options::notify(defaults_values);
        EXPECT_TRUE(defaults_cfg.vllm.sleep_reset_connector) << action;
    }

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "server", "sleep", "llama-cpp") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "vllm-server-sleep-reset-connector=false\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_vllm_server_reset_running_requests)
{
    CommandLineArgs explicit_false_args{ "Hermit.exe", "server", "reset-prefix-cache", "--backend", "vllm",
        "--vllm-server-reset-running-requests", "false" };
    hermit::Config explicit_false_cfg;
    EXPECT_EQ(hermit::command_line::Parse(explicit_false_args.argc(), explicit_false_args.argv(), explicit_false_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(explicit_false_cfg.vllm.reset_running_requests);

    hermit::Config default_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(default_cfg, "server", "reset-prefix-cache", "vllm") };
    boost::program_options::variables_map default_values;
    std::istringstream empty_config;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, empty_config, default_values));
    boost::program_options::notify(default_values);
    EXPECT_FALSE(default_cfg.vllm.reset_running_requests);

    for (const std::string value : { "true", "false" })
    {
        hermit::Config ini_cfg;
        const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "server", "reset-prefix-cache", "vllm") };
        boost::program_options::variables_map ini_values;
        std::istringstream ini{ "vllm-server-reset-running-requests=" + value + "\n" };
        ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(ini_options, ini, ini_values));
        boost::program_options::notify(ini_values);
        EXPECT_EQ(ini_cfg.vllm.reset_running_requests, value == "true");
    }

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "server", "reset-mm-cache", "vllm") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "vllm-server-reset-running-requests=true\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_vllm_server_reset_external_cache)
{
    CommandLineArgs explicit_false_args{ "Hermit.exe", "server", "reset-prefix-cache", "--backend", "vllm",
        "--vllm-server-reset-external-cache", "false" };
    hermit::Config explicit_false_cfg;
    EXPECT_EQ(hermit::command_line::Parse(explicit_false_args.argc(), explicit_false_args.argv(), explicit_false_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(explicit_false_cfg.vllm.reset_external_cache);

    hermit::Config default_cfg;
    const auto default_options{ hermit::command_line::MakeOptionsDescription(default_cfg, "server", "reset-prefix-cache", "vllm") };
    boost::program_options::variables_map default_values;
    std::istringstream empty_config;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(default_options, empty_config, default_values));
    boost::program_options::notify(default_values);
    EXPECT_FALSE(default_cfg.vllm.reset_external_cache);

    for (const std::string value : { "true", "false" })
    {
        hermit::Config ini_cfg;
        const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "server", "reset-prefix-cache", "vllm") };
        boost::program_options::variables_map ini_values;
        std::istringstream ini{ "vllm-server-reset-external-cache=" + value + "\n" };
        ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(ini_options, ini, ini_values));
        boost::program_options::notify(ini_values);
        EXPECT_EQ(ini_cfg.vllm.reset_external_cache, value == "true");
    }

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "server", "reset-mm-cache", "vllm") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "vllm-server-reset-external-cache=true\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_vllm_server_collective_rpc_options_from_ini)
{
    constexpr std::string_view rpc_options{ R"({"method":"worker_method","args":[4,true],"kwargs":{"enabled":true},"timeout":null})" };
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", "collective-rpc", "vllm") };
    boost::program_options::variables_map values;
    std::istringstream config{ "vllm-server-collective-rpc-options=" + std::string{ rpc_options } + "\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.vllm.collective_rpc_options, rpc_options);

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "server", "collective-rpc", "vllm") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_config;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_config, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_TRUE(defaults_cfg.vllm.collective_rpc_options.empty());

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "server", "metrics", "vllm") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "vllm-server-collective-rpc-options={\"method\":\"worker_method\"}\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, rejects_api_key_for_vllm_sagemaker_and_elastic_actions)
{
    const std::vector<std::vector<std::string>> arguments{
        { "Hermit.exe", "server", "ping", "--backend", "vllm", "--api-key", "unused-token" },
        { "Hermit.exe", "server", "invocations", "--backend", "vllm", "--request-json", R"({"prompt":"hello"})",
            "--api-key", "unused-token" },
        { "Hermit.exe", "server", "scale-elastic-ep", "--backend", "vllm", "--vllm-server-elastic-ep-options", "{}",
            "--api-key", "unused-token" },
        { "Hermit.exe", "server", "is-scaling-elastic-ep", "--backend", "vllm", "--api-key", "unused-token" }
    };
    for (const auto& values : arguments)
    {
        CommandLineArgs args{ values };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << values[2];
    }
}

TEST(ParseCommandLine, scopes_vllm_server_api_key_to_guarded_routes)
{
    const std::vector<std::string> unauthenticated_actions{
        "version", "load", "metrics", "tokenizer-info", "info", "ping", "invocations", "scale-elastic-ep",
        "is-scaling-elastic-ep", "pause", "resume", "is-paused", "weight-info", "world-size", "is-sleeping",
        "sleep", "wake-up", "release-kv-cache", "reset-prefix-cache", "reset-mm-cache", "reset-encoder-cache",
        "checkpoint-prepare", "checkpoint-status", "checkpoint-restore", "start-profile", "stop-profile",
        "init-weight-transfer", "start-weight-update", "start-draft-weight-update", "update-weights",
        "finish-weight-update", "set-weight-version", "shutdown-weight-transfer", "abort-requests", "collective-rpc",
        "weight-checker"
    };
    for (const std::string& action : unauthenticated_actions)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", action, "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "api-key=unused-token\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option)
            << action;
    }

    for (const std::string& action : { "run", "fault-tolerance-apply", "fault-tolerance-status", "omni-sleep",
             "omni-wake-up", "abort-token-requests" })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", action, "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "api-key=server-token\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << action;
    }

    CommandLineArgs cli_args{ "Hermit.exe", "server", "version", "--backend", "vllm", "--api-key", "unused-token" };
    hermit::Config cli_cfg;
    EXPECT_EQ(hermit::command_line::Parse(cli_args.argc(), cli_args.argv(), cli_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}


