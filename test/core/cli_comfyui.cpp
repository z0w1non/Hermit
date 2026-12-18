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

TEST(ParseCommandLine, requires_comfyui_model_folder_for_folder_actions)
{
    for (const std::string& action : { "models-folder", "models-experimental-folder", "model-preview" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "comfyui", action };
        if (action == "model-preview")
            arguments.insert(arguments.end(), { "--comfyui-model-path-index", "0", "--comfyui-model-file", "model.png" });
        CommandLineArgs missing_folder{ arguments };
        hermit::Config missing_folder_cfg;
        EXPECT_EQ(hermit::command_line::Parse(missing_folder.argc(), missing_folder.argv(), missing_folder_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << action;
    }

    constexpr std::string_view model_folder{ "checkpoints/secondary" };
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "comfyui", "models-folder") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-model-folder=" + std::string{ model_folder } + "\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.cu.api_model_folder, model_folder);

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "models", "--comfyui-model-folder", "checkpoints" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_model_file_for_preview)
{
    CommandLineArgs missing_file{ "Hermit.exe", "comfyui", "model-preview", "--comfyui-model-folder", "checkpoints",
        "--comfyui-model-path-index", "0" };
    hermit::Config missing_file_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_file.argc(), missing_file.argv(), missing_file_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    constexpr std::string_view model_file{ "nested/model.safetensors" };
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "comfyui", "model-preview") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-model-file=" + std::string{ model_file } + "\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.cu.api_model_file, model_file);

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "models-folder", "--comfyui-model-folder", "checkpoints",
        "--comfyui-model-file", "model.safetensors" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_model_path_index_for_preview)
{
    constexpr std::string_view index{ "0007" };
    CommandLineArgs selected{ "Hermit.exe", "comfyui", "model-preview", "--comfyui-model-folder", "checkpoints",
        "--comfyui-model-path-index", std::string{ index }, "--comfyui-model-file", "model.safetensors" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(selected.argc(), selected.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.cu.api_model_path_index, index);

    CommandLineArgs missing_index{ "Hermit.exe", "comfyui", "model-preview", "--comfyui-model-folder", "checkpoints",
        "--comfyui-model-file", "model.safetensors" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_index.argc(), missing_index.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    for (const std::string& invalid_index : { "-1", "+1", "1.0", "１" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "comfyui", "model-preview", "--comfyui-model-folder", "checkpoints",
            "--comfyui-model-path-index", invalid_index, "--comfyui-model-file", "model.safetensors" };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << invalid_index;
    }

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "model-preview") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-model-path-index=" + std::string{ index } + "\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.api_model_path_index, index);

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "models-folder", "--comfyui-model-folder", "checkpoints",
        "--comfyui-model-path-index", "1" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_metadata_folder_for_view)
{
    CommandLineArgs selected{ "Hermit.exe", "comfyui", "view-metadata", "--comfyui-metadata-folder", "check points",
        "--comfyui-api-options", R"({"filename":"model.safetensors"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(selected.argc(), selected.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.cu.api_metadata_folder, "check points");

    CommandLineArgs missing_folder{ "Hermit.exe", "comfyui", "view-metadata", "--comfyui-api-options",
        R"({"filename":"model.safetensors"})" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_folder.argc(), missing_folder.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "view-metadata") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-metadata-folder=checkpoints\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.api_metadata_folder, "checkpoints");

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "view", "--comfyui-metadata-folder", "checkpoints",
        "--comfyui-api-options", R"({"filename":"model.safetensors"})" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_userdata_path_for_file_actions)
{
    CommandLineArgs selected{ "Hermit.exe", "comfyui", "userdata-get", "--comfyui-userdata-path", "nested/config.json" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(selected.argc(), selected.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.cu.userdata_path, "nested/config.json");

    CommandLineArgs missing_path{ "Hermit.exe", "comfyui", "userdata-get" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_path.argc(), missing_path.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "userdata-get") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-userdata-path=nested/config.json\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.userdata_path, "nested/config.json");

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "userdata-list", "--comfyui-userdata-path", "nested/config.json",
        "--comfyui-api-options", R"({"dir":"settings"})" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_userdata_destination_for_move)
{
    CommandLineArgs selected{ "Hermit.exe", "comfyui", "userdata-move", "--comfyui-userdata-path", "source/name.bin",
        "--comfyui-userdata-destination", "archive/name.bin" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(selected.argc(), selected.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.cu.userdata_destination, "archive/name.bin");

    CommandLineArgs missing_destination{ "Hermit.exe", "comfyui", "userdata-move", "--comfyui-userdata-path", "source/name.bin" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_destination.argc(), missing_destination.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "userdata-move") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-userdata-destination=archive/name.bin\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.userdata_destination, "archive/name.bin");

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "userdata-get", "--comfyui-userdata-path", "source/name.bin",
        "--comfyui-userdata-destination", "archive/name.bin" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_upload_file_for_upload_actions)
{
    CommandLineArgs selected{ "Hermit.exe", "comfyui", "upload-image", "--comfyui-upload-file", "images/input.png" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(selected.argc(), selected.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.cu.upload_file, "images/input.png");

    for (const std::string& action : { "upload-image", "upload-mask", "userdata-put" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "comfyui", action };
        if (action == "upload-mask")
            arguments.insert(arguments.end(), { "--comfyui-api-options", R"({"original_ref":{"filename":"original.png"}})" });
        if (action == "userdata-put")
            arguments.insert(arguments.end(), { "--comfyui-userdata-path", "settings/file.bin" });
        CommandLineArgs missing_file{ arguments };
        hermit::Config missing_cfg;
        EXPECT_EQ(hermit::command_line::Parse(missing_file.argc(), missing_file.argv(), missing_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << action;
    }

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "upload-image") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-upload-file=images/input.png\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.upload_file, "images/input.png");

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "system-stats", "--comfyui-upload-file", "images/input.png" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_event_count)
{
    CommandLineArgs default_limit{ "Hermit.exe", "comfyui", "events" };
    hermit::Config default_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_limit.argc(), default_limit.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(default_cfg.cu.event_count, 0);

    CommandLineArgs explicit_limit{ "Hermit.exe", "comfyui", "events", "--comfyui-event-count", "3" };
    hermit::Config explicit_cfg;
    EXPECT_EQ(hermit::command_line::Parse(explicit_limit.argc(), explicit_limit.argv(), explicit_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(explicit_cfg.cu.event_count, 3);

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "events") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-event-count=4\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.event_count, 4);

    for (const std::string& invalid_count : { "-1", "2147483648", "1.5" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "comfyui", "events", "--comfyui-event-count", invalid_count };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << invalid_count;
    }

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "system-stats", "--comfyui-event-count", "2" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_client_id_for_events)
{
    CommandLineArgs default_id{ "Hermit.exe", "comfyui", "events" };
    hermit::Config default_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_id.argc(), default_id.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(default_cfg.cu.client_id.empty());

    constexpr std::string_view client_id{ "client&one/part" };
    CommandLineArgs selected{ "Hermit.exe", "comfyui", "events", "--comfyui-client-id", std::string{ client_id } };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(selected.argc(), selected.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.cu.client_id, client_id);

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "events") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-client-id=client-ini\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.client_id, "client-ini");

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "system-stats", "--comfyui-client-id", "client-1" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_user_id_for_api_actions)
{
    CommandLineArgs default_id{ "Hermit.exe", "comfyui", "system-stats" };
    hermit::Config default_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_id.argc(), default_id.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(default_cfg.cu.api_user_id.empty());

    CommandLineArgs selected{ "Hermit.exe", "comfyui", "upload-image", "--comfyui-upload-file", "image.png",
        "--comfyui-user-id", "upload_user-1" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(selected.argc(), selected.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.cu.api_user_id, "upload_user-1");

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "system-stats") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-user-id=ini_user-2\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.api_user_id, "ini_user-2");

    CommandLineArgs wrong_scope{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-prompt", "{}",
        "--comfyui-user-id", "generation_user" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_user_settings)
{
    CommandLineArgs get_all{ "Hermit.exe", "comfyui", "settings-get" };
    hermit::Config get_all_cfg;
    EXPECT_EQ(hermit::command_line::Parse(get_all.argc(), get_all.argv(), get_all_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(get_all_cfg.cu.api_setting_id.empty());

    CommandLineArgs get{ "Hermit.exe", "comfyui", "settings-get", "--comfyui-setting-id", "theme", "--comfyui-user-id", "user_1" };
    hermit::Config get_cfg;
    EXPECT_EQ(hermit::command_line::Parse(get.argc(), get.argv(), get_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(get_cfg.cu.api_setting_id, "theme");
    EXPECT_EQ(get_cfg.cu.api_user_id, "user_1");

    CommandLineArgs set{ "Hermit.exe", "comfyui", "settings-set", "--comfyui-setting-id", "theme", "--comfyui-api-options", R"("dark")" };
    hermit::Config set_cfg;
    EXPECT_EQ(hermit::command_line::Parse(set.argc(), set.argv(), set_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(set_cfg.cu.api_setting_id, "theme");

    CommandLineArgs merge{ "Hermit.exe", "comfyui", "settings-set", "--comfyui-api-options", R"({"theme":"dark"})" };
    hermit::Config merge_cfg;
    EXPECT_EQ(hermit::command_line::Parse(merge.argc(), merge.argv(), merge_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(merge_cfg.cu.api_setting_id.empty());

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "settings-get") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-setting-id=theme\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.api_setting_id, "theme");

    CommandLineArgs invalid_merge{ "Hermit.exe", "comfyui", "settings-set", "--comfyui-api-options", "42" };
    hermit::Config invalid_merge_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_merge.argc(), invalid_merge.argv(), invalid_merge_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_value{ "Hermit.exe", "comfyui", "settings-set" };
    hermit::Config missing_value_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_value.argc(), missing_value.argv(), missing_value_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs subgraph{ "Hermit.exe", "comfyui", "subgraph", "--comfyui-subgraph-id", "subgraph-1" };
    hermit::Config subgraph_cfg;
    EXPECT_EQ(hermit::command_line::Parse(subgraph.argc(), subgraph.argv(), subgraph_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(subgraph_cfg.cu.api_subgraph_id, "subgraph-1");

    CommandLineArgs encoded_subgraph{ "Hermit.exe", "comfyui", "subgraph", "--comfyui-subgraph-id", "group/name" };
    hermit::Config encoded_subgraph_cfg;
    EXPECT_EQ(hermit::command_line::Parse(encoded_subgraph.argc(), encoded_subgraph.argv(), encoded_subgraph_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(encoded_subgraph_cfg.cu.api_subgraph_id, "group/name");

    CommandLineArgs missing_subgraph_id{ "Hermit.exe", "comfyui", "subgraph" };
    hermit::Config missing_subgraph_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_subgraph_id.argc(), missing_subgraph_id.argv(), missing_subgraph_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs wrong_subgraph_scope{ "Hermit.exe", "comfyui", "subgraphs", "--comfyui-subgraph-id", "subgraph-1" };
    hermit::Config wrong_subgraph_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_subgraph_scope.argc(), wrong_subgraph_scope.argv(), wrong_subgraph_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_preview_path{ "Hermit.exe", "comfyui", "model-preview", "--comfyui-model-folder", "checkpoints",
        "--comfyui-model-path-index", "0" };
    hermit::Config missing_preview_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_preview_path.argc(), missing_preview_path.argv(), missing_preview_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs negative_preview_index{ "Hermit.exe", "comfyui", "model-preview", "--comfyui-model-folder", "checkpoints",
        "--comfyui-model-path-index", "-1", "--comfyui-model-file", "model.safetensors" };
    hermit::Config negative_preview_index_cfg;
    EXPECT_EQ(hermit::command_line::Parse(negative_preview_index.argc(), negative_preview_index.argv(), negative_preview_index_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_node_class_selector)
{
    CommandLineArgs all_nodes{ "Hermit.exe", "comfyui", "object-info" };
    hermit::Config all_nodes_cfg;
    EXPECT_EQ(hermit::command_line::Parse(all_nodes.argc(), all_nodes.argv(), all_nodes_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(all_nodes_cfg.cu.api_node_class.empty());

    constexpr std::string_view node_class{ "LoadImage/node" };
    CommandLineArgs selected_node{ "Hermit.exe", "comfyui", "object-info", "--comfyui-node-class", std::string{ node_class } };
    hermit::Config selected_node_cfg;
    EXPECT_EQ(hermit::command_line::Parse(selected_node.argc(), selected_node.argv(), selected_node_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(selected_node_cfg.cu.api_node_class, node_class);

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "object-info") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-node-class=LoadImage/node\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.api_node_class, node_class);

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "features", "--comfyui-node-class", "LoadImage" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_asset_export_task_id)
{
    CommandLineArgs missing{ "Hermit.exe", "comfyui", "asset-export-status" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing.argc(), missing.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    constexpr std::string_view task_id{ "4f1f3c6a-0d64-4ee5-86b0-5e558a4bf011" };
    CommandLineArgs status{ "Hermit.exe", "comfyui", "asset-export-status", "--comfyui-task-id", std::string{ task_id } };
    hermit::Config status_cfg;
    EXPECT_EQ(hermit::command_line::Parse(status.argc(), status.argv(), status_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(status_cfg.cu.api_task_id, task_id);

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "asset-export-status") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-task-id=" + std::string{ task_id } + "\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.api_task_id, task_id);

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "asset-export", "--comfyui-task-id", std::string{ task_id } };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_asset_export_name)
{
    for (const std::string action : { "asset-export-url", "asset-export-download" })
    {
        CommandLineArgs missing{ "Hermit.exe", "comfyui", action };
        hermit::Config missing_cfg;
        EXPECT_EQ(hermit::command_line::Parse(missing.argc(), missing.argv(), missing_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << action;

        CommandLineArgs selected{ "Hermit.exe", "comfyui", action, "--comfyui-export-name", "export-1.zip" };
        hermit::Config selected_cfg;
        EXPECT_EQ(hermit::command_line::Parse(selected.argc(), selected.argv(), selected_cfg),
            hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(selected_cfg.cu.api_export_name, "export-1.zip") << action;
    }

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "asset-export-download") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-export-name=export-1.zip\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.api_export_name, "export-1.zip");

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "asset-export-status", "--comfyui-export-name", "export-1.zip" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, requires_comfyui_asset_id_for_asset_selectors)
{
    const std::vector<std::string> actions{
        "asset-get", "asset-content", "asset-update", "asset-delete", "asset-tags-add", "asset-tags-remove" };
    for (const std::string& action : actions)
    {
        CommandLineArgs missing_id{ "Hermit.exe", "comfyui", action };
        hermit::Config missing_id_cfg;
        EXPECT_EQ(hermit::command_line::Parse(missing_id.argc(), missing_id.argv(), missing_id_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << action;
    }

    constexpr std::string_view asset_id{ "01234567-89ab-cdef-0123-456789abcdef" };
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "comfyui", "asset-get") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-asset-id=" + std::string{ asset_id } + "\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.cu.api_asset_id, asset_id);

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "asset-list", "--comfyui-asset-id", std::string{ asset_id } };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, requires_comfyui_asset_hash_for_existence_check)
{
    CommandLineArgs missing_hash{ "Hermit.exe", "comfyui", "asset-hash-exists" };
    hermit::Config missing_hash_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_hash.argc(), missing_hash.argv(), missing_hash_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    constexpr std::string_view asset_hash{ "BLAKE3:0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF" };
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "comfyui", "asset-hash-exists") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-asset-hash=" + std::string{ asset_hash } + "\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.cu.api_asset_hash, asset_hash);

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "asset-list", "--comfyui-asset-hash", std::string{ asset_hash } };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_proxy_headers_for_comfyui_assets)
{
    const std::string headers{ R"({"X-Proxy-Token":"comfy-asset"})" };
    const std::vector<std::string> actions{
        "asset-upload", "asset-create-from-hash", "asset-list", "asset-get", "asset-content", "asset-update", "asset-delete",
        "asset-hash-exists", "asset-tags", "asset-tags-refine", "asset-tags-add", "asset-tags-remove", "asset-seed",
        "asset-seed-status", "asset-seed-cancel", "asset-prune", "asset-export", "asset-export-status", "asset-export-url",
        "asset-export-download" };
    for (const std::string& action : actions)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "comfyui", action) };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers=" + headers + "\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << action;
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, headers) << action;
    }

    hermit::Config models_cfg;
    const auto models_options{ hermit::command_line::MakeOptionsDescription(models_cfg, "comfyui", "models") };
    boost::program_options::variables_map models_values;
    std::istringstream models_config{ "http-headers=" + headers + "\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(models_options, models_config, models_values));
}

TEST(ParseCommandLine, configures_comfyui_queue_and_control_operations)
{
        for (const std::string& action : std::vector<std::string>{ "request", "queue", "queue-update", "history", "history-item", "history-update", "interrupt", "free", "events", "websocket", "object-info", "models", "models-folder", "models-experimental", "models-experimental-folder", "model-preview", "embeddings", "extensions", "features", "upload-image", "upload-mask", "asset-upload", "asset-create-from-hash", "asset-list", "asset-get", "asset-content", "asset-update", "asset-delete", "asset-hash-exists", "asset-tags", "asset-tags-refine", "asset-tags-add", "asset-tags-remove", "asset-seed", "asset-seed-status", "asset-seed-cancel", "asset-prune", "asset-export", "asset-export-status", "asset-export-url", "asset-export-download", "view", "view-metadata", "system-stats", "default-workflow", "prompt-status", "workflow-templates", "i18n", "web-ui", "template-file", "users", "user-create", "userdata-list", "userdata-list-v2", "userdata-get", "userdata-put", "userdata-delete", "userdata-move", "settings-get", "settings-set", "subgraphs", "subgraph", "node-replacements", "jobs", "job", "job-cancel", "jobs-cancel" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "comfyui", action };
        if (action == "request")
        {
            arguments.emplace_back("--comfyui-api-path");
            arguments.emplace_back("/api/assets");
        }
        else if (action == "websocket")
        {
            arguments.emplace_back("--comfyui-api-path");
            arguments.emplace_back("/api/agent/events");
            arguments.emplace_back("--comfyui-api-websocket-receive-count");
            arguments.emplace_back("2");
            arguments.emplace_back("--comfyui-api-websocket-token");
            arguments.emplace_back("agent-secret");
            arguments.emplace_back("--comfyui-api-websocket-send");
            arguments.emplace_back(R"({"type":"ping"})");
        }
        else if (action == "queue-update")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"clear":true})");
        }
        else if (action == "history")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"max_items":5})");
        }
        else if (action == "history-item" || action == "job" || action == "job-cancel")
        {
            arguments.emplace_back("--comfyui-prompt-id");
            arguments.emplace_back("prompt-1");
        }
        else if (action == "asset-get" || action == "asset-content" || action == "asset-update" || action == "asset-delete"
            || action == "asset-tags-add" || action == "asset-tags-remove")
        {
            arguments.emplace_back("--comfyui-asset-id");
            arguments.emplace_back("01234567-89ab-cdef-0123-456789abcdef");
            if (action == "asset-content")
            {
                arguments.emplace_back("--comfyui-api-options");
                arguments.emplace_back(R"({"disposition":"inline"})");
            }
            else if (action == "asset-update")
            {
                arguments.emplace_back("--comfyui-api-options");
                arguments.emplace_back(R"({"name":"renamed","user_metadata":{"source":"hermit"}})");
            }
            else if (action == "asset-tags-add" || action == "asset-tags-remove")
            {
                arguments.emplace_back("--comfyui-api-options");
                arguments.emplace_back(R"({"tags":["favorite"]})");
            }
        }
        else if (action == "asset-tags")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"prefix":"model_type","include_zero":false})");
        }
        else if (action == "asset-list")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"tags_all":["output"],"limit":50,"sort":"created_at","order":"desc"})");
        }
        else if (action == "asset-seed")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"roots":["output"],"wait":true})");
        }
        else if (action == "asset-export")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"asset_ids":["01234567-89ab-cdef-0123-456789abcdef"],"naming_strategy":"preserve"})");
        }
        else if (action == "asset-export-status")
        {
            arguments.emplace_back("--comfyui-task-id");
            arguments.emplace_back("01234567-89ab-cdef-0123-456789abcdef");
        }
        else if (action == "asset-export-url" || action == "asset-export-download")
        {
            arguments.emplace_back("--comfyui-export-name");
            arguments.emplace_back("comfy-export-2026-12-04-example.zip");
        }
        else if (action == "asset-tags-refine")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"tags_all":["output"],"tags_any":"model_type:checkpoints,model_type:loras","name_contains":"model","limit":40})");
        }
        else if (action == "asset-hash-exists")
        {
            arguments.emplace_back("--comfyui-asset-hash");
            arguments.emplace_back("blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        }
        else if (action == "asset-create-from-hash")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"hash":"blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","tags":["output"]})");
        }
        else if (action == "history-update")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"clear":true})");
        }
        else if (action == "jobs")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"limit":5,"status":"pending"})");
        }
        else if (action == "jobs-cancel")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"job_ids":["01234567-89ab-cdef-0123-456789abcdef"]})");
        }
        else if (action == "user-create")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"username":"Test User"})");
        }
        else if (action == "userdata-list")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"dir":"settings"})");
        }
        else if (action == "userdata-list-v2")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"path":"settings"})");
        }
        else if (action == "settings-set")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"theme":"dark"})");
        }
        else if (action == "subgraph")
        {
            arguments.emplace_back("--comfyui-subgraph-id");
            arguments.emplace_back("subgraph-1");
        }
        else if (action == "userdata-get" || action == "userdata-delete" || action == "userdata-put" || action == "userdata-move")
        {
            arguments.emplace_back("--comfyui-userdata-path");
            arguments.emplace_back("settings/config.json");
            if (action == "userdata-put")
            {
                arguments.emplace_back("--comfyui-upload-file");
                arguments.emplace_back("config.json");
            }
            if (action == "userdata-move")
            {
                arguments.emplace_back("--comfyui-userdata-destination");
                arguments.emplace_back("settings/archive.json");
            }
        }
        else if (action == "events")
        {
            arguments.emplace_back("--comfyui-client-id");
            arguments.emplace_back("client-1");
            arguments.emplace_back("--comfyui-event-count");
            arguments.emplace_back("2");
        }
        else if (action == "object-info")
        {
            arguments.emplace_back("--comfyui-node-class");
            arguments.emplace_back("LoadImage");
        }
        else if (action == "models-folder" || action == "models-experimental-folder" || action == "model-preview")
        {
            arguments.emplace_back("--comfyui-model-folder");
            arguments.emplace_back("checkpoints");
            if (action == "model-preview")
            {
                arguments.emplace_back("--comfyui-model-path-index");
                arguments.emplace_back("0");
                arguments.emplace_back("--comfyui-model-file");
                arguments.emplace_back("nested/model.safetensors");
            }
        }
        else if (action == "template-file")
        {
            arguments.emplace_back("--comfyui-template-path");
            arguments.emplace_back("example-node/example_workflows/example.json");
        }
        else if (action == "view")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"filename":"image one.png","type":"output"})");
        }
        else if (action == "view-metadata")
        {
            arguments.emplace_back("--comfyui-metadata-folder");
            arguments.emplace_back("checkpoints");
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"filename":"model.safetensors"})");
        }
        else if (action == "upload-image" || action == "upload-mask" || action == "asset-upload")
        {
            arguments.emplace_back("--comfyui-upload-file");
            arguments.emplace_back("images/input.png");
            if (action == "upload-mask")
            {
                arguments.emplace_back("--comfyui-api-options");
                arguments.emplace_back(R"({"original_ref":{"filename":"input.png"}})");
            }
        }
        if (action.starts_with("asset-"))
        {
            arguments.emplace_back("--http-headers");
            arguments.emplace_back(R"({"X-Proxy-Token":"comfy-asset"})");
        }
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageComfyuiApi) << action;
        EXPECT_EQ(cfg.cu.api_action, action) << action;
        EXPECT_EQ(cfg.cu.host, "localhost");
        EXPECT_EQ(cfg.cu.port, "8188");
        EXPECT_EQ(cfg.http_headers, action.starts_with("asset-") ? R"({"X-Proxy-Token":"comfy-asset"})" : "") << action;
        if (action == "events")
        {
            EXPECT_EQ(cfg.cu.client_id, "client-1");
            EXPECT_EQ(cfg.cu.event_count, 2);
        }
        if (action == "websocket")
        {
            EXPECT_EQ(cfg.cu.api_path, "/api/agent/events");
            EXPECT_EQ(cfg.cu.api_websocket_receive_count, 2);
            EXPECT_EQ(cfg.cu.api_websocket_token, "agent-secret");
            ASSERT_EQ(cfg.cu.api_websocket_messages.size(), 1U);
            EXPECT_EQ(nlohmann::json::parse(cfg.cu.api_websocket_messages.front()).at("type"), "ping");
        }
        if (action == "history-item" || action == "job" || action == "job-cancel")
            EXPECT_EQ(cfg.cu.api_prompt_id, "prompt-1") << action;
        if (action == "object-info") EXPECT_EQ(cfg.cu.api_node_class, "LoadImage");
        if (action == "models-folder") EXPECT_EQ(cfg.cu.api_model_folder, "checkpoints");
        if (action == "models-experimental-folder" || action == "model-preview") EXPECT_EQ(cfg.cu.api_model_folder, "checkpoints");
        if (action == "model-preview")
        {
            EXPECT_EQ(cfg.cu.api_model_path_index, "0");
            EXPECT_EQ(cfg.cu.api_model_file, "nested/model.safetensors");
        }
        if (action == "view-metadata") EXPECT_EQ(cfg.cu.api_metadata_folder, "checkpoints");
        if (action == "asset-get" || action == "asset-content" || action == "asset-update" || action == "asset-delete"
            || action == "asset-tags-add" || action == "asset-tags-remove") EXPECT_EQ(cfg.cu.api_asset_id, "01234567-89ab-cdef-0123-456789abcdef");
        if (action == "asset-content") EXPECT_EQ(cfg.cu.api_options, R"({"disposition":"inline"})");
        if (action == "asset-list") EXPECT_EQ(cfg.cu.api_options, R"({"tags_all":["output"],"limit":50,"sort":"created_at","order":"desc"})");
        if (action == "asset-seed") EXPECT_EQ(cfg.cu.api_options, R"({"roots":["output"],"wait":true})");
        if (action == "asset-export")
        {
            EXPECT_EQ(cfg.cu.api_options, R"({"asset_ids":["01234567-89ab-cdef-0123-456789abcdef"],"naming_strategy":"preserve"})");
        }
        if (action == "asset-export-status") EXPECT_EQ(cfg.cu.api_task_id, "01234567-89ab-cdef-0123-456789abcdef");
        if (action == "asset-export-url" || action == "asset-export-download")
            EXPECT_EQ(cfg.cu.api_export_name, "comfy-export-2026-12-04-example.zip");
        if (action == "asset-tags") EXPECT_EQ(cfg.cu.api_options, R"({"prefix":"model_type","include_zero":false})");
        if (action == "asset-tags-refine") EXPECT_EQ(cfg.cu.api_options, R"({"tags_all":["output"],"tags_any":"model_type:checkpoints,model_type:loras","name_contains":"model","limit":40})");
        if (action == "asset-hash-exists") EXPECT_EQ(cfg.cu.api_asset_hash, "blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        if (action == "asset-create-from-hash") EXPECT_EQ(cfg.cu.api_options, R"({"hash":"blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","tags":["output"]})");
        if (action == "asset-update") EXPECT_EQ(cfg.cu.api_options, R"({"name":"renamed","user_metadata":{"source":"hermit"}})");
        if (action == "asset-tags-add" || action == "asset-tags-remove") EXPECT_EQ(cfg.cu.api_options, R"({"tags":["favorite"]})");
        if (action == "upload-image" || action == "upload-mask") EXPECT_EQ(cfg.cu.upload_file, "images/input.png");
    }

    CommandLineArgs hash_upload_args{ "Hermit.exe", "comfyui", "asset-upload", "--comfyui-api-options",
        R"({"hash":"blake3:0000000000000000000000000000000000000000000000000000000000000000","tags":["output"]})" };
    hermit::Config hash_upload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(hash_upload_args.argc(), hash_upload_args.argv(), hash_upload_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(hash_upload_cfg.cu.api_action, "asset-upload");
    EXPECT_TRUE(hash_upload_cfg.cu.upload_file.empty());
    EXPECT_EQ(hash_upload_cfg.cu.api_options, R"({"hash":"blake3:0000000000000000000000000000000000000000000000000000000000000000","tags":["output"]})");

    CommandLineArgs missing_asset_hash_args{ "Hermit.exe", "comfyui", "asset-upload", "--comfyui-api-options", "{}" };
    hermit::Config missing_asset_hash_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_asset_hash_args.argc(), missing_asset_hash_args.argv(), missing_asset_hash_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_asset_input_args{ "Hermit.exe", "comfyui", "asset-upload" };
    hermit::Config missing_asset_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_asset_input_args.argc(), missing_asset_input_args.argv(), missing_asset_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs api_prefix_args{ "Hermit.exe", "comfyui", "system-stats", "--comfyui-api-prefix", "api" };
    hermit::Config api_prefix_cfg;
    EXPECT_EQ(hermit::command_line::Parse(api_prefix_args.argc(), api_prefix_args.argv(), api_prefix_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(api_prefix_cfg.cu.api_prefix, "api");

    EXPECT_EQ(api_prefix_cfg.cu.api_action, "system-stats");

    CommandLineArgs comfyui_typed_headers{ "Hermit.exe", "comfyui", "system-stats", "--http-headers", R"({"X-Proxy":"test"})" };
    hermit::Config comfyui_typed_headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(comfyui_typed_headers.argc(), comfyui_typed_headers.argv(), comfyui_typed_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(comfyui_typed_headers_cfg.http_headers, R"({"X-Proxy":"test"})");

    CommandLineArgs comfyui_generate_headers{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-prompt", "{}",
        "--http-headers", R"({"X-Proxy":"generate"})" };
    hermit::Config comfyui_generate_headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(comfyui_generate_headers.argc(), comfyui_generate_headers.argv(), comfyui_generate_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(comfyui_generate_headers_cfg.cu.prompt, "{}");
    EXPECT_EQ(comfyui_generate_headers_cfg.http_headers, R"({"X-Proxy":"generate"})");

    CommandLineArgs request_args{ "Hermit.exe", "comfyui", "request", "--comfyui-api-method", "POST", "--comfyui-api-path",
        "/api/assets", "--comfyui-api-options", R"({"name":"example"})", "--comfyui-api-content-type", "application/json",
        "--http-headers", R"({"X-Client":"test"})", "--comfyui-api-raw-response" };
    hermit::Config request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(request_args.argc(), request_args.argv(), request_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(request_cfg.cu.api_method, "POST");
    EXPECT_EQ(request_cfg.cu.api_path, "/api/assets");
    EXPECT_EQ(request_cfg.cu.api_options, R"({"name":"example"})");
    EXPECT_EQ(request_cfg.http_headers, R"({"X-Client":"test"})");
    EXPECT_TRUE(request_cfg.cu.api_raw_response);

    CommandLineArgs custom_node_request_args{ "Hermit.exe", "comfyui", "request", "--comfyui-api-method", "POST",
        "--comfyui-api-path", "/example-node/submit", "--comfyui-api-body-file", "custom-node-form.bin",
        "--comfyui-api-content-type", "multipart/form-data; boundary=node-boundary",
        "--http-headers", R"({"X-Node-Token":"node-token"})" };
    hermit::Config custom_node_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(custom_node_request_args.argc(), custom_node_request_args.argv(), custom_node_request_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(custom_node_request_cfg.cu.api_method, "POST");
    EXPECT_EQ(custom_node_request_cfg.cu.api_path, "/example-node/submit");
    EXPECT_EQ(custom_node_request_cfg.cu.api_body_file, "custom-node-form.bin");
    EXPECT_EQ(custom_node_request_cfg.cu.api_content_type, "multipart/form-data; boundary=node-boundary");
    EXPECT_EQ(custom_node_request_cfg.http_headers, R"({"X-Node-Token":"node-token"})");

    CommandLineArgs websocket_body_file{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-path", "/api/agent/events",
        "--comfyui-api-websocket-receive-count", "1", "--comfyui-api-body-file", "body.bin" };
    hermit::Config websocket_body_file_cfg;
    EXPECT_EQ(hermit::command_line::Parse(websocket_body_file.argc(), websocket_body_file.argv(), websocket_body_file_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs websocket_raw_response{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-path", "/api/agent/events",
        "--comfyui-api-websocket-receive-count", "1", "--comfyui-api-raw-response" };
    hermit::Config websocket_raw_response_cfg;
    EXPECT_EQ(hermit::command_line::Parse(websocket_raw_response.argc(), websocket_raw_response.argv(), websocket_raw_response_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_request_args{ "Hermit.exe", "comfyui", "request", "--comfyui-api-method", "TRACE", "--comfyui-api-path", "/api/assets" };
    hermit::Config invalid_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_request_args.argc(), invalid_request_args.argv(), invalid_request_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs ambiguous_body_args{ "Hermit.exe", "comfyui", "request", "--comfyui-api-path", "/api/assets",
        "--comfyui-api-options", "{}", "--comfyui-api-body-file", "body.bin" };
    hermit::Config ambiguous_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ambiguous_body_args.argc(), ambiguous_body_args.argv(), ambiguous_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs websocket_missing_count{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-path", "/api/agent/events" };
    hermit::Config websocket_missing_count_cfg;
    EXPECT_EQ(hermit::command_line::Parse(websocket_missing_count.argc(), websocket_missing_count.argv(), websocket_missing_count_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs websocket_valid{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-path", "/api/agent/events",
        "--comfyui-api-websocket-send", R"({"type":"event"})", R"({"type":"text","value":"line\nbreak"})",
        "--comfyui-api-websocket-send-binary-file", "frame.bin", "frame-2.bin",
        "--comfyui-api-websocket-receive-count", "1" };
    hermit::Config websocket_valid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(websocket_valid.argc(), websocket_valid.argv(), websocket_valid_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(websocket_valid_cfg.cu.api_websocket_messages,
        (std::vector<std::string>{ R"({"type":"event"})", R"({"type":"text","value":"line\nbreak"})" }));
    EXPECT_TRUE(websocket_valid_cfg.cu.api_websocket_token.empty());
    EXPECT_EQ(websocket_valid_cfg.cu.api_websocket_binary_files, (std::vector<std::string>{ "frame.bin", "frame-2.bin" }));

    for (const std::string& count : { "0", "-1", "2147483648" })
    {
        CommandLineArgs invalid_receive_count{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-path", "/api/agent/events",
            "--comfyui-api-websocket-receive-count", count };
        hermit::Config invalid_receive_count_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_receive_count.argc(), invalid_receive_count.argv(), invalid_receive_count_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << count;
    }

    for (const std::string& action : { "history-item", "job", "job-cancel" })
    {
        CommandLineArgs missing_prompt_id{ "Hermit.exe", "comfyui", action };
        hermit::Config missing_prompt_id_cfg;
        EXPECT_EQ(hermit::command_line::Parse(missing_prompt_id.argc(), missing_prompt_id.argv(), missing_prompt_id_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << action;
    }

    hermit::Config prompt_id_ini_cfg;
    const auto prompt_id_options{ hermit::command_line::MakeOptionsDescription(prompt_id_ini_cfg, "comfyui", "history-item", "") };
    boost::program_options::variables_map prompt_id_values;
    std::istringstream prompt_id_ini{ "comfyui-prompt-id=prompt-ini\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(prompt_id_options, prompt_id_ini, prompt_id_values));
    boost::program_options::notify(prompt_id_values);
    EXPECT_EQ(prompt_id_ini_cfg.cu.api_prompt_id, "prompt-ini");

    hermit::Config websocket_binary_ini_cfg;
    const auto websocket_binary_options{ hermit::command_line::MakeOptionsDescription(websocket_binary_ini_cfg, "comfyui", "websocket", "") };
    boost::program_options::variables_map websocket_binary_values;
    std::istringstream websocket_binary_ini{ "comfyui-api-websocket-send-binary-file=inputs/frame.bin\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(websocket_binary_options, websocket_binary_ini, websocket_binary_values));
    boost::program_options::notify(websocket_binary_values);
    EXPECT_EQ(websocket_binary_ini_cfg.cu.api_websocket_binary_files, (std::vector<std::string>{ "inputs/frame.bin" }));

    hermit::Config websocket_receive_ini_cfg;
    const auto websocket_receive_options{ hermit::command_line::MakeOptionsDescription(websocket_receive_ini_cfg, "comfyui", "websocket", "") };
    boost::program_options::variables_map websocket_receive_values;
    std::istringstream websocket_receive_ini{ "comfyui-api-websocket-receive-count=3\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(websocket_receive_options, websocket_receive_ini, websocket_receive_values));
    boost::program_options::notify(websocket_receive_values);
    EXPECT_EQ(websocket_receive_ini_cfg.cu.api_websocket_receive_count, 3);

    hermit::Config websocket_token_ini_cfg;
    const auto websocket_token_options{ hermit::command_line::MakeOptionsDescription(websocket_token_ini_cfg, "comfyui", "websocket", "") };
    boost::program_options::variables_map websocket_token_values;
    std::istringstream websocket_token_ini{ "comfyui-api-websocket-token=a&b\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(websocket_token_options, websocket_token_ini, websocket_token_values));
    boost::program_options::notify(websocket_token_values);
    EXPECT_EQ(websocket_token_ini_cfg.cu.api_websocket_token, "a&b");

    CommandLineArgs request_websocket_token{ "Hermit.exe", "comfyui", "request", "--comfyui-api-path", "/custom",
        "--comfyui-api-websocket-token", "secret" };
    hermit::Config request_websocket_token_cfg;
    EXPECT_EQ(hermit::command_line::Parse(request_websocket_token.argc(), request_websocket_token.argv(), request_websocket_token_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs request_binary_file{ "Hermit.exe", "comfyui", "request", "--comfyui-api-path", "/custom",
        "--comfyui-api-websocket-send-binary-file", "frame.bin" };
    hermit::Config request_binary_file_cfg;
    EXPECT_EQ(hermit::command_line::Parse(request_binary_file.argc(), request_binary_file.argv(), request_binary_file_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config websocket_ini_cfg;
    const auto websocket_options{ hermit::command_line::MakeOptionsDescription(websocket_ini_cfg, "comfyui", "websocket", "") };
    boost::program_options::variables_map websocket_values;
    std::istringstream websocket_ini{ R"(comfyui-api-websocket-send={"type":"text","value":"line\nbreak"})" "\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(websocket_options, websocket_ini, websocket_values));
    boost::program_options::notify(websocket_values);
    EXPECT_EQ(websocket_ini_cfg.cu.api_websocket_messages,
        (std::vector<std::string>{ R"({"type":"text","value":"line\nbreak"})" }));

    CommandLineArgs websocket_body{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-path", "/api/agent/events",
        "--comfyui-api-websocket-receive-count", "1", "--comfyui-api-options", "{}" };
    hermit::Config websocket_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(websocket_body.argc(), websocket_body.argv(), websocket_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs abbreviated_websocket_option{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-ws-receive-count", "1" };
    hermit::Config abbreviated_websocket_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abbreviated_websocket_option.argc(), abbreviated_websocket_option.argv(), abbreviated_websocket_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_prefix_args{ "Hermit.exe", "comfyui", "system-stats", "--comfyui-api-prefix", "v2" };
    hermit::Config invalid_prefix_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_prefix_args.argc(), invalid_prefix_args.argv(), invalid_prefix_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, scopes_comfyui_api_prefix_to_route_selecting_actions)
{
    for (const std::string& action : { "upload-image", "upload-mask", "websocket" })
    {
        CommandLineArgs args{ "Hermit.exe", "comfyui", action, "--comfyui-api-prefix", "api" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << action;

        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "comfyui", action, "") };
        boost::program_options::variables_map values;
        std::istringstream ini{ "comfyui-api-prefix=api\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, ini, values), boost::program_options::unknown_option) << action;
    }

    CommandLineArgs typed_route_args{ "Hermit.exe", "comfyui", "system-stats", "--comfyui-api-prefix", "api" };
    hermit::Config typed_route_cfg;
    EXPECT_EQ(hermit::command_line::Parse(typed_route_args.argc(), typed_route_args.argv(), typed_route_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(typed_route_cfg.cu.api_prefix, "api");

    hermit::Config ini_cfg;
    const auto typed_route_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "system-stats", "") };
    boost::program_options::variables_map ini_values;
    std::istringstream ini{ "comfyui-api-prefix=api\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(typed_route_options, ini, ini_values));
    boost::program_options::notify(ini_values);
    EXPECT_EQ(ini_cfg.cu.api_prefix, "api");
}

TEST(ParseCommandLine, configures_comfyui_request_method_scope_and_values)
{
    const std::vector<std::string> methods{ "GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS" };
    for (const std::string& method : methods)
    {
        CommandLineArgs args{ "Hermit.exe", "comfyui", "request", "--comfyui-api-path", "/custom" ,
            "--comfyui-api-method", method };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << method;
        EXPECT_EQ(cfg.cu.api_method, method);
    }

    CommandLineArgs defaults{ "Hermit.exe", "comfyui", "request", "--comfyui-api-path", "/custom" };
    hermit::Config defaults_cfg;
    EXPECT_EQ(hermit::command_line::Parse(defaults.argc(), defaults.argv(), defaults_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(defaults_cfg.cu.api_method, "GET");

    for (const std::string& method : { "get", "TRACE" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "comfyui", "request", "--comfyui-api-path", "/custom", "--comfyui-api-method", method };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << method;
    }

    hermit::Config ini_cfg;
    const auto request_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "request", "") };
    boost::program_options::variables_map request_values;
    std::istringstream request_ini{ "comfyui-api-method=DELETE\ncomfyui-api-path=/custom\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(request_options, request_ini, request_values));
    boost::program_options::notify(request_values);
    EXPECT_EQ(ini_cfg.cu.api_method, "DELETE");

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(unsupported_cfg, "comfyui", "queue", "") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_ini{ "comfyui-api-method=POST\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_ini, unsupported_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_comfyui_host_for_api_and_generate_scopes)
{
    CommandLineArgs api_args{ "Hermit.exe", "comfyui", "queue", "--comfyui-host", "https://comfy.example.test" };
    hermit::Config api_cli_cfg;
    ASSERT_EQ(hermit::command_line::Parse(api_args.argc(), api_args.argv(), api_cli_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(api_cli_cfg.cu.host, "https://comfy.example.test");
    EXPECT_EQ(api_cli_cfg.cu.port, "8188");

    hermit::Config api_cfg;
    const auto api_options{ hermit::command_line::MakeOptionsDescription(api_cfg, "comfyui", "queue", "") };
    boost::program_options::variables_map api_values;
    std::istringstream api_ini{ "comfyui-host=https://comfy.example.test\ncomfyui-port=9443\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(api_options, api_ini, api_values));
    boost::program_options::notify(api_values);
    EXPECT_EQ(api_cfg.cu.host, "https://comfy.example.test");
    EXPECT_EQ(api_cfg.cu.port, "9443");

    hermit::Config generation_cfg;
    const auto generation_options{ hermit::command_line::MakeOptionsDescription(generation_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map generation_values;
    std::istringstream generation_ini{ "comfyui-host=workflow.example.test\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(generation_options, generation_ini, generation_values));
    boost::program_options::notify(generation_values);
    EXPECT_EQ(generation_cfg.cu.host, "workflow.example.test");
    EXPECT_EQ(generation_cfg.cu.port, "8188");

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(unsupported_cfg, "generate", "", "ollama") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_ini{ "comfyui-host=ignored.example.test\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_ini, unsupported_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, validates_comfyui_port_across_cli_and_ini)
{
    for (const std::string port : { "1", "65535" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-port", port };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.cu.port, port);
    }

    for (const std::string port : { "0", "65536", "abc", "8188x", "-1" })
    {
        CommandLineArgs args{ "Hermit.exe", "comfyui", "queue", "--comfyui-port", port };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << port;
    }

    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "comfyui", "queue", "") };
    boost::program_options::variables_map values;
    std::istringstream ini{ "comfyui-port=9443\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, ini, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.cu.port, "9443");

    hermit::Config invalid_cfg;
    const auto invalid_options{ hermit::command_line::MakeOptionsDescription(invalid_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map invalid_values;
    std::istringstream invalid_ini{ "comfyui-port=65536\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(invalid_options, invalid_ini, invalid_values));
    EXPECT_THROW(boost::program_options::notify(invalid_values), boost::program_options::invalid_option_value);
}

TEST(ParseCommandLine, preserves_comfyui_prompt_workflow_json)
{
    constexpr std::string_view workflow{ R"({"1":{"class_type":"CLIPTextEncode","inputs":{"text":"Line 1\nLine 2 and \"quoted\""}}})" };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-prompt", std::string{ workflow } };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.cu.prompt, workflow);

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map values;
    std::istringstream config{ "comfyui-prompt=" + std::string{ workflow } + "\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.cu.prompt, workflow);

    CommandLineArgs wrong_scope{ "Hermit.exe", "comfyui", "features", "--comfyui-prompt", std::string{ workflow } };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_prompt_file_for_generate_scope)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-prompt-file", "workflows/main.json" };
    hermit::Config cli_cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cli_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cli_cfg.cu.prompt_file, "workflows/main.json");

    hermit::Config ini_cfg;
    const auto generation_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map generation_values;
    std::istringstream generation_ini{ "comfyui-prompt-file=workflows/from-ini.json\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(generation_options, generation_ini, generation_values));
    boost::program_options::notify(generation_values);
    EXPECT_EQ(ini_cfg.cu.prompt_file, "workflows/from-ini.json");

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_ini;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_ini, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_EQ(defaults_cfg.cu.prompt_file, "prompt.json");

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "comfyui", "features", "") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_ini{ "comfyui-prompt-file=workflow.json\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_ini, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_comfyui_output_directory_for_generate_scope)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-output-directory", "renders/{{N}}" };
    hermit::Config cli_cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cli_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cli_cfg.cu.output_directory, "renders/{{N}}");

    hermit::Config ini_cfg;
    const auto generation_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map generation_values;
    std::istringstream generation_ini{ "comfyui-output-directory=render-output\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(generation_options, generation_ini, generation_values));
    boost::program_options::notify(generation_values);
    EXPECT_EQ(ini_cfg.cu.output_directory, "render-output");

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_ini;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_ini, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_EQ(defaults_cfg.cu.output_directory, "output");

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "comfyui", "features", "") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_ini{ "comfyui-output-directory=renders\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_ini, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_comfyui_upload_images_for_generate_scope)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-upload-images",
        "reference=inputs/ref=one.png", "logo=assets/logo.png" };
    hermit::Config cli_cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cli_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cli_cfg.cu.upload_images, (std::vector<std::string>{ "reference=inputs/ref=one.png", "logo=assets/logo.png" }));

    hermit::Config ini_cfg;
    const auto generation_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map generation_values;
    std::istringstream generation_ini{ "comfyui-upload-images=reference=inputs/reference.png\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(generation_options, generation_ini, generation_values));
    boost::program_options::notify(generation_values);
    EXPECT_EQ(ini_cfg.cu.upload_images, (std::vector<std::string>{ "reference=inputs/reference.png" }));

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_ini;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_ini, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_TRUE(defaults_cfg.cu.upload_images.empty());

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "comfyui", "features", "") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_ini{ "comfyui-upload-images=reference=inputs/reference.png\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_ini, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_comfyui_preserve_subdirectories_for_generate_scope)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-preserve-subdirectories" };
    hermit::Config cli_cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cli_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cli_cfg.cu.preserve_subdirectories);

    hermit::Config ini_cfg;
    const auto generation_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map generation_values;
    std::istringstream generation_ini{ "comfyui-preserve-subdirectories=true\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(generation_options, generation_ini, generation_values));
    boost::program_options::notify(generation_values);
    EXPECT_TRUE(ini_cfg.cu.preserve_subdirectories);

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_ini;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_ini, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_FALSE(defaults_cfg.cu.preserve_subdirectories);

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "comfyui", "features", "") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_ini{ "comfyui-preserve-subdirectories=true\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_ini, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_comfyui_template_path_for_template_file_scope)
{
    constexpr std::string_view template_path{ "Example Node/example_workflows/video demo.json" };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "template-file", "--comfyui-template-path", std::string{ template_path } };
    hermit::Config cli_cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cli_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cli_cfg.cu.api_template_path, template_path);

    hermit::Config ini_cfg;
    const auto template_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "comfyui", "template-file", "") };
    boost::program_options::variables_map template_values;
    std::istringstream template_ini{ "comfyui-template-path=Example Node/example_workflows/video demo.json\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(template_options, template_ini, template_values));
    boost::program_options::notify(template_values);
    EXPECT_EQ(ini_cfg.cu.api_template_path, template_path);

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "comfyui", "template-file", "") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_ini;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_ini, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_TRUE(defaults_cfg.cu.api_template_path.empty());

    CommandLineArgs missing_args{ "Hermit.exe", "comfyui", "template-file" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_args.argc(), missing_args.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "comfyui", "features", "") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_ini{ "comfyui-template-path=example/workflow.json\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_ini, wrong_scope_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_comfyui_prompt_target_for_generate_scope)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-prompt-target", "custom/prompt?client=hermit" };
    hermit::Config cli_cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cli_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cli_cfg.cu.prompt_target, "/custom/prompt?client=hermit");

    hermit::Config ini_cfg;
    const auto generation_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map generation_values;
    std::istringstream generation_ini{ "comfyui-prompt-target=workflow/submit\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(generation_options, generation_ini, generation_values));
    boost::program_options::notify(generation_values);
    EXPECT_EQ(ini_cfg.cu.prompt_target, "/workflow/submit");

    hermit::Config api_cfg;
    const auto api_options{ hermit::command_line::MakeOptionsDescription(api_cfg, "comfyui", "queue", "") };
    boost::program_options::variables_map api_values;
    std::istringstream api_ini{ "comfyui-prompt-target=/wrong-scope\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(api_options, api_ini, api_values), boost::program_options::unknown_option);

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_ini;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_ini, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_EQ(defaults_cfg.cu.prompt_target, "/prompt");
}

TEST(ParseCommandLine, configures_comfyui_upload_image_target_for_supported_scopes)
{
    const std::vector<std::pair<std::string, std::string>> supported_scopes
    {
        { "generate", "comfyui" },
        { "upload-image", "comfyui" }
    };
    for (const auto& [action, backend] : supported_scopes)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg,
            action == "generate" ? "generate" : "comfyui", action == "generate" ? "" : action,
            action == "generate" ? backend : "") };
        boost::program_options::variables_map values;
        std::istringstream ini{ "comfyui-upload-image-target=custom/upload/image\n" };
        ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, ini, values)) << action;
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.cu.upload_image_target, "/custom/upload/image") << action;
    }

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_ini;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_ini, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_EQ(defaults_cfg.cu.upload_image_target, "/upload/image");

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(unsupported_cfg, "comfyui", "upload-mask", "") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_ini{ "comfyui-upload-image-target=/not-supported\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_ini, unsupported_values),
        boost::program_options::unknown_option);
}


