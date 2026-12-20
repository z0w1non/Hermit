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
#include "test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ExceptionSafeMain, maps_ollama_account_options_to_cli_requests)
{
    struct Case
    {
        std::string action;
        boost::beast::http::status status;
        std::string response_body;
    };
    const std::vector<Case> cases{
        { "show", boost::beast::http::status::ok,
            R"({"id":"550e8400-e29b-41d4-a716-446655440000","email":"redacted","name":"Example User","bio":"Profile","avatarurl":"/avatar","firstname":"Example","lastname":"User","plan":"pro"})" },
        { "show", boost::beast::http::status::unauthorized,
            R"({"error":"unauthorized","signin_url":"https://ollama.com/connect?name=loopback&key=signin"})" },
        { "signout", boost::beast::http::status::ok, "null" },
        { "signout", boost::beast::http::status::ok, "" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), test_case.action == "show" ? "/api/me" : "/api/signout");
            EXPECT_TRUE(request.body().empty());
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            LoopbackHttpServer::Response response{ test_case.status, 11 };
            if (!test_case.response_body.empty()) response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "account", test_case.action, "--backend", "ollama", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_ollama_account_disconnect_option_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::delete_);
        EXPECT_EQ(request.target(), "/api/user/keys/key%2Fwith%20reserved");
        EXPECT_TRUE(request.body().empty());
        EXPECT_FALSE(request[boost::beast::http::field::authorization].size());
        EXPECT_TRUE(request["X-Proxy-Token"].empty());
        return LoopbackHttpServer::Response{ boost::beast::http::status::no_content, 11 };
    } };
    CommandLineArgs args{ "Hermit.exe", "account", "disconnect", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--ollama-account-encoded-key", "key/with reserved", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "\n");
}

TEST(ExceptionSafeMain, maps_ollama_blob_options_to_cli_requests)
{
    const std::string digest{ "sha256:" + std::string(64, 'a') };
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto output_root{ temporary_directory.path() / "runtime-ollama-blobs-cli-test" };
    std::filesystem::create_directories(output_root);
    {
        std::ofstream payload{ output_root / "payload.bin", std::ios::binary };
        ASSERT_TRUE(payload.is_open());
        payload << "blob-payload";
    }

    struct Case
    {
        std::string action;
        boost::beast::http::status response_status;
        std::string expected_output;
    };
    const std::vector<Case> cases{
        { "exists", boost::beast::http::status::ok, "{\"exists\":true}\n" },
        { "exists", boost::beast::http::status::not_found, "{\"exists\":false}\n" },
        { "create", boost::beast::http::status::created, "created\n" },
        { "create", boost::beast::http::status::ok, "exists\n" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&digest, &test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.target(), "/api/blobs/" + digest);
            EXPECT_FALSE(request[boost::beast::http::field::authorization].size());
            EXPECT_EQ(request["X-Proxy-Token"], "ollama-blob");
            if (test_case.action == "exists")
            {
                EXPECT_EQ(request.method(), boost::beast::http::verb::head);
                EXPECT_TRUE(request.body().empty());
            }
            else
            {
                EXPECT_EQ(request.method(), boost::beast::http::verb::post);
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/octet-stream");
                EXPECT_EQ(request.body(), "blob-payload");
            }
            return LoopbackHttpServer::Response{ test_case.response_status, 11 };
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "blobs", test_case.action, "--backend", "ollama",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--ollama-blob-digest", digest,
            "--http-headers", R"({"X-Proxy-Token":"ollama-blob"})", "--path-base", output_root.string(), "--logging-file", "" };
        if (test_case.action == "create") arguments.insert(arguments.end() - 2, { "--request-body-file", "payload.bin" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.expected_output) << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_ollama_openai_model_list_api_key_to_cli_request)
{
    const nlohmann::json response_body{ { "object", "list" }, { "data", nlohmann::json::array({ nlohmann::json{
        { "id", "gemma4:latest" }, { "object", "model" }, { "created", 1765152000 }, { "owned_by", "library" } } }) } };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-openai-model-list-key");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "ollama-openai-model-list-key", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_health_methods_to_cli_requests)
{
    LoopbackHttpServer get_server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-health");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = "Ollama is running";
        return response;
    } };
    CommandLineArgs get_args{ "Hermit.exe", "health", "check", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", get_server.port(), "--http-headers", R"({"X-Proxy-Token":"ollama-health"})", "--logging-file", "" };
    {
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(get_args.argc(), get_args.argv()), 0);
        get_server.Finish();
        EXPECT_NE(cout.str().find("Ollama is running"), std::string::npos);
    }

    LoopbackHttpServer head_server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::head);
        EXPECT_EQ(request.target(), "/");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-health");
        EXPECT_TRUE(request.body().empty());
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    CommandLineArgs head_args{ "Hermit.exe", "health", "check", "--backend", "ollama", "--http-method", "HEAD",
        "--backend-host", "127.0.0.1", "--backend-port", head_server.port(),
        "--http-headers", R"({"X-Proxy-Token":"ollama-health"})", "--logging-file", "" };
    {
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(head_args.argc(), head_args.argv()), 0);
        head_server.Finish();
        EXPECT_EQ(cout.str(), "\n");
    }
}

TEST(ExceptionSafeMain, maps_ollama_openai_model_detail_to_cli_request)
{
    const nlohmann::json response_body{ { "id", "publisher/model name" }, { "object", "model" },
        { "created", 1765152000 }, { "owned_by", "publisher" } };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models/publisher%2Fmodel%20name");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-openai-model-detail-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-openai-model-detail");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "openai-show", "--backend", "ollama", "--model", "publisher/model name",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "ollama-openai-model-detail-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-openai-model-detail"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_version_to_cli_request)
{
    const std::string response_body{ R"({"version":"0.7.0"})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/version");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-version");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "version", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"ollama-version"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_model_recommendations_to_cli_request)
{
    const std::string response_body{
        R"({"recommendations":[{"model":"qwen3:8b","description":"General assistant","context_length":32768,"max_output_tokens":8192,"vram_bytes":8589934592,"required_plan":"pro","thinking":{"values":[false,true,"high"],"default":true}}],"mappings":{"codex":{"model":"qwen3-coder:30b","required_plan":"pro"}}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/experimental/model-recommendations");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-recommendations-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-recommendations");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "recommendations", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "ollama-recommendations-key", "--http-headers",
        R"({"X-Proxy-Token":"ollama-recommendations"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_cloud_status_to_cli_request)
{
    const std::string response_body{ R"({"cloud":{"disabled":false,"source":"both"}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/status");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-cloud-status");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "cloud", "status", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"ollama-cloud-status"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_model_list_api_key_to_cli_request)
{
    const nlohmann::json response_body{ { "models", nlohmann::json::array({ nlohmann::json{
        { "name", "gemma4:latest" }, { "model", "gemma4:latest" }, { "digest", "sha256:abc" },
        { "size", 1024 }, { "modified_at", "2026-12-08T00:00:00Z" }, { "details", nlohmann::json::object() } } }) } };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/tags");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-model-list-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-model-list");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "ollama-model-list-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-model-list"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_model_action_options_to_cli_requests)
{
    struct Case
    {
        std::string action;
        boost::beast::http::verb method;
        std::string target;
        std::string body;
    };
    const std::vector<Case> cases{
        { "create", boost::beast::http::verb::post, "/api/create",
            R"({"model":"new-model","from":"base","files":{"model.gguf":"sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"stream":false})" },
        { "copy", boost::beast::http::verb::post, "/api/copy", R"({"source":"base","destination":"backup"})" },
        { "delete", boost::beast::http::verb::delete_, "/api/delete", R"({"model":"old-model"})" },
        { "pull", boost::beast::http::verb::post, "/api/pull", R"({"model":"library/model","stream":false})" },
        { "push", boost::beast::http::verb::post, "/api/push", R"({"model":"account/model","stream":false})" },
        { "pull", boost::beast::http::verb::post, "/proxy/ollama/pull", R"({"model":"library/model","stream":false})" },
        { "push", boost::beast::http::verb::post, "/proxy/ollama/push", R"({"model":"account/model","stream":false})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method) << test_case.action;
            EXPECT_EQ(request.target(), test_case.target) << test_case.action;
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-model-token") << test_case.action;
            EXPECT_EQ(request["X-Proxy-Token"], "ollama-model-lifecycle") << test_case.action;
            EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body)) << test_case.action;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"status":"success"})";
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "models", test_case.action, "--backend", "ollama",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--model-action-json", test_case.body,
            "--api-key", "ollama-model-token", "--http-headers", R"({"X-Proxy-Token":"ollama-model-lifecycle"})",
            "--logging-file", "" };
        if ((test_case.action == "pull" && test_case.target != "/api/pull")
            || (test_case.action == "push" && test_case.target != "/api/push"))
            arguments.insert(arguments.end() - 2, { "--ollama-model-action-target", test_case.target });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), "{\"status\":\"success\"}\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_ollama_local_web_options_to_cli_requests)
{
    struct Case
    {
        std::string action;
        std::string target;
        std::string body;
        std::string response_body;
    };
    const std::vector<Case> cases{
        { "search", "/api/experimental/web_search", R"({"query":"local model tools","max_results":2})",
            R"({"results":[{"title":"Local docs","url":"https://example.com","content":"available"}]})" },
        { "fetch", "/api/experimental/web_fetch", R"({"url":"https://example.com/docs"})",
            R"({"title":"Local docs","content":"available","links":["https://example.com"]})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post) << test_case.action;
            EXPECT_EQ(request.target(), test_case.target) << test_case.action;
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json") << test_case.action;
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty()) << test_case.action;
            EXPECT_EQ(request["X-Proxy-Token"], "ollama-local-web") << test_case.action;
            EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.body)) << test_case.action;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "web", test_case.action, "--backend", "ollama",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--ollama-web-target", "local",
            "--http-headers", R"({"X-Proxy-Token":"ollama-local-web"})", "--logging-file", "" };
        if (test_case.action == "search")
            arguments.insert(arguments.end() - 2, { "--query", "local model tools", "--ollama-web-max-results", "2" });
        else arguments.insert(arguments.end() - 2, { "--ollama-web-url", "https://example.com/docs" });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_web_search_to_cli_request)
{
    const std::string response_body{ R"([{"title":"Release","url":"https://example.test","snippet":"Details"}])" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/extra/websearch");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-web-key");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-web-search");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json({ { "q", "latest release" } }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "web", "search", "--backend", "koboldcpp", "--query", "latest release",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "kobold-web-key",
        "--http-headers", R"({"X-Proxy-Token":"kobold-web-search"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_local_cloud_proxy_routes_api_key_to_cli_requests)
{
    struct Case
    {
        std::string path;
        std::string response_body;
        std::string proxy_token;
    };
    const std::vector<Case> cases{
        { "/api/balance", R"({"included":{"session":{"remaining_percent":75}}})", "ollama-local-balance" },
        { "/api/usage?range=24h&scope=team", R"({"range":"24h","scope":"team"})", "ollama-local-usage" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), test_case.path);
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-local-cloud-key");
            EXPECT_EQ(request["X-Proxy-Token"], test_case.proxy_token);
            EXPECT_TRUE(request.body().empty());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "ollama", "--http-method", "GET",
            "--http-path", test_case.path, "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--api-key", "ollama-local-cloud-key", "--http-headers", "{\"X-Proxy-Token\":\"" + test_case.proxy_token
                + "\"}", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.path;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.path;
    }
}

TEST(ExceptionSafeMain, maps_ollama_running_models_target_to_cli_request)
{
    const std::string response_body{
        R"({"models":[{"name":"gemma4","model":"gemma4","digest":"sha256:abc","size":10,"details":{},"expires_at":"2025-10-03T23:34:03Z","size_vram":8,"context_length":4096}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/proxy/ollama/running?source=inventory-test");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-running-token");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-running-models");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "running", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--ollama-running-models-target", "/proxy/ollama/running?source=inventory-test",
        "--api-key", "ollama-running-token", "--http-headers", R"({"X-Proxy-Token":"ollama-running-models"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, validates_ollama_running_models_response_for_custom_target)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/proxy/ollama/ps");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"unexpected":[]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "running", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--ollama-running-models-target", "/proxy/ollama/ps", "--logging-file", "" };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 1);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_koboldcpp_ollama_compatible_model_actions_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string target;
        boost::beast::http::verb method;
        std::string request_body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "show", "/api/show", boost::beast::http::verb::post, R"({"model":"kobold-model"})", R"({})" },
        { "running", "/api/ps", boost::beast::http::verb::get, {}, R"({"models":[]})" },
        { "ollama-version", "/api/version", boost::beast::http::verb::get, {}, R"({"version":"0.7.0"})" }
    };

    for (const TestCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.method);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            EXPECT_EQ(request["X-Proxy-Token"], "kobold-model-api");
            EXPECT_EQ(request.body(), test_case.request_body);
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };

        std::vector<std::string> arguments{ "Hermit.exe", "models", test_case.action, "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-headers",
            R"({"X-Proxy-Token":"kobold-model-api"})", "--logging-file", "" };
        if (test_case.action == "show")
        {
            arguments.insert(arguments.begin() + 3, { "--model", "kobold-model" });
        }
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_ollama_native_generation_options_to_cli_request)
{
    const std::string response_body{ R"({"model":"selected-model","created_at":"2026-12-07T00:00:00Z","response":"generated","done":true,"prompt_eval_count":2,"eval_count":1})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/generate");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-cli-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-native-generation");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-model");
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_FALSE(body.at("stream").get<bool>());
        EXPECT_EQ(body.at("keep_alive"), "5m");
        EXPECT_EQ(body.at("options").at("num_predict"), 123);
        EXPECT_DOUBLE_EQ(body.at("options").at("temperature").get<double>(), 0.25);
        EXPECT_DOUBLE_EQ(body.at("options").at("top_p").get<double>(), 0.8);
        EXPECT_EQ(body.at("options").at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
        EXPECT_DOUBLE_EQ(body.at("options").at("frequency_penalty").get<double>(), 0.3);
        EXPECT_DOUBLE_EQ(body.at("options").at("presence_penalty").get<double>(), -0.2);
        EXPECT_EQ(body.at("options").at("num_ctx"), 4096);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "native-generate", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json",
        R"({"model":"base-model","prompt":"hello","stream":false,"options":{"num_ctx":4096,"temperature":0.9},"keep_alive":"5m"})",
        "--model", "selected-model", "--max-tokens", "123", "--temperature", "0.25", "--top-p", "0.8",
        "--stop-sequence", "END", "<DONE>", "--frequency-penalty", "0.3", "--presence-penalty", "-0.2",
        "--api-key", "ollama-cli-key", "--http-headers", R"({"X-Proxy-Token":"ollama-native-generation"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_native_chat_options_to_cli_request)
{
    const nlohmann::json response_body = nlohmann::json::parse(
        R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","message":{"role":"assistant","content":"","tool_calls":[{"function":{"name":"lookup","arguments":{"query":"Hermit"}}}]},"done":true,"prompt_eval_count":5,"eval_count":2})");
    const nlohmann::json request_body = nlohmann::json::parse(
        R"({"model":"body-model","messages":[{"role":"user","content":"find Hermit"}],"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object","properties":{"query":{"type":"string"}},"required":["query"]}}}],"stream":false,"keep_alive":"5m","options":{"num_ctx":4096,"temperature":0.9},"vendor_extension":{"keep":true}})");
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/chat");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-chat-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-native-chat");
        nlohmann::json expected_body = request_body;
        expected_body["model"] = "selected-model";
        expected_body["options"]["num_predict"] = 123;
        expected_body["options"]["temperature"] = 0.25;
        expected_body["options"]["top_p"] = 0.8;
        expected_body["options"]["stop"] = nlohmann::json::array({ "END", "<DONE>" });
        expected_body["options"]["frequency_penalty"] = 0.3;
        expected_body["options"]["presence_penalty"] = -0.2;
        EXPECT_EQ(nlohmann::json::parse(request.body()), expected_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "native-chat", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--model", "selected-model",
        "--max-tokens", "123", "--temperature", "0.25", "--top-p", "0.8", "--stop-sequence", "END", "<DONE>",
        "--frequency-penalty", "0.3", "--presence-penalty", "-0.2", "--api-key", "ollama-chat-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-native-chat"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, streams_ollama_native_chat_options_from_cli)
{
    const std::string response_body{
        R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","message":{"role":"assistant","content":"Hi"},"done":false})" "\n"
        R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","message":{"role":"assistant","content":""},"done":true,"done_reason":"stop","total_duration":10,"prompt_eval_count":1,"eval_count":1})" "\n" };
    const nlohmann::json request_body = nlohmann::json::parse(
        R"({"model":"body-model","messages":[{"role":"user","content":"hello"}],"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object"}}}],"stream":true,"keep_alive":"5m","options":{"num_ctx":4096,"temperature":0.9},"vendor_extension":{"keep":true}})");
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/chat");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-chat-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-native-chat-stream");
        nlohmann::json expected_body = request_body;
        expected_body["model"] = "selected-model";
        expected_body["options"]["num_predict"] = 32;
        expected_body["options"]["temperature"] = 0.25;
        expected_body["options"]["top_p"] = 0.8;
        expected_body["options"]["stop"] = nlohmann::json::array({ "END" });
        expected_body["options"]["frequency_penalty"] = 0.3;
        expected_body["options"]["presence_penalty"] = -0.2;
        EXPECT_EQ(nlohmann::json::parse(request.body()), expected_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/x-ndjson");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "native-chat", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body.dump(), "--model", "selected-model",
        "--max-tokens", "32", "--temperature", "0.25", "--top-p", "0.8", "--stop-sequence", "END",
        "--frequency-penalty", "0.3", "--presence-penalty", "-0.2", "--api-key", "ollama-chat-stream-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-native-chat-stream"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body);
}

TEST(ExceptionSafeMain, maps_koboldcpp_ollama_compatible_native_commands_to_cli_requests)
{
    LoopbackHttpServer generate_server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/generate");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-native");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-model");
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_EQ(body.at("keep_alive"), "5m");
        EXPECT_TRUE(body.at("vendor_extension").at("keep").get<bool>());
        EXPECT_FALSE(body.at("stream").get<bool>());
        EXPECT_EQ(body.at("options").at("num_predict"), 48);
        EXPECT_DOUBLE_EQ(body.at("options").at("temperature").get<double>(), 0.2);
        EXPECT_DOUBLE_EQ(body.at("options").at("top_p").get<double>(), 0.7);
        EXPECT_FALSE(body.at("options").contains("frequency_penalty"));
        EXPECT_DOUBLE_EQ(body.at("options").at("presence_penalty").get<double>(), -0.1);
        EXPECT_EQ(body.at("options").at("num_ctx"), 4096);
        EXPECT_EQ(body.at("options").at("stop"), nlohmann::json::array({ "END" }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","response":"generated","done":true})";
        return response;
    } };
    CommandLineArgs generate_args{ "Hermit.exe", "native-generate", "create", "--backend", "koboldcpp",
        "--backend-host", "127.0.0.1", "--backend-port", generate_server.port(), "--api-key", "kobold-password",
        "--http-headers", R"({"X-Proxy-Token":"kobold-native"})", "--request-json",
        R"({"model":"body-model","prompt":"hello","stream":false,"keep_alive":"5m","options":{"num_ctx":4096},"vendor_extension":{"keep":true}})",
        "--model", "selected-model", "--max-tokens", "48",
        "--temperature", "0.2", "--top-p", "0.7", "--presence-penalty", "-0.1",
        "--stop-sequence", "END", "--logging-file", "" };
    {
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(generate_args.argc(), generate_args.argv()), 0);
        EXPECT_NE(cout.str().find("generated"), std::string::npos);
    }
    generate_server.Finish();

    LoopbackHttpServer chat_server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/chat");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-native");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-model");
        EXPECT_EQ(body.at("messages").size(), 1U);
        EXPECT_EQ(body.at("tools").size(), 1U);
        EXPECT_TRUE(body.at("vendor_extension").at("keep").get<bool>());
        EXPECT_FALSE(body.at("stream").get<bool>());
        EXPECT_EQ(body.at("options").at("num_predict"), 32);
        EXPECT_DOUBLE_EQ(body.at("options").at("temperature").get<double>(), 0.3);
        EXPECT_DOUBLE_EQ(body.at("options").at("top_p").get<double>(), 0.9);
        EXPECT_EQ(body.at("options").at("num_ctx"), 8192);
        EXPECT_EQ(body.at("options").at("stop"), nlohmann::json::array({ "END" }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"model":"selected-model","created_at":"2026-12-09T00:00:00Z","message":{"role":"assistant","content":"chat"},"done":true})";
        return response;
    } };
    CommandLineArgs chat_args{ "Hermit.exe", "native-chat", "create", "--backend", "koboldcpp",
        "--backend-host", "127.0.0.1", "--backend-port", chat_server.port(), "--api-key", "kobold-password",
        "--http-headers", R"({"X-Proxy-Token":"kobold-native"})", "--request-json",
        R"({"model":"body-model","messages":[{"role":"user","content":"hello"}],"stream":false,"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object"}}}],"options":{"num_ctx":8192},"vendor_extension":{"keep":true}})",
        "--model", "selected-model",
        "--max-tokens", "32", "--temperature", "0.3", "--top-p", "0.9", "--stop-sequence", "END", "--logging-file", "" };
    {
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(chat_args.argc(), chat_args.argv()), 0);
        EXPECT_NE(cout.str().find("chat"), std::string::npos);
    }
    chat_server.Finish();
}

TEST(ExceptionSafeMain, maps_text_generation_webui_health_check_to_cli_request)
{
    const std::string response_body{ R"({"status":"ok"})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/internal/health");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-health-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-health");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "tg-health-key", "--http-headers", R"({"X-Proxy-Token":"tg-health"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_textgen_root_options_request_to_cli)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::options);
        EXPECT_EQ(request.target(), "/");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-options-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-options");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"("OK")";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "request", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-method", "OPTIONS", "--http-path", "/", "--api-key", "textgen-options-key",
        "--http-headers", R"({"X-Proxy-Token":"textgen-options"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), R"("OK")" "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_audio_transcription_to_cli_request)
{
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto output_root{ temporary_directory.path() / "runtime-textgen-audio-test" };
    std::filesystem::create_directories(output_root);
    const std::string audio_data{ "RIFF\0WAVE", 9 };
    {
        std::ofstream audio_file{ output_root / "speech.wav", std::ios::binary };
        ASSERT_TRUE(audio_file.is_open());
        audio_file.write(audio_data.data(), static_cast<std::streamsize>(audio_data.size()));
    }

    const std::string response_body{ R"({"text":"recognized words"})" };
    LoopbackHttpServer server{ [&audio_data, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/transcriptions");
        EXPECT_TRUE(std::string{ request[boost::beast::http::field::content_type] }.starts_with("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-audio-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-audio");
        EXPECT_NE(request.body().find("name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav"), std::string::npos);
        EXPECT_NE(request.body().find(audio_data), std::string::npos);
        EXPECT_NE(request.body().find("name=\"model\"\r\n\r\ntiny\r\n"), std::string::npos);
        EXPECT_NE(request.body().find("name=\"language\"\r\n\r\nja\r\n"), std::string::npos);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "transcribe", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--input-audio", "speech.wav", "--request-json", R"({"language":"ja"})",
        "--api-key", "textgen-audio-key", "--http-headers", R"({"X-Proxy-Token":"textgen-audio"})",
        "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_model_info_to_cli_request)
{
    const std::string response_body{ R"({"model_name":"ExampleModel","lora_names":["style-a","style-b"]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/internal/model/info");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-model-info-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-model-info");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "info", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "tg-model-info-key", "--http-headers", R"({"X-Proxy-Token":"tg-model-info"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_textgen_anthropic_messages_to_cli_request)
{
    const nlohmann::json request_body{
        { "max_tokens", 64 },
        { "system", "Be concise." },
        { "messages", nlohmann::json::array({
            nlohmann::json{ { "role", "user" }, { "content", "hello" } }
        }) },
        { "metadata", nlohmann::json{ { "user_id", "cli-user" } } }
    };
    const std::string response_body{
        R"({"id":"msg_cli_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":3,"output_tokens":1}})"
    };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/messages");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["x-api-key"], "textgen-anthropic-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-anthropic");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "textgen-anthropic-key", "--request-json", request_body.dump(),
        "--http-headers", R"({"X-Proxy-Token":"textgen-anthropic"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_textgen_chat_completions_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/chat/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-chat-completions-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-chat-completions");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-model");
        EXPECT_EQ(body.at("messages"), nlohmann::json::array({ nlohmann::json{ { "role", "user" }, { "content", "hello" } } }));
        EXPECT_EQ(body.at("max_tokens"), 32);
        EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.4);
        EXPECT_TRUE(body.at("tool_choice").is_string());
        EXPECT_EQ(body.at("custom_extension"), "preserved");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"id":"chatcmpl_textgen_cli","object":"chat.completion","choices":[{"index":0,"message":{"role":"assistant","content":"hello"},"finish_reason":"stop"}]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "create", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "textgen-chat-completions-key", "--request-json",
        R"({"model":"original-model","messages":[{"role":"user","content":"hello"}],"tool_choice":"auto","custom_extension":"preserved"})",
        "--model", "selected-model", "--max-tokens", "32", "--temperature", "0.4", "--http-headers",
        R"({"X-Proxy-Token":"textgen-chat-completions"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_NE(cout.str().find("chatcmpl_textgen_cli"), std::string::npos);
}

TEST(ExceptionSafeMain, maps_textgen_openai_model_commands_to_cli_requests)
{
    struct Case
    {
        std::string command;
        std::string model;
        std::string target;
        std::string response_body;
    };
    const std::vector<Case> cases{
        { "openai-list", "", "/v1/models",
            R"({"object":"list","data":[{"id":"publisher/model","object":"model","created":1735689600,"owned_by":"publisher"}]})" },
        { "openai-show", "publisher/model", "/v1/models/publisher%2Fmodel",
            R"({"id":"publisher/model","object":"model","created":1735689600,"owned_by":"publisher"})" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), test_case.target);
            EXPECT_TRUE(request.body().empty());
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-model-key");
            EXPECT_EQ(request["X-Proxy-Token"], "textgen-models");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> argv{ "Hermit.exe", "models", test_case.command, "--backend", "text-generation-webui",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "textgen-model-key",
            "--http-headers", R"({"X-Proxy-Token":"textgen-models"})", "--logging-file", "" };
        if (!test_case.model.empty()) argv.insert(argv.end() - 2, { "--model", test_case.model });
        CommandLineArgs args{ argv };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.command;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.command;
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_openai_model_list_to_cli_request)
{
    const std::string response_body{
        R"({"object":"list","data":[{"id":"koboldcpp/model.gguf","object":"model"}]})"
    };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-model-list");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "koboldcpp",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--http-headers", R"({"X-Proxy-Token":"kobold-model-list"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_generation_stop_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/internal/stop-generation");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-stop-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-stop");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"("OK")";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generation", "stop", "--backend", "text-generation-webui", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "tg-stop-key", "--http-headers", R"({"X-Proxy-Token":"tg-stop"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), R"("OK")" "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_chat_prompt_to_cli_request)
{
    const nlohmann::json request_body{
        { "messages", nlohmann::json::array({
            nlohmann::json{ { "role", "system" }, { "content", "Be concise." } },
            nlohmann::json{ { "role", "user" }, { "content", "hello" } }
        }) },
        { "max_new_tokens", 24 },
        { "custom_extension", true }
    };
    const std::string response_body{ R"({"prompt":"formatted prompt"})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/internal/chat-prompt");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-chat-prompt-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-chat-prompt");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "chat-prompt", "create", "--backend", "text-generation-webui", "--request-json", request_body.dump(),
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "tg-chat-prompt-key",
        "--http-headers", R"({"X-Proxy-Token":"tg-chat-prompt"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_text_generation_webui_logits_to_cli_request)
{
    const std::string response_body{ R"({"logits":{"hello":-0.25,"world":1.5}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/internal/logits");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer tg-logits-key");
        EXPECT_EQ(request["X-Proxy-Token"], "tg-logits");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_EQ(body.at("temperature"), 0.7);
        EXPECT_EQ(body.at("top_k"), 20);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "logits", "get", "--backend", "text-generation-webui", "--request-json",
        R"({"prompt":"hello","temperature":0.7,"top_k":20})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--api-key", "tg-logits-key", "--http-headers", R"({"X-Proxy-Token":"tg-logits"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_health_check_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/ping");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "health");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"status":"available"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"health"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), R"({"status":"available"})" "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_generation_check_methods_to_cli_requests)
{
    struct TestCase
    {
        boost::beast::http::verb method;
        std::string body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { boost::beast::http::verb::get, "", R"({"results":[]})" },
        { boost::beast::http::verb::post, R"({"genkey":"request-42"})", R"({"results":[{"text":"partial"}]})" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), test_case.method);
        EXPECT_EQ(request.target(), "/api/extra/generate/check");
        EXPECT_EQ(request.body(), test_case.body);
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer kobold-generation-key");
        EXPECT_EQ(request["X-Proxy-Token"], "generation-check-cli");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generation", "check", "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "kobold-generation-key",
            "--http-headers", R"({"X-Proxy-Token":"generation-check-cli"})" };
        if (!test_case.body.empty()) arguments.insert(arguments.end(), { "--request-json", test_case.body });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

