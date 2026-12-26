#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#include <boost/program_options.hpp>

#include "config.hpp"
#include "command_line_vllm_server_options_internal.hpp"

namespace hermit
{
    namespace command_line
    {
        namespace detail
        {
            void AddVllmServerOptions(Config& cfg, std::string_view command, std::string_view action, bool all_options,
                boost::program_options::options_description& options_description)
            {
                namespace po = boost::program_options;
                po::options_description vllm_pause_options("vLLM server pause");
                po::options_description vllm_info_options("vLLM server information");
                vllm_info_options.add_options()
                    ("vllm-server-info-format", po::value(&cfg.vllm.server_info_format)->default_value("json"), "vLLM server configuration format: text or json")
                    ;
                vllm_pause_options.add_options()
                    ("vllm-server-pause-mode", po::value(&cfg.vllm.pause_mode)->default_value("abort"), "vLLM server pause handling for in-flight requests: abort, wait, or keep")
                    ("vllm-server-pause-clear-cache", po::value(&cfg.vllm.pause_clear_cache)->default_value(true)->implicit_value(true), "Clear vLLM cache when pausing generation")
                    ;
                po::options_description vllm_checkpoint_options("vLLM server checkpoint");
                vllm_checkpoint_options.add_options()
                    ("vllm-server-checkpoint-mode", po::value(&cfg.vllm.checkpoint_mode)->default_value("wait"), "vLLM process checkpoint drain mode: abort, wait, or keep")
                    ;
                po::options_description vllm_sleep_options("vLLM server sleep");
                vllm_sleep_options.add_options()
                    ("vllm-server-sleep-level", po::value(&cfg.vllm.sleep_level)->default_value(1), "vLLM sleep level (0, 1, or 2)")
                    ("vllm-server-sleep-mode", po::value(&cfg.vllm.sleep_mode)->default_value("abort"), "vLLM sleep handling for in-flight requests: abort, wait, or keep")
                    ;
                po::options_description vllm_sleep_reset_connector_options("vLLM server sleep/cache connector");
                vllm_sleep_reset_connector_options.add_options()
                    ("vllm-server-sleep-reset-connector", po::value(&cfg.vllm.sleep_reset_connector)->default_value(true), "Reset vLLM KV connector cache during sleep or cache release")
                    ;
                po::options_description vllm_cache_options("vLLM server cache reset");
                vllm_cache_options.add_options()
                    ("vllm-server-reset-running-requests", po::value(&cfg.vllm.reset_running_requests)->default_value(false)->implicit_value(true), "Reset running requests when resetting vLLM prefix cache")
                    ("vllm-server-reset-external-cache", po::value(&cfg.vllm.reset_external_cache)->default_value(false)->implicit_value(true), "Reset vLLM external connector prefix cache")
                    ;
                po::options_description vllm_profile_options("vLLM server profiling");
                vllm_profile_options.add_options()
                    ("vllm-server-profile-options", po::value(&cfg.vllm.profile_options)->default_value(""), "Optional vLLM profiler request fields as a JSON object")
                    ;
                po::options_description vllm_elastic_ep_options("vLLM server elastic EP");
                vllm_elastic_ep_options.add_options()
                    ("vllm-server-elastic-ep-options", po::value(&cfg.vllm.elastic_ep_options)->default_value(""), "vLLM Elastic EP scaling request fields as a JSON object")
                    ;
                po::options_description vllm_weight_transfer_options("vLLM server weight transfer");
                vllm_weight_transfer_options.add_options()
                    ("vllm-server-weight-transfer-options", po::value(&cfg.vllm.weight_transfer_options)->default_value(""), "vLLM weight-transfer HTTP request body as a JSON object")
                    ;
                po::options_description vllm_collective_rpc_options("vLLM server collective RPC");
                vllm_collective_rpc_options.add_options()
                    ("vllm-server-collective-rpc-options", po::value(&cfg.vllm.collective_rpc_options)->default_value(""), "vLLM collective RPC JSON fields: method, args, kwargs, and optional timeout")
                    ;
                po::options_description vllm_weight_checker_options("vLLM server weight checker");
                vllm_weight_checker_options.add_options()
                    ("vllm-server-weight-checker-options", po::value(&cfg.vllm.weight_checker_options)->default_value(""), "vLLM weight checker action and optional checksum baseline as a JSON object; reset zeroes model weights")
                    ;
                po::options_description vllm_wake_up_options("vLLM server wake up");
                vllm_wake_up_options.add_options()
                    ("vllm-server-wake-up-tags", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& tags) { cfg.vllm.wake_up_tags = tags; }), "vLLM memory tags to reallocate during wake-up: weights, kv_cache, scheduling")
                    ;
                po::options_description vllm_abort_options("vLLM server abort requests");
                vllm_abort_options.add_options()
                    ("vllm-server-abort-request-ids", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& request_ids) { cfg.vllm.abort_request_ids = request_ids; }), "vLLM request IDs to abort; omit to abort all in-flight requests")
                    ;
                po::options_description vllm_world_size_options("vLLM server world size");
                vllm_world_size_options.add_options()
                    ("vllm-server-world-size-include-data-parallelism", po::value(&cfg.vllm.world_size_include_dp)->default_value(true)->implicit_value(true), "Include data parallelism in vLLM server world size")
                    ;
    
                po::options_description vllm_health_options("vLLM generation readiness");
                vllm_health_options.add_options()
                    ("vllm-server-health-timeout-seconds", po::value<double>()->notifier([&cfg](double value)
                    {
                        if (!std::isfinite(value) || value <= 0.0)
                            throw po::validation_error(po::validation_error::invalid_option_value,
                                "vllm-server-health-timeout-seconds", std::to_string(value));
                        cfg.vllm.health_timeout_s = value;
                    }), "vLLM generation readiness probe timeout in seconds (>0; server default: 20)")
                    ;
    
                if (all_options)
                {
                    options_description.add(vllm_pause_options).add(vllm_info_options).add(vllm_checkpoint_options).add(vllm_sleep_options)
                        .add(vllm_sleep_reset_connector_options).add(vllm_cache_options).add(vllm_profile_options)
                        .add(vllm_elastic_ep_options).add(vllm_weight_transfer_options).add(vllm_collective_rpc_options)
                        .add(vllm_weight_checker_options).add(vllm_wake_up_options).add(vllm_abort_options)
                        .add(vllm_world_size_options).add(vllm_health_options);
                    return;
                }
                if (command == "server")
                {
                    if (action == "info") options_description.add(vllm_info_options);
                    if (action == "pause") options_description.add(vllm_pause_options);
                    if (action == "checkpoint-prepare") options_description.add(vllm_checkpoint_options);
                    if (action == "sleep") options_description.add(vllm_sleep_options).add(vllm_sleep_reset_connector_options);
                    if (action == "release-kv-cache") options_description.add(vllm_sleep_reset_connector_options);
                    if (action == "reset-prefix-cache") options_description.add(vllm_cache_options);
                    if (action == "start-profile") options_description.add(vllm_profile_options);
                    if (action == "scale-elastic-ep") options_description.add(vllm_elastic_ep_options);
                    if (action == "init-weight-transfer" || action == "start-weight-update"
                        || action == "start-draft-weight-update" || action == "update-weights"
                        || action == "finish-weight-update" || action == "set-weight-version"
                        || action == "shutdown-weight-transfer") options_description.add(vllm_weight_transfer_options);
                    if (action == "collective-rpc") options_description.add(vllm_collective_rpc_options);
                    if (action == "weight-checker") options_description.add(vllm_weight_checker_options);
                    if (action == "wake-up") options_description.add(vllm_wake_up_options);
                    if (action == "abort-requests" || action == "abort-token-requests") options_description.add(vllm_abort_options);
                    if (action == "world-size") options_description.add(vllm_world_size_options);
                }
                if (command == "health" && action == "ready") options_description.add(vllm_health_options);
            }
        }
    }
}
