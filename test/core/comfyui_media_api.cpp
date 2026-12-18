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
#include "cu_asset_api_internal.hpp"
#include "cu_manage_api_internal.hpp"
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
#include "test_support.hpp"


#include "core/loopback_http_server.hpp"
#include "core/websocket_test_support.hpp"

TEST(ComfyUiManageResponse, rejects_duplicate_catalog_and_settings_keys)
{
    hermit::Config cfg;
    hermit::public_api::HttpResponseData response{};
    response.status_code = 200;
    cfg.cu.api_action = "settings-get";
    response.body = R"({"setting":1})";
    EXPECT_EQ(hermit::cu::detail::ValidateManageApiResponse(cfg, response), response.body);
    response.body = R"({"setting":1,"setting":2})";
    EXPECT_THROW(hermit::cu::detail::ValidateManageApiResponse(cfg, response), std::invalid_argument);
    cfg.cu.api_action = "node-replacements";
    response.body = R"({"old":[{"new_node_id":"","new_node_id":"new"}]})";
    EXPECT_THROW(hermit::cu::detail::ValidateManageApiResponse(cfg, response), std::invalid_argument);
    cfg.cu.api_action = "models-experimental";
    response.body = R"([{"name":"a","name":"b","folders":[],"extensions":[]}])";
    EXPECT_THROW(hermit::cu::detail::ValidateManageApiResponse(cfg, response), std::invalid_argument);
}

TEST(ComfyUiAssetResponse, rejects_duplicate_keys_before_validating_records)
{
    using namespace hermit::cu::detail;
    hermit::public_api::HttpResponseData response{};
    response.status_code = 200;
    response.body = R"({"assets":[],"total":0,"has_more":false})";
    EXPECT_NO_THROW(ValidateAssetListResponse(response));
    response.body = R"({"assets":[],"total":-1,"total":0,"has_more":false})";
    EXPECT_THROW(ValidateAssetListResponse(response), std::invalid_argument);
    response.body = R"({"status":"failed","status":"completed","marked":0})";
    EXPECT_THROW(ValidateAssetPruneResponse(response), std::invalid_argument);
    response.body = R"({"id":"a","name":"n","created_new":true,"created_at":"t","updated_at":"t","tags":[],"user_metadata":{"x":1,"x":2}})";
    response.status_code = 201;
    EXPECT_THROW(ValidateAssetCreatedResponse(response), std::invalid_argument);
    response.status_code = 200;
    response.body = R"({"id":"a","name":"n","created_at":"t","updated_at":"t","tags":[],"user_metadata":{}})";
    EXPECT_NO_THROW(ValidateAssetResponse(response));
    response.body = R"({"id":"a","name":"n","created_at":"t","updated_at":"t","tags":[],"user_metadata":{},"size":-1})";
    EXPECT_THROW(ValidateAssetResponse(response), std::runtime_error);
}

TEST(ExceptionSafeMain, maps_comfyui_asset_export_task_id_to_status_request)
{
    const std::string task_id{ "4f1f3c6a-0d64-4ee5-86b0-5e558a4bf011" };
    const std::string response_body{ "{\"id\":\"" + task_id + "\",\"idempotency_key\":\"export:key\",\"task_name\":\"task:export\","
        "\"payload\":{\"job_ids\":[],\"asset_ids\":[\"01234567-89ab-cdef-0123-456789abcdef\"],"
        "\"naming_strategy\":\"preserve\",\"job_asset_name_filters\":{},\"include_previews\":false},"
        "\"status\":\"completed\",\"create_time\":\"2026-12-04T00:00:00Z\","
        "\"update_time\":\"2026-12-04T00:00:01Z\",\"result\":{\"success\":true}}" };
    LoopbackHttpServer server{ [&task_id, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/tasks/" + task_id);
        EXPECT_EQ(request.body(), "");
        EXPECT_EQ(request["comfy-user"], "export_user");
        EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-export-user");
        EXPECT_EQ(request["X-Proxy-Token"], "asset-export-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "asset-export-status", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-task-id", task_id, "--comfyui-user-id", "export_user",
        "--http-headers", R"({"Cookie":"session=asset-export-user","X-Proxy-Token":"asset-export-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_comfyui_asset_export_options_to_create_request)
{
    const nlohmann::json request_body{ { "asset_ids", nlohmann::json::array({ "01234567-89ab-cdef-0123-456789abcdef" }) },
        { "naming_strategy", "preserve" } };
    const std::string response_body{ R"({"task_id":"4f1f3c6a-0d64-4ee5-86b0-5e558a4bf011","status":"created","message":"Export task created"})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/assets/export");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        EXPECT_EQ(request["comfy-user"], "export_user");
        EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-export-user");
        EXPECT_EQ(request["X-Proxy-Token"], "asset-export-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::accepted, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "asset-export", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-api-options", request_body.dump(), "--comfyui-user-id", "export_user",
        "--http-headers", R"({"Cookie":"session=asset-export-user","X-Proxy-Token":"asset-export-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_comfyui_asset_export_name_to_viewer_url)
{
    const std::string export_name{ "comfy-export-2026-12-04-abcdef12.zip" };
    const std::string response_body{ "{\"url\":\"/api/view?filename=" + export_name + "&type=temp&subfolder=exports\"}" };
    LoopbackHttpServer server{ [&export_name, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/assets/exports/" + export_name);
        EXPECT_EQ(request.body(), "");
        EXPECT_EQ(request["comfy-user"], "export_user");
        EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-export-user");
        EXPECT_EQ(request["X-Proxy-Token"], "asset-export-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "asset-export-url", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-export-name", export_name, "--comfyui-user-id", "export_user",
        "--http-headers", R"({"Cookie":"session=asset-export-user","X-Proxy-Token":"asset-export-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_comfyui_asset_export_name_to_zip_download)
{
    const std::string export_name{ "comfy-export-2026-12-04-abcdef12.zip" };
    const std::string archive_bytes{ 'P', 'K', '\0', static_cast<char>(0xFF) };
    LoopbackHttpServer server{ [&export_name, &archive_bytes](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/view?filename=" + export_name + "&type=temp&subfolder=exports");
        EXPECT_EQ(request.body(), "");
        EXPECT_EQ(request["comfy-user"], "export_user");
        EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-export-user");
        EXPECT_EQ(request["X-Proxy-Token"], "asset-export-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/zip");
        response.body() = archive_bytes;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "asset-export-download", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-export-name", export_name, "--comfyui-user-id", "export_user",
        "--http-headers", R"({"Cookie":"session=asset-export-user","X-Proxy-Token":"asset-export-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), archive_bytes);
}

TEST(ExceptionSafeMain, maps_comfyui_asset_id_to_metadata_request)
{
    const std::string asset_id{ "01234567-89ab-cdef-0123-456789abcdef" };
    const std::string response_body{ R"({"id":"01234567-89ab-cdef-0123-456789abcdef","name":"model.safetensors","created_at":"2026-12-02T00:00:00Z","updated_at":"2026-12-03T00:00:00Z","tags":["models","model_type:checkpoints"],"user_metadata":{"source":"hermit"},"size":42,"is_immutable":false,"metadata":{"format":"safetensors"},"hash":"blake3:0123456789abcdef"})" };
    LoopbackHttpServer server{ [&asset_id, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/assets/" + asset_id);
        EXPECT_EQ(request.body(), "");
        EXPECT_EQ(request["comfy-user"], "asset_user");
        EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-session");
        EXPECT_EQ(request["X-Proxy-Token"], "asset-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "asset-get", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-asset-id", asset_id, "--comfyui-user-id", "asset_user",
        "--http-headers", R"({"Cookie":"session=asset-session","X-Proxy-Token":"asset-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_comfyui_asset_content_options_to_binary_download)
{
    const std::string asset_id{ "01234567-89ab-cdef-0123-456789abcdef" };
    const std::string binary{ '\0', static_cast<char>(0xFF), 'A' };
    LoopbackHttpServer server{ [&asset_id, &binary](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/assets/" + asset_id + "/content?disposition=inline");
        EXPECT_EQ(request.body(), "");
        EXPECT_EQ(request["comfy-user"], "asset_user");
        EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-session");
        EXPECT_EQ(request["X-Proxy-Token"], "asset-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/octet-stream");
        response.body() = binary;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "asset-content", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-asset-id", asset_id, "--comfyui-api-options", R"({"disposition":" Inline "})",
        "--comfyui-user-id", "asset_user", "--http-headers", R"({"Cookie":"session=asset-session","X-Proxy-Token":"asset-proxy"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), binary);
}

TEST(ExceptionSafeMain, maps_comfyui_asset_list_filters_and_pagination_to_query)
{
    const std::string response_body{ R"({"assets":[],"total":0,"has_more":false,"next_cursor":null})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/assets?limit=50&offset=10&order=desc&sort=created_at&tags_all=output&tags_all=checkpoint");
        EXPECT_EQ(request.body(), "");
        EXPECT_EQ(request["comfy-user"], "asset_user");
        EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-session");
        EXPECT_EQ(request["X-Proxy-Token"], "asset-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "asset-list", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-api-options",
        R"({"tags_all":["output","checkpoint"],"limit":50,"offset":10,"sort":"created_at","order":"desc"})",
        "--comfyui-user-id", "asset_user", "--http-headers", R"({"Cookie":"session=asset-session","X-Proxy-Token":"asset-proxy"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_comfyui_asset_tag_filters_to_loopback_queries)
{
    struct Case
    {
        std::string action;
        std::string options;
        std::string target;
        std::string response;
    };
    const std::vector<Case> cases
    {
        { "asset-tags", R"({"prefix":" model type ","limit":25,"offset":50,"order":"name_asc","include_zero":false})",
            "/api/tags?include_zero=false&limit=25&offset=50&order=name_asc&prefix=model+type",
            R"({"tags":[{"name":"model_type:checkpoints","count":12}],"total":1,"has_more":false})" },
        { "asset-tags-refine", R"({"tags_all":[" output "],"tags_any":"model_type:checkpoints,model_type:loras","name_contains":"model","limit":40})",
            "/api/assets/tags/refine?limit=40&name_contains=model&tags_all=output&tags_any=model_type:checkpoints&tags_any=model_type:loras",
            R"({"tag_counts":{"output":8,"model_type:checkpoints":3}})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_EQ(request.body(), "");
            EXPECT_EQ(request["comfy-user"], "asset_user");
            EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-session");
            EXPECT_EQ(request["X-Proxy-Token"], "asset-proxy");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "comfyui", test_case.action, "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
            "--comfyui-api-prefix", "api", "--comfyui-api-options", test_case.options, "--comfyui-user-id", "asset_user",
            "--http-headers", R"({"Cookie":"session=asset-session","X-Proxy-Token":"asset-proxy"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_comfyui_asset_seed_options_and_lifecycle_to_loopback)
{
    struct Case
    {
        std::string action;
        std::string options;
        boost::beast::http::verb method;
        std::string target;
        boost::beast::http::status status;
        std::string response;
        std::string body;
    };
    const std::vector<Case> cases
    {
        { "asset-seed", R"({"roots":["output","models"],"wait":true})", boost::beast::http::verb::post,
            "/api/assets/seed?wait=true", boost::beast::http::status::ok,
            R"({"status":"completed","progress":{"scanned":12,"total":12,"created":2,"skipped":10},"errors":[]})",
            R"({"roots":["output","models"]})" },
        { "asset-seed", R"({"roots":["output"]})", boost::beast::http::verb::post,
            "/api/assets/seed", boost::beast::http::status::accepted, R"({"status":"started"})", R"({"roots":["output"]})" },
        { "asset-seed-status", "", boost::beast::http::verb::get, "/api/assets/seed/status", boost::beast::http::status::ok,
            R"({"state":"running","progress":{"scanned":5,"total":10,"created":1,"skipped":4},"errors":[]})", "" },
        { "asset-seed-cancel", "", boost::beast::http::verb::post, "/api/assets/seed/cancel", boost::beast::http::status::ok,
            R"({"status":"idle"})", "" },
        { "asset-prune", "", boost::beast::http::verb::post, "/api/assets/prune", boost::beast::http::status::ok,
            R"({"status":"completed","marked":3})", "" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method);
            EXPECT_EQ(request.target(), test_case.target);
            if (test_case.body.empty()) EXPECT_EQ(request.body(), "");
            else EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body));
            EXPECT_EQ(request["comfy-user"], "asset_user");
            EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-session");
            EXPECT_EQ(request["X-Proxy-Token"], "asset-proxy");
            LoopbackHttpServer::Response response{ test_case.status, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "comfyui", test_case.action, "--comfyui-host", "127.0.0.1",
            "--comfyui-port", server.port(), "--comfyui-api-prefix", "api", "--comfyui-user-id", "asset_user",
            "--http-headers", R"({"Cookie":"session=asset-session","X-Proxy-Token":"asset-proxy"})", "--logging-file", "" };
        if (!test_case.options.empty())
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.push_back(test_case.options);
        }
        std::vector<char*> argv;
        argv.reserve(arguments.size());
        for (std::string& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_comfyui_standalone_image_and_mask_upload_options_to_loopback)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-comfyui-standalone-upload-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    const std::string image_bytes{ "PNG\0upload-image", 16 };
    {
        std::ofstream image{ output_root / "inputs" / "input.png", std::ios::binary };
        ASSERT_TRUE(image.is_open());
        image.write(image_bytes.data(), static_cast<std::streamsize>(image_bytes.size()));
    }
    struct UploadCase
    {
        std::string action;
        std::string target;
        std::string options;
        std::vector<std::string> expected_fields;
    };
    const std::vector<UploadCase> cases
    {
        { "upload-image", "/custom/upload/image", "", { "name=\"overwrite\"\r\n\r\ntrue" } },
        { "upload-mask", "/upload/mask", R"({"original_ref":{"filename":"base.png","type":"output","subfolder":"nested"},"type":"input","subfolder":"masks"})",
            { "name=\"original_ref\"\r\n\r\n{\"filename\":\"base.png\",\"subfolder\":\"nested\",\"type\":\"output\"}",
                "name=\"type\"\r\n\r\ninput", "name=\"subfolder\"\r\n\r\nmasks" } }
    };
    for (const UploadCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case, &image_bytes](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_EQ(request["X-Proxy-Token"], "comfy-standalone-upload");
            EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
            EXPECT_NE(request.body().find("filename=\"input.png\""), std::string::npos);
            EXPECT_NE(request.body().find(image_bytes), std::string::npos);
            for (const std::string& field : test_case.expected_fields)
                EXPECT_NE(request.body().find(field), std::string::npos) << field;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"name":"uploaded/input.png"})";
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "comfyui", test_case.action, "--comfyui-host", "127.0.0.1",
            "--comfyui-port", server.port(), "--comfyui-upload-file", "inputs/input.png",
            "--http-headers", R"({"X-Proxy-Token":"comfy-standalone-upload"})", "--path-base", output_root.string(), "--logging-file", "" };
        if (test_case.action == "upload-image")
        {
            arguments.emplace_back("--comfyui-upload-image-target");
            arguments.emplace_back("custom/upload/image");
        }
        if (!test_case.options.empty())
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.push_back(test_case.options);
        }
        std::vector<char*> argv;
        argv.reserve(arguments.size());
        for (std::string& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), "{\"name\":\"uploaded/input.png\"}\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_comfyui_asset_upload_and_hash_creation_to_loopback)
{
    const std::filesystem::path temp_directory{ std::filesystem::current_path() / "runtime-comfyui-asset-cli-upload-test" };
    std::filesystem::remove_all(temp_directory);
    std::filesystem::create_directories(temp_directory / "inputs");
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::error_code error; std::filesystem::remove_all(path, error); }
    } cleanup{ temp_directory };
    const std::filesystem::path upload_path{ temp_directory / "inputs" / "asset-upload-cli-test.bin" };
    const std::string binary{ "\0\x01\xFF" "asset-data", 13 };
    {
        std::ofstream file{ upload_path, std::ios::binary };
        ASSERT_TRUE(file.is_open());
        file.write(binary.data(), static_cast<std::streamsize>(binary.size()));
        ASSERT_TRUE(file.good());
    }
    const std::string asset_response{ R"({"id":"asset-id","name":"sample","created_new":true,"created_at":"2026-12-02T00:00:00Z","updated_at":"2026-12-02T00:00:00Z","tags":["output"],"user_metadata":{"source":"hermit"}})" };
    {
        LoopbackHttpServer server{ [&binary, &asset_response](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/api/assets");
            EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
            EXPECT_THAT(request.body(), testing::HasSubstr("name=\"file\"; filename=\"asset-upload-cli-test.bin\""));
            EXPECT_THAT(request.body(), testing::HasSubstr(binary));
            EXPECT_THAT(request.body(), testing::HasSubstr("name=\"name\"\r\n\r\nsample"));
            EXPECT_THAT(request.body(), testing::HasSubstr("name=\"tags\"\r\n\r\noutput"));
            EXPECT_THAT(request.body(), testing::HasSubstr("name=\"user_metadata\"\r\n\r\n{\"source\":\"hermit\"}"));
            EXPECT_EQ(request["comfy-user"], "asset_user");
            EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-session");
            EXPECT_EQ(request["X-Proxy-Token"], "asset-proxy");
            LoopbackHttpServer::Response response{ boost::beast::http::status::created, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = asset_response;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "comfyui", "asset-upload", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
            "--comfyui-api-prefix", "api", "--comfyui-upload-file", "inputs/asset-upload-cli-test.bin",
            "--path-base", temp_directory.string(), "--comfyui-api-options",
            R"({"name":"sample","tags":[" output "],"user_metadata":{"source":"hermit"}})", "--comfyui-user-id", "asset_user",
            "--http-headers", R"({"Cookie":"session=asset-session","X-Proxy-Token":"asset-proxy"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), asset_response + "\n");
    }

    {
        const std::string response_body{ R"({"id":"asset-id","name":"sample","created_new":false,"created_at":"2026-12-02T00:00:00Z","updated_at":"2026-12-02T00:00:00Z","tags":["output"],"user_metadata":{"source":"hermit"}})" };
        LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/api/assets/from-hash");
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("hash"), "blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
            EXPECT_EQ(body.at("name"), "sample");
            EXPECT_EQ(body.at("tags"), nlohmann::json::array({ "output" }));
            EXPECT_EQ(body.at("user_metadata").at("source"), "hermit");
            EXPECT_EQ(request["comfy-user"], "asset_user");
            EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-session");
            EXPECT_EQ(request["X-Proxy-Token"], "asset-proxy");
            LoopbackHttpServer::Response response{ boost::beast::http::status::created, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "comfyui", "asset-create-from-hash", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
            "--comfyui-api-prefix", "api", "--comfyui-api-options",
            R"({"hash":" BLAKE3:0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF ","name":"sample","tags":[" output ","output"],"user_metadata":{"source":"hermit"}})",
            "--comfyui-user-id", "asset_user", "--http-headers",
            R"({"Cookie":"session=asset-session","X-Proxy-Token":"asset-proxy"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), response_body + "\n");
    }
}

TEST(ExceptionSafeMain, maps_comfyui_job_options_and_ids_to_loopback_requests)
{
    struct Case
    {
        std::string action;
        std::string options;
        std::string prompt_id;
        boost::beast::http::verb method;
        std::string target;
        std::string body;
        std::string response;
    };
    const std::vector<Case> cases
    {
        { "jobs", R"({"status":"pending,failed","workflow_id":"workflow one","sort_by":"created_at","sort_order":"desc","limit":20,"offset":4})",
            "", boost::beast::http::verb::get,
            "/api/jobs?limit=20&offset=4&sort_by=created_at&sort_order=desc&status=pending,failed&workflow_id=workflow+one", "",
            R"({"jobs":[],"total":0})" },
        { "job", "", "job/one", boost::beast::http::verb::get, "/api/jobs/job%2Fone", "",
            R"({"job_id":"job/one","status":"running"})" },
        { "job-cancel", "", "job/one", boost::beast::http::verb::post, "/api/jobs/job%2Fone/cancel", "{}",
            R"({"status":"cancelled"})" },
        { "jobs-cancel", R"({"job_ids":["01234567-89ab-cdef-0123-456789abcdef","11234567-89ab-cdef-0123-456789abcdef"]})", "", boost::beast::http::verb::post, "/api/jobs/cancel",
            R"({"job_ids":["01234567-89ab-cdef-0123-456789abcdef","11234567-89ab-cdef-0123-456789abcdef"]})",
            R"({"cancelled":["01234567-89ab-cdef-0123-456789abcdef"]})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method);
            EXPECT_EQ(request.target(), test_case.target);
            if (test_case.body.empty()) EXPECT_EQ(request.body(), "");
            else EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body));
            EXPECT_EQ(request["comfy-user"], "job_user");
            EXPECT_EQ(request[boost::beast::http::field::cookie], "session=job-session");
            EXPECT_EQ(request["X-Proxy-Token"], "job-proxy");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "comfyui", test_case.action, "--comfyui-host", "127.0.0.1",
            "--comfyui-port", server.port(), "--comfyui-api-prefix", "api", "--comfyui-user-id", "job_user", "--http-headers",
            R"({"Cookie":"session=job-session","X-Proxy-Token":"job-proxy"})", "--logging-file", "" };
        if (!test_case.prompt_id.empty())
        {
            arguments.emplace_back("--comfyui-prompt-id");
            arguments.push_back(test_case.prompt_id);
        }
        if (!test_case.options.empty())
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.push_back(test_case.options);
        }
        std::vector<char*> argv;
        argv.reserve(arguments.size());
        for (std::string& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, rejects_invalid_comfyui_jobs_cancel_options)
{
    const std::vector<std::string> invalid_options
    {
        R"({})", R"({"job_ids":[]})", R"({"job_ids":"invalid"})",
        R"({"job_ids":["invalid"]})", R"({"job_ids":[42]})",
        R"({"job_ids":["01234567-89ab-cdef-0123-456789abcdef"],"extra":true})"
    };
    std::vector<std::string> options{ invalid_options };
    nlohmann::json too_many = nlohmann::json::array();
    for (int index{ 0 }; index < 101; ++index)
        too_many.push_back("01234567-89ab-cdef-0123-456789abcdef");
    options.push_back(nlohmann::json{ { "job_ids", too_many } }.dump());
    for (const std::string& value : options)
    {
        CommandLineArgs args{ "Hermit.exe", "comfyui", "jobs-cancel", "--comfyui-api-options", value, "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 1);
    }
}

TEST(ExceptionSafeMain, maps_comfyui_history_and_queue_options_to_loopback)
{
    struct Case
    {
        std::string action;
        std::string options;
        boost::beast::http::verb method;
        std::string target;
        std::string body;
        std::string response;
    };
    const std::vector<Case> cases
    {
        { "queue", "", boost::beast::http::verb::get, "/api/queue", "", R"({"queue_running":[],"queue_pending":[]})" },
        { "history", R"({"max_items":5,"offset":2})", boost::beast::http::verb::get,
            "/api/history?max_items=5&offset=2", "", R"({"prompt-1":{"outputs":{}}})" },
        { "history-update", R"({"clear":true})", boost::beast::http::verb::post, "/api/history",
            R"({"clear":true})", R"({"ok":true})" },
        { "history-update", R"({"delete":["prompt-1","prompt-2"]})", boost::beast::http::verb::post, "/api/history",
            R"({"delete":["prompt-1","prompt-2"]})", R"({"ok":true})" },
        { "queue-update", R"({"clear":true})", boost::beast::http::verb::post, "/api/queue",
            R"({"clear":true})", R"({"ok":true})" },
        { "queue-update", R"({"delete":["prompt-1","prompt-2"]})", boost::beast::http::verb::post, "/api/queue",
            R"({"delete":["prompt-1","prompt-2"]})", R"({"ok":true})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method);
            EXPECT_EQ(request.target(), test_case.target);
            if (test_case.body.empty()) EXPECT_EQ(request.body(), "");
            else EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body));
            EXPECT_EQ(request["comfy-user"], "history_user");
            EXPECT_EQ(request[boost::beast::http::field::cookie], "session=history-session");
            EXPECT_EQ(request["X-Proxy-Token"], "history-proxy");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "comfyui", test_case.action, "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
            "--comfyui-api-prefix", "api" };
        if (!test_case.options.empty())
        {
            arguments.insert(arguments.end(), { "--comfyui-api-options", test_case.options });
        }
        arguments.insert(arguments.end(), { "--comfyui-user-id", "history_user", "--http-headers",
            R"({"Cookie":"session=history-session","X-Proxy-Token":"history-proxy"})", "--logging-file", "" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action << " " << test_case.options;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action << " " << test_case.options;
    }
}

TEST(ExceptionSafeMain, maps_comfyui_interrupt_options_to_loopback)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/interrupt");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(R"({"prompt_id":"prompt-42"})"));
        EXPECT_EQ(request["comfy-user"], "interrupt-user");
        EXPECT_EQ(request[boost::beast::http::field::cookie], "session=interrupt-session");
        EXPECT_EQ(request["X-Proxy-Token"], "interrupt-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"interrupted":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "interrupt", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-api-options", R"({"prompt_id":"prompt-42"})", "--comfyui-user-id", "interrupt-user",
        "--http-headers", R"({"Cookie":"session=interrupt-session","X-Proxy-Token":"interrupt-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), R"({"interrupted":true})" "\n");
}

TEST(ExceptionSafeMain, maps_comfyui_history_item_id_to_loopback_route)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/history/prompt-42");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["comfy-user"], "history-item-user");
        EXPECT_EQ(request[boost::beast::http::field::cookie], "session=history-item-session");
        EXPECT_EQ(request["X-Proxy-Token"], "history-item-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"prompt-42":{"outputs":{"3":{"images":[{"filename":"result.png","subfolder":"","type":"output"}]}}}})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "history-item", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-prompt-id", "prompt-42", "--comfyui-user-id", "history-item-user",
        "--http-headers", R"({"Cookie":"session=history-item-session","X-Proxy-Token":"history-item-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), R"({"prompt-42":{"outputs":{"3":{"images":[{"filename":"result.png","subfolder":"","type":"output"}]}}}})" "\n");
}

TEST(ExceptionSafeMain, maps_comfyui_asset_mutation_options_to_loopback_requests)
{
    const std::string asset_id{ "01234567-89ab-cdef-0123-456789abcdef" };
    struct Case
    {
        std::string action;
        boost::beast::http::verb method;
        std::string target;
        std::string options;
        nlohmann::json expected_body;
        int status;
        std::string response;
    };
    const std::vector<Case> cases
    {
        { "asset-update", boost::beast::http::verb::put, "/api/assets/" + asset_id,
            R"({"name":"renamed","user_metadata":{"source":"hermit"},"preview_id":null})",
            nlohmann::json::parse(R"({"name":"renamed","user_metadata":{"source":"hermit"},"preview_id":null})"),
            200,
            R"({"id":"01234567-89ab-cdef-0123-456789abcdef","name":"renamed","created_at":"2026-12-04T00:00:00Z","updated_at":"2026-12-04T00:01:00Z","tags":["output"],"user_metadata":{"source":"hermit"}})" },
        { "asset-delete", boost::beast::http::verb::delete_, "/api/assets/" + asset_id, "", nlohmann::json::object(), 204, "" },
        { "asset-tags-add", boost::beast::http::verb::post, "/api/assets/" + asset_id + "/tags",
            R"({"tags":[" favorite ","favorite","project:demo"]})", nlohmann::json{ { "tags", { "favorite", "project:demo" } } }, 200,
            R"({"added":["favorite","project:demo"],"already_present":[],"total_tags":["output","favorite","project:demo"]})" },
        { "asset-tags-remove", boost::beast::http::verb::delete_, "/api/assets/" + asset_id + "/tags",
            R"({"tags":[" favorite ","favorite","project:demo"]})", nlohmann::json{ { "tags", { "favorite", "project:demo" } } }, 200,
            R"({"removed":["favorite"],"not_present":["project:demo"],"total_tags":["output"],"protected":[]})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_EQ(request["comfy-user"], "asset_user");
            EXPECT_EQ(request[boost::beast::http::field::cookie], "session=asset-session");
            EXPECT_EQ(request["X-Proxy-Token"], "asset-proxy");
            if (test_case.expected_body.empty()) EXPECT_EQ(request.body(), "");
            else EXPECT_EQ(nlohmann::json::parse(request.body()), test_case.expected_body);
            if (!test_case.options.empty() && test_case.method != boost::beast::http::verb::delete_)
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            LoopbackHttpServer::Response response{ static_cast<boost::beast::http::status>(test_case.status), 11 };
            if (!test_case.response.empty())
            {
                response.set(boost::beast::http::field::content_type, "application/json");
                response.body() = test_case.response;
            }
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "comfyui", test_case.action, "--comfyui-host", "127.0.0.1",
            "--comfyui-port", server.port(), "--comfyui-api-prefix", "api", "--comfyui-asset-id", asset_id,
            "--comfyui-user-id", "asset_user", "--http-headers",
            R"({"Cookie":"session=asset-session","X-Proxy-Token":"asset-proxy"})", "--logging-file", "" };
        if (!test_case.options.empty())
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.push_back(test_case.options);
        }
        std::vector<char*> argv;
        argv.reserve(arguments.size());
        for (std::string& argument : arguments) argv.push_back(argument.data());
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(static_cast<int>(argv.size()), argv.data()), 0) << test_case.action;
        server.Finish();
        if (!test_case.response.empty()) EXPECT_EQ(cout.str(), test_case.response + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, generates_comfyui_workflow_from_cli_and_saves_output)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-comfyui-cli-generation-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    const std::string reference_image_bytes{ "PNG\0source-image", 16 };
    {
        std::ofstream reference_image{ output_root / "inputs" / "reference.png", std::ios::binary };
        ASSERT_TRUE(reference_image.is_open());
        reference_image.write(reference_image_bytes.data(), static_cast<std::streamsize>(reference_image_bytes.size()));
    }
    {
        std::ofstream workflow_file{ output_root / "inputs" / "workflow.json" };
        ASSERT_TRUE(workflow_file.is_open());
        workflow_file << R"({"1":{"class_type":"test","inputs":{"image":"{{reference}}"}}})";
    }
    const std::string image_bytes{ "PNG\0generated-image", 19 };
    std::vector<std::string> request_targets;
    LoopbackHttpServer server{ [&request_targets, &image_bytes, &reference_image_bytes](const LoopbackHttpServer::Request& request)
    {
        request_targets.emplace_back(request.target());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        if (request.target() == "/custom/upload/image")
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
            EXPECT_NE(request.body().find("filename=\"reference.png\""), std::string::npos);
            EXPECT_NE(request.body().find(reference_image_bytes), std::string::npos);
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"name":"uploaded/reference.png"})";
        }
        else if (request.target() == "/custom/prompt")
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("prompt").at("1").at("class_type"), "test");
            EXPECT_EQ(body.at("prompt").at("1").at("inputs").at("image"), "uploaded/reference.png");
            response.body() = R"({"prompt_id":"prompt-1"})";
        }
        else if (request.target() == "/history/prompt-1")
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            response.body() = R"({"prompt-1":{"outputs":{"node":{"images":[{"filename":"generated.png","subfolder":"nested/folder","type":"output"}]}}}})";
        }
        else
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_THAT(request.target(), testing::StartsWith("/?filename=generated.png&subfolder=nested/folder&type=output"));
            response.body() = image_bytes;
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-host", "127.0.0.1",
        "--comfyui-port", server.port(), "--comfyui-prompt-target", "custom/prompt", "--comfyui-prompt-file", "inputs/workflow.json",
        "--comfyui-upload-images", "reference=inputs/reference.png", "--comfyui-upload-image-target", "custom/upload/image",
        "--comfyui-output-directory", "renders", "--comfyui-preserve-subdirectories", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    ASSERT_EQ(request_targets.size(), 4U);
    EXPECT_EQ(request_targets[0], "/custom/upload/image");
    EXPECT_EQ(request_targets[1], "/custom/prompt");
    EXPECT_EQ(request_targets[2], "/history/prompt-1");
    EXPECT_THAT(request_targets[3], testing::StartsWith("/?filename=generated.png"));
    const std::filesystem::path image_path{ output_root / "renders" / "nested" / "folder" / "generated.png" };
    std::ifstream image{ image_path, std::ios::binary };
    ASSERT_TRUE(image.is_open()) << image_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} }), image_bytes);
}

TEST(ExceptionSafeMain, maps_comfyui_inline_prompt_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-comfyui-inline-prompt-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    const std::string image_bytes{ "PNG\0inline-image", 15 };
    std::vector<std::string> request_targets;
    LoopbackHttpServer server{ [&request_targets, &image_bytes](const LoopbackHttpServer::Request& request)
    {
        request_targets.emplace_back(request.target());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request.target() == "/prompt")
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("prompt").at("1").at("class_type"), "CLIPTextEncode");
            EXPECT_EQ(body.at("prompt").at("1").at("inputs").at("text"), "Line 1\nLine 2 and \"quoted\"");
            response.body() = R"({"prompt_id":"inline-prompt"})";
        }
        else if (request.target().starts_with("/?filename=inline.png"))
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            response.set(boost::beast::http::field::content_type, "image/png");
            response.body() = image_bytes;
        }
        else
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/history/inline-prompt");
            response.body() = R"({"inline-prompt":{"outputs":{"1":{"images":[{"filename":"inline.png","subfolder":"","type":"output"}]}}}})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-host", "127.0.0.1",
        "--comfyui-port", server.port(), "--comfyui-prompt",
        R"({"1":{"class_type":"CLIPTextEncode","inputs":{"text":"Line 1\nLine 2 and \"quoted\""}}})",
        "--comfyui-output-directory", "renders", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    ASSERT_EQ(request_targets.size(), 3U);
    EXPECT_EQ(request_targets[0], "/prompt");
    EXPECT_EQ(request_targets[1], "/history/inline-prompt");
    EXPECT_THAT(request_targets[2], testing::StartsWith("/?filename=inline.png"));
    std::ifstream image{ output_root / "renders" / "inline.png", std::ios::binary };
    ASSERT_TRUE(image.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} }), image_bytes);
}

TEST(ExceptionSafeMain, saves_koboldcpp_speech_with_mime_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-speech-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    const std::string audio{ "MP3\0voice", 9 };
    LoopbackHttpServer server{ [&audio](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/extra/tts");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("input"), "Hello there.");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/mpeg");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp",
        "--request-json", R"({"input":"Hello there.","response_format":"mp3"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/voice" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "voice.mp3", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, maps_koboldcpp_speech_route_aliases_to_cli_requests)
{
    struct TestCase
    {
        std::string path;
        std::string body;
        std::string content_type;
        std::string output_extension;
        bool uses_bearer_auth;
    };
    const std::vector<TestCase> cases{
        { "/v1/audio/speech", R"({"input":"Hello","voice":"alloy","response_format":"wav"})",
            "audio/wav", ".wav", true },
        { "/audio/speech", R"({"input":"Hello","voice":"alloy","response_format":"mp3"})",
            "audio/mpeg", ".mp3", true },
        { "/tts_to_audio", R"({"text":"Hello","speaker_wav":"speaker.wav","language":"en"})",
            "audio/wav", ".wav", false }
    };
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-koboldcpp-speech-route-alias-test" };
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    std::size_t request_index{};
    const std::string audio{ "speech\0bytes", 12 };
    LoopbackHttpServer server{ [&cases, &request_index, &audio](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-speech-alias");
        EXPECT_EQ(request[boost::beast::http::field::authorization],
            test_case.uses_bearer_auth ? "Bearer kobold-speech-key" : "");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, test_case.content_type);
        response.body() = audio;
        return response;
    } };
    for (std::size_t index{}; index < cases.size(); ++index)
    {
        const TestCase& test_case{ cases[index] };
        std::vector<std::string> arguments{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp",
            "--http-path", test_case.path, "--request-json", test_case.body,
            "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--http-headers", R"({"X-Proxy-Token":"kobold-speech-alias"})",
            "--output-file", "renders/voice-" + std::to_string(index), "--path-base", root.string(), "--logging-file", "" };
        if (test_case.uses_bearer_auth)
        {
            arguments.emplace_back("--api-key");
            arguments.emplace_back("kobold-speech-key");
        }
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.path;
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    for (std::size_t index{}; index < cases.size(); ++index)
    {
        std::ifstream output{ root / "renders" / ("voice-" + std::to_string(index) + cases[index].output_extension),
            std::ios::binary };
        ASSERT_TRUE(output.is_open()) << cases[index].path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_transcription_routes_and_inputs_to_cli_requests)
{
    struct TestCase
    {
        std::string path;
        std::string request_json;
        bool uses_audio_file;
    };
    const std::vector<TestCase> cases{
        { "/api/extra/transcribe", R"({"language":"ja","prompt":"names"})", true },
        { "/v1/audio/transcriptions", R"({"language":"ja","prompt":"names"})", true },
        { "/audio/transcriptions", R"({"language":"ja","prompt":"names"})", true },
        { "/api/extra/transcribe",
            R"({"audio_data":"data:audio/wav;base64,UklGRg==","language":"ja","langcode":"ja","prompt":"names","suppress_non_speech":true})",
            false }
    };
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-koboldcpp-transcription-routes-test" };
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    std::filesystem::create_directories(root);
    const std::string audio{ "RIFF\0WAVE\x01\x02", 12 };
    { std::ofstream input{ root / "speech.wav", std::ios::binary }; input.write(audio.data(), static_cast<std::streamsize>(audio.size())); }
    std::size_t request_index{};
    const std::string response_body{ R"({"text":"recognized","language":"ja"})" };
    LoopbackHttpServer server{ [&cases, &request_index, &audio, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-transcription-key");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-transcription");
        if (test_case.uses_audio_file)
        {
            EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
            EXPECT_THAT(request.body(), testing::HasSubstr("name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n"));
            EXPECT_NE(request.body().find(audio), std::string::npos);
            EXPECT_THAT(request.body(), testing::HasSubstr("name=\"language\"\r\n\r\nja\r\n"));
            EXPECT_THAT(request.body(), testing::HasSubstr("name=\"prompt\"\r\n\r\nnames\r\n"));
        }
        else
        {
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.request_json));
        }
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "speech", "transcribe", "--backend", "koboldcpp",
            "--http-path", test_case.path, "--request-json", test_case.request_json,
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "kobold-transcription-key",
            "--http-headers", R"({"X-Proxy-Token":"kobold-transcription"})", "--path-base", root.string(), "--logging-file", "" };
        if (test_case.uses_audio_file)
        {
            arguments.emplace_back("--input-audio");
            arguments.emplace_back("speech.wav");
        }
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.path;
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), response_body + "\n" + response_body + "\n" + response_body + "\n" + response_body + "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_speaker_list_route_aliases_to_cli_requests)
{
    struct TestCase
    {
        std::string option_path;
        std::string request_path;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "", "/api/extra/speakers_list", R"(["native-speaker"])" },
        { "/api/extra/speakers_list", "/api/extra/speakers_list", R"(["native-speaker"])" },
        { "/v1/audio/voices", "/v1/audio/voices", R"({"status":"ok","voices":["openai-speaker"]})" },
        { "/audio/voices", "/audio/voices", R"({"status":"ok","voices":["legacy-speaker"]})" },
        { "/speakers_list", "/speakers_list", R"(["xtts-speaker.wav"])" },
        { "/speakers", "/speakers", R"([{"name":"XTTS voice","voice_id":"xtts-speaker"}])" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), test_case.request_path);
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-speaker-routes");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "speech", "speakers", "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--http-headers", R"({"X-Proxy-Token":"kobold-speaker-routes"})", "--logging-file", "" };
        if (!test_case.option_path.empty())
        {
            arguments.emplace_back("--http-path");
            arguments.emplace_back(test_case.option_path);
        }
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.request_path;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_koboldcpp_xtts_settings_and_legacy_voice_routes_to_cli)
{
    struct Route
    {
        std::string method;
        std::string path;
        std::string request_body;
        std::string response_body;
    };
    const std::vector<Route> routes{
        { "GET", "/get_tts_settings", "", R"({"speed":1.0})" },
        { "POST", "/set_tts_settings", R"({"speed":1.0})", R"({"updated":true})" },
        { "GET", "/voice/check", "", R"({"available":true})" },
        { "GET", "/voice/speakers", "", R"(["legacy-speaker"])" },
        { "GET", "/voice/vits", "", R"({"voices":["legacy-vits"]})" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&routes, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, routes.size());
        if (request_index >= routes.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const Route& route{ routes[request_index++] };
        EXPECT_EQ(request.method_string(), route.method);
        EXPECT_EQ(request.target(), route.path);
        EXPECT_EQ(request.body(), route.request_body);
        EXPECT_EQ(request[boost::beast::http::field::authorization], "");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-xtts-routes");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = route.response_body;
        return response;
    } };
    for (const Route& route : routes)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-method", route.method,
            "--http-path", route.path, "--http-headers", R"({"X-Proxy-Token":"kobold-xtts-routes"})", "--logging-file", "" };
        if (!route.request_body.empty())
        {
            arguments.emplace_back("--request-json");
            arguments.push_back(route.request_body);
        }
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << route.path;
        EXPECT_EQ(cout.str(), route.response_body + "\n") << route.path;
    }
    server.Finish();
    EXPECT_EQ(request_index, routes.size());
}

TEST(ExceptionSafeMain, saves_llama_cpp_speech_with_mime_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-llama-speech-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    const std::string audio{ "WAVE\0speech", 11 };
    LoopbackHttpServer server{ [&audio](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/speech");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("input"), "Hello there.");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav;rate=24000");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp",
        "--request-json", R"({"input":"Hello there.","response_format":"wav"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/voice" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "voice.wav", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, maps_llama_cpp_speech_route_alias_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-llama-speech-alias-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    const std::string audio{ "alias-wave\0data", 15 };
    LoopbackHttpServer server{ [&audio](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/audio/speech");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-speech-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-speech-alias");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("input"), "Alias speech.");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp", "--http-path", "/audio/speech",
        "--request-json", R"({"input":"Alias speech.","response_format":"wav"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "llama-speech-key", "--http-headers",
        R"({"X-Proxy-Token":"llama-speech-alias"})", "--path-base", output_root.string(), "--logging-file", "",
        "--output-file", "renders/voice" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "voice.wav", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, maps_llama_cpp_native_tts_to_cli_request)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-llama-native-tts-route-test" };
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    std::filesystem::create_directories(root / "inputs");
    const std::string multipart_body{ "--HermitBoundary\r\nContent-Disposition: form-data; name=\"text\"\r\n\r\nHello from native TTS\r\n--HermitBoundary--\r\n" };
    {
        std::ofstream input{ root / "inputs" / "tts.multipart", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(multipart_body.data(), static_cast<std::streamsize>(multipart_body.size()));
        ASSERT_TRUE(input.good());
    }
    const std::string audio{ "native-wave\0data", 16 };
    LoopbackHttpServer server{ [&multipart_body, &audio](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/tts");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "multipart/form-data; boundary=HermitBoundary");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-native-tts-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-native-tts");
        EXPECT_EQ(request.body(), multipart_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp", "--http-path", "/tts",
        "--request-body-file", "inputs/tts.multipart", "--request-content-type", "multipart/form-data; boundary=HermitBoundary",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "llama-native-tts-key",
        "--http-headers", R"({"X-Proxy-Token":"llama-native-tts"})", "--path-base", root.string(),
        "--logging-file", "", "--output-file", "renders/voice" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "voice.wav", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, maps_llama_cpp_transcription_route_aliases_to_cli_requests)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-llama-transcription-route-test" };
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    std::filesystem::create_directories(root / "inputs");
    std::string multipart_body{ "--HermitBoundary\r\nContent-Disposition: form-data; name=\"file\"; filename=\"voice.wav\"\r\nContent-Type: audio/wav\r\n\r\nWAVE" };
    multipart_body.push_back('\0');
    multipart_body += "audio\r\n--HermitBoundary--\r\n";
    {
        std::ofstream input{ root / "inputs" / "transcription.multipart", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(multipart_body.data(), static_cast<std::streamsize>(multipart_body.size()));
        ASSERT_TRUE(input.good());
    }
    const std::vector<std::pair<std::string, std::string>> routes{
        { "", "/v1/audio/transcriptions" }, { "/audio/transcriptions", "/audio/transcriptions" } };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&routes, &request_index, &multipart_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, routes.size());
        if (request_index >= routes.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const std::string& expected_target = routes[request_index++].second;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), expected_target);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "multipart/form-data; boundary=HermitBoundary");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-transcription-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-transcription-routes");
        EXPECT_EQ(request.body(), multipart_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"text":"recognized through CLI"})";
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    for (const auto& [option_path, expected_target] : routes)
    {
        static_cast<void>(expected_target);
        std::vector<std::string> arguments{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--request-body-file", "inputs/transcription.multipart",
            "--request-content-type", "multipart/form-data; boundary=HermitBoundary", "--api-key", "llama-transcription-key",
            "--http-headers", R"({"X-Proxy-Token":"llama-transcription-routes"})", "--path-base", root.string() };
        if (!option_path.empty()) arguments.insert(arguments.end(), { "--http-path", option_path });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << option_path;
    }
    server.Finish();
    EXPECT_EQ(request_index, routes.size());
    EXPECT_EQ(cout.str(), R"({"text":"recognized through CLI"})" "\n" R"({"text":"recognized through CLI"})" "\n");
}

TEST(ExceptionSafeMain, saves_koboldcpp_music_with_mime_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-music-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    {
        std::ofstream plan{ output_root / "inputs" / "music-plan.json" };
        ASSERT_TRUE(plan.is_open());
        plan << R"({"plan":"file-plan","response_format":"mp3"})";
    }
    const std::string audio{ "MP3\0music", 8 };
    LoopbackHttpServer server{ [&audio](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/extra/music/generate");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("plan"), "file-plan");
        EXPECT_EQ(body.at("response_format"), "mp3");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/mpeg");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "music", "generate", "--backend", "koboldcpp",
        "--request-body-file", "inputs/music-plan.json", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/track" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "track.mp3", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, maps_ollama_audio_transcription_to_cli_multipart_and_sse)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-ollama-audio-transcription-cli-test" };
    std::filesystem::remove_all(root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ root };
    std::filesystem::create_directories(root / "inputs");
    const std::string audio_bytes{ "RIFF\0WAVE\x01\x02audio", 16 };
    {
        std::ofstream audio{ root / "inputs" / "speech.wav", std::ios::binary };
        ASSERT_TRUE(audio.is_open());
        audio.write(audio_bytes.data(), static_cast<std::streamsize>(audio_bytes.size()));
        ASSERT_TRUE(audio.good());
    }
    struct TestCase
    {
        std::string options;
        bool streaming;
        std::string response;
    };
    const std::vector<TestCase> cases{
        { R"({"language":"ja","prompt":"meeting audio","response_format":"json","temperature":0.2})", false,
            R"({"text":"recognized words","segments":[]})" },
        { R"({"response_format":"json","stream":true})", true,
            "data: {\"type\":\"transcript.text.delta\",\"delta\":\"recognized \"}\n\n"
            "data: {\"type\":\"transcript.text.done\",\"text\":\"recognized words\",\"usage\":{}}\n\n" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index, &audio_bytes](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/transcriptions");
        EXPECT_TRUE(std::string{ request[boost::beast::http::field::content_type] }.starts_with("multipart/form-data; boundary="));
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-transcription-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-transcription");
        EXPECT_NE(request.body().find("name=\"file\"; filename=\"speech.wav\""), std::string::npos);
        EXPECT_NE(request.body().find(audio_bytes), std::string::npos);
        EXPECT_NE(request.body().find("name=\"model\"\r\n\r\nwhisper-model\r\n"), std::string::npos);
        EXPECT_NE(request.body().find("name=\"response_format\"\r\n\r\njson\r\n"), std::string::npos);
        if (test_case.streaming)
            EXPECT_NE(request.body().find("name=\"stream\"\r\n\r\ntrue\r\n"), std::string::npos);
        else
        {
            EXPECT_NE(request.body().find("name=\"language\"\r\n\r\nja\r\n"), std::string::npos);
            EXPECT_NE(request.body().find("name=\"prompt\"\r\n\r\nmeeting audio\r\n"), std::string::npos);
            EXPECT_NE(request.body().find("name=\"temperature\"\r\n\r\n0.2\r\n"), std::string::npos);
        }
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type,
            test_case.streaming ? "text/event-stream; charset=utf-8" : "application/json");
        response.body() = test_case.response;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        CommandLineArgs args{ "Hermit.exe", "speech", "transcribe", "--backend", "ollama", "--input-audio", "inputs/speech.wav",
            "--model", "whisper-model", "--request-json", test_case.options, "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--api-key", "ollama-transcription-key", "--http-headers",
            R"({"X-Proxy-Token":"ollama-transcription"})", "--path-base", root.string(), "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        expected_output.append(test_case.response);
        if (!test_case.streaming) expected_output.push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_ollama_audio_translation_to_cli_multipart_and_sse)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-ollama-audio-translation-cli-test" };
    std::filesystem::remove_all(root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ root };
    std::filesystem::create_directories(root / "inputs");
    const std::string audio_bytes{ "RIFF\0WAVE\x01\x02audio", 16 };
    {
        std::ofstream audio{ root / "inputs" / "speech.wav", std::ios::binary };
        ASSERT_TRUE(audio.is_open());
        audio.write(audio_bytes.data(), static_cast<std::streamsize>(audio_bytes.size()));
        ASSERT_TRUE(audio.good());
    }
    struct TestCase
    {
        std::string options;
        bool streaming;
        std::string response;
    };
    const std::vector<TestCase> cases{
        { R"({"language":"en","to_language":"ja","prompt":"meeting audio","response_format":"text","temperature":0.2})", false,
            "translated words" },
        { R"({"to_language":"ja","stream":true})", true,
            "data: {\"type\":\"transcript.text.delta\",\"delta\":\"translated \"}\n\n"
            "data: {\"type\":\"transcript.text.done\",\"text\":\"translated words\"}\n\n" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index, &audio_bytes](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/translations");
        EXPECT_TRUE(std::string{ request[boost::beast::http::field::content_type] }.starts_with("multipart/form-data; boundary="));
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-translation-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-translation");
        EXPECT_NE(request.body().find("name=\"file\"; filename=\"speech.wav\""), std::string::npos);
        EXPECT_NE(request.body().find(audio_bytes), std::string::npos);
        EXPECT_NE(request.body().find("name=\"model\"\r\n\r\nwhisper-model\r\n"), std::string::npos);
        EXPECT_NE(request.body().find("name=\"to_language\"\r\n\r\nja\r\n"), std::string::npos);
        if (test_case.streaming)
            EXPECT_NE(request.body().find("name=\"stream\"\r\n\r\ntrue\r\n"), std::string::npos);
        else
        {
            EXPECT_NE(request.body().find("name=\"language\"\r\n\r\nen\r\n"), std::string::npos);
            EXPECT_NE(request.body().find("name=\"prompt\"\r\n\r\nmeeting audio\r\n"), std::string::npos);
            EXPECT_NE(request.body().find("name=\"response_format\"\r\n\r\ntext\r\n"), std::string::npos);
            EXPECT_NE(request.body().find("name=\"temperature\"\r\n\r\n0.2\r\n"), std::string::npos);
        }
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type,
            test_case.streaming ? "text/event-stream; charset=utf-8" : "text/plain");
        response.body() = test_case.response;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        CommandLineArgs args{ "Hermit.exe", "speech", "translate", "--backend", "ollama", "--input-audio", "inputs/speech.wav",
            "--model", "whisper-model", "--request-json", test_case.options, "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--api-key", "ollama-translation-key", "--http-headers",
            R"({"X-Proxy-Token":"ollama-translation"})", "--path-base", root.string(), "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        expected_output.append(test_case.response);
        if (!test_case.streaming) expected_output.push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_vllm_audio_transcription_and_translation_to_cli_requests)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-vllm-audio-transcription-cli-test" };
    std::filesystem::remove_all(root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ root };
    std::filesystem::create_directories(root / "inputs");
    const std::string audio_bytes{ "RIFF\0WAVE\x01\x02" "audio", 16 };
    {
        std::ofstream audio{ root / "inputs" / "speech.wav", std::ios::binary };
        ASSERT_TRUE(audio.is_open());
        audio.write(audio_bytes.data(), static_cast<std::streamsize>(audio_bytes.size()));
        ASSERT_TRUE(audio.good());
    }
    struct TestCase
    {
        std::string command;
        std::string target;
        std::string model;
        std::string options;
        bool streaming;
        std::string transcript;
    };
    const std::vector<TestCase> cases{
        { "transcribe", "/v1/audio/transcriptions", "vllm-asr-model",
            R"({"language":"ja","response_format":"verbose_json","temperature":0.2,"stream":false,"timestamp_granularities":["word","segment"]})",
            false, R"({"text":"recognized words"})" },
        { "translate", "/v1/audio/translations", "vllm-translation-model", "", false,
            R"({"text":"translated words"})" },
        { "transcribe", "/v1/audio/transcriptions", "vllm-asr-model",
            R"({"response_format":"json","stream":true,"stream_include_usage":true})", true,
            "data: {\"id\":\"trsc-cli\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"vllm-asr-model\",\"choices\":[{\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n"
            "data: {\"id\":\"trsc-cli\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"vllm-asr-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":3,\"completion_tokens\":2,\"total_tokens\":5}}\n\n"
            "data: [DONE]\n\n" },
        { "translate", "/v1/audio/translations", "vllm-translation-model",
            R"({"language":"it","stream":true,"stream_include_usage":true})", true,
            "data: {\"id\":\"translation-cli\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"vllm-translation-model\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Hello\"},\"finish_reason\":null}]}\n\n"
            "data: {\"id\":\"translation-cli\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"vllm-translation-model\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
            "data: {\"id\":\"translation-cli\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"vllm-translation-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":4,\"completion_tokens\":2,\"total_tokens\":6}}\n\n"
            "data: [DONE]\n\n" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index, &audio_bytes](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case = cases[request_index++];
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.target);
        EXPECT_TRUE(std::string{ request[boost::beast::http::field::content_type] }.starts_with("multipart/form-data; boundary="));
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-speech-cli-key");
        EXPECT_EQ(request["X-Trace"], "vllm-speech-cli");
        EXPECT_NE(request.body().find("name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n"), std::string::npos);
        EXPECT_NE(request.body().find(audio_bytes), std::string::npos);
        EXPECT_NE(request.body().find("name=\"model\"\r\n\r\n" + test_case.model + "\r\n"), std::string::npos);
        if (test_case.streaming)
        {
            EXPECT_NE(request.body().find("name=\"stream\"\r\n\r\ntrue\r\n"), std::string::npos);
            EXPECT_NE(request.body().find("name=\"stream_include_usage\"\r\n\r\ntrue\r\n"), std::string::npos);
            if (test_case.command == "translate")
                EXPECT_NE(request.body().find("name=\"language\"\r\n\r\nit\r\n"), std::string::npos);
        }
        else if (!test_case.options.empty())
        {
            EXPECT_NE(request.body().find("name=\"language\"\r\n\r\nja\r\n"), std::string::npos);
            EXPECT_NE(request.body().find("name=\"response_format\"\r\n\r\nverbose_json\r\n"), std::string::npos);
            EXPECT_NE(request.body().find("name=\"timestamp_granularities[]\"\r\n\r\nword\r\n"), std::string::npos);
            EXPECT_NE(request.body().find("name=\"timestamp_granularities[]\"\r\n\r\nsegment\r\n"), std::string::npos);
        }
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type,
            test_case.streaming ? "text/event-stream; charset=utf-8" : "application/json");
        response.body() = test_case.transcript;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "speech", test_case.command, "--backend", "vllm",
            "--input-audio", "inputs/speech.wav", "--model", test_case.model, "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--api-key", "vllm-speech-cli-key", "--http-headers",
            R"({"X-Trace":"vllm-speech-cli"})", "--path-base", root.string() };
        if (!test_case.options.empty()) arguments.insert(arguments.end(), { "--request-json", test_case.options });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.command;
        expected_output.append(test_case.transcript);
        if (!test_case.streaming) expected_output.push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, saves_vllm_speech_batch_with_numbered_media_extensions)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-speech-batch-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string wav_bytes{ "WAV\0one", 7 };
    const std::string mp3_bytes{ "MP3\0two", 7 };
    const nlohmann::json usage{ { "input_tokens", 2 }, { "output_tokens", 3 }, { "total_tokens", 5 },
        { "input_token_details", { { "text_tokens", 2 }, { "audio_tokens", 0 } } } };
    const nlohmann::json response_body{ { "id", "speech-batch-1" }, { "total", 2 }, { "succeeded", 2 }, { "failed", 0 },
        { "results", nlohmann::json::array({
            nlohmann::json{ { "index", 0 }, { "status", "success" },
                { "audio_data", hermit::string_utils::Base64Encode(wav_bytes) }, { "media_type", "audio/wav" }, { "usage", usage } },
            nlohmann::json{ { "index", 1 }, { "status", "success" },
                { "audio_data", hermit::string_utils::Base64Encode(mp3_bytes) }, { "media_type", "audio/mpeg" }, { "usage", usage } } }) } };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/speech/batch");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer batch-audio-key");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "tts-model");
        EXPECT_EQ(body.at("items").size(), 2U);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "batch", "--backend", "vllm", "--model", "tts-model",
        "--request-json", R"({"items":[{"input":"first"},{"input":"second"}]})", "--api-key", "batch-audio-key",
        "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "results/batch.old" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    for (const auto& [relative_path, expected] : std::array<std::pair<std::filesystem::path, std::string>, 2>{
        std::pair{ std::filesystem::path{ "results/batch-0001.wav" }, wav_bytes },
        std::pair{ std::filesystem::path{ "results/batch-0002.mp3" }, mp3_bytes } })
    {
        std::ifstream output{ output_root / relative_path, std::ios::binary };
        ASSERT_TRUE(output.is_open()) << relative_path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), expected);
    }
}

TEST(ExceptionSafeMain, preserves_successful_vllm_speech_batch_outputs_when_item_fails)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-speech-batch-partial-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "WAV\0one", 7 };
    const nlohmann::json usage{ { "input_tokens", 2 }, { "output_tokens", 3 }, { "total_tokens", 5 },
        { "input_token_details", { { "text_tokens", 2 }, { "audio_tokens", 0 } } } };
    const nlohmann::json response_body{ { "id", "speech-batch-partial" }, { "total", 2 }, { "succeeded", 1 }, { "failed", 1 },
        { "results", nlohmann::json::array({
            nlohmann::json{ { "index", 0 }, { "status", "success" },
                { "audio_data", hermit::string_utils::Base64Encode(audio) }, { "media_type", "audio/wav" }, { "usage", usage } },
            nlohmann::json{ { "index", 1 }, { "status", "error" }, { "error", "Input text cannot be empty" } } }) } };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/speech/batch");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer partial-batch-key");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "batch", "--backend", "vllm", "--model", "tts-model",
        "--request-json", R"({"items":[{"input":"first"},{"input":""}]})", "--api-key", "partial-batch-key",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "results/batch.old" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 1);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path successful_output{ output_root / "results" / "batch-0001.wav" };
    const std::filesystem::path failed_output{ output_root / "results" / "batch-0002.wav" };
    std::ifstream output{ successful_output, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << successful_output;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
    EXPECT_FALSE(std::filesystem::exists(failed_output));
    EXPECT_NE(cout.str().find("\"succeeded\": 1"), std::string::npos);
    EXPECT_NE(cout.str().find("\"failed\": 1"), std::string::npos);
    EXPECT_NE(cout.str().find("Input text cannot be empty"), std::string::npos);
}

TEST(ExceptionSafeMain, stops_vllm_speech_batch_writes_after_output_failure)
{
    const auto root = std::filesystem::current_path() / "runtime-vllm-speech-batch-write-failure-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "batch-0002.wav");
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ root };
    const nlohmann::json usage{ { "input_tokens", 1 }, { "output_tokens", 1 }, { "total_tokens", 2 },
        { "input_token_details", { { "text_tokens", 1 }, { "audio_tokens", 0 } } } };
    nlohmann::json results = nlohmann::json::array();
    for (unsigned index{}; index < 3; ++index)
        results.push_back({ { "index", index }, { "status", "success" }, { "audio_data", "AQIDBA==" },
            { "media_type", "audio/wav" }, { "usage", usage } });
    const nlohmann::json response{ { "id", "batch-write-failure" }, { "total", 3 }, { "succeeded", 3 },
        { "failed", 0 }, { "results", results } };
    std::size_t calls{};
    LoopbackHttpServer server{ [&](const LoopbackHttpServer::Request&)
    {
        ++calls;
        LoopbackHttpServer::Response reply{ boost::beast::http::status::ok, 11 };
        reply.set(boost::beast::http::field::content_type, "application/json");
        reply.body() = response.dump();
        return reply;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "batch", "--backend", "vllm", "--model", "tts-model",
        "--request-json", R"({"items":[{"input":"one"},{"input":"two"},{"input":"three"}]})",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--path-base", root.string(),
        "--logging-file", "", "--output-file", "batch.wav" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 1);
    server.Finish();
    EXPECT_EQ(calls, 1U);
    std::ifstream first{ root / "batch-0001.wav", std::ios::binary };
    ASSERT_TRUE(first.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ first }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x01\x02\x03\x04", 4 }));
    first.close();
    EXPECT_TRUE(std::filesystem::is_directory(root / "batch-0002.wav"));
    EXPECT_FALSE(std::filesystem::exists(root / "batch-0003.wav"));
    EXPECT_TRUE(cout.str().empty());
}

TEST(ExceptionSafeMain, saves_vllm_speech_stream_as_numbered_wav_segments)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-speech-stream-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    acceptor.non_blocking(true);
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_upgrade{};
    bool received_expected_configuration{};
    bool client_closed{};
    std::atomic_bool client_operation_completed{};
    std::exception_ptr server_error;
    const std::array<std::string, 2> segments{ std::string{ "WAV\0first", 9U }, std::string{ "WAV\0second", 10U } };
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code accept_error;
            for (unsigned int attempt{}; attempt < 500U; ++attempt)
            {
                acceptor.accept(beast::get_lowest_layer(socket).socket(), accept_error);
                if (!accept_error) break;
                if (accept_error != asio::error::would_block && accept_error != asio::error::try_again)
                    throw boost::system::system_error{ accept_error };
                std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
            }
            if (accept_error) throw boost::system::system_error{ accept_error };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_upgrade = upgrade_request.target() == "/v1/audio/speech/stream"
                && upgrade_request["Authorization"] == "Bearer speech-token"
                && upgrade_request["X-Trace"] == "speech-stream";
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept(upgrade_request);
            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            const nlohmann::json configuration = nlohmann::json::parse(beast::buffers_to_string(incoming.data()));
            received_expected_configuration = configuration.at("type") == "session.config"
                && configuration.at("model") == "tts-model" && configuration.at("response_format") == "wav"
                && configuration.at("stream_audio").get<bool>();
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            EXPECT_EQ(nlohmann::json::parse(beast::buffers_to_string(incoming.data())).dump(), R"({"text":"Hello there.","type":"input.text"})");
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            EXPECT_EQ(nlohmann::json::parse(beast::buffers_to_string(incoming.data())).at("type"), "input.done");

            const auto send_text = [&socket](const std::string& event)
            {
                socket.text(true);
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.write(asio::buffer(event));
            };
            for (std::size_t index{}; index < segments.size(); ++index)
            {
                send_text(nlohmann::json{ { "type", "audio.start" }, { "utterance_index", 0 },
                    { "sentence_index", index }, { "format", "wav" }, { "sample_rate", 24000 }, { "channels", 1 } }.dump());
                socket.binary(true);
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.write(asio::buffer(segments[index]));
                send_text(nlohmann::json{ { "type", "audio.done" }, { "utterance_index", 0 },
                    { "sentence_index", index }, { "total_bytes", segments[index].size() }, { "error", false } }.dump());
            }
            send_text(R"({"type":"session.done","utterance_index":0,"total_sentences":2})");
            hermit_test::ReplyToWebsocketCloseFrame(beast::get_lowest_layer(socket).socket());
            client_closed = true;
            hermit_test::WaitForWebsocketClientOperation(client_operation_completed);
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "stream", "--backend", "vllm", "--model", "tts-model", "--prompt", "Hello there.",
        "--request-json", R"({"response_format":"wav","stream_audio":true})", "--api-key", "speech-token",
        "--http-headers", R"({"X-Trace":"speech-stream"})", "--backend-host", "127.0.0.1", "--backend-port", port,
        "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/speech" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    const int result{ hermit::ExceptionSafeMain(args.argc(), args.argv()) };
    client_operation_completed.store(true, std::memory_order_release);
    EXPECT_EQ(result, 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "vLLM speech WebSocket loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_upgrade);
    EXPECT_TRUE(received_expected_configuration);
    EXPECT_TRUE(client_closed);
    for (std::size_t index{}; index < segments.size(); ++index)
    {
        const std::string suffix{ index == 0U ? "0001" : "0002" };
        const std::filesystem::path audio_path{ output_root / "renders" / ("speech." + suffix + ".wav") };
        std::ifstream output{ audio_path, std::ios::binary };
        ASSERT_TRUE(output.is_open()) << audio_path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), segments[index]);
    }
}

TEST(ExceptionSafeMain, replaces_koboldcpp_upscale_output_suffix_with_image_format)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-upscale-output-test" };
    std::filesystem::remove_all(output_root);
    std::filesystem::create_directories(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };

    {
        std::ofstream input{ output_root / "input.png", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input << "source-image";
    }
    const std::string response_body{ R"({"image":"/9j/","html_info":"upscaled"})" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/upscale");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("image"), "c291cmNlLWltYWdl");
        EXPECT_EQ(body.at("upscaler_1"), "Lanczos");
        EXPECT_EQ(body.at("upscaling_resize"), 2);
        EXPECT_EQ(body.at("show_extras_results"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "upscale", "--backend", "koboldcpp", "--input-image", "input.png",
        "--request-json", R"({"upscaler_1":"Lanczos","upscaling_resize":2})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "output.png" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);

    const std::filesystem::path image_path{ output_root / "output.jpg" };
    std::ifstream image{ image_path, std::ios::binary };
    ASSERT_TRUE(image.is_open()) << image_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\xFF\xD8\xFF", 3 }));
}

TEST(ExceptionSafeMain, maps_koboldcpp_upscale_alias_to_cli_request)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-koboldcpp-upscale-alias-test" };
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    { std::ofstream input{ root / "source.png", std::ios::binary }; input << "source-image"; }
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/extra-single-image");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-upscale-alias");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("image"), "c291cmNlLWltYWdl");
        EXPECT_EQ(body.at("upscaler_1"), "Lanczos");
        EXPECT_EQ(body.at("show_extras_results"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"image":"/9j/","html_info":"upscaled"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "upscale", "--backend", "koboldcpp", "--input-image", "source.png",
        "--request-json", R"({"upscaler_1":"Lanczos","upscaling_resize":2})", "--http-path", "/sdapi/v1/extra-single-image",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-headers",
        R"({"X-Proxy-Token":"kobold-upscale-alias"})", "--output-file", "renders/upscaled.png",
        "--path-base", root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "upscaled.jpg", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\xff\xd8\xff", 3 }));
}

TEST(ExceptionSafeMain, replaces_koboldcpp_upscale_batch_output_suffixes_by_image_format)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-upscale-batch-output-test" };
    std::filesystem::remove_all(output_root);
    std::filesystem::create_directories(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };

    {
        std::ofstream first{ output_root / "first.png", std::ios::binary };
        ASSERT_TRUE(first.is_open());
        first << "first-image";
        std::ofstream second{ output_root / "second.jpg", std::ios::binary };
        ASSERT_TRUE(second.is_open());
        second << "second-image";
    }
    const std::string response_body{ R"({"images":["iVBORw0KGgo=","/9j/"],"html_info":"upscaled"})" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/extra-batch-images");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("upscaler_1"), "Lanczos");
        EXPECT_EQ(body.at("upscaling_resize"), 2);
        EXPECT_EQ(body.at("show_extras_results"), true);
        EXPECT_EQ(body.at("imageList").size(), 2U);
        EXPECT_EQ(body.at("imageList").at(0).at("name"), "first.png");
        EXPECT_EQ(body.at("imageList").at(0).at("data"), "Zmlyc3QtaW1hZ2U=");
        EXPECT_EQ(body.at("imageList").at(1).at("name"), "second.jpg");
        EXPECT_EQ(body.at("imageList").at(1).at("data"), "c2Vjb25kLWltYWdl");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "upscale-batch", "--backend", "koboldcpp", "--input-image", "first.png",
        "--input-images", "second.jpg", "--request-json", R"({"upscaler_1":"Lanczos","upscaling_resize":2})",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "upscaled.gif" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);

    for (const auto& [filename, expected_bytes] : {
        std::pair<std::string_view, std::string>{ "upscaled-1.png", std::string{ "\x89PNG\r\n\x1a\n", 8 } },
        std::pair<std::string_view, std::string>{ "upscaled-2.jpg", std::string{ "\xFF\xD8\xFF", 3 } }
    })
    {
        const std::filesystem::path image_path{ output_root / filename };
        std::ifstream image{ image_path, std::ios::binary };
        ASSERT_TRUE(image.is_open()) << image_path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} }), expected_bytes);
    }
}

