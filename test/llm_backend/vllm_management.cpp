#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <boost/exception/diagnostic_information.hpp>
#include <boost/url.hpp>
#include <gtest/gtest.h>

#include "config.hpp"
#include "backend_failure_internal.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "string_utils.hpp"
#include "tg_kc_config.hpp"
#include "test_support.hpp"

TEST(llm_backend_parameters, lists_vllm_lora_models_with_api_key)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-lora-list"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-lora-list");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"id":"base-model"},{"id":"sql-adapter","parent":"base-model"}]})" };
    } };
    EXPECT_NE(hermit::llm::ListVllmLoras(cfg, executor).find("sql-adapter"), std::string::npos);

    const hermit::public_api::HttpExecutor invalid{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"list","data":[{"id":4}]})" };
    } };
    EXPECT_THROW(hermit::llm::ListVllmLoras(cfg, invalid), hermit::CommandLineException);
}

TEST(llm_backend_parameters, loads_and_unloads_vllm_lora_adapters)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-lora-manage"})";
    cfg.llm.model_action = "load";
    cfg.llm.model_action_options = R"({"lora_name":"sql-adapter","lora_path":"/models/sql","load_inplace":true,"is_3d_lora_weight":false})";
    const hermit::public_api::HttpExecutor load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/load_lora_adapter");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-lora-manage");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("lora_name"), "sql-adapter");
        EXPECT_TRUE(body.at("load_inplace").get<bool>());
        return hermit::public_api::HttpResponseData{ 200, "Success: LoRA adapter 'sql-adapter' added successfully." };
    } };
    EXPECT_EQ(hermit::llm::ManageVllmLora(cfg, load_executor), "Success: LoRA adapter 'sql-adapter' added successfully.");

    cfg.llm.model_action = "unload";
    cfg.llm.model_action_options = R"({"lora_name":"sql-adapter"})";
    const hermit::public_api::HttpExecutor unload_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/unload_lora_adapter");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-lora-manage");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("lora_name"), "sql-adapter");
        return hermit::public_api::HttpResponseData{ 200, "Success: LoRA adapter 'sql-adapter' removed successfully." };
    } };
    EXPECT_EQ(hermit::llm::ManageVllmLora(cfg, unload_executor), "Success: LoRA adapter 'sql-adapter' removed successfully.");

    cfg.llm.model_action = "load";
    for (const std::string options : { "{}", R"({"lora_name":"sql-adapter"})",
        R"({"lora_name":"sql-adapter","lora_path":"/models/sql","load_inplace":"yes"})" })
    {
        cfg.llm.model_action_options = options;
        EXPECT_THROW(hermit::llm::ManageVllmLora(cfg, load_executor), hermit::CommandLineException) << options;
    }
}

TEST(llm_backend_parameters, routes_vllm_sagemaker_lora_adapter_aliases)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-sagemaker-lora"})";
    cfg.llm.model_action = "sagemaker-load";
    cfg.llm.model_action_options = R"({"lora_name":"sql adapter","lora_path":"/models/sql","load_inplace":true,"is_3d_lora_weight":false})";
    const hermit::public_api::HttpExecutor load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/adapters");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-sagemaker-lora");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("name"), "sql adapter");
        EXPECT_EQ(body.at("src"), "/models/sql");
        EXPECT_TRUE(body.at("load_inplace").get<bool>());
        EXPECT_FALSE(body.at("is_3d_lora_weight").get<bool>());
        return hermit::public_api::HttpResponseData{ 200, "Success: adapter loaded" };
    } };
    EXPECT_EQ(hermit::llm::ManageVllmLora(cfg, load_executor), "Success: adapter loaded");
}

TEST(llm_backend_parameters, unloads_vllm_sagemaker_lora_adapter_by_encoded_path_segment)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-sagemaker-lora"})";
    cfg.llm.model_action = "sagemaker-unload";
    cfg.llm.model_action_options = R"({"lora_name":"adapter/name"})";
    const hermit::public_api::HttpExecutor unload_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/adapters/adapter%2Fname");
        EXPECT_TRUE(request.body.empty());
        EXPECT_TRUE(request.content_type.empty());
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-sagemaker-lora");
        return hermit::public_api::HttpResponseData{ 200, "Success: adapter unloaded" };
    } };
    EXPECT_EQ(hermit::llm::ManageVllmLora(cfg, unload_executor), "Success: adapter unloaded");

    cfg.llm.model_action_options = R"({"name":"sql adapter"})";
    EXPECT_THROW(hermit::llm::ManageVllmLora(cfg, unload_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, checks_vllm_liveness_and_generation_readiness)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.model_action = "check";
    cfg.http_headers = R"({"X-Proxy-Token":"health"})";
    const hermit::public_api::HttpExecutor live_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/health");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.count("X-Proxy-Token"), 1U);
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::CheckVllmHealth(cfg, live_executor).empty());

    cfg.llm.model_action = "ready";
    const hermit::public_api::HttpExecutor ready_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/health_generate");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.count("X-Proxy-Token"), 1U);
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"ok"})" };
    } };
    EXPECT_EQ(hermit::llm::CheckVllmHealth(cfg, ready_executor), R"({"status":"ok"})");

    cfg.vllm.health_timeout_s = 0.25;
    const hermit::public_api::HttpExecutor ready_timeout_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/health_generate?timeout_s=0.25");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::CheckVllmHealth(cfg, ready_timeout_executor).empty());

    cfg.llm.model_action = "check";
    EXPECT_THROW(hermit::llm::CheckVllmHealth(cfg, ready_timeout_executor), hermit::CommandLineException);
    cfg.llm.model_action = "ready";
    cfg.vllm.health_timeout_s = std::numeric_limits<double>::infinity();
    EXPECT_THROW(hermit::llm::CheckVllmHealth(cfg, ready_timeout_executor), hermit::CommandLineException);
    cfg.vllm.health_timeout_s = 0.25;

    const hermit::public_api::HttpExecutor not_ready_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503,
            R"({"status":"not_ready","reason":"sleeping","message":"engine rank 1 is paused"})" };
    } };
    try
    {
        hermit::llm::CheckVllmHealth(cfg, not_ready_executor);
        FAIL() << "Readiness failure should preserve the HTTP status";
    }
    catch (const hermit::HttpStatusException& error)
    {
        const int* status = boost::get_error_info<hermit::error_info::http::response::Status>(error);
        ASSERT_NE(status, nullptr);
        EXPECT_EQ(*status, 503);
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(*description, "vLLM generation readiness probe returned HTTP 503");
    }

    const hermit::public_api::HttpExecutor scaling_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 503, R"({"error":"elastic scaling is active"})" };
    } };
    try
    {
        hermit::llm::CheckVllmHealth(cfg, scaling_executor);
        FAIL() << "Scaling failure should preserve the HTTP status";
    }
    catch (const hermit::HttpStatusException& error)
    {
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(*description, "vLLM generation readiness probe returned HTTP 503");
    }

    cfg.http_headers = R"({"Host":"attacker.example"})";
    bool invalid_headers_reached_executor{};
    const hermit::public_api::HttpExecutor invalid_headers_executor{ [&invalid_headers_reached_executor](
        const hermit::public_api::HttpRequestData&)
    {
        invalid_headers_reached_executor = true;
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_THROW(hermit::llm::CheckVllmHealth(cfg, invalid_headers_executor), hermit::CommandLineException);
    EXPECT_FALSE(invalid_headers_reached_executor);
}

TEST(llm_backend_parameters, gets_vllm_server_version_and_prometheus_metrics)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.model_action = "version";
    const hermit::public_api::HttpExecutor version_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/version");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"version":"0.12.0"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, version_executor), R"({"version":"0.12.0"})");
    const hermit::public_api::HttpExecutor invalid_version_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"version":4})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_version_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor duplicate_version{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"version":"old","version":"new"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, duplicate_version), hermit::CommandLineException);

    cfg.llm.model_action = "load";
    const hermit::public_api::HttpExecutor load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/load");
        return hermit::public_api::HttpResponseData{ 200, R"({"server_load":17})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, load_executor), R"({"server_load":17})");
    for (const std::string response_body : { "{}", R"({"server_load":-1})", R"({"server_load":"17"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_load_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_load_executor), hermit::CommandLineException)
            << response_body;
    }

    cfg.llm.model_action = "metrics";
    const hermit::public_api::HttpExecutor metrics_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/metrics");
        return hermit::public_api::HttpResponseData{ 200,
            "# HELP vllm:num_requests_running Number of running requests.\n# TYPE vllm:num_requests_running gauge\nvllm:num_requests_running 0\n" };
    } };
    EXPECT_NE(hermit::llm::ExecuteVllmServerAction(cfg, metrics_executor).find("vllm:num_requests_running 0"), std::string::npos);
    const hermit::public_api::HttpExecutor invalid_metrics_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not prometheus metrics" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_metrics_executor), hermit::CommandLineException);

    cfg.llm.model_action = "tokenizer-info";
    const hermit::public_api::HttpExecutor tokenizer_info_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/tokenizer_info");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"tokenizer_class":"Qwen2Tokenizer","model_max_length":32768,"chat_template":"{{ messages }}"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, tokenizer_info_executor),
        R"({"tokenizer_class":"Qwen2Tokenizer","model_max_length":32768,"chat_template":"{{ messages }}"})");
    const hermit::public_api::HttpExecutor invalid_tokenizer_info_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "[]" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_tokenizer_info_executor), hermit::CommandLineException);

    cfg.llm.model_action = "info";
    const hermit::public_api::HttpExecutor server_info_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/server_info?config_format=json");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"vllm_config":{"model_config":{"model":"example/model"}},"vllm_env":{"VLLM_USE_V1":true},"system_env":{"platform":"Linux"}})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, server_info_executor),
        R"({"vllm_config":{"model_config":{"model":"example/model"}},"vllm_env":{"VLLM_USE_V1":true},"system_env":{"platform":"Linux"}})");
    cfg.vllm.server_info_format = "text";
    const hermit::public_api::HttpExecutor text_info_executor{ [](const auto& request)
    {
        EXPECT_EQ(request.target, "/server_info?config_format=text");
        return hermit::public_api::HttpResponseData{ 200, R"({"vllm_config":"config","vllm_env":{},"system_env":{}})" };
    } };
    EXPECT_NO_THROW(hermit::llm::ExecuteVllmServerAction(cfg, text_info_executor));
    cfg.vllm.server_info_format = "invalid";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, text_info_executor), hermit::CommandLineException);
    cfg.vllm.server_info_format = "json";
    for (const std::string response_body : { "[]", R"({"vllm_config":{},"vllm_env":[]})",
        R"({"vllm_config":{},"system_env":{}})" })
    {
        const hermit::public_api::HttpExecutor invalid_server_info_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_server_info_executor), hermit::CommandLineException)
            << response_body;
    }

    cfg.llm.model_action = "pause";
    for (const std::string mode : { "abort", "wait", "keep" })
    {
        cfg.vllm.pause_mode = mode;
        cfg.vllm.pause_clear_cache = mode != "keep";
        const hermit::public_api::HttpExecutor pause_executor{ [mode](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/pause?mode=" + mode + (mode == "keep" ? "&clear_cache=false" : "&clear_cache=true"));
            EXPECT_TRUE(request.body.empty());
            return hermit::public_api::HttpResponseData{ 200, R"({"status":"paused"})" };
        } };
        EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, pause_executor), R"({"status":"paused"})");
    }
    cfg.vllm.pause_mode = "abort";
    cfg.llm.model_action = "resume";
    const hermit::public_api::HttpExecutor resume_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/resume");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"resumed"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, resume_executor), R"({"status":"resumed"})");
    cfg.llm.model_action = "is-paused";
    for (const std::string response_body : { R"({"is_paused":true})", R"({"is_paused":false})" })
    {
        const hermit::public_api::HttpExecutor pause_status_executor{ [response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/is_paused");
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, pause_status_executor), response_body);
    }
    for (const std::string response_body : { "{}", R"({"is_paused":"true"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_pause_status_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_pause_status_executor), hermit::CommandLineException)
            << response_body;
    }
    cfg.llm.model_action = "weight-info";
    const hermit::public_api::HttpExecutor weight_info_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/weight_info");
        return hermit::public_api::HttpResponseData{ 200, R"({"weight_version":"step-42","future_metadata":{"rank":0}})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, weight_info_executor),
        R"({"weight_version":"step-42","future_metadata":{"rank":0}})");
    for (const std::string response_body : { "[]", "null", "\"step-42\"" })
    {
        const hermit::public_api::HttpExecutor invalid_weight_info_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_weight_info_executor), hermit::CommandLineException)
            << response_body;
    }
    cfg.llm.model_action = "world-size";
    cfg.vllm.world_size_include_dp = true;
    const hermit::public_api::HttpExecutor world_size_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/get_world_size?include_dp=true");
        return hermit::public_api::HttpResponseData{ 200, R"({"world_size":8})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, world_size_executor), R"({"world_size":8})");
    cfg.vllm.world_size_include_dp = false;
    const hermit::public_api::HttpExecutor world_size_without_dp_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/get_world_size?include_dp=false");
        return hermit::public_api::HttpResponseData{ 200, R"({"world_size":4})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, world_size_without_dp_executor), R"({"world_size":4})");
    for (const std::string response_body : { "{}", R"({"world_size":0})", R"({"world_size":-1})", R"({"world_size":"8"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_world_size_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_world_size_executor), hermit::CommandLineException)
            << response_body;
    }
    cfg.llm.model_action = "is-sleeping";
    for (const std::string response_body : { R"({"is_sleeping":true})", R"({"is_sleeping":false})" })
    {
        const hermit::public_api::HttpExecutor is_sleeping_executor{ [response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/is_sleeping");
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, is_sleeping_executor), response_body);
    }
    for (const std::string response_body : { "{}", R"({"is_sleeping":"true"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_is_sleeping_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_is_sleeping_executor), hermit::CommandLineException)
            << response_body;
    }
    cfg.llm.model_action = "sleep";
    cfg.vllm.sleep_level = 2;
    for (const std::string mode : { "abort", "wait", "keep" })
    {
        cfg.vllm.sleep_mode = mode;
        for (const bool reset_connector : { false, true })
        {
            cfg.vllm.sleep_reset_connector = reset_connector;
            const hermit::public_api::HttpExecutor sleep_executor{ [mode, reset_connector](const hermit::public_api::HttpRequestData& request)
            {
                EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
                EXPECT_EQ(request.target, "/sleep?level=2&mode=" + mode + "&reset_connector="
                    + (reset_connector ? "true" : "false"));
                EXPECT_TRUE(request.body.empty());
                return hermit::public_api::HttpResponseData{ 200, R"({"status":"sleeping","level":2})" };
            } };
            EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, sleep_executor), R"({"status":"sleeping","level":2})");
        }
    }
    for (const std::string response_body : { "{}", R"({"status":"awake","level":2})", R"({"status":"sleeping","level":"2"})" })
    {
        const hermit::public_api::HttpExecutor invalid_sleep_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_sleep_executor), hermit::CommandLineException) << response_body;
    }
    cfg.llm.model_action = "wake-up";
    cfg.vllm.wake_up_tags.clear();
    const hermit::public_api::HttpExecutor wake_all_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/wake_up");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"awake","tags":null})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, wake_all_executor), R"({"status":"awake","tags":null})");
    cfg.vllm.wake_up_tags = { "weights", "kv_cache" };
    const hermit::public_api::HttpExecutor wake_tags_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/wake_up?tags=weights&tags=kv_cache");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"sleeping","tags":["weights","kv_cache"]})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, wake_tags_executor),
        R"({"status":"sleeping","tags":["weights","kv_cache"]})");
    for (const std::string response_body : { "{}", R"({"status":"warming","tags":null})", R"({"status":"awake","tags":[1]})" })
    {
        const hermit::public_api::HttpExecutor invalid_wake_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_wake_executor), hermit::CommandLineException) << response_body;
    }
    cfg.llm.model_action = "release-kv-cache";
    for (const bool reset_connector : { false, true })
    {
        cfg.vllm.sleep_reset_connector = reset_connector;
        const hermit::public_api::HttpExecutor release_cache_executor{ [reset_connector](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, std::string{ "/release_kv_cache_memory?reset_connector=" }
                + (reset_connector ? "true" : "false"));
            return hermit::public_api::HttpResponseData{ 200, R"({"status":"kv_cache_released"})" };
        } };
        EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, release_cache_executor), R"({"status":"kv_cache_released"})");
    }
    for (const std::string response_body : { "{}", R"({"status":"failed"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_release_cache_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_release_cache_executor), hermit::CommandLineException) << response_body;
    }
    cfg.llm.model_action = "reset-prefix-cache";
    for (const bool reset_running_requests : { false, true })
    {
        for (const bool reset_external_cache : { false, true })
        {
            cfg.vllm.reset_running_requests = reset_running_requests;
            cfg.vllm.reset_external_cache = reset_external_cache;
            const hermit::public_api::HttpExecutor reset_prefix_cache_executor{
                [reset_running_requests, reset_external_cache](const hermit::public_api::HttpRequestData& request)
            {
                EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
                EXPECT_EQ(request.target, std::string{ "/reset_prefix_cache?reset_running_requests=" }
                    + (reset_running_requests ? "true" : "false") + "&reset_external="
                    + (reset_external_cache ? "true" : "false"));
                EXPECT_TRUE(request.body.empty());
                return hermit::public_api::HttpResponseData{ 200, R"({"success":true})" };
            } };
            EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, reset_prefix_cache_executor), R"({"success":true})");
        }
    }
    for (const std::string response_body : { "{}", R"({"success":false})", R"({"success":"true"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_reset_prefix_cache_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_reset_prefix_cache_executor), hermit::CommandLineException)
            << response_body;
    }
    cfg.llm.model_action = "reset-mm-cache";
    const hermit::public_api::HttpExecutor reset_mm_cache_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/reset_mm_cache");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, reset_mm_cache_executor).empty());

    cfg.llm.model_action = "reset-encoder-cache";
    const hermit::public_api::HttpExecutor reset_encoder_cache_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/reset_encoder_cache");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, reset_encoder_cache_executor).empty());

    cfg.llm.model_action = "checkpoint-prepare";
    cfg.vllm.checkpoint_mode = "abort";
    const hermit::public_api::HttpExecutor checkpoint_prepare_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/checkpoint/prepare?mode=abort");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"state":"PREPARING"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, checkpoint_prepare_executor), R"({"state":"PREPARING"})");
    cfg.vllm.checkpoint_mode = "invalid";
    const hermit::public_api::HttpExecutor invalid_checkpoint_mode_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid checkpoint mode must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"state":"PREPARING"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_checkpoint_mode_executor), hermit::CommandLineException);
    cfg.vllm.checkpoint_mode = "abort";

    cfg.llm.model_action = "checkpoint-status";
    const hermit::public_api::HttpExecutor checkpoint_status_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/checkpoint/status");
        return hermit::public_api::HttpResponseData{ 503, R"({"state":"PREPARING"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, checkpoint_status_executor), R"({"state":"PREPARING"})");
    const hermit::public_api::HttpExecutor failed_checkpoint_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 500, R"({"state":"FAILED","error":"checkpoint failed"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, failed_checkpoint_status_executor),
        R"({"state":"FAILED","error":"checkpoint failed"})");
    const hermit::public_api::HttpExecutor malformed_checkpoint_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, R"({"state":3})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, malformed_checkpoint_status_executor), hermit::CommandLineException);

    cfg.llm.model_action = "checkpoint-restore";
    const hermit::public_api::HttpExecutor checkpoint_restore_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/checkpoint/restore");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"state":"RESTORING"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, checkpoint_restore_executor), R"({"state":"RESTORING"})");

    cfg.llm.model_action = "start-profile";
    cfg.vllm.profile_options = R"({"profiler_kwargs":{"with_stack":true}})";
    const hermit::public_api::HttpExecutor start_profile_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/start_profile");
        EXPECT_EQ(request.body, R"({"profiler_kwargs":{"with_stack":true}})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, start_profile_executor).empty());
    cfg.vllm.profile_options = "[]";
    const hermit::public_api::HttpExecutor unused_profile_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid profile options must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_profile_executor), hermit::CommandLineException);
    cfg.llm.model_action = "stop-profile";
    const hermit::public_api::HttpExecutor stop_profile_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/stop_profile");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, stop_profile_executor).empty());
    cfg.llm.model_action = "init-weight-transfer";
    cfg.vllm.weight_transfer_options = R"({"init_info":{"backend":"ipc","packed":false}})";
    const hermit::public_api::HttpExecutor init_weight_transfer_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/init_weight_transfer_engine");
        EXPECT_EQ(request.body, R"({"init_info":{"backend":"ipc","packed":false}})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Weight transfer initialized"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, init_weight_transfer_executor), R"({"message":"Weight transfer initialized"})");
    cfg.llm.model_action = "start-weight-update";
    cfg.vllm.weight_transfer_options.clear();
    const hermit::public_api::HttpExecutor start_weight_update_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/start_weight_update");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Weight update started"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, start_weight_update_executor), R"({"message":"Weight update started"})");
    cfg.llm.model_action = "start-draft-weight-update";
    const hermit::public_api::HttpExecutor start_draft_weight_update_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/start_draft_weight_update");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Draft weight update started"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, start_draft_weight_update_executor),
        R"({"message":"Draft weight update started"})");
    cfg.llm.model_action = "update-weights";
    cfg.vllm.weight_transfer_options = R"({"update_info":{}})";
    const hermit::public_api::HttpExecutor update_weights_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/update_weights");
        EXPECT_EQ(request.body, R"({"update_info":{}})");
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Weights updated"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, update_weights_executor), R"({"message":"Weights updated"})");
    cfg.vllm.weight_transfer_options = R"({"not_update_info":{}})";
    const hermit::public_api::HttpExecutor invalid_update_weights_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "An update without update_info must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_update_weights_executor), hermit::CommandLineException);
    cfg.llm.model_action = "finish-weight-update";
    cfg.vllm.weight_transfer_options = R"({"weight_version":"policy-42"})";
    const hermit::public_api::HttpExecutor finish_weight_update_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/finish_weight_update");
        EXPECT_EQ(request.body, R"({"weight_version":"policy-42"})");
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Weight update finished"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, finish_weight_update_executor), R"({"message":"Weight update finished"})");
    cfg.llm.model_action = "set-weight-version";
    cfg.vllm.weight_transfer_options = R"({"new_version":"policy-42"})";
    const hermit::public_api::HttpExecutor set_weight_version_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/update_weight_version");
        EXPECT_EQ(request.body, R"({"new_version":"policy-42"})");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true,"new_version":"policy-42"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, set_weight_version_executor),
        R"({"success":true,"new_version":"policy-42"})");
    cfg.llm.model_action = "shutdown-weight-transfer";
    cfg.vllm.weight_transfer_options.clear();
    const hermit::public_api::HttpExecutor shutdown_weight_transfer_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/shutdown_weight_transfer_engine");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Weight transfer shut down"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, shutdown_weight_transfer_executor), R"({"message":"Weight transfer shut down"})");
    cfg.llm.model_action = "abort-requests";
    cfg.vllm.abort_request_ids = { "generate-tokens-42", "generate-tokens-43" };
    const hermit::public_api::HttpExecutor abort_selected_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/abort_requests");
        EXPECT_EQ(request.body, R"({"request_ids":["generate-tokens-42","generate-tokens-43"]})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, abort_selected_executor).empty());
    cfg.vllm.abort_request_ids.clear();
    const hermit::public_api::HttpExecutor abort_all_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.body, "{}");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, abort_all_executor).empty());
    cfg.llm.model_action = "abort-token-requests";
    cfg.vllm.abort_request_ids = { "generate-tokens-42" };
    cfg.backend_connection.api_key = "test-token";
    const hermit::public_api::HttpExecutor abort_token_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/inference/v1/abort_requests");
        EXPECT_EQ(request.body, R"({"request_ids":["generate-tokens-42"]})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, abort_token_executor).empty());
    cfg.llm.api_path = "/abort_requests";
    const hermit::public_api::HttpExecutor abort_token_alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/abort_requests");
        EXPECT_EQ(request.body, R"({"request_ids":["generate-tokens-42"]})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_FALSE(request.headers.contains("Authorization"));
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, abort_token_alias_executor).empty());
    cfg.llm.model_action = "collective-rpc";
    cfg.vllm.collective_rpc_options = R"({"method":"get_cache_block_count","args":[7,true,null,{"name":"x"}],"kwargs":{"count":3,"enabled":true,"nested":{"ready":true}},"timeout":5})";
    const hermit::public_api::HttpExecutor collective_rpc_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/collective_rpc");
        EXPECT_EQ(request.body,
            R"({"args":[7,true,null,{"name":"x"}],"kwargs":{"count":3,"enabled":true,"nested":{"ready":true}},"method":"get_cache_block_count","timeout":5})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[12,12]})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, collective_rpc_executor), R"({"results":[12,12]})");
    cfg.vllm.collective_rpc_options = R"({"method":"get_cache_block_count","timeout":null})";
    const hermit::public_api::HttpExecutor indefinite_collective_rpc_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.body, R"({"method":"get_cache_block_count","timeout":null})");
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[12]})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, indefinite_collective_rpc_executor), R"({"results":[12]})");
    for (const std::string invalid_options : { "", "[]", R"({"method":""})", R"({"method":1})",
        R"({"method":"custom_method","args":{}})", R"({"method":"custom_method","kwargs":[]})",
        R"({"method":"custom_method","timeout":-1})", R"({"method":"custom_method","timeout":"5"})" })
    {
        cfg.vllm.collective_rpc_options = invalid_options;
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, collective_rpc_executor), hermit::CommandLineException)
            << invalid_options;
    }
}

TEST(llm_backend_parameters, forwards_vllm_fastapi_documentation_routes_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.api_method = "GET";
    cfg.llm.api_options.clear();
    const std::vector<std::pair<std::string, std::string>> routes
    {
        { "/openapi.json", "application/json" },
        { "/docs", "text/html; charset=utf-8" },
        { "/redoc", "text/html; charset=utf-8" }
    };

    for (const auto& [path, content_type] : routes)
    {
        cfg.llm.api_path = path;
        const std::string body{ "documentation response for " + path };
        const hermit::public_api::HttpExecutor executor{ [&path, &content_type, &body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.host, "vbackend-host");
            EXPECT_EQ(request.port, "8000");
            EXPECT_EQ(request.target, path);
            EXPECT_TRUE(request.body.empty());
            EXPECT_FALSE(request.options.authorization.has_value());
            return hermit::public_api::HttpResponseData{ 200, body, content_type };
        } };

        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << path;
        EXPECT_EQ(response.content_type, content_type) << path;
        EXPECT_EQ(response.body, body) << path;
    }
}

TEST(llm_backend_parameters, forwards_vllm_endpoint_plugin_routes_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/plugins/example/admin/status";
    cfg.llm.api_options = R"({"refresh":true})";
    cfg.llm.api_content_type = "application/json";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vllm-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/plugins/example/admin/status");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"refresh":true})"));
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"enabled":true})", "application/json" };
    } };

    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(response.status_code, 200);
    EXPECT_EQ(response.body, R"({"enabled":true})");
    EXPECT_EQ(response.content_type, "application/json");
}
TEST(llm_backend_parameters, forwards_vllm_audio_transcription_and_translation_multipart)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_body_file = "audio-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=vllm-boundary";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 9;
    const std::string multipart_body{
        "--vllm-boundary\r\nContent-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\naudio-bytes\r\n--vllm-boundary\r\n"
        "Content-Disposition: form-data; name=\"model\"\r\n\r\nwhisper-model\r\n--vllm-boundary--\r\n" };
    const hermit::filesystem::FileReader reader{ [&multipart_body](const std::filesystem::path&, std::ios_base::openmode)
    {
        return multipart_body;
    } };

    for (const std::string& path : { "/v1/audio/transcriptions", "/v1/audio/translations" })
    {
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor executor{ [&multipart_body, &path](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            EXPECT_EQ(request.content_type, "multipart/form-data; boundary=vllm-boundary");
            EXPECT_EQ(request.body, multipart_body);
            return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized speech"})", "application/json" };
        } };
        const auto response{ hermit::llm::MakeApiRequest(cfg, executor, reader) };
        EXPECT_EQ(nlohmann::json::parse(response.body).at("text"), "recognized speech");
    }

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid vLLM audio request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
    } };
    cfg.llm.api_path = "/v1/audio/transcriptions";
    cfg.llm.api_method = "GET";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_executor, reader), std::invalid_argument);
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_executor, reader), std::invalid_argument);
    cfg.llm.api_content_type = "multipart/form-data";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_executor, reader), std::invalid_argument);
    cfg.llm.api_content_type = "multipart/form-data; boundary=vllm-boundary";
    cfg.llm.api_body_file.clear();
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_executor, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, validates_vllm_audio_json_response_shapes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_body_file = "audio-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=audio";
    cfg.llm.api_path = "/v1/audio/transcriptions";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "--audio--" };
    } };
    const hermit::public_api::HttpExecutor response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"task":"transcribe","duration":2.5,"text":"hello","segments":[{"id":"seg_0","start":0.0,"end":2.5,"text":"hello","speaker":"S01"}],"usage":{"type":"tokens"}})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::MakeApiRequest(cfg, response_executor, reader));

    cfg.llm.api_path = "/v1/audio/translations";
    const hermit::public_api::HttpExecutor translation_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"text":"Hello","language":"ja","duration":2.5,"segments":[{"id":0,"start":0.0,"end":2.5,"text":"Hello"}],"words":[{"word":"Hello","start":0.0,"end":2.5}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::MakeApiRequest(cfg, translation_executor, reader));

    for (const std::string& body : { "{}", R"({"text":4})", R"({"text":"hello","segments":{}})",
        R"({"text":"hello","segments":[{"start":0,"end":"late","text":"hello"}]})",
        R"({"text":"hello","language":7})",
        R"({"text":"hello","segments":[{"id":{},"start":0,"end":1,"text":"hello"}]})",
        R"({"text":"hello","words":[{"word":"hello","start":2,"end":1}]})",
        R"({"text":"hello","words":[{"word":4,"start":0,"end":1}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body, "application/json; charset=utf-8" };
        } };
        EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, invalid_executor, reader), hermit::CommandLineException) << body;
        try
        {
            hermit::llm::MakeApiRequest(cfg, invalid_executor, reader);
            FAIL() << "Invalid audio response was accepted";
        }
        catch (const boost::exception& error)
        {
            const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
            const auto* status{ boost::get_error_info<hermit::error_info::FailureExitStatus>(error) };
            ASSERT_NE(origin, nullptr);
            ASSERT_NE(status, nullptr);
            EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
            EXPECT_EQ(*status, 1);
        }
    }
    const hermit::public_api::HttpExecutor text_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "hello", "text/plain" };
    } };
    EXPECT_NO_THROW(hermit::llm::MakeApiRequest(cfg, text_executor, reader));
}

TEST(llm_backend_parameters, validates_vllm_diarized_transcription_sse_events_and_preserves_chunks)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/audio/transcriptions";
    cfg.llm.api_body_file = "audio-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=audio";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "--audio--" };
    } };
    const std::vector<std::string> chunks{
        "event: transcript.text.delta\ndata: {\"type\":\"transcript.text.delta\",",
        "\"delta\":\"Hello.\",\"segment_id\":\"seg_0\"}\n\n",
        "event: transcript.text.segment\ndata: {\"type\":\"transcript.text.segment\",\"id\":\"seg_0\",\"start\":0,\"end\":1,\"text\":\"Hello.\",\"speaker\":\"S01\"}\n\n",
        "event: transcript.text.done\ndata: {\"type\":\"transcript.text.done\",\"text\":\"Hello.\",\"usage\":{}}\n\n",
        "data: [DONE]\n\n" };
    std::string received;
    const hermit::public_api::HttpStreamExecutor executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_NO_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler, reader));
    std::string expected;
    for (const std::string& chunk : chunks) expected += chunk;
    EXPECT_EQ(received, expected);

    const hermit::public_api::HttpStreamExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"type\":\"transcript.text.delta\",\"delta\":\"missing id\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_executor, handler, reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, accepts_cancelled_vllm_transcription_stream)
{
    hermit::Config cfg;
    cfg.llm.audio_file = "audio.wav";
    cfg.llm.model = "asr-model";
    cfg.llm.api_options = R"({"stream":true})";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return "audio"; } };
    const hermit::public_api::HttpExecutor executor{ [](const auto&) { return hermit::public_api::HttpResponseData{}; } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const auto&, const auto& handler)
    {
        EXPECT_FALSE(handler("data: {\"id\":\"a\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"m\",\"choices\":[]}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream", true };
    } };
    EXPECT_TRUE(hermit::llm::TranscribeVllmAudio(cfg, executor, stream_executor, reader, [](auto) { return false; }));
}

TEST(llm_backend_parameters, builds_multipart_and_streams_vllm_diarized_transcription)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "asr-model";
    cfg.llm.audio_file = "meeting.wav";
    cfg.llm.api_options = R"({"language":"ja","response_format":"diarized_json","stream":true})";
    cfg.backend_connection.api_key = "api-token";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "\x01\x00audio-bytes", 13 };
    } };
    const std::vector<std::string> chunks{
        "event: transcript.text.delta\ndata: {\"type\":\"transcript.text.delta\",\"delta\":\"こんにちは\",\"segment_id\":\"seg_0\"}\n\n",
        "event: transcript.text.segment\ndata: {\"type\":\"transcript.text.segment\",\"id\":\"seg_0\",\"start\":0,\"end\":1,\"text\":\"こんにちは\",\"speaker\":\"S01\"}\n\n",
        "event: transcript.text.done\ndata: {\"type\":\"transcript.text.done\",\"text\":\"こんにちは\",\"usage\":{}}\n\n",
        "data: [DONE]\n\n" };
    std::string received;
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming transcription must use the stream executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        EXPECT_EQ(request.options.authorization, "Bearer api-token");
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_NE(request.body.find("name=\"file\"; filename=\"meeting.wav\""), std::string::npos);
        EXPECT_NE(request.body.find("Content-Type: audio/wav"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"model\"\r\n\r\nasr-model"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"response_format\"\r\n\r\ndiarized_json"), std::string::npos);
        for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    EXPECT_TRUE(hermit::llm::TranscribeVllmAudio(cfg, http_executor, stream_executor, reader, handler));
    std::string expected;
    for (const std::string& chunk : chunks) expected += chunk;
    EXPECT_EQ(received, expected);

    cfg.llm.api_options = R"({"stream":true,"response_format":"verbose_json"})";
    EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, http_executor, stream_executor, reader, handler),
        std::invalid_argument);

    cfg.llm.api_options = R"({"stream":true,"response_format":"diarized_json"})";
    const hermit::public_api::HttpStreamExecutor incomplete_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"type\":\"transcript.text.done\",\"text\":\"done\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, http_executor, incomplete_executor, reader, handler),
        hermit::CommandLineException);

    const hermit::public_api::HttpStreamExecutor error_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"error\":{\"message\":\"invalid audio\"}}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, http_executor, error_executor, reader, handler),
        hermit::CommandLineException);
}

TEST(llm_backend_parameters, builds_multipart_and_streams_vllm_json_transcription_chunks)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "asr-model";
    cfg.llm.audio_file = "meeting.wav";
    cfg.llm.api_options = R"({"language":"ja","stream":true,"stream_include_usage":true})";
    cfg.backend_connection.api_key = "api-token";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "\x01\x00audio-bytes", 13 };
    } };
    const std::string text_chunk{ "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[{\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\r\n\r\n" };
    const std::string usage_chunk{ "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":3,\"completion_tokens\":2,\"total_tokens\":5}}\n\n" };
    const std::string done{ "data: [DONE]\n\n" };
    std::string received;
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming transcription must use the stream executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        EXPECT_EQ(request.options.authorization, "Bearer api-token");
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_NE(request.body.find("name=\"stream\"\r\n\r\ntrue"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"stream_include_usage\"\r\n\r\ntrue"), std::string::npos);
        EXPECT_TRUE(stream_handler(std::string_view{ text_chunk }.substr(0, 23)));
        EXPECT_TRUE(stream_handler(std::string_view{ text_chunk }.substr(23)));
        EXPECT_TRUE(stream_handler(usage_chunk));
        EXPECT_TRUE(stream_handler(done));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    EXPECT_TRUE(hermit::llm::TranscribeVllmAudio(cfg, http_executor, stream_executor, reader, handler));
    EXPECT_EQ(received, text_chunk + usage_chunk + done);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_json_transcription_stream_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "asr-model";
    cfg.llm.audio_file = "meeting.wav";
    cfg.llm.api_options = R"({"stream":true,"response_format":"json"})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "audio-bytes" };
    } };
    const std::string valid_chunk{ "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[{\"delta\":{\"content\":\"hello\"}}]}\n\n" };
    for (const std::pair<std::string, std::string> response : {
        std::pair{ std::string{ "text/event-stream" }, valid_chunk },
        std::pair{ std::string{ "text/event-stream" }, std::string{ "data: {\"object\":\"transcription.chunk\"}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"id\":\"a\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"m\",\"choices\":[],\"choi\\u0063es\":[{\"delta\":{\"content\":\"x\"}}]}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, valid_chunk + "data: [DONE]\n\ndata: [DONE]\n\n" },
        std::pair{ std::string{ "application/json" }, valid_chunk + "data: [DONE]\n\n" },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":9223372036854775807,\"completion_tokens\":1,\"total_tokens\":9223372036854775807}}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":18446744073709551615,\"completion_tokens\":1,\"total_tokens\":0}}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":3,\"completion_tokens\":2,\"total_tokens\":8}}\n\ndata: [DONE]\n\n" } } })
    {
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&response](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_TRUE(stream_handler(response.second));
            return hermit::public_api::HttpStreamResponseData{ 200, response.first };
        } };
        const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
        {
            ADD_FAILURE() << "streaming transcription must use the stream executor";
            return hermit::public_api::HttpResponseData{};
        } };
        const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
        EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, http_executor, stream_executor, reader, handler),
            hermit::CommandLineException);
    }
}

