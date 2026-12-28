#include <algorithm>
#include <chrono>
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

TEST(llm_backend_parameters, consumes_native_ollama_default_ndjson_streams)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.tg.openai_compatible = false;
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.llm.completions_target = "/api/generate";
    cfg.llm.chat_completions_target = "/api/chat";
    hermit::KcParameters parameters;
    parameters.ollama_compatible = true;
    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} });

    const auto stream = [](std::string bytes, bool chat)
    {
        return hermit::public_api::HttpStreamExecutor{ [bytes = std::move(bytes), chat](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.target, chat ? "/api/chat" : "/api/generate");
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_FALSE(body.contains("stream"));
            for (std::size_t offset{}; offset < bytes.size(); offset += 9)
                EXPECT_TRUE(handler(std::string_view{ bytes }.substr(offset, std::min<std::size_t>(9, bytes.size() - offset))));
            return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson; charset=utf-8" };
        } };
    };
    const std::string generate_records{
        "{\"model\":\"test\",\"created_at\":\"now\",\"response\":\"hel\",\"done\":false}\n"
        "{\"model\":\"test\",\"created_at\":\"now\",\"response\":\"lo\",\"done\":true}\n" };
    EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, "hello", parameters, 16, stream(generate_records, false)), "hello");

    const std::string chat_records{
        "{\"model\":\"test\",\"created_at\":\"now\",\"message\":{\"role\":\"assistant\",\"content\":\"hel\"},\"done\":false}\n"
        "{\"model\":\"test\",\"created_at\":\"now\",\"message\":{\"role\":\"assistant\",\"content\":\"lo\"},\"done\":true}\n" };
    EXPECT_EQ(hermit::llm::SendChatCompletionsRequest(cfg, parameters, messages, stream(chat_records, true)), "hello");

}

TEST(llm_backend_parameters, validates_ollama_model_list_records)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.models_target = "/api/tags";
    const std::string body{ R"({"models":[{"name":"gemma4","model":"gemma4","modified_at":"2025-10-03T23:34:03Z","size":10,"digest":"sha256:abc","details":{"format":"gguf"}}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/tags");
        return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), body);

    for (const std::string invalid_body : { R"({})", R"({"models":[{}]})",
        R"({"models":[{"name":"gemma4","model":"gemma4","digest":"sha256:abc","size":-1,"details":{}}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, lists_running_ollama_models_with_get)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.ollama.running_models_target = "/api/ps";
    cfg.http_headers = R"({"X-Proxy-Token":"ollama-model"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/ps");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-model");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"models":[{"name":"gemma4","model":"gemma4","digest":"sha256:abc","size":10,"details":{},"expires_at":"2025-10-03T23:34:03Z","size_vram":8,"context_length":4096}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::ListRunningModels(cfg, executor));
    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"models":[{"name":"gemma4","model":"gemma4","digest":"sha256:abc","size":10,"details":{},"size_vram":"8"}]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ListRunningModels(cfg, invalid_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_ollama_version_with_get)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.http_headers = R"({"X-Proxy-Token":"ollama-model"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/version");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-model");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"version":"0.5.1"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaVersion(cfg, executor), R"({"version":"0.5.1"})");
    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"version":3})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetOllamaVersion(cfg, invalid_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor duplicate_version{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"version":"old","version":"0.5.1"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetOllamaVersion(cfg, duplicate_version), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_ollama_cloud_status_and_validates_source)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.http_headers = R"({"X-Proxy-Token":"cloud-status"})";
    const std::string response_body{ R"({"cloud":{"disabled":true,"source":"env"}})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/status");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "cloud-status");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaCloudStatus(cfg, executor), response_body);

    for (const std::string invalid_body : {
        R"({"cloud":{"disabled":1,"source":"env"}})",
        R"({"cloud":{"disabled":false,"source":"unknown"}})",
        R"({"cloud":{"disabled":false}})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::GetOllamaCloudStatus(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, gets_ollama_account_profile_and_validates_schema)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "must-not-be-sent-to-local-account-route";
    cfg.timeout_connect = 4;
    cfg.timeout_request = 9;
    const std::string response_body{ R"({"id":"550e8400-e29b-41d4-a716-446655440000","email":"redacted","name":"Example User","bio":"Profile","avatarurl":"/avatar","firstname":"Example","lastname":"User","plan":"pro"})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/me");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.host, "ollama-host");
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 4 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaAccount(cfg, executor), response_body);

    for (const std::string invalid_body : {
        R"({"email":"redacted","name":"Example User"})",
        R"({"id":"not-a-uuid","email":"redacted","name":"Example User"})",
        R"({"id":"550e8400-e29b-41d4-a716-446655440000","email":4,"name":"Example User"})",
        R"({"id":"550e8400-e29b-41d4-a716-446655440000","email":"redacted","name":"Example User","plan":false})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::GetOllamaAccount(cfg, invalid_executor), std::exception);
    }

    const std::string sign_in_response{ R"({"error":"unauthorized","signin_url":"https://ollama.com/connect?name=server&key=abc"})" };
    const hermit::public_api::HttpExecutor signed_out_executor{ [&sign_in_response](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 401, sign_in_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaAccount(cfg, signed_out_executor), sign_in_response);
}

TEST(llm_backend_parameters, signs_out_ollama_local_account)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/signout");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, "null", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SignoutOllamaAccount(cfg, executor), "null");

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SignoutOllamaAccount(cfg, invalid_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor unauthorized_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 401, R"({"error":"you are not currently signed in"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SignoutOllamaAccount(cfg, unauthorized_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, disconnects_ollama_account_key_as_an_encoded_path_segment)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "must-not-be-sent-to-local-account-route";
    cfg.ollama.account_encoded_key = "key/with reserved";
    cfg.timeout_connect = 4;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/api/user/keys/key%2Fwith%20reserved");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.host, "ollama-host");
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 4 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        return hermit::public_api::HttpResponseData{ 204, {}, {} };
    } };
    EXPECT_TRUE(hermit::llm::DisconnectOllamaAccount(cfg, executor).empty());

    cfg.ollama.account_encoded_key.clear();
    EXPECT_THROW(hermit::llm::DisconnectOllamaAccount(cfg, executor), hermit::CommandLineException);

    cfg.ollama.account_encoded_key = "valid-key";
    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 404, R"({"error":"not found"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::DisconnectOllamaAccount(cfg, invalid_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, lists_ollama_model_recommendations_and_validates_metadata)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "local-token";
    cfg.http_headers = R"({"X-Proxy-Token":"recommendations"})";
    const std::string response_body{ R"({"recommendations":[{"model":"qwen3:8b","description":"General assistant","context_length":32768,"max_output_tokens":8192,"vram_bytes":8589934592,"required_plan":"pro","thinking":{"values":[false,true,"high"],"default":true}}],"mappings":{"codex":{"model":"qwen3-coder:30b","required_plan":"pro"}}})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/experimental/model-recommendations");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization.value_or(std::string{}), "Bearer local-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "recommendations");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListOllamaModelRecommendations(cfg, executor), response_body);

    const hermit::public_api::HttpExecutor empty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"recommendations":[]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListOllamaModelRecommendations(cfg, empty_executor), R"({"recommendations":[]})");

    for (const std::string invalid_body : {
        R"({})",
        R"({"recommendations":[{"model":"qwen3","description":4}]})",
        R"({"recommendations":[{"model":"qwen3","description":"assistant","vram_bytes":-1}]})",
        R"({"recommendations":[{"model":"qwen3","description":"assistant","thinking":{"values":[false,true],"default":"high"}}]})",
        R"({"recommendations":[],"mappings":{"codex":{"required_plan":"pro"}}})",
        R"({"recommendations":[],"mappings":{"codex":{"model":""}}})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListOllamaModelRecommendations(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, gets_ollama_cloud_usage_and_validates_grouped_buckets)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "https://ollama.com";
    cfg.backend_connection.port = "443";
    cfg.backend_connection.api_key = "ollama-cloud-token";
    cfg.ollama.usage_range = "24h";
    cfg.ollama.usage_scope = "team";
    cfg.ollama.usage_group_by = "model";
    cfg.http_headers = R"({"X-Proxy-Token":"cloud-usage"})";
    const std::string response_body{ R"({"range":"24h","scope":"team","granularity":"hour","group_by":"model","from":"2026-11-30T02:00:00Z","until":"2026-12-01T02:30:00Z","totals":{"request_count":2,"usage_usd":0.02,"input_tokens":100,"cached_input_tokens":10,"output_tokens":20,"groups":[{"model":"qwen3","request_count":2,"usage_usd":0.02}]},"buckets":[{"from":"2026-12-01T02:00:00Z","until":"2026-12-01T02:30:00Z","partial":true,"request_count":2,"usage_usd":0.02,"input_tokens":100,"cached_input_tokens":10,"output_tokens":20,"groups":[{"model":"qwen3","request_count":2,"usage_usd":0.02}]}]})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "ollama.com");
        EXPECT_EQ(request.port, "443");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.options.authorization, "Bearer ollama-cloud-token");
        EXPECT_EQ(request.target, "/api/usage?range=24h&scope=team&group_by=model");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "cloud-usage");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaUsage(cfg, executor), response_body);

    const hermit::public_api::HttpExecutor duplicate_executor{ [&response_body](const auto&)
    {
        std::string body{ response_body };
        body.insert(body.find("\"request_count\""), "\"request_count\":0,");
        return hermit::public_api::HttpResponseData{ 200, std::move(body), "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetOllamaUsage(cfg, duplicate_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"range":"7d"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetOllamaUsage(cfg, invalid_executor), std::exception);

    auto ranked = nlohmann::json::parse(response_body);
    ranked["totals"]["groups"].push_back({ { "model", "second" }, { "request_count", 1 } });
    ranked["buckets"][0]["groups"].push_back({ { "model", "second" }, { "request_count", 1 } });
    const auto verify = [&cfg](const nlohmann::json& value)
    {
        const hermit::public_api::HttpExecutor injected{ [&value](const auto&)
        {
            return hermit::public_api::HttpResponseData{ 200, value.dump(), "application/json" };
        } };
        return hermit::llm::GetOllamaUsage(cfg, injected);
    };
    EXPECT_NO_THROW(verify(ranked));
    auto times = nlohmann::json::parse(response_body);
    times["until"] = times["from"];
    EXPECT_THROW(verify(times), std::exception);
    times = nlohmann::json::parse(response_body);
    times["buckets"][0]["until"] = "2026-12-01T02:00:00Z";
    EXPECT_THROW(verify(times), std::exception);
    times = nlohmann::json::parse(response_body);
    times["buckets"].push_back(times["buckets"][0]);
    EXPECT_THROW(verify(times), std::exception);
    times = nlohmann::json::parse(response_body);
    times["buckets"][0]["until"] = "2026-12-01T02:30:00.000000001Z";
    EXPECT_THROW(verify(times), std::exception);
    std::swap(ranked["buckets"][0]["groups"][0], ranked["buckets"][0]["groups"][1]);
    EXPECT_THROW(verify(ranked), std::exception);
    ranked["buckets"][0]["groups"][0]["model"] = "unknown";
    EXPECT_THROW(verify(ranked), std::exception);
    ranked = nlohmann::json::parse(response_body);
    ranked["totals"]["groups"].push_back(ranked["totals"]["groups"][0]);
    EXPECT_THROW(verify(ranked), std::exception);
    ranked = nlohmann::json::parse(response_body);
    ranked["buckets"][0]["groups"].push_back(ranked["buckets"][0]["groups"][0]);
    EXPECT_THROW(verify(ranked), std::exception);

    auto timestamp = nlohmann::json::parse(response_body);
    for (const std::string& invalid : { "aZ", "2026-02-29T00:00:00Z", "2026-01-01T24:00:00Z",
        "2026-01-01T00:00:00.Z", "2026-01-01T00:00:00+00:00", "2026-01-01T00:00:00Z\n" })
    {
        timestamp["from"] = invalid;
        EXPECT_THROW(verify(timestamp), std::exception) << invalid;
    }
    timestamp["from"] = "2024-02-29T00:00:00.123456789Z";
    EXPECT_NO_THROW(verify(timestamp));
}

TEST(llm_backend_parameters, gets_ollama_local_cloud_proxy_without_forwarding_credentials)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.api_path = "/api/balance";
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "11434";
    const hermit::public_api::HttpExecutor executor{ [](const auto& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/balance");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"included":{"balance_usd":1,"allowance_usd":2,"period":{"from":"2026-01-01T00:00:00Z","until":"2026-02-01T00:00:00Z"}},"purchased":{"balance_usd":0}})", "application/json" };
    } };
    EXPECT_FALSE(hermit::llm::GetOllamaBalance(cfg, executor).empty());
    cfg.backend_connection.api_key = "must-not-be-forwarded";
    EXPECT_THROW(hermit::llm::GetOllamaBalance(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, accepts_ollama_usage_with_request_counts_only)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "https://ollama.com";
    cfg.backend_connection.port = "443";
    cfg.backend_connection.api_key = "ollama-legacy-usage-key";
    const std::string response_body{ R"({"range":"7d","scope":"self","granularity":"day","from":"2026-11-24T00:00:00Z","until":"2026-12-01T12:00:00Z","totals":{"request_count":0},"buckets":[{"from":"2026-11-30T00:00:00Z","until":"2026-12-01T12:00:00Z","partial":true,"request_count":0}]})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/usage?range=7d&scope=self");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-legacy-usage-key");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaUsage(cfg, executor), response_body);

    std::string large_count{ response_body };
    const auto count_position{ large_count.find("\"request_count\":0") };
    ASSERT_NE(count_position, std::string::npos);
    large_count.replace(count_position, std::string_view{ "\"request_count\":0" }.size(),
        "\"request_count\":18446744073709551615");
    const hermit::public_api::HttpExecutor large_executor{ [&large_count](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, large_count, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaUsage(cfg, large_executor), large_count);
}

TEST(llm_backend_parameters, checks_and_creates_ollama_blobs)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "must-not-be-sent";
    cfg.ollama.blob_digest = "sha256:" + std::string(64, 'a');
    const hermit::public_api::HttpExecutor exists_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kHead);
        EXPECT_EQ(request.target, "/api/blobs/sha256:" + std::string(64, 'a'));
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, {}, {} };
    } };
    EXPECT_EQ(hermit::llm::CheckOllamaBlob(cfg, exists_executor), R"({"exists":true})");
    const hermit::public_api::HttpExecutor missing_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 404, {}, {} };
    } };
    EXPECT_EQ(hermit::llm::CheckOllamaBlob(cfg, missing_executor), R"({"exists":false})");
    cfg.ollama.blob_digest = "sha256:../escape";
    EXPECT_THROW(hermit::llm::CheckOllamaBlob(cfg, exists_executor), std::exception);
    cfg.ollama.blob_digest = "sha256:" + std::string(64, 'A');
    EXPECT_THROW(hermit::llm::CheckOllamaBlob(cfg, exists_executor), std::exception);

    cfg.ollama.blob_digest = "sha256:" + std::string(64, 'a');
    cfg.llm.api_body_file = "blob.bin";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, "blob.bin");
        EXPECT_NE(mode & std::ios::binary, std::ios_base::openmode{});
        return std::string{ "raw\0blob", 8 };
    } };
    const hermit::public_api::HttpExecutor created_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/blobs/sha256:" + std::string(64, 'a'));
        EXPECT_EQ(request.content_type, "application/octet-stream");
        EXPECT_EQ(request.body, std::string("raw\0blob", 8));
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 201, {}, {} };
    } };
    EXPECT_EQ(hermit::llm::CreateOllamaBlob(cfg, created_executor, reader), "created");

    const hermit::public_api::HttpExecutor existing_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        return hermit::public_api::HttpResponseData{ 200, {}, {} };
    } };
    EXPECT_EQ(hermit::llm::CreateOllamaBlob(cfg, existing_executor, reader), "exists");
}

TEST(llm_backend_parameters, gets_ollama_cloud_balance_for_current_and_legacy_plans)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "https://ollama.com";
    cfg.backend_connection.port = "443";
    cfg.backend_connection.api_key = "ollama-cloud-token";
    cfg.http_headers = R"({"X-Proxy-Token":"cloud-balance"})";
    const std::string current_balance{ R"({"included":{"balance_usd":72.5,"allowance_usd":100,"period":{"from":"2026-11-15T09:30:00Z","until":"2026-12-15T09:30:00Z"}},"purchased":{"balance_usd":25}})" };
    const hermit::public_api::HttpExecutor executor{ [&current_balance](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/balance");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.options.authorization, "Bearer ollama-cloud-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "cloud-balance");
        return hermit::public_api::HttpResponseData{ 200, current_balance, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaBalance(cfg, executor), current_balance);
    auto reversed = nlohmann::json::parse(current_balance);
    std::swap(reversed["included"]["period"]["from"], reversed["included"]["period"]["until"]);
    const hermit::public_api::HttpExecutor reversed_executor{ [&reversed](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, reversed.dump(), "application/json" }; } };
    EXPECT_THROW(hermit::llm::GetOllamaBalance(cfg, reversed_executor), std::exception);

    const std::string legacy_balance{ R"({"included":{"session":{"remaining_percent":75,"resets_at":"2026-12-01T07:00:00Z"},"weekly":{"remaining_percent":40,"resets_at":"2026-12-05T00:00:00Z"}},"purchased":{"balance_usd":25}})" };
    const hermit::public_api::HttpExecutor legacy_executor{ [&legacy_balance](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, legacy_balance, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaBalance(cfg, legacy_executor), legacy_balance);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"included":{},"purchased":{}})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetOllamaBalance(cfg, invalid_executor), std::exception);
}

TEST(llm_backend_parameters, searches_and_fetches_ollama_hosted_web_content)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "https://ollama.com";
    cfg.backend_connection.port = "443";
    cfg.backend_connection.api_key = "ollama-cloud-token";
    cfg.http_headers = R"({"X-Proxy-Token":"ollama-web"})";
    cfg.llm.web_query = "latest Ollama release";
    cfg.ollama.web_max_results = 2;
    const std::string search_response{ R"({"results":[{"title":"Ollama","url":"https://ollama.com","content":"Official site"}]})" };
    const hermit::public_api::HttpExecutor search_executor{ [&search_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/web_search");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-cloud-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-web");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("query"), "latest Ollama release");
        EXPECT_EQ(body.at("max_results"), 2);
        return hermit::public_api::HttpResponseData{ 200, search_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SearchOllamaWeb(cfg, search_executor), search_response);
    cfg.llm.backend_name = "ollama";
    cfg.ollama.web_target = "local";
    cfg.backend_connection.host = "http://localhost";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key.clear();
    const hermit::public_api::HttpExecutor local_search_executor{ [&search_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/experimental/web_search");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.host, "localhost");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-web");
        return hermit::public_api::HttpResponseData{ 200, search_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SearchOllamaWeb(cfg, local_search_executor), search_response);
    const hermit::public_api::HttpExecutor invalid_search_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[{"title":3}]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SearchOllamaWeb(cfg, invalid_search_executor), std::exception);
    const hermit::public_api::HttpExecutor sparse_search_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[{"content":"partial result"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SearchOllamaWeb(cfg, sparse_search_executor), R"({"results":[{"content":"partial result"}]})");
    const hermit::public_api::HttpExecutor empty_search_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"results":null})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SearchOllamaWeb(cfg, empty_search_executor), R"({"results":null})");
    cfg.ollama.web_max_results = 11;
    EXPECT_THROW(hermit::llm::SearchOllamaWeb(cfg, search_executor), std::exception);
    cfg.ollama.web_max_results = 2;

    cfg.ollama.web_url = "https://ollama.com";
    cfg.ollama.web_target = "hosted";
    cfg.backend_connection.api_key = "ollama-cloud-token";
    cfg.backend_connection.host = "https://ollama.com";
    cfg.backend_connection.port = "443";
    const std::string fetch_response{ R"({"title":"Ollama","content":"Official site","links":["https://ollama.com"]})" };
    const hermit::public_api::HttpExecutor fetch_executor{ [&fetch_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/web_fetch");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-cloud-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-web");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("url"), "https://ollama.com");
        return hermit::public_api::HttpResponseData{ 200, fetch_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::FetchOllamaWeb(cfg, fetch_executor), fetch_response);
    for (const std::string& url : { "not-a-url", "ftp://example.com", "https:///missing-host", "//example.com" })
    {
        cfg.ollama.web_url = url;
        const hermit::public_api::HttpExecutor unexpected_executor{ [](const hermit::public_api::HttpRequestData&)
        {
            ADD_FAILURE() << "Invalid Ollama web URL reached the HTTP executor";
            return hermit::public_api::HttpResponseData{ 200, R"({"content":"unexpected"})", "application/json" };
        } };
        EXPECT_THROW(hermit::llm::FetchOllamaWeb(cfg, unexpected_executor), hermit::CommandLineException) << url;
    }
    cfg.ollama.web_url = "https://ollama.com";
    cfg.ollama.web_target = "local";
    cfg.backend_connection.api_key.clear();
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "11434";
    const hermit::public_api::HttpExecutor local_fetch_executor{ [&fetch_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/experimental/web_fetch");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-web");
        return hermit::public_api::HttpResponseData{ 200, fetch_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::FetchOllamaWeb(cfg, local_fetch_executor), fetch_response);
    cfg.backend_connection.api_key = "fixture-key";
    const hermit::public_api::HttpExecutor reject_key_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Local web request with an API key reached the executor";
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SearchOllamaWeb(cfg, reject_key_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::FetchOllamaWeb(cfg, reject_key_executor), hermit::CommandLineException);
    cfg.backend_connection.api_key.clear();
    const hermit::public_api::HttpExecutor invalid_fetch_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"title":"Ollama","content":"site","links":[1]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::FetchOllamaWeb(cfg, invalid_fetch_executor), std::exception);
    const hermit::public_api::HttpExecutor sparse_fetch_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"Readable body"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::FetchOllamaWeb(cfg, sparse_fetch_executor), std::exception);
    const hermit::public_api::HttpExecutor null_links_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"title":"Page","content":"Body","links":null})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::FetchOllamaWeb(cfg, null_links_executor), R"({"title":"Page","content":"Body","links":null})");
}

TEST(llm_backend_parameters, shows_ollama_model_with_verbose_option)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.model = "gemma4";
    cfg.http_headers = R"({"X-Proxy-Token":"ollama-model"})";
    cfg.ollama.model_info_target = "/proxy/ollama/show";
    cfg.ollama.model_info_options = R"({"verbose":true})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/proxy/ollama/show");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-model");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "gemma4");
        EXPECT_TRUE(body.at("verbose"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"capabilities":["completion"],"details":{"format":"gguf"},"model_info":{"general.architecture":"gemma4"},"template":"{{ .Prompt }}"})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::ShowModel(cfg, executor));

    cfg.ollama.model_info_options = R"({"all_manifests":true})";
    const std::string manifests_response{ R"({"license":"MIT","manifests":[{"runner":"cpu","details":{"family":"llama"},"model_info":{"general.architecture":"llama"}},{"runner":"gpu","licenses":["MIT"],"capabilities":["completion"]}]})" };
    const hermit::public_api::HttpExecutor manifests_executor{ [&manifests_response](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/proxy/ollama/show");
        EXPECT_EQ(body.at("model"), "gemma4");
        EXPECT_TRUE(body.at("all_manifests"));
        return hermit::public_api::HttpResponseData{ 200, manifests_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ShowModel(cfg, manifests_executor), manifests_response);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"capabilities":[1]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ShowModel(cfg, invalid_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor invalid_manifests_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"manifests":[{"runner":false}]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ShowModel(cfg, invalid_manifests_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor detailed_metadata_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"thinking":{"values":[false,"high"],"default":"high"},"messages":[{"role":"assistant","content":"hello"}],"tensors":[{"name":"weight","type":"F16","shape":[2,4]}],"manifests":[{"digest":"sha256:abc","runner":"cpu","format":"gguf","selected":true}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::ShowModel(cfg, detailed_metadata_executor));

    for (const std::string& invalid_metadata : {
        R"({"messages":[{"role":"assistant"}]})",
        R"({"tensors":[{"name":"weight","type":"F16","shape":[2,-1]}]})",
        R"({"manifests":[{"selected":"yes"}]})",
        R"({"thinking":{"values":["low","high"],"default":"medium"}})"
    })
    {
        const hermit::public_api::HttpExecutor invalid_metadata_executor{ [&invalid_metadata](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_metadata, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ShowModel(cfg, invalid_metadata_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, routes_ollama_model_lifecycle_actions_with_exact_methods_and_bodies)
{
    struct ActionCase
    {
        std::string action;
        std::string target;
        hermit::public_api::HttpMethod method;
        std::string body;
        std::string response;
    };
    const std::vector<ActionCase> actions
    {
        { "create", "/api/create", hermit::public_api::HttpMethod::kPost, R"({"model":"new-model","from":"base","files":{"model.gguf":"sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"stream":false})" },
        { "copy", "/api/copy", hermit::public_api::HttpMethod::kPost, R"({"source":"base","destination":"backup"})" },
        { "delete", "/api/delete", hermit::public_api::HttpMethod::kDelete, R"({"model":"old-model"})" },
        { "pull", "/api/pull", hermit::public_api::HttpMethod::kPost, R"({"model":"library/model","stream":false})" },
        { "push", "/api/push", hermit::public_api::HttpMethod::kPost, R"({"model":"account/model","stream":false})" }
    };
    for (const ActionCase& action : actions)
    {
        hermit::Config cfg;
        cfg.llm.model_action = action.action;
        cfg.llm.model_action_options = action.body;
        cfg.backend_connection.host = "ollama-host";
        cfg.backend_connection.port = "11434";
        cfg.backend_connection.api_key = "ollama-token";
        cfg.http_headers = R"({"X-Proxy-Token":"ollama-model"})";
        cfg.timeout_connect = 2;
        cfg.timeout_request = 7;
        const hermit::public_api::HttpExecutor executor{ [&action](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, action.method);
            EXPECT_EQ(request.target, action.target);
            EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-model");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(action.body));
            return hermit::public_api::HttpResponseData{ 200, "{\"status\":\"success\"}" };
        } };
        EXPECT_EQ(hermit::llm::ManageOllamaModel(cfg, executor), "{\"status\":\"success\"}") << action.action;
    }

    for (const std::string& action : { "pull", "push" })
    {
        hermit::Config cfg;
        cfg.llm.model_action = action;
        cfg.llm.model_action_options = R"({"model":"library/model","stream":false})";
        cfg.ollama.model_action_target = "/proxy/ollama/" + action;
        const hermit::public_api::HttpExecutor executor{ [&action](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.target, "/proxy/ollama/" + action);
            return hermit::public_api::HttpResponseData{ 200, R"({"status":"success"})" };
        } };
        EXPECT_EQ(hermit::llm::ManageOllamaModel(cfg, executor), R"({"status":"success"})") << action;
    }
}

TEST(llm_backend_parameters, validates_ollama_model_lifecycle_status_records)
{
    const std::vector<std::pair<std::string, std::string>> streaming_actions{
        { "create", R"({"model":"new-model"})" },
        { "pull", R"({"model":"library/model"})" },
        { "push", R"({"model":"account/model"})" }
    };
    const std::string progress_response{
        R"({"status":"pulling manifest"})" "\n"
        R"({"status":"downloading","digest":"sha256:abc","total":100,"completed":25})" "\n"
        R"({"status":"success"})" "\n"
    };
    for (const auto& [action, options] : streaming_actions)
    {
        hermit::Config cfg;
        cfg.llm.model_action = action;
        cfg.llm.model_action_options = options;
        const hermit::public_api::HttpExecutor executor{ [&progress_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, progress_response, "application/x-ndjson" };
        } };
        EXPECT_EQ(hermit::llm::ManageOllamaModel(cfg, executor), progress_response) << action;
    }

    hermit::Config delete_cfg;
    delete_cfg.llm.model_action = "delete";
    delete_cfg.llm.model_action_options = R"({"model":"old-model"})";
    const hermit::public_api::HttpExecutor delete_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, {}, "" };
    } };
    EXPECT_TRUE(hermit::llm::ManageOllamaModel(delete_cfg, delete_executor).empty());

    hermit::Config copy_cfg;
    copy_cfg.llm.model_action = "copy";
    copy_cfg.llm.model_action_options = R"({"source":"base","destination":"backup"})";
    const hermit::public_api::HttpExecutor copy_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "", "application/json", false };
    } };
    EXPECT_TRUE(hermit::llm::ManageOllamaModel(copy_cfg, copy_executor).empty());

    struct InvalidResponseCase
    {
        std::string action;
        std::string options;
        std::string response;
    };
    const std::vector<InvalidResponseCase> invalid_responses{
        { "create", R"({"model":"new-model"})", R"({"digest":"sha256:abc"})" },
        { "pull", R"({"model":"library/model"})", R"({"status":"downloading","total":-1})" },
        { "push", R"({"model":"account/model"})", R"({"status":"pushing manifest"})" },
        { "create", R"({"model":"new-model"})", R"({"status":"success"})" "\n" R"({"status":"writing manifest"})" },
        { "pull", R"({"model":"library/model"})", R"({"status":"downloading"})" "\n" R"({"status":"downloading","st\u0061tus":"success"})" },
        { "copy", R"({"source":"base","destination":"backup"})", R"({"status":"copied","st\u0061tus":"success"})" },
        { "copy", R"({"source":"base","destination":"backup"})", R"({"status":"copied"})" }
    };
    for (const InvalidResponseCase& invalid_response : invalid_responses)
    {
        hermit::Config cfg;
        cfg.llm.model_action = invalid_response.action;
        cfg.llm.model_action_options = invalid_response.options;
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response.response, "application/x-ndjson" };
        } };
        EXPECT_THROW(hermit::llm::ManageOllamaModel(cfg, invalid_executor), hermit::CommandLineException)
            << invalid_response.action << ": " << invalid_response.response;
    }
}

TEST(llm_backend_parameters, creates_ollama_openai_compatible_speech_audio)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.http_headers = R"({"X-Proxy-Token":"tts"})";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "ollama-token";
    cfg.llm.api_options = R"({"model":"tts-model","input":"Hello","voice":"af_heart","response_format":"pcm","speed":1,"stream_format":"audio"})";
    const std::string audio_data{ "\x01\x02\0\x03", 4 };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&audio_data](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.host, "ollama-host");
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.target, "/v1/audio/speech");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "tts");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "tts-model");
        EXPECT_EQ(body.at("voice"), "af_heart");
        EXPECT_EQ(body.at("speed"), 1);
        EXPECT_TRUE(handler(std::string_view{ audio_data.data(), 2U }));
        EXPECT_TRUE(handler(std::string_view{ audio_data.data() + 2U, audio_data.size() - 2U }));
        return hermit::public_api::HttpStreamResponseData{ 200, "audio/pcm;rate=24000" };
    } };
    const hermit::public_api::HttpResponseData response{ hermit::llm::CreateOllamaSpeech(cfg, {}, stream_executor) };
    EXPECT_EQ(response.body, audio_data);
    EXPECT_TRUE(response.is_binary);

    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "RIFFxxxxWAVEdata", "audio/wav", true };
    } };
    cfg.llm.api_options = R"({"input":"Hello"})";
    cfg.llm.model = "configured-tts-model";
    EXPECT_EQ(hermit::llm::CreateOllamaSpeech(cfg, executor, {}).body, "RIFFxxxxWAVEdata");

    cfg.llm.api_options = nlohmann::json{ { "model", "m" }, { "input", std::string(4097, 'x') } }.dump();
    EXPECT_THROW(hermit::llm::CreateOllamaSpeech(cfg, executor, {}), hermit::CommandLineException);

    for (const std::string& request_body : { R"({"input":"Hello"})", R"({"model":"m","input":"Hello","voice":{"id":"x"}})",
        R"({"model":"m","input":"Hello","speed":1.1})", R"({"model":"m","input":"Hello","response_format":"mp3"})",
        R"({"model":"m","input":"Hello","instructions":"Speak softly"})" })
    {
        cfg.llm.model.clear();
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::CreateOllamaSpeech(cfg, executor, stream_executor), hermit::CommandLineException) << request_body;
    }
}

TEST(llm_backend_parameters, builds_ollama_audio_transcription_and_translation_multipart)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.llm.model = "whisper-model";
    cfg.llm.audio_file = "speech.wav";
    cfg.backend_connection.api_key = "ollama-token";
    cfg.llm.api_options = R"({"language":"ja","response_format":"verbose_json","temperature":0.2})";
    const std::string audio_data{ "RIFF\0WAVE", 9 };
    const hermit::filesystem::FileReader reader{ [&audio_data](const std::filesystem::path&, std::ios_base::openmode)
    {
        return audio_data;
    } };
    const hermit::public_api::HttpExecutor transcription_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
        EXPECT_NE(request.body.find("name=\"language\"\r\n\r\nja\r\n"), std::string::npos);

        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized","segments":[]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::TranscribeOllamaAudio(cfg, transcription_executor, reader),
        R"({"text":"recognized","segments":[]})");
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "unsupported Ollama transcription options must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"unexpected"})", "application/json" };
    } };
    cfg.llm.api_options = R"({"timestamp_granularities":["word"]})";
    EXPECT_THROW(hermit::llm::TranscribeOllamaAudio(cfg, unused_executor, reader), std::invalid_argument);
    EXPECT_THROW(hermit::llm::TranslateOllamaAudio(cfg, unused_executor, reader), std::invalid_argument);
    for (const std::string response_format : { "srt", "vtt" })
    {
        cfg.llm.api_options = nlohmann::json{ { "response_format", response_format } }.dump();
        EXPECT_THROW(hermit::llm::TranscribeOllamaAudio(cfg, unused_executor, reader), std::invalid_argument);
        EXPECT_THROW(hermit::llm::TranslateOllamaAudio(cfg, unused_executor, reader), std::invalid_argument);
    }

    cfg.llm.api_options = R"({"to_language":"ja","language":"en","response_format":"text"})";
    const hermit::public_api::HttpExecutor translation_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/audio/translations");
        EXPECT_NE(request.body.find("name=\"to_language\"\r\n\r\nja\r\n"), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, "translated", "text/plain" };
    } };
    EXPECT_EQ(hermit::llm::TranslateOllamaAudio(cfg, translation_executor, reader), "translated");
    const hermit::public_api::HttpStreamExecutor unused_stream_executor{
        [](const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler&)
        {
            ADD_FAILURE() << "non-streaming translation must use the HTTP executor";
            return hermit::public_api::HttpStreamResponseData{};
        } };
    std::string non_streamed_translation;
    const hermit::public_api::HttpStreamHandler translation_handler{ [&non_streamed_translation](std::string_view chunk)
    {
        non_streamed_translation.append(chunk);
        return true;
    } };
    EXPECT_FALSE(hermit::llm::TranslateOllamaAudio(cfg, translation_executor,
        unused_stream_executor, reader, translation_handler));
    EXPECT_EQ(non_streamed_translation, "translated");

    cfg.llm.api_options = R"({"stream":true})";
    EXPECT_THROW(hermit::llm::TranscribeOllamaAudio(cfg, transcription_executor, reader), std::invalid_argument);

    cfg.llm.api_options = R"({"stream":true,"response_format":"json"})";
    std::string streamed;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        EXPECT_NE(request.body.find("name=\"stream\"\r\n\r\ntrue\r\n"), std::string::npos);
        EXPECT_TRUE(stream_handler("data: {\"type\":\"transcript.text.delta\",\"del"));
        EXPECT_TRUE(stream_handler("ta\":\"recognized\"}\r\n\r\n"));
        EXPECT_TRUE(stream_handler("data: {\"type\":\"transcript.text.done\",\"text\":"));
        EXPECT_TRUE(stream_handler("\"recognized\",\"usage\":{}}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&streamed](std::string_view chunk)
    {
        streamed.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::TranscribeOllamaAudio(cfg, transcription_executor, stream_executor, reader, handler));
    EXPECT_NE(streamed.find("transcript.text.delta"), std::string::npos);

    cfg.llm.api_options = R"({"stream":true,"to_language":"ja"})";
    streamed.clear();
    const hermit::public_api::HttpStreamExecutor translation_stream_executor{
        [](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_EQ(request.target, "/v1/audio/translations");
            EXPECT_NE(request.body.find("name=\"to_language\"\r\n\r\nja\r\n"), std::string::npos);
            EXPECT_NE(request.body.find("name=\"stream\"\r\n\r\ntrue\r\n"), std::string::npos);
            EXPECT_TRUE(stream_handler("data: {\"type\":\"transcript.text.delta\",\"delta\":\"traduit\"}\n\n"));
            EXPECT_TRUE(stream_handler("data: {\"type\":\"transcript.text.done\",\"text\":\"traduit\"}\n\n"));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
    EXPECT_TRUE(hermit::llm::TranslateOllamaAudio(cfg, transcription_executor,
        translation_stream_executor, reader, handler));
    EXPECT_NE(streamed.find("transcript.text.done"), std::string::npos);

    const hermit::public_api::HttpStreamExecutor incomplete_stream_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"type\":\"transcript.text.delta\",\"delta\":\"partial\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeOllamaAudio(cfg, transcription_executor, incomplete_stream_executor,
        reader, handler), hermit::CommandLineException);

    for (const std::string events : {
        std::string{ "data: {\"type\":\"transcript.text.done\",\"text\":\"x\"}\n\ndata: {\"type\":\"transcript.text.done\",\"text\":\"x\"}\n\n" },
        std::string{ "data: {\"type\":\"transcript.text.done\",\"text\":\"x\"}\n\ndata: {\"type\":\"transcript.text.delta\",\"delta\":\"y\"}\n\n" },
        std::string{ "data: [DONE]\n\ndata: {\"type\":\"transcript.text.done\",\"text\":\"x\"}\n\n" },
        std::string{ "data: {\"type\":\"transcript.text.done\",\"text\":\"x\"}\n\ndata: [DONE]\n\ndata: [DONE]\n\n" } })
    {
        const hermit::public_api::HttpStreamExecutor invalid{ [&events](const auto&, const auto& consume)
        {
            consume(events);
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        EXPECT_THROW(hermit::llm::TranscribeOllamaAudio(cfg, transcription_executor, invalid, reader, handler),
            hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, sends_ollama_openai_responses_tool_request)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.llm.backend_name = "ollama";
    cfg.llm.api_options = R"({"model":"qwen3:8b","input":"weather in Tokyo","tools":[{"type":"function","name":"get_weather","parameters":{"type":"object","properties":{"city":{"type":"string"}}}}],"truncation":"disabled","stream":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "ollama-host");
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_FALSE(request.options.authorization.has_value());
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("tools").at(0).at("name"), "get_weather");
        EXPECT_EQ(sent.at("truncation"), "disabled");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"resp-ollama-1","object":"response","status":"completed","output":[{"type":"function_call","name":"get_weather","arguments":"{\"city\":\"Tokyo\"}"}]})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateOllamaResponse(cfg, executor).find("function_call"), std::string::npos);
}

TEST(llm_backend_parameters, compacts_ollama_openai_responses_and_validates_compaction_item)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.api_key = "ollama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"compact"})";
    cfg.llm.api_options = R"({"model":"qwen3:8b","input":[{"type":"message","role":"user","content":"hello"}],"tools":[]})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 9;
    const std::string response_body{
        R"({"id":"resp_compact_1","object":"response.compaction","created_at":1730000000,"output":[{"type":"compaction","encrypted_content":"{\"type\":\"ollama_compaction\",\"version\":1,\"summary\":\"hello\"}"}],"usage":{"input_tokens":12,"output_tokens":4,"total_tokens":16}})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "ollama-host");
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses/compact");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "compact");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        const nlohmann::json request_body = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_body.at("model"), "qwen3:8b");
        EXPECT_EQ(request_body.at("input").at(0).at("role"), "user");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CompactOllamaResponse(cfg, executor), response_body);

    const std::vector<std::string> invalid_responses{
        R"({"id":"resp","object":"response.compaction","created_at":1,"output":[],"usage":null})",
        R"({"id":"resp","object":"response.compaction","created_at":1,"output":[{"type":"message","encrypted_content":"x"}],"usage":null})",
        R"({"id":"resp","object":"response.compaction","created_at":1,"output":[{"type":"compaction","encrypted_content":""}],"usage":null})",
        R"({"id":"resp","object":"response.compaction","created_at":1,"output":[{"type":"compaction","encrypted_content":"x"}],"usage":{"input_tokens":2,"output_tokens":3,"total_tokens":4}})",
        R"({"id":"resp","object":"response","created_at":1,"output":[{"type":"compaction","encrypted_content":"{\"type\":\"ollama_compaction\",\"version\":1,\"summary\":\"hello\"}"}],"usage":{"input_tokens":1,"output_tokens":1,"total_tokens":2}})"
    };
    for (const std::string& invalid_response : invalid_responses)
    {
        SCOPED_TRACE(invalid_response);
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CompactOllamaResponse(cfg, invalid_executor), hermit::CommandLineException);
    }

    cfg.llm.api_options = R"({"model":"qwen3:8b","input":"hello","stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming compaction request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CompactOllamaResponse(cfg, unused_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_ollama_openai_responses_stateful_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.api_options = R"({"model":"qwen3","input":"continue","previous_response_id":"resp-old"})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Ollama Responses stateful input must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"resp-1","output":[]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateOllamaResponse(cfg, unused_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_ollama_tool_call_chat_and_preserves_assistant_message)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "test-key";
    cfg.http_headers = R"({"X-Proxy-Token":"ollama-native-chat"})";
    cfg.llm.api_options = R"({"model":"qwen3","messages":[{"role":"user","content":"weather in Tokyo"}],"tools":[{"type":"function","function":{"name":"get_weather","parameters":{"type":"object","properties":{"city":{"type":"string"}},"required":["city"]}}}],"stream":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "ollama-host");
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/chat");
        EXPECT_EQ(request.options.authorization.value_or(""), "Bearer test-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-native-chat");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("tools").at(0).at("function").at("name"), "get_weather");
        EXPECT_FALSE(sent.at("stream").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"qwen3","created_at":"2026-01-01T00:00:00Z","message":{"role":"assistant","content":"","tool_calls":[{"function":{"name":"get_weather","arguments":{"city":"Tokyo"}}}]},"done":true})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateOllamaChat(cfg, executor));
    EXPECT_EQ(response.at("message").at("tool_calls").at(0).at("function").at("arguments").at("city"), "Tokyo");
}

TEST(llm_backend_parameters, sends_ollama_generate_json_and_preserves_native_fields)
{
    hermit::Config cfg;
    cfg.backend_connection.api_key = "test-key";
    cfg.http_headers = R"({"X-Proxy-Token":"ollama-native-generate"})";
    cfg.llm.api_options = R"({"model":"qwen3","prompt":"hello","system":"be concise","raw":true,"stream":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/generate");
        EXPECT_EQ(request.options.authorization.value_or(""), "Bearer test-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-native-generate");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("system"), "be concise");
        EXPECT_TRUE(sent.at("raw").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"qwen3","created_at":"2026-01-01T00:00:00Z","response":"hello","done":true,"prompt_eval_count":1})",
            "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::CreateOllamaGenerate(cfg, executor)).at("response"), "hello");
}

TEST(llm_backend_parameters, streams_ollama_generate_ndjson_and_preserves_records)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"ollama-native-generate-stream"})";
    cfg.llm.api_options = R"({"model":"qwen3","prompt":"hello"})";
    const std::string first{ R"({"model":"qwen3","created_at":"2026-01-01T00:00:00Z","response":"hel","done":false})" "\n" };
    const std::string last{ R"({"model":"qwen3","created_at":"2026-01-01T00:00:00Z","response":"lo","done":true,"done_reason":"stop","eval_count":1})" "\n" };
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "non-stream executor must not be used";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& validator)
    {
        EXPECT_EQ(request.target, "/api/generate");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-native-generate-stream");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        EXPECT_TRUE(validator(std::string_view{ first }.substr(0, 29)));
        EXPECT_TRUE(validator(std::string_view{ first }.substr(29)));
        EXPECT_TRUE(validator(last));
        return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&](std::string_view bytes)
    {
        received.append(bytes);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateOllamaGenerate(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_EQ(received, first + last);
}

TEST(llm_backend_parameters, rejects_invalid_ollama_generate_request_and_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Ollama generate request must fail before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::string options : { "[]", R"({"prompt":"missing model"})", R"({"model":"m","prompt":3})",
        R"({"model":"m","stream":"yes"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateOllamaGenerate(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","prompt":"hello","stream":false})";
    for (const std::string response_body : { R"({"model":"m","created_at":"now","response":"x","done":false})",
        R"({"model":"m","created_at":"now","done":true})",
        R"({"model":"m","created_at":"now","response":"x","done":true,"eval_count":-1})" })
    {
        const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateOllamaGenerate(cfg, executor), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, ollama_native_metrics_respect_signed_64_bit_range)
{
    hermit::Config cfg;
    const std::string chat_request{ R"({"model":"m","messages":[{"role":"user","content":"hello"}]})" };
    const std::string generate_request{ R"({"model":"m","prompt":"hello"})" };
    for (const char* field : { "total_duration", "load_duration", "prompt_eval_duration", "eval_duration",
        "prompt_eval_count", "prompt_eval_cached_count", "eval_count" })
    {
        for (const auto& [value, valid] : std::vector<std::pair<std::string, bool>>{
            { "0", true }, { "9223372036854775807", true }, { "9223372036854775808", false },
            { "18446744073709551615", false }, { "-1", false }, { "1.5", false } })
        {
            SCOPED_TRACE(std::string{ field } + ":" + value);
            auto response = nlohmann::json::parse(
                R"({"model":"m","created_at":"now","message":{"role":"assistant","content":"x"},"response":"x","done":true})");
            response[field] = nlohmann::json::parse(value);
            const hermit::public_api::HttpExecutor executor{ [&response](const auto&)
            {
                return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
            } };
            cfg.llm.api_options = chat_request;
            if (valid) EXPECT_FALSE(hermit::llm::CreateOllamaChat(cfg, executor).empty());
            else EXPECT_THROW(hermit::llm::CreateOllamaChat(cfg, executor), hermit::CommandLineException);
            cfg.llm.api_options = generate_request;
            if (valid) EXPECT_FALSE(hermit::llm::CreateOllamaGenerate(cfg, executor).empty());
            else EXPECT_THROW(hermit::llm::CreateOllamaGenerate(cfg, executor), hermit::CommandLineException);
        }
    }
}

TEST(llm_backend_parameters, streams_ollama_chat_ndjson_and_preserves_complete_records)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"ollama-native-chat-stream"})";
    cfg.backend_connection.api_key = "test-key";
    cfg.llm.api_options = R"({"model":"qwen3","messages":[{"role":"user","content":"hello"}],"stream":true})";
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "non-stream executor must not be used";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const std::string first{ R"({"model":"qwen3","created_at":"2026-01-01T00:00:00Z","message":{"role":"assistant","content":"Hi"},"done":false})" "\n" };
    const std::string last{ R"({"model":"qwen3","created_at":"2026-01-01T00:00:00Z","message":{"role":"assistant","content":""},"done":true,"done_reason":"stop","total_duration":10,"prompt_eval_count":1,"eval_count":1})" "\n" };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/api/chat");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-native-chat-stream");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization.value_or(""), "Bearer test-key");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_TRUE(sent.at("stream").get<bool>());
        EXPECT_TRUE(handler(std::string_view{ first }.substr(0, 37)));
        EXPECT_TRUE(handler(std::string_view{ first }.substr(37)));
        EXPECT_TRUE(handler(last));
        return hermit::public_api::HttpStreamResponseData{ 200, "Application/X-NDJSON; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    EXPECT_TRUE(hermit::llm::CreateOllamaChat(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_EQ(received, first + last);
}

TEST(llm_backend_parameters, ollama_generate_stream_cancellation_and_pending_limit)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","prompt":"hello","stream":true})";
    const hermit::public_api::HttpStreamExecutor cancelled{ [](const auto&, const auto& handler)
    {
        EXPECT_FALSE(handler("{\"model\":\"m\",\"created_at\":\"now\",\"response\":\"x\",\"done\":false}\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson", true };
    } };
    EXPECT_TRUE(hermit::llm::CreateOllamaGenerate(cfg, {}, cancelled, [](auto) { return false; }).empty());
    const hermit::public_api::HttpStreamExecutor oversized{ [](const auto&, const auto& handler)
    {
        const std::string bytes(16 * 1024 * 1024 + 1, 'x');
        handler(bytes);
        return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
    } };
    EXPECT_THROW(hermit::llm::CreateOllamaGenerate(cfg, {}, oversized, [](auto) { return true; }), std::length_error);
}

TEST(llm_backend_parameters, rejects_invalid_ollama_chat_stream_contracts)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"qwen3","messages":[{"role":"user","content":"hello"}],"stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "non-stream executor must not be used";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::pair<std::string, std::string> response : {
        std::pair{ std::string{ "application/x-ndjson" }, std::string{ "{}\n" } },
        std::pair{ std::string{ "application/json" }, std::string{
            R"({"model":"m","created_at":"now","message":{"role":"assistant","content":"x"},"done":true})" "\n" } },
        std::pair{ std::string{ "application/x-ndjson" }, std::string{
            R"({"model":"m","created_at":"now","message":{"role":"user","content":"x"},"done":true})" "\n" } },
        std::pair{ std::string{ "application/x-ndjson" }, std::string{
            R"({"model":"m","created_at":"now","message":{"role":"assistant","content":"x"},"done":false})" "\n" } },
        std::pair{ std::string{ "application/x-ndjson" }, std::string{
            R"({"model":"m","created_at":"now","message":{"role":"assistant","content":"x"},"done":true})" "\n{}\n" } } })
    {
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&response](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            EXPECT_TRUE(handler(response.second));
            return hermit::public_api::HttpStreamResponseData{ 200, response.first };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
        EXPECT_THROW(hermit::llm::CreateOllamaChat(cfg, unused_executor, stream_executor, handler),
            hermit::CommandLineException);
        try
        {
            hermit::llm::CreateOllamaChat(cfg, unused_executor, stream_executor, handler);
            FAIL() << "Invalid stream was accepted";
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
}

TEST(llm_backend_parameters, rejects_invalid_ollama_tool_call_chat_contracts)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Ollama chat request must fail before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::string options : { "[]", R"({"model":"m","messages":[]})",
        R"({"model":"m","messages":[{"role":"user"}],"stream":true})",
        R"({"model":"m","messages":[{"role":"assistant","tool_calls":[{"function":{"name":"f","arguments":[]}}]}]})",
        R"({"model":"m","messages":[{"role":"user","content":"x"}],"tools":[{"type":2}]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateOllamaChat(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"message":{"role":"user","content":"oops"}})" };
    } };
    EXPECT_THROW(hermit::llm::CreateOllamaChat(cfg, invalid_response_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_ollama_responses_sse_chunks)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.api_options = R"({"model":"qwen3","input":"hello","truncation":"disabled","stream":true})";
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Responses streaming must use the stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/v1/responses");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_TRUE(sent.at("stream").get<bool>());
        EXPECT_EQ(sent.at("truncation"), "disabled");
        EXPECT_TRUE(handler("event: response.created\ndata: {\"type\":\"response.created\"}\n\n"));
        EXPECT_TRUE(handler("event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateOllamaResponse(cfg, unused_executor, stream_executor, writer).empty());
    EXPECT_NE(received.find("response.completed"), std::string::npos);
}

TEST(llm_backend_parameters, sends_ollama_anthropic_messages_with_version_and_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "ollama-token";
    cfg.http_headers = R"({"x-trace":"messages-1","Anthropic-Version":"2025-01-01"})";
    cfg.llm.api_options = R"({"model":"gemma4:31b","max_tokens":64,"messages":[{"role":"user","content":"hello"}],"stream":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "ollama-host");
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        EXPECT_EQ(request.headers.at("x-trace"), "messages-1");
        EXPECT_EQ(request.headers.at("Anthropic-Version"), "2025-01-01");
        EXPECT_EQ(request.headers.count("anthropic-version"), 0);
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "gemma4:31b");
        EXPECT_EQ(sent.at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_ollama","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"gemma4:31b","stop_reason":"end_turn","usage":{"input_tokens":3,"output_tokens":1}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, executor).find("msg_ollama"), std::string::npos);

    cfg.http_headers.clear();
    cfg.llm.api_options = R"({"model":"gemma4:31b","max_tokens":64,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor default_version_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.headers.at("anthropic-version"), "2023-06-01");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_ollama","type":"message","role":"assistant","content":[],"model":"gemma4:31b","stop_reason":"end_turn","usage":{"input_tokens":3,"output_tokens":1}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, default_version_executor).find("msg_ollama"), std::string::npos);
    const hermit::public_api::HttpExecutor stop_sequence_executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_ollama","type":"message","role":"assistant","content":[],"model":"m","stop_reason":"stop_sequence","usage":{"input_tokens":3,"output_tokens":1}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, stop_sequence_executor).find("stop_sequence"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_unsupported_ollama_anthropic_messages_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.api_options = R"({"model":"m","max_tokens":16,"messages":[{"role":"user","content":"hello"}],"tool_choice":{"type":"auto"}})";
    bool executor_called{};
    const hermit::public_api::HttpExecutor executor{ [&executor_called](const hermit::public_api::HttpRequestData&)
    {
        executor_called = true;
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"model":"m","max_tokens":16,"messages":[{"role":"user","content":[{"type":"text","text":"hello","cache_control":{"type":"ephemeral"}}]}]})";
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"model":"m","max_tokens":16,"messages":[{"role":"user","content":"hello"}],"tools":[{"name":"lookup","description":"lookup","input_schema":{"type":"object"},"cache_control":{"type":"ephemeral"}}]})";
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException);
    EXPECT_FALSE(executor_called);
}

TEST(llm_backend_parameters, streams_ollama_anthropic_messages_with_version_and_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.api_key = "ollama-token";
    cfg.llm.api_options = R"({"model":"gemma4:31b","max_tokens":32,"messages":[{"role":"user","content":"hello"}],"stream":true})";
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
        EXPECT_EQ(request.headers.at("anthropic-version"), "2023-06-01");
        const std::string chunk{
            "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"model\":\"m\",\"content\":[],\"usage\":{\"input_tokens\":1,\"output_tokens\":0}}}\n\n"
            "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"hello\"}}\n\n"
            "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":0}\n\n"
            "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"},\"usage\":{\"input_tokens\":1,\"output_tokens\":1}}\n\n"
            "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n" };
        EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_NE(received.find("message_start"), std::string::npos);
}

TEST(llm_backend_parameters, sends_ollama_systemone_request_and_validates_typed_answers)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "ollama-key";
    cfg.http_headers = R"({"X-Proxy-Token":"ollama-systemone"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    cfg.llm.api_options = R"({"model":"nimble","state":{"ticket":"charged twice"},"questions":{"team":{"type":"choice","instructions":"Which team?","criteria":{"billing":"payments","shipping":"deliveries"}},"urgent":{"type":"noul","instructions":"Urgent?","criteria":{"true":"account locked","false":"normal request"}},"tone":{"type":"score","instructions":"How upset?","criteria":["calm","annoyed"]}},"images":["YWJj"],"keep_alive":"5m"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "ollama-host");
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.target, "/v1/systemone");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-key");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "ollama-systemone");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("images").at(0), "YWJj");
        EXPECT_EQ(sent.at("keep_alive"), "5m");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"nimble","answers":{"team":{"type":"choice","choice":"billing","probabilities":{"billing":0.97,"shipping":0.03},"confidence":0.90},"urgent":{"type":"noul","noul":0.02},"tone":{"type":"score","score":0.6}},"usage":{"input_tokens":24,"output_tokens":3}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateOllamaSystemOne(cfg, executor).find("urgent"), std::string::npos);

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Ollama System One request must fail before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::string options : { R"({"model":"m","questions":{"q":{"type":"noul"}}})",
        R"({"model":"m","state":"","questions":{"q":{"type":"noul"}}})",
        R"({"model":"m","state":"x","questions":[]})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"choice","criteria":{"one":"single"}}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"noul","criteria":{"maybe":"bad"}}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"noul"}},"stream":false})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateOllamaSystemOne(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","state":"x","questions":{"q":{"type":"noul"}}})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"other","answers":{"q":{"type":"noul","noul":0.5}},"usage":{"input_tokens":1,"output_tokens":1}})" };
    } };
    EXPECT_THROW(hermit::llm::CreateOllamaSystemOne(cfg, invalid_response_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor large_usage_executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"m","answers":{"q":{"type":"noul","noul":0.5}},"usage":{"input_tokens":18446744073709551615,"output_tokens":1}})" };
    } };
    cfg.llm.api_options = R"({"model":"m","state":"x","questions":{"q":{"type":"noul"}}})";
    EXPECT_NO_THROW(hermit::llm::CreateOllamaSystemOne(cfg, large_usage_executor));
    const hermit::public_api::HttpExecutor duplicate_answer{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"m","answers":{"q":{},"q":{"type":"noul","noul":0.5}},"usage":{"input_tokens":1,"output_tokens":1}})" };
    } };
    EXPECT_THROW(hermit::llm::CreateOllamaSystemOne(cfg, duplicate_answer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, checks_ollama_root_health_response)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"health"})";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/");
        EXPECT_EQ(request.host, "ollama-host");
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        return hermit::public_api::HttpResponseData{ 200, "Ollama is running" };
    } };
    EXPECT_EQ(hermit::llm::CheckOllamaHealth(cfg, executor), "Ollama is running");

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "unexpected response" };
    } };
    EXPECT_THROW(hermit::llm::CheckOllamaHealth(cfg, invalid_executor), hermit::CommandLineException);

    cfg.llm.api_method = "HEAD";
    const hermit::public_api::HttpExecutor head_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kHead);
        EXPECT_EQ(request.target, "/");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::CheckOllamaHealth(cfg, head_executor).empty());

    const hermit::public_api::HttpExecutor invalid_head_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kHead);
        return hermit::public_api::HttpResponseData{ 200, "unexpected response" };
    } };
    EXPECT_THROW(hermit::llm::CheckOllamaHealth(cfg, invalid_head_executor), hermit::CommandLineException);

    cfg.llm.api_method = "POST";
    EXPECT_THROW(hermit::llm::CheckOllamaHealth(cfg, head_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, forwards_ollama_blob_exists_and_binary_upload_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "ollama-token";
    cfg.llm.api_path = "/api/blobs/sha256:0123456789abcdef";
    const hermit::public_api::HttpExecutor head_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kHead);
        EXPECT_EQ(request.target, "/api/blobs/sha256:0123456789abcdef");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    cfg.llm.api_method = "HEAD";
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, head_executor).status_code, 200);

    cfg.llm.api_method = "POST";
    cfg.llm.api_body_file = "model.gguf";
    cfg.llm.api_content_type = "application/octet-stream";
    const std::string blob_body{ "GGUF\0data", 9 };
    const hermit::filesystem::FileReader reader{ [&blob_body](const std::filesystem::path&, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios_base::binary);
        return blob_body;
    } };
    const hermit::public_api::HttpExecutor upload_executor{ [&blob_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/blobs/sha256:0123456789abcdef");
        EXPECT_EQ(request.content_type, "application/octet-stream");
        EXPECT_EQ(request.body, blob_body);
        EXPECT_EQ(request.body.size(), 9u);
        return hermit::public_api::HttpResponseData{ 201, "" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, upload_executor, reader).status_code, 201);
}

TEST(llm_backend_parameters, forwards_ollama_status_account_experimental_legacy_and_codex_proxy_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    const hermit::public_api::HttpExecutor executor{ [&cfg](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "ollama-host");
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.target, cfg.llm.api_path);
        if (cfg.llm.api_method == "GET") EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        else if (cfg.llm.api_method == "HEAD") EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kHead);
        else if (cfg.llm.api_method == "POST") EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        else if (cfg.llm.api_method == "DELETE") EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        if (cfg.llm.api_options.empty()) EXPECT_TRUE(request.body.empty());
        else EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(cfg.llm.api_options));
        if (request.method == hermit::public_api::HttpMethod::kHead)
            return hermit::public_api::HttpResponseData{ 200, "", "application/json" };
        return hermit::public_api::HttpResponseData{ 200, R"({"ok":true})", "application/json" };
    } };
    const auto check_route = [&cfg, &executor](std::string_view method, std::string_view path, std::string_view body)
    {
        cfg.llm.api_method = method;
        cfg.llm.api_path = path;
        cfg.llm.api_options = body;
        cfg.llm.api_body_file.clear();
        cfg.llm.api_content_type.clear();
        cfg.http_headers.clear();
        EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, executor).status_code, 200) << path;
    };

    check_route("GET", "/", "");
    check_route("HEAD", "/", "");
    check_route("HEAD", "/api/version", "");
    check_route("GET", "/api/status", "");
    check_route("HEAD", "/api/tags", "");
    check_route("GET", "/api/balance", "");
    check_route("GET", "/api/usage", "");
    check_route("POST", "/api/me", "{}");
    check_route("POST", "/api/signout", "");
    check_route("DELETE", "/api/user/keys/encoded-key", "");
    check_route("GET", "/api/experimental/model-recommendations", "");
    check_route("POST", "/api/experimental/web_search", R"({"query":"latest release"})");
    check_route("POST", "/api/experimental/web_fetch", R"({"url":"https://ollama.com"})");
    check_route("POST", "/api/embeddings", R"({"model":"test-model","prompt":"hello"})");
    check_route("POST", "/api/codex/v1/responses", R"({"model":"qwen3:8b","input":"hello"})");
    check_route("GET", "/debug/pprof/", "");
    check_route("GET", "/debug/pprof/symbol?0x1234", "");
    check_route("GET", "/debug/pprof/goroutine?debug=1", "");
    check_route("GET", "/debug/pprof/profile?seconds=1", "");
    check_route("GET", "/debug/pprof/trace?seconds=1", "");
}

TEST(llm_backend_parameters, preserves_binary_ollama_pprof_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/debug/pprof/heap";
    const std::string profile{ "profile\0bytes", 13 };
    const hermit::public_api::HttpExecutor executor{ [&profile](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/debug/pprof/heap");
        return hermit::public_api::HttpResponseData{ 200, profile, "application/octet-stream", true };
    } };
    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_TRUE(response.is_binary);
    EXPECT_EQ(response.body, profile);
}

TEST(llm_backend_parameters, validates_koboldcpp_ollama_model_list_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.models_target = "/api/tags";
    const std::string valid_body{ R"({"models":[{"name":"loaded-model.gguf"}]})" };
    const hermit::public_api::HttpExecutor valid_executor{ [&valid_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/tags");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, valid_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, valid_executor), valid_body);

    for (const std::string invalid_body : { "[]", R"({})", R"({"models":[null]})", R"({"models":[[]]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/api/tags");
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException) << invalid_body;
    }
}

TEST(llm_backend_parameters, omits_authentication_from_public_koboldcpp_ollama_model_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.model = "example";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";

    cfg.ollama.running_models_target = "/api/ps";
    const hermit::public_api::HttpExecutor running_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/ps");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"models":[]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListRunningModels(cfg, running_executor), R"({"models":[]})");

    cfg.ollama.model_info_target = "/api/show";
    const hermit::public_api::HttpExecutor show_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/show");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ShowModel(cfg, show_executor), "{}");

    const hermit::public_api::HttpExecutor version_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/version");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"version":"0.7.0"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaVersion(cfg, version_executor), R"({"version":"0.7.0"})");
}

TEST(llm_backend_parameters, lists_and_gets_ollama_openai_compatible_models)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "ollama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"model-detail"})";
    const std::string list_body{ R"({"object":"list","data":[{"id":"publisher/model","object":"model","created":1730000000,"owned_by":"library"}]})" };
    const hermit::public_api::HttpExecutor list_executor{ [&list_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
        return hermit::public_api::HttpResponseData{ 200, list_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListOpenaiModels(cfg, list_executor), list_body);

    const hermit::public_api::HttpExecutor invalid_list_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"id":"publisher/model","object":"model","owned_by":"library"}]})" };
    } };
    EXPECT_THROW(hermit::llm::ListOpenaiModels(cfg, invalid_list_executor), hermit::CommandLineException);

    cfg.llm.model = "publisher/model";
    const std::string detail_body{ R"({"id":"publisher/model","object":"model","created":1730000000,"owned_by":"library"})" };
    const hermit::public_api::HttpExecutor detail_executor{ [&detail_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models/publisher%2Fmodel");
        EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "model-detail");
        return hermit::public_api::HttpResponseData{ 200, detail_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOpenaiModel(cfg, detail_executor), detail_body);

    const hermit::public_api::HttpExecutor invalid_detail_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"other","object":"model","created":0,"owned_by":"library"})" };
    } };
    EXPECT_THROW(hermit::llm::GetOpenaiModel(cfg, invalid_detail_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, merges_typed_ollama_openai_generation_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.llm.chat_completions_target = "/v1/chat/completions";
    cfg.llm.api_options = R"({"response_format":{"type":"json_object"},"reasoning_effort":"high"})";
    cfg.tg.openai_compatible = true;
    cfg.tg.common.model = "llama3.2";
    cfg.tg.common.max_tokens = 64;
    cfg.tg.common.explicitly_set_fields = { "max_tokens" };
    const nlohmann::json messages = nlohmann::json::array({ { { "role", "user" }, { "content", "return JSON" } } });
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "llama3.2");
        EXPECT_EQ(body.at("max_tokens"), 64);
        EXPECT_EQ(body.at("response_format").at("type"), "json_object");
        EXPECT_EQ(body.at("reasoning_effort"), "high");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"choices":[{"message":{"content":"{\"ok\":true}"}}]})", "application/json" };
    } };

    EXPECT_EQ(hermit::llm::SendChatCompletionsRequest(cfg, cfg.tg, messages, executor), "{\"ok\":true}");
}

TEST(llm_backend_parameters, validates_ollama_openai_completion_and_chat_sse_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "ollama-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    struct StreamCase
    {
        std::string path;
        std::string request_body;
        std::vector<std::string> chunks;
    };
    const std::vector<StreamCase> routes{
        { "/v1/completions", R"({"model":"m","prompt":"hello","stream":true,"stream_options":{"include_usage":true}})",
            { "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"text\":\"!\",\"finish_reason\":\"stop\"}]}\n\n",
                "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":2,\"total_tokens\":4}}\n\ndata: [DONE]\n\n" } },
        { "/v1/chat/completions", R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":true,"stream_options":{"include_usage":true}})",
            { "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"world\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n",
                "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1,\"total_tokens\":3}}\n\ndata: [DONE]\n\n" } }
    };
    for (const StreamCase& route : routes)
    {
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        std::string received;
        const hermit::public_api::HttpStreamExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            for (const std::string& chunk : route.chunks) EXPECT_TRUE(stream_handler(chunk));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
        std::string expected;
        for (const std::string& chunk : route.chunks) expected += chunk;
        EXPECT_EQ(response.content_type, "text/event-stream; charset=utf-8");
        EXPECT_EQ(received, expected);
    }

    cfg.llm.api_path = "/v1/chat/completions";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":false,"stream_options":{"include_usage":true}})";
    bool executor_called{};
    const hermit::public_api::HttpStreamExecutor invalid_request_executor{ [&executor_called](
        const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler&)
    {
        executor_called = true;
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler unused_handler{ [](std::string_view) { return true; } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_request_executor, unused_handler), hermit::CommandLineException);
    EXPECT_FALSE(executor_called);

    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":true,"stream_options":{"include_usage":true}})";
    const hermit::public_api::HttpStreamExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n"));
        EXPECT_TRUE(stream_handler("data: [DONE]\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_response_executor, unused_handler), hermit::CommandLineException);
}

TEST(llm_backend_parameters, forwards_koboldcpp_anthropic_and_ollama_compatibility_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "11434";
    cfg.backend_connection.api_key = "server-password";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 12;

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/messages";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"model":"koboldcpp/model","max_tokens":32,"messages":[{"role":"user","content":"hello"}],"stream":true})";
    cfg.http_headers = R"({"anthropic-version":"2023-06-01"})";
    const hermit::public_api::HttpExecutor anthropic_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        EXPECT_EQ(request.headers.at("anthropic-version"), "2023-06-01");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200, R"(event: message
data: {"type":"message_start"}

)", "text/event-stream" };
    } };
    const hermit::public_api::HttpResponseData anthropic_response{ hermit::llm::MakeApiRequest(cfg, anthropic_executor) };
    EXPECT_EQ(anthropic_response.content_type, "text/event-stream");
    EXPECT_NE(anthropic_response.body.find("message_start"), std::string::npos);

    const std::vector<std::pair<std::string, std::string>> ollama_routes{
        { "/api/generate", R"({"model":"llama3.2","prompt":"hello","stream":false})" },
        { "/api/chat", R"({"model":"llama3.2","messages":[{"role":"user","content":"hello"}],"stream":false})" },
        { "/api/embed", R"({"model":"embeddinggemma","input":["hello","world"]})" },
        { "/api/show", R"({"model":"llama3.2"})" }
    };
    for (const auto& [path, expected_body] : ollama_routes)
    {
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = path;
        cfg.llm.api_options = expected_body;
        cfg.http_headers.clear();
        const bool protected_route{ path != "/api/show" };
        cfg.backend_connection.api_key = protected_route ? "server-password" : "";
        const hermit::public_api::HttpExecutor executor{ [&path, &expected_body, protected_route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(expected_body));
            EXPECT_EQ(request.options.authorization.has_value(), protected_route);
            if (protected_route) EXPECT_EQ(request.options.authorization, "Bearer server-password");
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };
        EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, executor).status_code, 200) << path;
    }

    cfg.llm.api_options.clear();
    cfg.backend_connection.api_key.clear();
    for (const std::string path : { "/api/tags", "/api/ps", "/api/version" })
    {
        cfg.llm.api_method = "GET";
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor executor{ [&path](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, path);
            EXPECT_FALSE(request.options.authorization.has_value());
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << path;
        EXPECT_EQ(response.content_type, "application/json") << path;
        EXPECT_EQ(response.body, "{}") << path;
    }

    cfg.backend_connection.api_key = "server-password";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/generate";
    cfg.llm.api_options = R"({"model":"llama3.2","prompt":"hello"})";
    const std::vector<std::string> ollama_chunks{
        R"({"model":"llama3.2","response":"Hello","done":false})" "\n",
        R"({"model":"llama3.2","response":"!","done":true,"done_reason":"stop"})" "\n"
    };
    std::string received_stream;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&ollama_chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/generate");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json({ { "model", "llama3.2" }, { "prompt", "hello" } }));
        EXPECT_FALSE(nlohmann::json::parse(request.body).contains("stream"));
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        for (const std::string& chunk : ollama_chunks) EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
    } };
    const hermit::public_api::HttpStreamHandler stream_handler{ [&received_stream](std::string_view chunk)
    {
        received_stream.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamResponseData stream_response{
        hermit::llm::StreamApiRequest(cfg, stream_executor, stream_handler)
    };
    EXPECT_EQ(stream_response.status_code, 200);
    EXPECT_EQ(stream_response.content_type, "application/x-ndjson");
    EXPECT_EQ(received_stream, ollama_chunks[0] + ollama_chunks[1]);
}

TEST(llm_backend_parameters, streams_ollama_native_tool_calls_and_preserves_tool_history)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "ollama-host";
    cfg.backend_connection.port = "11434";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/chat";
    const nlohmann::json request_body{
        { "model", "llama3.2" },
        { "messages", nlohmann::json::array({
            {{"role", "user"}, {"content", "weather in Tokyo"}},
            {{"role", "assistant"}, {"content", ""}, {"tool_calls", nlohmann::json::array({
                {{"function", {{"name", "get_weather"}, {"arguments", {{"city", "Tokyo"}}}}}}
            })}},
            {{"role", "tool"}, {"content", "Sunny"}, {"tool_name", "get_weather"}}
        }) },
        { "tools", nlohmann::json::array({
            {{"type", "function"}, {"function", {{"name", "get_weather"}, {"description", "Get weather"}, {"parameters", {{"type", "object"}, {"properties", {{"city", {{"type", "string"}}}}}, {"required", nlohmann::json::array({ "city" })}}}}}}
        }) },
        { "stream", true }
    };
    cfg.llm.api_options = request_body.dump();
    const std::vector<std::string> chunks{
        R"({"model":"llama3.2","created_at":"2025-07-07T20:22:19.184789Z","message":{"role":"assistant","content":"","tool_calls":[{"function":{"name":"get_weather","arguments":{"city":"Tokyo"}}}]},"done":false})" "\n",
        R"({"model":"llama3.2","created_at":"2025-07-07T20:22:19.19314Z","message":{"role":"assistant","content":""},"done_reason":"stop","done":true})" "\n"
    };
    std::string expected_stream;
    for (const std::string& chunk : chunks) expected_stream += chunk;
    std::string received;
    const hermit::public_api::HttpStreamExecutor executor{ [&request_body, &chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/chat");
        EXPECT_EQ(nlohmann::json::parse(request.body), request_body);
        for (const std::string& chunk : chunks) EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
    EXPECT_EQ(response.content_type, "application/x-ndjson");
    EXPECT_EQ(received, expected_stream);
}

TEST(llm_backend_parameters, creates_ollama_embeddings_without_openai_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.port = "11434";
    cfg.llm.model = "embeddinggemma";
    cfg.llm.prompt = "text to embed";
    cfg.llm.embedding_target = "/api/embed";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.target, "/api/embed");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), "text to embed");
        EXPECT_EQ(body.at("model"), "embeddinggemma");
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"embeddinggemma","embeddings":[[0.2]],"total_duration":1,"load_duration":1,"prompt_eval_count":1})",
            "application/json" };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor),
        R"({"model":"embeddinggemma","embeddings":[[0.2]],"total_duration":1,"load_duration":1,"prompt_eval_count":1})");

    const std::string large_metrics{ R"({"model":"embeddinggemma","embeddings":[[0.2]],"total_duration":9223372036854775807,"prompt_eval_count":9223372036854775807})" };
    const hermit::public_api::HttpExecutor large_executor{ [&large_metrics](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, large_metrics, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, large_executor), large_metrics);

    for (const std::string invalid_response : {
        R"({"embeddings":[[0.2]]})",
        R"({"model":"embeddinggemma","embeddings":[]})",
        R"({"model":"embeddinggemma","embeddings":[["invalid"]]})",
        R"({"model":"embeddinggemma","embeddings":[[0.2]],"total_duration":-1})",
        R"({"model":"embeddinggemma","embeddings":[[0.2]],"total_duration":18446744073709551615})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, creates_ollama_multimodal_embeddings)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.port = "11434";
    cfg.llm.model = "embeddinggemma";
    cfg.llm.embedding_target = "/api/embed";
    cfg.llm.embedding_options = R"({"input":[{"text":"describe this","image":"iVBORw0KGgo="},{"audio":"UklGRg=="},"plain text"],"truncate":false,"dimensions":2})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/embed");
        EXPECT_EQ(request.content_type, "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json::array({
            nlohmann::json::object({ { "text", "describe this" }, { "image", "iVBORw0KGgo=" } }),
            nlohmann::json::object({ { "audio", "UklGRg==" } }), "plain text" }));
        EXPECT_EQ(body.at("truncate"), false);
        EXPECT_EQ(body.at("dimensions"), 2);
        EXPECT_EQ(body.at("model"), "embeddinggemma");
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"embeddinggemma","embeddings":[[0.2,0.3],[0.4,0.5],[0.6,0.7]]})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateEmbeddings(cfg, executor));

    cfg.llm.embedding_options = R"({"input":"single text input"})";
    const hermit::public_api::HttpExecutor single_input_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), "single text input");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"embeddinggemma","embeddings":[[0.2,0.3]]})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateEmbeddings(cfg, single_input_executor));

    const hermit::public_api::HttpExecutor rejecting_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Unsupported Ollama multimodal embedding input must be rejected before sending";
        return hermit::public_api::HttpResponseData{};
    } };
    for (const std::string invalid_input : {
        R"({"input":[]})", R"({"input":[{}]})", R"({"input":[{"video":"AAAA"}]})",
        R"({"input":[{"image":3}]})", R"({"input":{"image":"AAAA"}})" })
    {
        cfg.llm.embedding_options = invalid_input;
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, rejecting_executor), hermit::CommandLineException) << invalid_input;
    }

    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.embedding_options = R"({"input":[{"image":"iVBORw0KGgo="}]})";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, rejecting_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_ollama_legacy_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.port = "11434";
    cfg.llm.model = "all-minilm";
    cfg.llm.prompt = "text to embed";
    cfg.llm.embedding_target = "/api/embeddings";
    cfg.llm.embedding_options = R"({"keep_alive":"5m","options":{"temperature":0}})";
    const std::string response_body{ R"({"embedding":[0.2,-0.1,0.4]})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.target, "/api/embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "all-minilm");
        EXPECT_EQ(body.at("prompt"), "text to embed");
        EXPECT_FALSE(body.contains("input"));
        EXPECT_FALSE(body.contains("encoding_format"));
        EXPECT_EQ(body.at("keep_alive"), "5m");
        EXPECT_EQ(body.at("options").at("temperature"), 0);
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), response_body);

    cfg.llm.embedding_inputs = { "first", "second" };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);

    cfg.llm.embedding_inputs.clear();
    cfg.llm.prompt.clear();
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    cfg.llm.prompt = "text to embed";
    cfg.llm.embedding_options = R"({"prompt":"override"})";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);

    cfg.llm.embedding_options.clear();
    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"embedding":[]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, invalid_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_ollama_openai_compatible_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.port = "11434";
    cfg.llm.model = "embeddinggemma";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.embedding_inputs = { "first", "second" };
    const std::string response_body{ R"({"object":"list","data":[{"object":"embedding","embedding":[0.1,0.2],"index":0},{"object":"embedding","embedding":[0.3,0.4],"index":1}],"model":"embeddinggemma","usage":{"prompt_tokens":5,"total_tokens":5}})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "embeddinggemma");
        EXPECT_EQ(body.at("input"), nlohmann::json({ "first", "second" }));
        EXPECT_EQ(body.at("encoding_format"), "float");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), response_body);

    cfg.llm.embedding_inputs.clear();
    cfg.llm.embedding_options = R"({"input":[{"content":[{"type":"text","text":"multimodal input"}]}]})";
    const hermit::public_api::HttpExecutor multimodal_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input").at(0).at("content").at(0).at("text"), "multimodal input");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"embeddinggemma","usage":{"prompt_tokens":1,"total_tokens":1}})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_executor));

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"list","data":[],"model":"embeddinggemma","usage":{"prompt_tokens":0,"total_tokens":0}})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, invalid_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, builds_and_parses_ollama_native_requests)
{
    hermit::KcParameters defaults;
    defaults.ollama_compatible = true;
    const nlohmann::json default_request = defaults.GetRequestForCompletions("prompt", 16);
    EXPECT_FALSE(default_request.at("options").contains("num_batch"));
    EXPECT_FALSE(default_request.at("options").contains("repeat_last_n"));
    EXPECT_FALSE(default_request.at("options").contains("repeat_penalty"));

    hermit::KcParameters parameters;
    parameters.ollama_compatible = true;
    parameters.model = "llama3.2:latest";
    parameters.common.max_length = 64;
    parameters.common.max_length_explicit = true;
    parameters.common.temperature = 0.3;
    parameters.common.top_p = 0.8;
    parameters.common.stop_sequence = { "END" };
    parameters.common.explicitly_set_fields = { "seed", "temperature", "top_p", "stop_sequence" };
    parameters.common.sampler_seed = 19;
    parameters.ollama_generation.num_batch = 512;
    parameters.ollama_generation.repeat_last_n = 32;
    parameters.ollama_generation.repeat_penalty = 1.1;

    const nlohmann::json completion = parameters.GetRequestForCompletions("prompt", 16) ;
    EXPECT_EQ(completion.at("model"), "llama3.2:latest");
    EXPECT_EQ(completion.at("prompt"), "prompt");
    EXPECT_FALSE(completion.contains("stream"));
    EXPECT_TRUE(completion.at("raw"));
    EXPECT_EQ(completion.at("options").at("num_predict"), 16);
    EXPECT_EQ(completion.at("options").at("num_batch"), 512);
    EXPECT_EQ(completion.at("options").at("repeat_last_n"), 32);
    EXPECT_DOUBLE_EQ(completion.at("options").at("repeat_penalty").get<double>(), 1.1);
    EXPECT_EQ(parameters.ParseResponseForCompletions(R"({"response":"answer"})"), "answer");

    const nlohmann::json count = parameters.GetRequestForTokenCount("prompt") ;
    EXPECT_FALSE(count.at("stream").get<bool>());
    EXPECT_EQ(count.at("options").at("num_predict"), 0);
    EXPECT_EQ(count.at("options").at("num_batch"), 512);
    EXPECT_FALSE(count.at("options").contains("repeat_last_n"));
    EXPECT_FALSE(count.at("options").contains("repeat_penalty"));
    EXPECT_EQ(parameters.ParseResponseForTokenCount(R"({"prompt_eval_count":7})"), 7);

    for (const int repeat_last_n : { -1, 0 })
    {
        hermit::KcParameters option_parameters;
        option_parameters.ollama_compatible = true;
        option_parameters.ollama_generation.repeat_last_n = repeat_last_n;
        const nlohmann::json option_request = option_parameters.GetRequestForCompletions("prompt", 16);
        EXPECT_EQ(option_request.at("options").at("repeat_last_n"), repeat_last_n);
        const nlohmann::json option_count = option_parameters.GetRequestForTokenCount("prompt");
        EXPECT_FALSE(option_count.at("options").contains("repeat_last_n"));
    }

    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} });
    const nlohmann::json chat = parameters.GetRequestForChatCompletions(messages) ;
    EXPECT_FALSE(chat.contains("stream"));
    EXPECT_EQ(chat.at("model"), "llama3.2:latest");
    EXPECT_EQ(chat.at("messages"), messages);
    EXPECT_EQ(chat.at("options").at("num_predict"), 64);
    EXPECT_EQ(chat.at("options").at("stop").at(0), "END");
    EXPECT_EQ(chat.at("options").at("seed"), 19);
    EXPECT_EQ(parameters.ParseResponseForChatCompletions(R"({"message":{"content":"reply"}})"), "reply");
}

TEST(llm_backend_parameters, attaches_kobold_images_to_ollama_user_message)
{
    hermit::KcParameters parameters;
    parameters.ollama_compatible = true;
    parameters.chat_completions.images = { "iVBORw0KGgo=" };
    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "look"}} });

    const nlohmann::json request = parameters.GetRequestForChatCompletions(messages) ;
    EXPECT_EQ(request.at("messages").at(0).at("content"), "look");
    EXPECT_EQ(request.at("messages").at(0).at("images"), nlohmann::json::array({ "iVBORw0KGgo=" }));
}

