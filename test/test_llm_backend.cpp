#include <chrono>
#include <stdexcept>
#include <tuple>

#include <gtest/gtest.h>

#include "config.hpp"
#include "errors.hpp"
#include "llm.hpp"
#include "tg_kc_config.hpp"
#include "test_support.hpp"

TEST(llm_backend_parameters, builds_and_parses_text_generation_requests)
{
    hermit::TgParameters parameters;
    parameters.common.model = "test-model";
    parameters.common.max_tokens = 128;
    parameters.common.seed = 42;
    parameters.completions.suffix = "suffix";
    parameters.completions.echo = true;
    parameters.completions.best_of = 3;
    parameters.completions.n = 2;
    parameters.completions.logprobs = 1.0;
    const nlohmann::json request{ parameters.GetRequestForCompletions("hello", 0) };
    EXPECT_EQ(request.at("prompt"), "hello");
    EXPECT_EQ(request.at("max_tokens"), 0);
    EXPECT_EQ(request.at("seed"), 42);
    EXPECT_EQ(request.at("suffix"), "suffix");
    EXPECT_EQ(request.at("echo"), true);
    EXPECT_EQ(request.at("best_of"), 3);
    EXPECT_EQ(request.at("n"), 2);
    EXPECT_EQ(request.at("logprobs"), 1.0);
    EXPECT_EQ(parameters.ParseResponseForCompletions(R"({"choices":[{"text":"answer"}]})"), "answer");
    EXPECT_EQ(parameters.ParseResponseForTokenCount(R"({"length":7})"), 7);
    EXPECT_EQ(parameters.GetMaxTokens(), 128);
}

TEST(llm_backend_parameters, lists_models_with_get_auth_and_timeout_options)
{
    hermit::Config cfg;
    cfg.llm.host = "localhost";
    cfg.llm.port = "1234";
    cfg.llm.models_target = "/api/v1/models";
    cfg.llm.api_key = "test-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "localhost");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.target, "/api/v1/models");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        return hermit::public_api::HttpResponseData{ 200, R"({"models":[]})", "application/json" };
    } };

    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), R"({"models":[]})");
}

TEST(llm_backend_parameters, queries_koboldcpp_model_configuration_and_version)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_key = "secret";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::vector<std::pair<std::string, std::string>> actions{
        { "info", "/api/extra/version" }, { "model", "/api/v1/model" },
        { "max-length", "/api/v1/config/max_length" },
        { "max-context-length", "/api/v1/config/max_context_length" },
        { "soft-prompt", "/api/v1/config/soft_prompt" }, { "soft-prompts-list", "/api/v1/config/soft_prompts_list" },
        { "version", "/api/v1/info/version" }, { "true-max-context-length", "/api/extra/true_max_context_length" },
        { "performance", "/api/extra/perf" }, { "preloadstory", "/api/extra/preloadstory" }
    };
    for (const auto& [action, target] : actions)
    {
        cfg.llm.model_action = action;
        const hermit::public_api::HttpExecutor executor{ [&target](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, target);
            EXPECT_TRUE(request.body.empty());
            EXPECT_EQ(request.options.authorization, "Bearer secret");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            return hermit::public_api::HttpResponseData{ 200, R"({"ok":true})", "application/json" };
        } };
        EXPECT_EQ(hermit::llm::GetKcInfo(cfg, executor), R"({"ok":true})");
    }
    cfg.llm.model_action = "unknown";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid KoboldCpp info action must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::GetKcInfo(cfg, unused_executor), hermit::CommandLineException);

    cfg.llm.api_key.clear();
    cfg.llm.model_action = "model";
    const hermit::public_api::HttpExecutor protected_model_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/v1/model");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"result":"koboldcpp/protected-model"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetKcInfo(cfg, protected_model_executor), R"({"result":"koboldcpp/protected-model"})");

    cfg.llm.model_action = "max-length";
    const hermit::public_api::HttpExecutor public_config_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/v1/config/max_length");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"value":80})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetKcInfo(cfg, public_config_executor), R"({"value":80})");
}

TEST(llm_backend_parameters, lists_tg_models_with_admin_auth_and_validates_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.models_target = "/v1/internal/model/list";
    cfg.llm.api_key = "regular-key";
    cfg.llm.admin_api_key = "admin-key";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 10;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/internal/model/list");
        EXPECT_EQ(request.options.authorization, "Bearer admin-key");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 10 });
        return hermit::public_api::HttpResponseData{ 200, R"({"model_names":["model-a","model-b"]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), R"({"model_names":["model-a","model-b"]})");

    cfg.llm.admin_api_key.clear();
    cfg.llm.api_key = "regular-key";
    const hermit::public_api::HttpExecutor api_key_fallback{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.options.authorization, "Bearer regular-key");
        return hermit::public_api::HttpResponseData{ 200, R"({"model_names":[1]})" };
    } };
    EXPECT_THROW(hermit::llm::ListModels(cfg, api_key_fallback), hermit::CommandLineException);
}

TEST(llm_backend_parameters, loads_and_unloads_tg_models_with_admin_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.model_action = "load";
    cfg.llm.model_action_options = R"({"model_name":"ExampleModel","args":{"n_gpu_layers":8},"instruction_template":"ChatML"})";
    cfg.llm.admin_api_key = "admin-key";
    cfg.llm.api_key = "regular-key";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 12;
    const hermit::public_api::HttpExecutor load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/model/load");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer admin-key");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 12 });
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("model_name"), "ExampleModel");
        EXPECT_EQ(body.at("args").at("n_gpu_layers"), 8);
        EXPECT_EQ(body.at("instruction_template"), "ChatML");
        return hermit::public_api::HttpResponseData{ 200, R"("OK")", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageTgModel(cfg, load_executor), R"("OK")");

    cfg.llm.model_action = "unload";
    cfg.llm.model_action_options.clear();
    cfg.llm.admin_api_key.clear();
    const hermit::public_api::HttpExecutor unload_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/model/unload");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer regular-key");
        return hermit::public_api::HttpResponseData{ 200, R"("OK")", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageTgModel(cfg, unload_executor), R"("OK")");

    cfg.llm.model_action = "load";
    cfg.llm.model_action_options = R"({"model_name":""})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid model load request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"("OK")" };
    } };
    EXPECT_THROW(hermit::llm::ManageTgModel(cfg, unused_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, lists_running_ollama_models_with_get)
{
    hermit::Config cfg;
    cfg.llm.host = "ollama-host";
    cfg.llm.port = "11434";
    cfg.llm.running_models_target = "/api/ps";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/ps");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"models":[]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListRunningModels(cfg, executor), R"({"models":[]})");
}

TEST(llm_backend_parameters, gets_ollama_version_with_get)
{
    hermit::Config cfg;
    cfg.llm.host = "ollama-host";
    cfg.llm.port = "11434";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/version");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"version":"0.5.1"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOllamaVersion(cfg, executor), R"({"version":"0.5.1"})");
}

TEST(llm_backend_parameters, shows_ollama_model_with_verbose_option)
{
    hermit::Config cfg;
    cfg.llm.model = "gemma4";
    cfg.llm.model_info_target = "/api/show";
    cfg.llm.model_info_options = R"({"verbose":true})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/show");
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("model"), "gemma4");
        EXPECT_TRUE(body.at("verbose"));
        return hermit::public_api::HttpResponseData{ 200, R"({"capabilities":["completion"]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ShowModel(cfg, executor), R"({"capabilities":["completion"]})");
}

TEST(llm_backend_parameters, shows_lmstudio_model_through_legacy_rest_v0_endpoint)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lmstudio";
    cfg.llm.model = "publisher/model";
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.api_key = "test-token";
    const std::string body{ R"({"id":"publisher/model","type":"llm","publisher":"publisher","arch":"llama","compatibility_type":"gguf","quantization":"Q4_K_M","state":"not-loaded","max_context_length":32768})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/v0/models/publisher%2Fmodel");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ShowModel(cfg, executor), body);

    cfg.llm.model = ".";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Executor must not be called for a dot-segment model ID";
        return hermit::public_api::HttpResponseData{};
    } };
    EXPECT_THROW(hermit::llm::ShowModel(cfg, unused_executor), hermit::CommandLineException);

    cfg.llm.model = "model-a";
    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"model-a"})", "application/json", false };
    } };
    EXPECT_THROW(hermit::llm::ShowModel(cfg, invalid_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, routes_ollama_model_lifecycle_actions_with_exact_methods_and_bodies)
{
    struct action_case
    {
        std::string action;
        std::string target;
        hermit::public_api::HttpMethod method;
        std::string body;
    };
    const std::vector<action_case> actions
    {
        { "create", "/api/create", hermit::public_api::HttpMethod::kPost, R"({"model":"new-model","from":"base","stream":false})" },
        { "copy", "/api/copy", hermit::public_api::HttpMethod::kPost, R"({"source":"base","destination":"backup"})" },
        { "delete", "/api/delete", hermit::public_api::HttpMethod::kDelete, R"({"model":"old-model"})" },
        { "pull", "/api/pull", hermit::public_api::HttpMethod::kPost, R"({"model":"library/model","stream":false})" },
        { "push", "/api/push", hermit::public_api::HttpMethod::kPost, R"({"model":"account/model","stream":false})" }
    };
    for (const action_case& action : actions)
    {
        hermit::Config cfg;
        cfg.llm.model_action = action.action;
        cfg.llm.model_action_options = action.body;
        cfg.llm.host = "ollama-host";
        cfg.llm.port = "11434";
        cfg.llm.api_key = "ollama-token";
        cfg.timeout_connect = 2;
        cfg.timeout_request = 7;
        const hermit::public_api::HttpExecutor executor{ [&action](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, action.method);
            EXPECT_EQ(request.target, action.target);
            EXPECT_EQ(request.options.authorization, "Bearer ollama-token");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(action.body));
            return hermit::public_api::HttpResponseData{ 200, "{\"status\":\"success\"}" };
        } };
        EXPECT_EQ(hermit::llm::ManageOllamaModel(cfg, executor), "{\"status\":\"success\"}") << action.action;
    }
}

TEST(llm_backend_parameters, model_action_rejects_missing_fields_and_non_objects)
{
    hermit::Config cfg;
    cfg.llm.model_action = "copy";
    cfg.llm.model_action_options = R"({"source":"only-source"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Executor must not be called for invalid action input";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::ManageOllamaModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action = "delete";
    cfg.llm.model_action_options = "[]";
    EXPECT_THROW(hermit::llm::ManageOllamaModel(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, routes_lmstudio_model_management_with_json_and_encoded_job_path)
{
    struct action_case
    {
        std::string action;
        std::string target;
        hermit::public_api::HttpMethod method;
        std::string body;
    };
    const std::vector<action_case> actions
    {
        { "load", "/api/v1/models/load", hermit::public_api::HttpMethod::kPost,
            R"({"context_length":8192,"flash_attention":true,"model":"catalog/model"})" },
        { "unload", "/api/v1/models/unload", hermit::public_api::HttpMethod::kPost,
            R"({"instance_id":"instance-1"})" },
        { "download", "/api/v1/models/download", hermit::public_api::HttpMethod::kPost,
            R"({"model":"catalog/model","quantization":"Q4_K_M"})" },
        { "download-status", "/api/v1/models/download/status/job%2Fpart", hermit::public_api::HttpMethod::kGet, "" }
    };
    for (const action_case& action : actions)
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "lmstudio";
        cfg.llm.model_action = action.action;
        cfg.llm.model_action_options = action.action == "load" ? action.body
            : action.action == "unload" ? action.body
            : action.action == "download" ? action.body : R"({"job_id":"job/part"})";
        cfg.llm.host = "lmstudio-host";
        cfg.llm.port = "1234";
        cfg.llm.api_key = "lm-token";
        cfg.timeout_connect = 2;
        cfg.timeout_request = 7;
        const hermit::public_api::HttpExecutor executor{ [&action](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, action.method);
            EXPECT_EQ(request.target, action.target);
            EXPECT_EQ(request.options.authorization, "Bearer lm-token");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_EQ(request.body, action.body);
            return hermit::public_api::HttpResponseData{ 200, "{\"status\":\"ok\"}" };
        } };
        EXPECT_EQ(hermit::llm::ManageLmstudioModel(cfg, executor), "{\"status\":\"ok\"}") << action.action;
    }
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_model_management_options)
{
    hermit::Config cfg;
    cfg.llm.model_action = "load";
    cfg.llm.model_action_options = R"({"context_length":8192})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Executor must not be called for invalid LM Studio input";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action = "unload";
    cfg.llm.model_action_options = "[]";
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action = "download-status";
    cfg.llm.model_action_options = R"({"job_id":"job-1","extra":true})";
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action_options = R"({"job_id":".."})";
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action = "unknown";
    cfg.llm.model_action_options = "{}";
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_lmstudio_responses_request_and_validates_json_contract)
{
    hermit::Config cfg;
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.api_key = "lm-token";
    cfg.llm.api_options = R"({"model":"test-model","input":[{"role":"user","content":"hello"}],"previous_response_id":"resp-previous"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "lmstudio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(
            R"({"model":"test-model","input":[{"role":"user","content":"hello"}],"previous_response_id":"resp-previous"})"));
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"resp-1","object":"response","status":"completed","output":[]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLmstudioResponse(cfg, executor),
        R"({"id":"resp-1","object":"response","status":"completed","output":[]})");
}

TEST(llm_backend_parameters, sends_lmstudio_native_chat_request_and_validates_response)
{
    hermit::Config cfg;
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.api_key = "lm-token";
    cfg.llm.api_options = R"({"model":"ibm/granite-4-micro","input":"hello","store":false,"context_length":4096})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "lmstudio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v1/chat");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("context_length"), 4096);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model_instance_id":"ibm/granite-4-micro","output":[{"type":"message","content":"hello"}],"stats":{"input_tokens":1},"response_id":"resp-1"})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateLmstudioChat(cfg, executor).find("resp-1"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_native_chat_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid native chat request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"model_instance_id":"m","output":[]})" };
    } };
    for (const std::string options : { "[]", R"({"input":"hello"})", R"({"model":"m"})",
        R"({"model":"m","input":1})", R"({"model":"m","input":"hello","stream":"yes"})",
        R"({"model":"m","input":"hello","stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","input":"hello"})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"model_instance_id":"m","output":1})" };
    } };
    EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, invalid_response_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_lmstudio_native_chat_events_as_received)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","input":"hello","stream":true})";
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "non-stream executor must not be used";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/api/v1/chat");
        EXPECT_EQ(request.content_type, "application/json");
        const std::string first{ "event: chat.start\ndata: {\"type\":\"chat.start\"}\n\n" };
        const std::string last{ "event: chat.end\ndata: {\"type\":\"chat.end\"}\n\n" };
        EXPECT_TRUE(handler(first));
        EXPECT_TRUE(handler(last));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateLmstudioChat(cfg, unused_executor, stream_executor, writer).empty());
    EXPECT_NE(received.find("chat.start"), std::string::npos);
    EXPECT_NE(received.find("chat.end"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_or_streaming_lmstudio_responses_requests_before_transport)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Responses input must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"resp-1","output":[]})" };
    } };
    for (const std::string options : { "[]", R"({"input":"hello"})", R"({"model":"m"})",
        R"({"model":"m","input":1})", R"({"model":"m","input":"hello","stream":true})",
        R"({"model":"m","input":"hello","stream":"yes"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLmstudioResponse(cfg, executor), hermit::CommandLineException) << options;
    }

    cfg.llm.api_options = R"({"model":"m","input":"hello"})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"resp-1"})" };
    } };
    EXPECT_THROW(hermit::llm::CreateLmstudioResponse(cfg, invalid_response_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_lmstudio_responses_as_received_sse_chunks)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","input":"hello","stream":true})";
    std::string received;
    int chunk_count{};
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "non-stream executor must not be used";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&chunk_count](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_EQ(request.content_type, "application/json");
        const std::string first{ "event: response.created\ndata: {\"type\":\"response.created\"}\n\n" };
        const std::string second{ "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" };
        EXPECT_TRUE(handler(first));
        EXPECT_TRUE(handler(second));
        chunk_count = 2;
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateLmstudioResponse(cfg, unused_executor, stream_executor, writer).empty());
    EXPECT_EQ(chunk_count, 2);
    EXPECT_NE(received.find("response.created"), std::string::npos);
    EXPECT_NE(received.find("response.completed"), std::string::npos);
}

TEST(llm_backend_parameters, sends_lmstudio_decisions_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.api_key = "lm-token";
    cfg.llm.api_options = R"({"model":"decision-model","input":"I was charged twice.","questions":[{"type":"predicate","name":"angry","instructions":"Is the customer angry?"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/decisions");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("questions").at(0).at("name"), "angry");
        return hermit::public_api::HttpResponseData{ 200, R"({"model":"decision-model","answers":[{"type":"predicate","name":"angry","probability":0.98}],"usage":{}})" };
    } };
    EXPECT_NE(hermit::llm::CreateLmstudioDecision(cfg, executor).find("\"answers\""), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_decisions_before_transport)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Decisions input must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":[]})" };
    } };
    for (const std::string options : { "[]", R"({"input":"text","questions":[]})",
        R"({"model":"m","input":4,"questions":[{}]})",
        R"({"model":"m","input":"text","questions":[{"type":2,"instructions":"test"}]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLmstudioDecision(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":"test"}]})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"model":"m"})" };
    } };
    EXPECT_THROW(hermit::llm::CreateLmstudioDecision(cfg, invalid_response_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_lmstudio_anthropic_messages_request_and_validates_response)
{
    hermit::Config cfg;
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.api_key = "lm-token";
    cfg.llm.api_options = R"({"model":"m","max_tokens":64,"messages":[{"role":"user","content":"hello"}],"stream":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("x-api-key"), "lm-token");
        const nlohmann::json sent{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(sent.at("max_tokens"), 64);
        EXPECT_EQ(sent.at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"m","stop_reason":"end_turn"})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateLmstudioMessages(cfg, executor).find("msg_1"), std::string::npos);
}

TEST(llm_backend_parameters, sends_textgen_anthropic_messages_with_x_api_key)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "anthropic-token";
    cfg.llm.api_options = R"({"max_tokens":64,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "textgen-host");
        EXPECT_EQ(request.port, "5000");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("x-api-key"), "anthropic-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_FALSE(nlohmann::json::parse(request.body).contains("model"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"model-a","stop_reason":"end_turn"})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateLmstudioMessages(cfg, executor).find("msg_1"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_anthropic_messages_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Anthropic Messages request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"type":"message","role":"assistant","content":[]})" };
    } };
    for (const std::string options : { "[]", R"({"model":"m","messages":[]})",
        R"({"model":"m","max_tokens":0,"messages":[{"role":"user","content":"x"}]})",
        R"({"model":"m","max_tokens":2,"messages":[{"role":"system","content":"x"}]})",
        R"({"model":"m","max_tokens":2,"messages":[{"role":"user","content":2}]})",
        R"({"model":"m","max_tokens":2,"messages":[{"role":"user","content":"x"}],"stream":"yes"})",
        R"({"model":"m","max_tokens":2,"messages":[{"role":"user","content":"x"}],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLmstudioMessages(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","max_tokens":2,"messages":[{"role":"user","content":"x"}]})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"type":"not_message","content":[]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateLmstudioMessages(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_lmstudio_anthropic_messages_sse_as_received)
{
    hermit::Config cfg;
    cfg.llm.api_key = "secret";
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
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
        EXPECT_EQ(request.headers.at("x-api-key"), "secret");
        const std::string chunk{ "event: message_start\ndata: {\"type\":\"message_start\"}\n\n" };
        EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateLmstudioMessages(cfg, unused_executor, stream_executor, writer).empty());
    EXPECT_NE(received.find("message_start"), std::string::npos);
}

TEST(llm_backend_parameters, streams_textgen_anthropic_messages_sse_as_received)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "anthropic-token";
    cfg.llm.api_options = R"({"max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
    std::string received;
    const std::vector<std::string> chunks{
        "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"content\":[],\"model\":\"model-a\",\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":1,\"output_tokens\":1}}}\n\n",
        "event: ping\ndata: {\"type\":\"ping\"}\n\n",
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"hello\"}}\n\n",
        "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":0}\n\n",
        "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\",\"stop_sequence\":null},\"usage\":{\"output_tokens\":1}}\n\n",
        "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n"
    };
    std::string expected_stream;
    for (const std::string& chunk : chunks) expected_stream += chunk;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Anthropic streaming must use the stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.host, "textgen-host");
        EXPECT_EQ(request.port, "5000");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.headers.at("x-api-key"), "anthropic-token");
        for (const std::string& chunk : chunks) EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateLmstudioMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_EQ(received, expected_stream);
}

TEST(llm_backend_parameters, rejects_invalid_textgen_anthropic_stream_messages_before_transport)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid streaming messages must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor unused_stream_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        ADD_FAILURE() << "invalid streaming messages must be rejected before transport";
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler unused_handler{ [](std::string_view)
    {
        ADD_FAILURE() << "invalid streaming messages must be rejected before transport";
        return true;
    } };
    for (const std::string options : { R"({"max_tokens":10,"messages":[{}],"stream":true})",
        R"({"max_tokens":10,"messages":[{"role":"system","content":"x"}],"stream":true})",
        R"({"max_tokens":10,"messages":[{"role":"user","content":2}],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLmstudioMessages(cfg, unused_executor, unused_stream_executor, unused_handler),
            hermit::CommandLineException) << options;
    }
}

TEST(llm_backend_parameters, sends_lmstudio_jev_systemone_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.api_key = "jev-token";
    cfg.llm.api_options = R"({"model":"decision-model","state":"charged twice","questions":{"angry":{"type":"noul","instructions":"Is the customer angry?"},"severity":{"type":"score","instructions":"Rate severity","criteria":["low","medium","high"]},"cause":{"type":"choice","instructions":"Choose cause","criteria":{"billing":"billing issue","other":"other"}}}})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/systemone");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer jev-token");
        const nlohmann::json sent{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(sent.at("state"), "charged twice");
        EXPECT_EQ(sent.at("questions").at("cause").at("type"), "choice");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"answers":{"angry":{"value":true},"severity":{"value":0.8},"cause":{"value":"billing"}}})", "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateLmstudioSystemOne(cfg, executor).find("severity"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_lmstudio_jev_systemone_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid System One request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":{}})" };
    } };
    for (const std::string options : { "[]", R"({"model":"m","state":"x","questions":[]})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"noul"}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"unknown","instructions":"x"}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"score","instructions":"x","criteria":[]}}})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLmstudioSystemOne(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","state":"x","questions":{"q":{"type":"noul","instructions":"x"}}})";
    const hermit::public_api::HttpExecutor missing_answer{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":{}})" };
    } };
    EXPECT_THROW(hermit::llm::CreateLmstudioSystemOne(cfg, missing_answer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_vllm_batched_chat_and_checks_choice_count)
{
    hermit::Config cfg;
    cfg.llm.host = "vllm-host";
    cfg.llm.port = "8000";
    cfg.llm.api_key = "vllm-token";
    cfg.llm.api_options = R"({"model":"test-model","messages":[[{"role":"user","content":"one"}],[{"role":"user","content":"two"}]],"max_tokens":12})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions/batch");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("messages").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"choices":[{"index":0,"message":{"role":"assistant","content":"first"}},{"index":1,"message":{"role":"assistant","content":"second"}}]})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmBatchChat(cfg, executor).find("second"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_batch_chat_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid batch chat must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[]})" };
    } };
    for (const std::string options : { "[]", R"({"messages":[[{"role":"user","content":"x"}]]})",
        R"({"model":"m","messages":[]})", R"({"model":"m","messages":[[]]})",
        R"({"model":"m","messages":[[{"role":"user","content":2}]]})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"stream":true})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"tools":[]})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"n":2})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmBatchChat(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","messages":[[{"role":"user","content":"x"}],[{"role":"user","content":"y"}]]})";
    const hermit::public_api::HttpExecutor wrong_count{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0}]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmBatchChat(cfg, wrong_count), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_tg_moderation_request_and_validates_results)
{
    hermit::Config cfg;
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "test-key";
    cfg.llm.api_options = R"({"input":["first text","second text"]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/moderations");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer test-key");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("input").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"moderation-1","model":"textgen","results":[{"flagged":false,"categories":{"hate":false},"category_scores":{"hate":0.01}},{"flagged":true,"categories":{"hate":true},"category_scores":{"hate":0.91}}]})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateTgModerations(cfg, executor).find("moderation-1"), std::string::npos);
}

TEST(llm_backend_parameters, forwards_empty_text_items_in_non_empty_tg_moderation_input)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"input":[""]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json sent{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(sent.at("input").size(), 1U);
        EXPECT_EQ(sent.at("input").at(0), "");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"results":[{"flagged":false,"categories":{},"category_scores":{}}]})" };
    } };
    EXPECT_NE(hermit::llm::CreateTgModerations(cfg, executor).find("results"), std::string::npos);
}

TEST(llm_backend_parameters, accepts_disabled_tg_moderation_stub_for_multiple_inputs)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"input":["first","second"]})";
    const hermit::public_api::HttpExecutor disabled_moderation{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"results":[{"flagged":false,"categories":{"hate":false,"violence":false},"category_scores":{"hate":0,"violence":0}}]})" };
    } };
    EXPECT_NE(hermit::llm::CreateTgModerations(cfg, disabled_moderation).find("results"), std::string::npos);

    const hermit::public_api::HttpExecutor non_stub_single_result{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"results":[{"flagged":true,"categories":{"hate":true},"category_scores":{"hate":0.8}}]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateTgModerations(cfg, non_stub_single_result), hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_invalid_tg_moderation_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid moderation input must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"input":""})", R"({"input":[]})",
        R"({"input":["ok",2]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateTgModerations(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"input":"test"})";
    for (const std::string response : { "{}", R"({"results":[]})", R"({"results":[{}]})",
        R"({"results":[{"flagged":"false","categories":{},"category_scores":{}}]})",
        R"({"results":[{"flagged":false,"categories":{"hate":"false"},"category_scores":{"hate":0.01}}]})",
        R"({"results":[{"flagged":false,"categories":{"hate":false},"category_scores":{"hate":"0.01"}}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [&response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response };
        } };
        EXPECT_THROW(hermit::llm::CreateTgModerations(cfg, invalid_response), hermit::CommandLineException) << response;
    }
}

TEST(llm_backend_parameters, checks_tg_health_and_validates_status)
{
    hermit::Config cfg;
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "health-key";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/internal/health");
        EXPECT_EQ(request.options.authorization, "Bearer health-key");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"ok"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CheckTgHealth(cfg, executor), R"({"status":"ok"})");

    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"starting"})" };
    } };
    EXPECT_THROW(hermit::llm::CheckTgHealth(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, reads_and_validates_tg_current_model_info)
{
    hermit::Config cfg;
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "model-info-key";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/internal/model/info");
        EXPECT_EQ(request.body, "");
        EXPECT_EQ(request.options.authorization, "Bearer model-info-key");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model_name":"ExampleModel","lora_names":["style-a","style-b"]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetTgModelInfo(cfg, executor),
        R"({"model_name":"ExampleModel","lora_names":["style-a","style-b"]})");

    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"model_name":"ExampleModel","lora_names":[1]})" };
    } };
    EXPECT_THROW(hermit::llm::GetTgModelInfo(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, stops_tg_generation_with_admin_auth)
{
    hermit::Config cfg;
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "test-key";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/stop-generation");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer test-key");
        return hermit::public_api::HttpResponseData{ 200, R"("OK")" };
    } };
    EXPECT_EQ(hermit::llm::StopTgGeneration(cfg, executor), R"("OK")");
    const hermit::public_api::HttpExecutor invalid{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"result":"OK"})" };
    } };
    EXPECT_THROW(hermit::llm::StopTgGeneration(cfg, invalid), hermit::CommandLineException);
}

TEST(llm_backend_parameters, requests_and_validates_tg_logits)
{
    hermit::Config cfg;
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "logits-key";
    cfg.llm.api_options = R"({"prompt":"hello","top_logits":2})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/logits");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer logits-key");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("top_logits"), 2);
        return hermit::public_api::HttpResponseData{ 200, R"({"logits":{"hello":1.25,"world":-0.5}})" };
    } };
    EXPECT_NE(hermit::llm::GetTgLogits(cfg, executor).find("logits"), std::string::npos);
    cfg.llm.api_options = R"({"prompt":""})";
    const hermit::public_api::HttpExecutor empty_prompt_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("prompt"), "");
        return hermit::public_api::HttpResponseData{ 200, R"({"logits":{}})" };
    } };
    EXPECT_NE(hermit::llm::GetTgLogits(cfg, empty_prompt_executor).find("logits"), std::string::npos);

    for (const std::string options : { "[]", "{}", R"({"prompt":3})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::GetTgLogits(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"prompt":"hello"})";
    const hermit::public_api::HttpExecutor invalid{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"logits":{"hello":"1.0"}})" };
    } };
    EXPECT_THROW(hermit::llm::GetTgLogits(cfg, invalid), hermit::CommandLineException);
}

TEST(llm_backend_parameters, requests_and_validates_tg_chat_prompt)
{
    hermit::Config cfg;
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "prompt-key";
    cfg.llm.api_options = R"({"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/chat-prompt");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer prompt-key");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("messages").size(), 1U);
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":"formatted prompt"})" };
    } };
    EXPECT_EQ(hermit::llm::CreateTgChatPrompt(cfg, executor), R"({"prompt":"formatted prompt"})");
    for (const std::string options : { "[]", "{}", R"({"messages":[]})", R"({"messages":["user"]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateTgChatPrompt(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"messages":[{}]})";
    const hermit::public_api::HttpExecutor invalid{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":5})" };
    } };
    EXPECT_THROW(hermit::llm::CreateTgChatPrompt(cfg, invalid), hermit::CommandLineException);
}

TEST(llm_backend_parameters, lists_tg_loras_with_admin_auth_and_validates_response)
{
    hermit::Config cfg;
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "fallback-key";
    cfg.llm.admin_api_key = "admin-key";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/internal/lora/list");
        EXPECT_EQ(request.options.authorization, "Bearer admin-key");
        return hermit::public_api::HttpResponseData{ 200, R"({"lora_names":["style-a","style-b"]})" };
    } };
    EXPECT_EQ(hermit::llm::ListTgLoras(cfg, executor), R"({"lora_names":["style-a","style-b"]})");
    const hermit::public_api::HttpExecutor invalid{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"lora_names":[1]})" };
    } };
    EXPECT_THROW(hermit::llm::ListTgLoras(cfg, invalid), hermit::CommandLineException);
}

TEST(llm_backend_parameters, loads_and_unloads_tg_loras_with_admin_auth)
{
    hermit::Config cfg;
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.admin_api_key = "admin-key";
    cfg.llm.model_action = "load";
    cfg.llm.model_action_options = R"({"lora_names":["style-a","style-b"]})";
    const hermit::public_api::HttpExecutor load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/lora/load");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer admin-key");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("lora_names").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200, R"("OK")" };
    } };
    EXPECT_EQ(hermit::llm::ManageTgLoras(cfg, load_executor), R"("OK")");
    cfg.llm.model_action = "unload";
    cfg.llm.model_action_options.clear();
    const hermit::public_api::HttpExecutor unload_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/lora/unload");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer admin-key");
        return hermit::public_api::HttpResponseData{ 200, R"("OK")" };
    } };
    EXPECT_EQ(hermit::llm::ManageTgLoras(cfg, unload_executor), R"("OK")");
    cfg.llm.model_action = "load";
    for (const std::string options : { "{}", R"({"lora_names":[3]})" })
    {
        cfg.llm.model_action_options = options;
        EXPECT_THROW(hermit::llm::ManageTgLoras(cfg, load_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.model_action_options = R"({"lora_names":[]})";
    const hermit::public_api::HttpExecutor empty_load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("lora_names").empty());
        return hermit::public_api::HttpResponseData{ 200, R"("OK")" };
    } };
    EXPECT_EQ(hermit::llm::ManageTgLoras(cfg, empty_load_executor), R"("OK")");
}

TEST(llm_backend_parameters, sends_generic_backend_api_request_with_method_body_auth_and_headers)
{
    hermit::Config cfg;
    cfg.llm.host = "backend-host";
    cfg.llm.port = "8080";
    cfg.llm.api_key = "test-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/responses";
    cfg.llm.api_options = R"({"model":"test-model","input":"hello"})";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_headers = R"({"X-Trace":"trace-1"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "backend-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"model":"test-model","input":"hello"})"));
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(request.headers.at("X-Trace"), "trace-1");
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"resp-1"})", "application/json", false };
    } };
    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(response.body, R"({"id":"resp-1"})");
}

TEST(llm_backend_parameters, forwards_textgen_api_options_preflight_route)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.api_key = "test-token";
    cfg.llm.api_method = "OPTIONS";
    cfg.llm.api_path = "/";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kOptions);
        EXPECT_EQ(request.target, "/");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        return hermit::public_api::HttpResponseData{ 200, R"("OK")", "application/json", false };
    } };

    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(response.status_code, 200);
    EXPECT_EQ(response.body, R"("OK")");
}

TEST(llm_backend_parameters, forwards_textgen_openai_model_and_billing_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "test-token";
    cfg.llm.api_method = "GET";
    const std::vector<std::pair<std::string, std::string>> routes{
        { "/v1/models", R"({"object":"list","data":[{"id":"model-a","object":"model"}]})" },
        { "/v1/models/model-a", R"({"id":"model-a","object":"model","created":0,"owned_by":"user"})" },
        { "/v1/billing/usage", R"({"total_usage":0})" },
        { "/v1/billing/usage?start_date=2026-11-01", R"({"total_usage":0})" },
        { "/v1/billing/usage?end_date=2026-11-28", R"({"total_usage":0})" },
        { "/v1/billing/usage?start_date=2026-11-01&end_date=2026-11-28", R"({"total_usage":0})" }
    };
    for (const auto& [path, body] : routes)
    {
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor executor{ [&path, &body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.host, "textgen-host");
            EXPECT_EQ(request.port, "5000");
            EXPECT_TRUE(request.body.empty());
            EXPECT_EQ(request.options.authorization, "Bearer test-token");
            return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
        } };

        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << path;
        EXPECT_EQ(response.body, body) << path;
        EXPECT_EQ(nlohmann::json::parse(response.body), nlohmann::json::parse(body)) << path;
    }

    cfg.llm.api_path = "/v1/billing/usage";
    const hermit::public_api::HttpExecutor malformed_billing_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"total_usage":"0"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, malformed_billing_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, preserves_all_textgen_completion_choices_in_generic_api_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "test-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_options = R"({"model":"loaded","prompt":"hello","max_tokens":8,"n":2})";
    const std::string response_body{ R"({"id":"cmpl-1","object":"text_completion","created":1,"model":"loaded","choices":[{"text":"first","index":0,"finish_reason":"stop"},{"text":"second","index":1,"finish_reason":"stop"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/completions");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("n"), 2);
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };

    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(response.body, response_body);
    EXPECT_EQ(nlohmann::json::parse(response.body).at("choices").size(), 2U);
}

TEST(llm_backend_parameters, forwards_textgen_embedding_token_id_input_shapes_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "test-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/embeddings";
    const std::vector<nlohmann::json> inputs{
        nlohmann::json::array({ 11, 22, 33 }),
        nlohmann::json::array({ nlohmann::json::array({ 11, 22 }), nlohmann::json::array({ 33, 44 }) })
    };
    const std::string response_body{ R"({"object":"list","data":[],"model":"embedding-model","usage":{"prompt_tokens":0,"total_tokens":0}})" };
    for (const nlohmann::json& input : inputs)
    {
        cfg.llm.api_options = nlohmann::json{ { "input", input } }.dump();
        const hermit::public_api::HttpExecutor executor{ [&input, &response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/v1/embeddings");
            EXPECT_EQ(request.options.authorization, "Bearer test-token");
            EXPECT_EQ(nlohmann::json::parse(request.body).at("input"), input);
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };

        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.body, response_body);
    }
}

TEST(llm_backend_parameters, forwards_textgen_audio_transcription_and_image_generation)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "test-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/audio/transcriptions";
    cfg.llm.api_body_file = "audio-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=hermit-boundary";
    const std::string multipart_body{
        "--hermit-boundary\r\nContent-Disposition: form-data; name=\"file\"; filename=\"sample.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\nfake-wav-data\r\n--hermit-boundary\r\n"
        "Content-Disposition: form-data; name=\"language\"\r\n\r\nen\r\n--hermit-boundary\r\n"
        "Content-Disposition: form-data; name=\"model\"\r\n\r\nbase\r\n--hermit-boundary--\r\n" };
    const hermit::filesystem::FileReader reader{ [&multipart_body](const std::filesystem::path&, std::ios_base::openmode)
    {
        return multipart_body;
    } };
    const hermit::public_api::HttpExecutor audio_executor{ [&multipart_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=hermit-boundary");
        EXPECT_EQ(request.body, multipart_body);
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized speech"})", "application/json" };
    } };
    cfg.llm.api_options.clear();
    const auto audio_response{ hermit::llm::MakeApiRequest(cfg, audio_executor, reader) };
    EXPECT_EQ(nlohmann::json::parse(audio_response.body).at("text"), "recognized speech");

    const hermit::public_api::HttpExecutor malformed_audio_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"text":3})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, malformed_audio_response, reader), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor unused_audio_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid TextGen audio transcription request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"ok"})", "application/json" };
    } };
    cfg.llm.api_method = "GET";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_audio_executor, reader), std::invalid_argument);
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_audio_executor, reader), std::invalid_argument);
    cfg.llm.api_content_type = "multipart/form-data; boundary=hermit-boundary";
    cfg.llm.api_body_file.clear();
    cfg.llm.api_options.clear();
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_audio_executor, reader), std::invalid_argument);

    cfg.llm.api_body_file.clear();
    cfg.llm.api_content_type.clear();
    cfg.llm.api_path = "/v1/images/generations";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"prompt":"blue square","size":"512x512","steps":4,"cfg_scale":1.5,"image_seed":7,"n":1,"response_format":"b64_json"})";
    const hermit::public_api::HttpExecutor image_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/generations");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(
            R"({"prompt":"blue square","size":"512x512","steps":4,"cfg_scale":1.5,"image_seed":7,"n":1,"response_format":"b64_json"})"));
        return hermit::public_api::HttpResponseData{ 200, R"({"created":0,"data":[{"b64_json":"aW1hZ2U="}]})", "application/json" };
    } };
    const auto image_response{ hermit::llm::MakeApiRequest(cfg, image_executor) };
    EXPECT_EQ(nlohmann::json::parse(image_response.body).at("data").size(), 1U);
}

TEST(llm_backend_parameters, forwards_vllm_audio_transcription_and_translation_multipart)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.host = "vllm-host";
    cfg.llm.port = "8000";
    cfg.llm.api_key = "vllm-token";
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

TEST(llm_backend_parameters, validates_textgen_image_generation_request_and_response)
{
    hermit::Config cfg;
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "test-token";
    cfg.llm.api_options = R"({"prompt":"blue square","negative_prompt":"text","size":"512x512","steps":4,"cfg_scale":1.5,"image_seed":7,"batch_size":2,"batch_count":1,"response_format":"b64_json","user":"test"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/generations");
        EXPECT_EQ(request.host, "textgen-host");
        EXPECT_EQ(request.port, "5000");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(request.content_type, "application/json");
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("prompt"), "blue square");
        EXPECT_EQ(body.at("batch_size"), 2);
        EXPECT_EQ(body.at("response_format"), "b64_json");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1730000000,"data":[{"b64_json":"aW1hZ2U="},{"url":"https://example.invalid/image.png"}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateTgImageGeneration(cfg, executor));

    for (const std::string& options : { "{}", R"({"prompt":""})", R"({"prompt":1})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateTgImageGeneration(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"prompt":"blue square"})";
    for (const std::string& response_body : { R"({"data":[]})", R"({"created":0,"data":[{}]})",
        R"({"created":0,"data":[{"b64_json":1}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateTgImageGeneration(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, validates_textgen_openai_model_list_schema)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_key = "test-token";
    const hermit::public_api::HttpExecutor valid_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"id":"model-a","object":"model","created":0,"owned_by":"user"}]})",
            "application/json", false };
    } };
    EXPECT_NO_THROW(hermit::llm::ListOpenaiModels(cfg, valid_executor));
    const hermit::public_api::HttpExecutor empty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"list","data":[]})", "application/json", false };
    } };
    EXPECT_NO_THROW(hermit::llm::ListOpenaiModels(cfg, empty_executor));

    for (const std::string& body : std::vector<std::string>{
        R"({"object":"list","data":[{"id":"model-a"}]})", R"({"data":[]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListOpenaiModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, lists_lmstudio_models_through_openai_compatible_endpoint)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lmstudio";
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.api_key = "test-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::string body{ R"({"object":"list","data":[{"id":"publisher/model"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.host, "lmstudio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };

    EXPECT_EQ(hermit::llm::ListOpenaiModels(cfg, executor), body);

    const hermit::public_api::HttpExecutor empty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"list","data":[]})", "application/json", false };
    } };
    EXPECT_NO_THROW(hermit::llm::ListOpenaiModels(cfg, empty_executor));

    for (const std::string& invalid_body : std::vector<std::string>{
        R"({"data":[]})", R"({"object":"list","data":[{}]})", R"({"object":"list","data":[{"id":""}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListOpenaiModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, sends_lmstudio_legacy_rest_v0_chat_completions_contract)
{
    hermit::Config cfg;
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.api_key = "test-token";
    cfg.llm.chat_completions_target = "/api/v0/chat/completions";
    hermit::TgParameters parameters;
    parameters.openai_compatible = true;
    parameters.common.model = "granite-3.0-2b-instruct";
    parameters.common.max_tokens = 64;
    parameters.common.temperature = 0.7;
    const nlohmann::json messages{ nlohmann::json::array({
        { {"role", "system"}, {"content", "Always answer in rhymes."} },
        { {"role", "user"}, {"content", "Introduce yourself."} }
    }) };
    const std::string response{ R"({"id":"chatcmpl-example","object":"chat.completion","created":1731990317,"model":"granite-3.0-2b-instruct","choices":[{"index":0,"logprobs":null,"finish_reason":"stop","message":{"role":"assistant","content":"Hello in rhyme."}}],"usage":{"prompt_tokens":24,"completion_tokens":5,"total_tokens":29},"stats":{"tokens_per_second":51.4,"time_to_first_token":0.1,"generation_time":0.2,"stop_reason":"eosFound"},"model_info":{"arch":"granite","quant":"Q4_K_M","format":"gguf","context_length":4096},"runtime":{"name":"llama.cpp","version":"1.3.0","supported_formats":["gguf"]}})" };
    const hermit::public_api::HttpExecutor executor{ [&response, &messages](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v0/chat/completions");
        EXPECT_EQ(request.host, "lmstudio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        const nlohmann::json request_body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(request_body.at("model"), "granite-3.0-2b-instruct");
        EXPECT_EQ(request_body.at("messages"), messages);
        EXPECT_EQ(request_body.at("max_tokens"), 64);
        EXPECT_DOUBLE_EQ(request_body.at("temperature").get<double>(), 0.7);
        EXPECT_FALSE(request_body.at("stream").get<bool>());
        return hermit::public_api::HttpResponseData{ 200, response, "application/json", false };
    } };

    EXPECT_EQ(hermit::llm::SendChatCompletionsRequest(cfg, parameters, messages, executor), "Hello in rhyme.");
}

TEST(llm_backend_parameters, sends_lmstudio_legacy_rest_v0_completions_contract)
{
    hermit::Config cfg;
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.api_key = "test-token";
    cfg.llm.completions_target = "/api/v0/completions";
    cfg.tg.openai_compatible = true;
    cfg.tg.common.model = "granite-3.0-2b-instruct";
    cfg.tg.common.temperature = 0.7;
    cfg.tg.common.top_p = 0.9;
    cfg.tg.common.stop = { "\n" };
    cfg.tg.common.frequency_penalty = 0.2;
    cfg.tg.common.presence_penalty = 0.1;
    cfg.tg.common.seed = 17;
    const std::string prompt{ "the meaning of life is" };
    const std::string response{ R"({"id":"cmpl-example","object":"text_completion","created":1731990488,"model":"granite-3.0-2b-instruct","choices":[{"index":0,"text":" to find your purpose","logprobs":null,"finish_reason":"length"}],"usage":{"prompt_tokens":5,"completion_tokens":5,"total_tokens":10},"stats":{"tokens_per_second":57.6,"time_to_first_token":0.3,"generation_time":0.16,"stop_reason":"maxPredictedTokensReached"},"model_info":{"arch":"granite","quant":"Q4_K_M","format":"gguf","context_length":4096},"runtime":{"name":"llama.cpp","version":"1.3.0","supported_formats":["gguf"]}})" };
    const hermit::public_api::HttpExecutor executor{ [&response, &prompt](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v0/completions");
        EXPECT_EQ(request.host, "lmstudio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        const nlohmann::json request_body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(request_body.at("model"), "granite-3.0-2b-instruct");
        EXPECT_EQ(request_body.at("prompt"), prompt);
        EXPECT_EQ(request_body.at("max_tokens"), 16);
        EXPECT_DOUBLE_EQ(request_body.at("temperature").get<double>(), 0.7);
        EXPECT_DOUBLE_EQ(request_body.at("top_p").get<double>(), 0.9);
        EXPECT_EQ(request_body.at("stop"), nlohmann::json::array({ "\n" }));
        EXPECT_FALSE(request_body.at("stream").get<bool>());
        EXPECT_DOUBLE_EQ(request_body.at("frequency_penalty").get<double>(), 0.2);
        EXPECT_DOUBLE_EQ(request_body.at("presence_penalty").get<double>(), 0.1);
        EXPECT_EQ(request_body.at("seed"), 17);
        return hermit::public_api::HttpResponseData{ 200, response, "application/json", false };
    } };

    EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, prompt, cfg.tg, 16, executor), " to find your purpose");
}

TEST(llm_backend_parameters, lists_lmstudio_models_through_legacy_rest_v0_endpoint)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lmstudio";
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.models_target = "/api/v0/models";
    cfg.llm.api_key = "test-token";
    const std::string body{ R"({"object":"list","data":[{"id":"model-a","type":"llm","publisher":"publisher-a","arch":"llama","compatibility_type":"gguf","quantization":"Q4_K_M","state":"not-loaded","max_context_length":32768}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/v0/models");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };

    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), body);

    const hermit::public_api::HttpExecutor empty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"list","data":[]})", "application/json", false };
    } };
    EXPECT_NO_THROW(hermit::llm::ListModels(cfg, empty_executor));

    for (const std::string& invalid_body : std::vector<std::string>{
        R"({"data":[]})",
        R"({"object":"list","data":[{}]})",
        R"({"object":"list","data":[{"id":"model-a","type":"llm","publisher":"publisher-a","arch":"llama","compatibility_type":"gguf","quantization":"Q4_K_M","state":"not-loaded","max_context_length":"32768"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_optional_routes_with_their_json_bodies)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_key = "server-password";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    struct route_case
    {
        std::string path;
        std::string body;
        std::string response_body;
        std::string response_content_type;
    };
    const std::vector<route_case> requests{
        { "/api/extra/websearch", R"({"q":"local inference"})", "[]", "application/json" },
        { "/api/extra/multiplayer/status", R"({"senderbusy":false,"sender":"client-1"})",
            R"({"turn_major":1,"turn_minor":1,"idle":true,"data_format":""})", "application/json" },
        { "/api/extra/multiplayer/getstory", "", "base64_lzma_str", "text/plain" },
        { "/api/extra/multiplayer/setstory", R"({"full_update":true,"sender":"client-1","data_format":"kcpp_lzma_b64","data":"base64_lzma_str"})",
            R"({"success":true,"turn_major":2,"turn_minor":1,"idle":true,"data_format":"kcpp_lzma_b64"})", "application/json" },
        { "/api/extra/data/list", "", R"(["Saved Story 1","Saved Story 2", "", ""])", "application/json" },
        { "/api/extra/data/load", R"({"slot":"1"})",
            R"({"success":true,"data":{"title":"Untitled Story","format":"kcpp_lzma_b64","data":"base64_data"}})", "application/json" },
        { "/api/extra/data/save", R"({"slot":"1","format":"kcpp_lzma_b64","title":"test","data":"base64_data"})",
            R"({"success":true,"error":""})", "application/json" }
    };
    for (const route_case& route : requests)
    {
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.body;
        const hermit::public_api::HttpExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, route.path);
            if (route.body.empty()) EXPECT_TRUE(request.body.empty());
            else EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
            return hermit::public_api::HttpResponseData{ 200, route.response_body, route.response_content_type };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.body, route.response_body) << route.path;
        EXPECT_EQ(response.content_type, route.response_content_type) << route.path;
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_admin_and_mcp_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_key = "admin-password";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/api/admin/list_options";
    cfg.llm.api_content_type = "application/json";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::vector<std::tuple<std::string, std::string, std::string, std::string>> requests{
        { "GET", "/api/admin/list_options", "", R"(["file1.kcpps","file2.kcpps"])" },
        { "POST", "/api/admin/reload_config", R"({"filename":"unload_model"})", R"({"success":true})" },
        { "POST", "/api/admin/check_state", "", R"({"success":true,"old_states":[{"tokens":10,"size":128}],"new_state_size":256,"new_tokens":20})" },
        { "POST", "/api/admin/save_state", R"({"slot":0})", R"({"success":true,"new_state_size":256,"new_tokens":20})" },
        { "POST", "/api/admin/load_state", R"({"slot":0})", R"({"success":true,"new_tokens":20})" },
        { "POST", "/api/admin/clear_state", "", R"({"success":true})" }
    };
    for (const auto& [method, path, expected_body, response_body] : requests)
    {
        cfg.llm.api_method = method;
        cfg.llm.api_path = path;
        cfg.llm.api_options = expected_body;
        const hermit::public_api::HttpExecutor executor{ [&method, &path, &expected_body, &response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, method == "GET" ? hermit::public_api::HttpMethod::kGet : hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.body, expected_body);
            EXPECT_EQ(request.options.authorization, "Bearer admin-password");
            EXPECT_EQ(request.content_type, "application/json");
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << path;
        EXPECT_EQ(response.content_type, "application/json") << path;
        EXPECT_EQ(response.body, response_body) << path;
    }

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/mcp";
    cfg.llm.api_key = "server-password";
    const std::vector<std::pair<std::string, std::string>> mcp_requests{
        { R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"Hermit test","version":"1"}}})",
            R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2024-11-05","capabilities":{},"serverInfo":{"name":"KoboldCpp","version":"1"}}})" },
        { R"({"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}})",
            R"({"jsonrpc":"2.0","id":2,"result":{"tools":[]}})" },
        { R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"sample","arguments":{"value":"test"}}})",
            R"({"jsonrpc":"2.0","id":3,"result":{"content":[{"type":"text","text":"ok"}],"isError":false}})" }
    };
    for (const auto& [request_body, response_body] : mcp_requests)
    {
        cfg.llm.api_options = request_body;
        const hermit::public_api::HttpExecutor mcp_executor{ [&request_body, &response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/mcp");
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(request_body));
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.content_type, "application/json");
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        const hermit::public_api::HttpResponseData mcp_response{ hermit::llm::MakeApiRequest(cfg, mcp_executor) };
        EXPECT_EQ(mcp_response.status_code, 200);
        EXPECT_EQ(mcp_response.content_type, "application/json");
        EXPECT_EQ(mcp_response.body, response_body);
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_documentation_metadata_and_ui_get_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_method = "GET";
    cfg.llm.api_content_type.clear();
    const std::vector<std::tuple<std::string, std::string>> routes{
        { "/api", "application/json" },
        { "/docs", "text/html" },
        { "/v1", "text/html" },
        { "/props", "application/json" },
        { "/.well-known/serviceinfo", "application/json" },
        { "/", "text/html" },
        { "/noscript", "text/html" },
        { "/lcpp/", "text/html" },
        { "/sdui", "text/html" },
        { "/musicui", "text/html" },
        { "/manifest.json", "application/manifest+json" }
    };
    for (const auto& [path, content_type] : routes)
    {
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor executor{ [&path, &content_type](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, path);
            EXPECT_TRUE(request.body.empty());
            EXPECT_FALSE(request.options.authorization.has_value());
            EXPECT_TRUE(request.content_type.empty());
            const std::string body{ "response for " + path };
            return hermit::public_api::HttpResponseData{ 200, body, content_type };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << path;
        EXPECT_EQ(response.content_type, content_type) << path;
        EXPECT_EQ(response.body, "response for " + path) << path;
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_local_shutdown_route)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "127.0.0.1";
    cfg.llm.port = "5001";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/extra/shutdown";
    cfg.llm.api_options.clear();
    cfg.llm.api_content_type.clear();
    cfg.llm.api_key.clear();

    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "127.0.0.1");
        EXPECT_EQ(request.target, "/api/extra/shutdown");
        EXPECT_TRUE(request.body.empty());
        EXPECT_TRUE(request.content_type.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(response.status_code, 200);
    EXPECT_EQ(nlohmann::json::parse(response.body).at("success"), true);
    EXPECT_EQ(response.content_type, "application/json");
}

TEST(llm_backend_parameters, performs_backend_api_websocket_handshake_without_http_body)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "127.0.0.1";
    cfg.llm.port = "5001";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/ws?clientId=client-1";
    cfg.llm.api_key = "test-key";
    cfg.llm.api_headers = R"({"X-Trace":"trace-1"})";
    int handshake_count{};
    const hermit::public_api::WebsocketHandshakeExecutor executor{ [&handshake_count](const hermit::public_api::HttpRequestData& request)
    {
        ++handshake_count;
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "127.0.0.1");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/ws?clientId=client-1");
        EXPECT_TRUE(request.body.empty());
        EXPECT_TRUE(request.content_type.empty());
        EXPECT_EQ(request.options.authorization, "Bearer test-key");
        EXPECT_EQ(request.headers.at("X-Trace"), "trace-1");
    } };

    hermit::llm::PerformApiWebsocketHandshake(cfg, executor);

    EXPECT_EQ(handshake_count, 1);
    cfg.llm.api_options = "{}";
    EXPECT_THROW(hermit::llm::PerformApiWebsocketHandshake(cfg, executor), std::invalid_argument);
    cfg.llm.api_options.clear();
    cfg.llm.api_headers = R"({"Upgrade":"websocket"})";
    EXPECT_THROW(hermit::llm::PerformApiWebsocketHandshake(cfg, executor), std::invalid_argument);
    EXPECT_EQ(handshake_count, 1);
}

TEST(llm_backend_parameters, forwards_koboldcpp_legacy_request_and_a1111_catalog_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_content_type = "application/json";
    const std::string mp3_bytes{ "\x49\x44\x33", 3 };
    const std::string png_bytes{ "\x89PNG", 4 };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        if (request.target == "/request")
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"text":"hello","max":32})"));
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.content_type, "application/json");
            return hermit::public_api::HttpResponseData{ 200, R"({"data":{"seqs":["reply"]}})", "application/json" };
        }
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.content_type, "application/json");
        if (request.target == "/sdapi/v1/sd-models")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"title":"stable_diffusion","model_name":"stable_diffusion","hash":"8888888888","sha256":"8888888888888888888888888888888888888888888888888888888888888888","filename":"model.safetensors","Config":null}])",
                "application/json" };
        }
        if (request.target == "/sdapi/v1/options")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"({"samples_format":"png","sd_model_checkpoint":"stable_diffusion"})", "application/json" };
        }
        if (request.target == "/sdapi/v1/samplers")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"name":"Euler a","aliases":["k_euler_a","k_euler_ancestral"],"options":{}}])", "application/json" };
        }
        if (request.target == "/sdapi/v1/loras")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"name":"example-lora","path":"loras/example-lora.safetensors"}])", "application/json" };
        }
        if (request.target == "/sdapi/v1/upscalers")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"name":"ESRGAN","model_name":"ESRGAN","model_path":"models/upscaler.pth","model_url":null,"scale":4}])",
                "application/json" };
        }
        if (request.target == "/sdapi/v1/schedulers")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"name":"Euler","label":"Euler"}])", "application/json" };
        }
        EXPECT_EQ(request.target, "/sdapi/v1/latent-upscale-modes");
        return hermit::public_api::HttpResponseData{ 200, R"([])", "application/json" };
    } };

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/request";
    cfg.llm.api_key = "server-password";
    cfg.llm.api_options = R"({"text":"hello","max":32})";
    const hermit::public_api::HttpResponseData legacy_response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(legacy_response.status_code, 200);
    EXPECT_EQ(legacy_response.content_type, "application/json");
    EXPECT_EQ(nlohmann::json::parse(legacy_response.body), nlohmann::json::parse(R"({"data":{"seqs":["reply"]}})"));

    cfg.llm.api_method = "GET";
    cfg.llm.api_key.clear();
    cfg.llm.api_options.clear();
    struct CatalogRoute
    {
        std::string path;
        std::string expected_body;
    };
    const std::vector<CatalogRoute> routes{
        { "/sdapi/v1/sd-models",
            R"([{"title":"stable_diffusion","model_name":"stable_diffusion","hash":"8888888888","sha256":"8888888888888888888888888888888888888888888888888888888888888888","filename":"model.safetensors","Config":null}])" },
        { "/sdapi/v1/options", R"({"samples_format":"png","sd_model_checkpoint":"stable_diffusion"})" },
        { "/sdapi/v1/samplers", R"([{"name":"Euler a","aliases":["k_euler_a","k_euler_ancestral"],"options":{}}])" },
        { "/sdapi/v1/schedulers", R"([{"name":"Euler","label":"Euler"}])" },
        { "/sdapi/v1/loras", R"([{"name":"example-lora","path":"loras/example-lora.safetensors"}])" },
        { "/sdapi/v1/upscalers",
            R"([{"name":"ESRGAN","model_name":"ESRGAN","model_path":"models/upscaler.pth","model_url":null,"scale":4}])" },
        { "/sdapi/v1/latent-upscale-modes", "[]" }
    };
    for (const CatalogRoute& route : routes)
    {
        cfg.llm.api_path = route.path;
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << route.path;
        EXPECT_EQ(nlohmann::json::parse(response.body), nlohmann::json::parse(route.expected_body)) << route.path;
        EXPECT_EQ(response.content_type, "application/json") << route.path;
    }
}

TEST(llm_backend_parameters, forwards_documented_koboldcpp_route_aliases_without_rewriting_paths)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_content_type = "application/json";
    const std::string mp3_bytes{ "\x49\x44\x33", 3 };
    const std::string png_bytes{ "\x89PNG", 4 };
    const std::string audio_multipart{
        "--kc-audio\r\nContent-Disposition: form-data; name=\"file\"; filename=\"sample.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\nfake-wav-data\r\n--kc-audio\r\n"
        "Content-Disposition: form-data; name=\"language\"\r\n\r\nen\r\n--kc-audio--\r\n" };
    const hermit::filesystem::FileReader audio_reader{ [&audio_multipart](const std::filesystem::path&, std::ios_base::openmode)
    {
        return audio_multipart;
    } };
    struct AliasRequest
    {
        std::string method;
        std::string path;
        std::string body;
        bool needs_password;
        bool is_multipart{};
    };
    const std::vector<AliasRequest> aliases{
        { "POST", "/api/latest/generate", R"({"prompt":"hello"})", true },
        { "POST", "/api/extra/Tokenize", R"({"prompt":"hello"})", true },
        { "POST", "/v1/completion", R"({"model":"m","prompt":"hello"})", true },
        { "POST", "/Completions", R"({"model":"m","prompt":"hello"})", true },
        { "POST", "/chat/Completions", R"({"model":"m","messages":[{"role":"user","content":"hello"}]})", true },
        { "POST", "/responses", R"({"model":"m","input":"hello"})", true },
        { "GET", "/api/latest/model", "", true },
        { "GET", "/api/latest/config/max_length", "", false },
        { "GET", "/api/latest/config/max_context_length", "", false },
        { "GET", "/api/latest/info/version", "", false },
        { "GET", "/models", "", false },
        { "POST", "/audio/transcriptions", "", true, true },
        { "POST", "/audio/speech", R"({"model":"m","input":"hello","voice":"alloy"})", true },
        { "GET", "/audio/voices", "", false },
        { "POST", "/images/generations", R"({"prompt":"hello"})", false },
        { "POST", "/messages", R"({"model":"m","max_tokens":8,"messages":[{"role":"user","content":"hello"}]})", true },
        { "GET", "/view.png", "", false },
        { "GET", "/api/view", "", false },
        { "GET", "/view_image", "", false },
        { "GET", "/api/history", "", false }
    };
    for (const AliasRequest& alias : aliases)
    {
        cfg.llm.api_method = alias.method;
        cfg.llm.api_path = alias.path;
        cfg.llm.api_options = alias.body;
        cfg.llm.api_body_file = alias.is_multipart ? "audio-form.bin" : "";
        cfg.llm.api_content_type = alias.is_multipart ? "multipart/form-data; boundary=kc-audio"
            : (alias.body.empty() ? "" : "application/json");
        cfg.llm.api_key = alias.needs_password ? "server-password" : "";
        const hermit::public_api::HttpExecutor executor{ [&alias, &mp3_bytes, &png_bytes, &audio_multipart](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.target, alias.path);
            EXPECT_EQ(request.method, alias.method == "GET" ? hermit::public_api::HttpMethod::kGet : hermit::public_api::HttpMethod::kPost);
            if (alias.is_multipart) EXPECT_EQ(request.body, audio_multipart);
            else if (alias.body.empty()) EXPECT_TRUE(request.body.empty());
            else EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(alias.body));
            EXPECT_EQ(request.content_type, alias.is_multipart ? "multipart/form-data; boundary=kc-audio"
                : (alias.body.empty() ? "" : "application/json"));
            EXPECT_EQ(request.options.authorization.has_value(), alias.needs_password);
            if (alias.needs_password) EXPECT_EQ(request.options.authorization, "Bearer server-password");
            if (alias.path == "/audio/speech")
            {
                return hermit::public_api::HttpResponseData{ 200, mp3_bytes, "audio/mpeg", true };
            }
            if (alias.path == "/view.png" || alias.path == "/api/view" || alias.path == "/view_image")
            {
                return hermit::public_api::HttpResponseData{ 200, png_bytes, "image/png", true };
            }
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor, audio_reader) };
        EXPECT_EQ(response.status_code, 200) << alias.path;
        if (alias.path == "/audio/speech")
        {
            EXPECT_EQ(response.body, mp3_bytes) << alias.path;
            EXPECT_EQ(response.content_type, "audio/mpeg") << alias.path;
            EXPECT_TRUE(response.is_binary) << alias.path;
        }
        else if (alias.path == "/view.png" || alias.path == "/api/view" || alias.path == "/view_image")
        {
            EXPECT_EQ(response.body, png_bytes) << alias.path;
            EXPECT_EQ(response.content_type, "image/png") << alias.path;
            EXPECT_TRUE(response.is_binary) << alias.path;
        }
        else
        {
            EXPECT_EQ(response.body, "{}") << alias.path;
            EXPECT_EQ(response.content_type, "application/json") << alias.path;
            EXPECT_FALSE(response.is_binary) << alias.path;
        }
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_a1111_progress_and_comfyui_metadata_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_method = "GET";
    cfg.llm.api_content_type.clear();
    struct RouteCase
    {
        std::string path;
        std::string response_body;
    };
    const std::string progress_response{
        R"({"progress":0.5,"eta_relative":2.0,"state":{"job_count":1,"job_no":0,"sampling_step":5,"sampling_steps":10,"interrupted":false,"skipped":false},"current_image":null,"textinfo":"step 5/10"})" };
    const std::vector<RouteCase> routes{
        { "/sdapi/v1/progress", progress_response },
        { "/sdapi/v1/progress?skip_current_image=true", progress_response },
        { "/sdapi/v1/progress?genkey=gen-1&skip_current_image=true", progress_response },
        { "/sdapi/v1/get_last.json?genkey=gen-1",
            R"({"images":["aW1hZ2U="],"parameters":{"prompt":"kobold"},"info":"{}"})" },
        { "/ping", "{}" },
        { "/system_stats", R"({"system":{},"devices":[]})" },
        { "/object_info", "{}" },
        { "/models/checkpoints", R"(["model.safetensors"])" },
        { "/api/models/checkpoints", R"(["model.safetensors"])" },
        { "/models/loras", R"(["detailer.safetensors"])" },
        { "/api/models/loras", R"(["detailer.safetensors"])" }
    };
    for (const RouteCase& route : routes)
    {
        cfg.llm.api_path = route.path;
        const hermit::public_api::HttpExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, route.path);
            EXPECT_TRUE(request.body.empty());
            EXPECT_FALSE(request.options.authorization.has_value());
            EXPECT_TRUE(request.content_type.empty());
            return hermit::public_api::HttpResponseData{ 200, route.response_body, "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << route.path;
        if (route.response_body.starts_with('{') || route.response_body.starts_with('['))
        {
            EXPECT_EQ(nlohmann::json::parse(response.body), nlohmann::json::parse(route.response_body)) << route.path;
        }
        else
        {
            EXPECT_EQ(response.body, route.response_body) << route.path;
        }
        EXPECT_EQ(response.content_type, "application/json") << route.path;
    }

    cfg.llm.api_path = "/sdapi/v1/get_last.json?genkey=not-cached";
    const hermit::public_api::HttpExecutor missing_result_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/sdapi/v1/get_last.json?genkey=not-cached");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 404, "{}", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, missing_result_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, forwards_koboldcpp_xtts_settings_and_legacy_voice_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    const std::vector<std::tuple<std::string, std::string, std::string>> routes{
        { "GET", "/get_tts_settings", "" },
        { "POST", "/set_tts_settings", R"({"speed":1.0})" },
        { "GET", "/voice/check", "" },
        { "GET", "/voice/speakers", "" },
        { "GET", "/voice/vits", "" }
    };
    for (const auto& [method, path, body] : routes)
    {
        cfg.llm.api_method = method;
        cfg.llm.api_path = path;
        cfg.llm.api_options = body;
        cfg.llm.api_content_type = body.empty() ? "" : "application/json";
        const hermit::public_api::HttpExecutor executor{ [&method, &path, &body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, method == "GET" ? hermit::public_api::HttpMethod::kGet : hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.body, body);
            EXPECT_FALSE(request.options.authorization.has_value());
            const std::string response_body{ "response for " + path };
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.body, "response for " + path) << path;
        EXPECT_EQ(response.content_type, "application/json") << path;
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_audio_embedding_music_and_speaker_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_key = "server-password";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    struct route_case
    {
        std::string path;
        std::string request_body;
        std::string response_body;
        std::string response_content_type;
        bool is_binary{};
    };
    const std::vector<route_case> json_requests{
        { "/api/extra/transcribe", R"({"audio_data":"AQID","langcode":"en","prompt":"greeting","suppress_non_speech":true})",
            R"({"text":"hello"})", "application/json", false },
        { "/api/extra/music/transcribe", R"({"audio_data":"AQID","langcode":"en","prompt":"piano","suppress_non_speech":true})",
            R"({"text":"C D E","abc":"X:1\nK:C\nCDE|"})", "application/json", false },
        { "/api/extra/tts", R"({"input":"hello","language":"en","response_format":"mp3"})",
            std::string{ "\x49\x44\x33", 3 }, "audio/mpeg", true },
        { "/api/extra/embeddings", R"({"input":"hello world","truncate":true})",
            R"({"object":"list","data":[{"object":"embedding","index":0,"embedding":[0.1,0.2]}],"model":"embedmodel","usage":{"prompt_tokens":2,"total_tokens":2}})",
            "application/json", false },
        { "/api/extra/music/prepare", R"({"caption":"calm piano","lyrics":"","duration":8,"gen_codes":true})",
            R"({"caption":"calm piano","lyrics":"","bpm":90,"duration":8,"keyscale":"C major","timesignature":"4/4","vocal_language":"en","seed":1})",
            "application/json", false },
        { "/api/extra/music/generate", R"({"caption":"calm piano","lyrics":"","duration":8,"bpm":90,"seed":1})",
            std::string{ "\x52\x49\x46\x46", 4 }, "audio/wav", true }
    };
    for (const route_case& route : json_requests)
    {
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        cfg.llm.api_body_file.clear();
        cfg.llm.api_content_type = "application/json";
        const hermit::public_api::HttpExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
            return hermit::public_api::HttpResponseData{ 200, route.response_body, route.response_content_type, route.is_binary };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.body, route.response_body) << route.path;
        EXPECT_EQ(response.content_type, route.response_content_type) << route.path;
        EXPECT_EQ(response.is_binary, route.is_binary) << route.path;
    }

    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/api/extra/speakers_list";
    cfg.llm.api_options.clear();
    cfg.llm.api_content_type.clear();
    cfg.llm.api_key.clear();
    const hermit::public_api::HttpExecutor speakers_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/extra/speakers_list");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"(["kobo","cheery","sleepy","shouty","chatty"])", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, speakers_executor).body, R"(["kobo","cheery","sleepy","shouty","chatty"])");

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/extra/transcribe";
    cfg.llm.api_body_file = "audio.wav";
    cfg.llm.api_content_type = "multipart/form-data; boundary=hermit-test";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios::openmode)
    {
        return std::string{ "--hermit-test\r\nContent-Disposition: form-data; name=\"file\"; filename=\"audio.wav\"\r\n\r\n" }
            + std::string{ "\x01\x02\x03", 3 } + "\r\n--hermit-test--\r\n";
    } };
    const hermit::public_api::HttpExecutor multipart_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/extra/transcribe");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=hermit-test");
        EXPECT_NE(request.body.find(std::string{ "\x01\x02\x03", 3 }), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"hello"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, multipart_executor, reader).body, R"({"text":"hello"})");

    cfg.llm.api_body_file.clear();
    cfg.llm.api_content_type.clear();
    const hermit::public_api::HttpExecutor audio_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, std::string{ "\x52\x49\x46\x46", 4 }, "audio/wav" };
    } };
    const hermit::public_api::HttpResponseData audio_response{ hermit::llm::MakeApiRequest(cfg, audio_executor) };
    const std::string expected_audio{ "\x52\x49\x46\x46", 4 };
    EXPECT_EQ(audio_response.body, expected_audio);
    EXPECT_EQ(audio_response.content_type, "audio/wav");
}

TEST(llm_backend_parameters, forwards_koboldcpp_openai_routes_with_route_specific_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_key = "server-password";
    cfg.llm.api_content_type = "application/json";
    const std::vector<std::pair<std::string, std::string>> protected_json_routes{
        { "/v1/completions", R"({"model":"koboldcpp/model","prompt":"hello"})" },
        { "/v1/chat/completions", R"({"model":"koboldcpp/model","messages":[{"role":"user","content":"hello"}]})" },
        { "/v1/responses", R"({"model":"koboldcpp/model","input":"hello"})" },
        { "/v1/embeddings", R"({"model":"koboldcpp/embeddings","input":"hello","encoding_format":"base64"})" },
        { "/v1/audio/speech", R"({"model":"tts","input":"hello","response_format":"mp3"})" }
    };
    for (const auto& [path, expected_body] : protected_json_routes)
    {
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = path;
        cfg.llm.api_options = expected_body;
        const hermit::public_api::HttpExecutor executor{ [&path, &expected_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(expected_body));
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << path;
        EXPECT_EQ(response.content_type, "application/json") << path;
        EXPECT_EQ(response.body, "{}") << path;
    }

    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "multipart/form-data; boundary=audio";
    cfg.llm.api_options.clear();
    cfg.llm.api_body_file = "audio-form.bin";
    const std::string transcription_body{
        "--audio\r\nContent-Disposition: form-data; name=\"file\"; filename=\"sample.wav\"\r\nContent-Type: audio/wav\r\n\r\n"
        + std::string{ "\x52\x49\x46\x46", 4 } + "\r\n--audio\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\nwhisper-1"
        "\r\n--audio\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\nen"
        "\r\n--audio\r\nContent-Disposition: form-data; name=\"prompt\"\r\n\r\ngreeting"
        "\r\n--audio\r\nContent-Disposition: form-data; name=\"transcript\"\r\n\r\nhello"
        "\r\n--audio\r\nContent-Disposition: form-data; name=\"return_timestamps\"\r\n\r\ntrue\r\n--audio--\r\n" };
    const hermit::filesystem::FileReader audio_reader{ [&transcription_body](const std::filesystem::path&, std::ios::openmode)
    {
        return transcription_body;
    } };
    for (const std::string& path : { "/v1/audio/transcriptions", "/audio/transcriptions" })
    {
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor transcription_executor{ [&transcription_body, &path](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.content_type, "multipart/form-data; boundary=audio");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.body, transcription_body);
            return hermit::public_api::HttpResponseData{ 200, R"({"text":"hello","words":[{"word":"hello","start":0,"end":1}]})", "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, transcription_executor, audio_reader) };
        EXPECT_EQ(response.body, R"({"text":"hello","words":[{"word":"hello","start":0,"end":1}]})") << path;
    }

    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/v1/models";
    cfg.llm.api_options.clear();
    cfg.llm.api_body_file.clear();
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_key.clear();
    const hermit::public_api::HttpExecutor public_get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"id":"model"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, public_get_executor).status_code, 200);

    cfg.llm.api_path = "/v1/audio/voices";
    const hermit::public_api::HttpExecutor voices_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/audio/voices");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"ok","voices":["alloy","random"]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, voices_executor).body, R"({"status":"ok","voices":["alloy","random"]})");

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/audio/speech";
    cfg.llm.api_key = "server-password";
    cfg.llm.api_options = R"({"model":"tts","input":"hello","voice":"alloy","response_format":"mp3"})";
    cfg.llm.api_content_type = "application/json";
    const std::string speech_bytes{ "\x49\x44\x33", 3 };
    const hermit::public_api::HttpExecutor speech_executor{ [&speech_bytes](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/speech");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("response_format"), "mp3");
        return hermit::public_api::HttpResponseData{ 200, speech_bytes, "audio/mpeg", true };
    } };
    const hermit::public_api::HttpResponseData speech_response{ hermit::llm::MakeApiRequest(cfg, speech_executor) };
    EXPECT_EQ(speech_response.body, speech_bytes);
    EXPECT_EQ(speech_response.content_type, "audio/mpeg");
    EXPECT_TRUE(speech_response.is_binary);

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/images/generations";
    cfg.llm.api_key.clear();
    cfg.llm.api_options.clear();
    cfg.llm.api_options = R"({"prompt":"a blue square","size":"512x512","response_format":"b64_json"})";
    const hermit::public_api::HttpExecutor public_post_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/generations");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(nlohmann::json::parse(request.body).at("response_format"), "b64_json");
        return hermit::public_api::HttpResponseData{ 200, R"({"created":1710000000,"data":[{"b64_json":"aW1hZ2U="}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, public_post_executor).status_code, 200);

    cfg.llm.api_path = "/v1/images/edits";
    cfg.llm.api_options.clear();
    cfg.llm.api_body_file = "image-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=edit";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios::openmode)
    {
        return std::string{ "--edit\r\nContent-Disposition: form-data; name=\"image\"; filename=\"source.png\"\r\nContent-Type: image/png\r\n\r\n" }
            + std::string{ "\x89PNG", 4 } + "\r\n--edit\r\nContent-Disposition: form-data; name=\"mask\"; filename=\"mask.png\"\r\nContent-Type: image/png\r\n\r\n"
            + std::string{ "\x89PNG", 4 } + "\r\n--edit\r\nContent-Disposition: form-data; name=\"prompt\"\r\n\r\nedit this"
            "\r\n--edit\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\nkcpp"
            "\r\n--edit\r\nContent-Disposition: form-data; name=\"size\"\r\n\r\n512x512"
            "\r\n--edit\r\nContent-Disposition: form-data; name=\"response_format\"\r\n\r\nb64_json\r\n--edit--\r\n";
    } };
    const hermit::public_api::HttpExecutor edit_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/images/edits");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=edit");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_NE(request.body.find(std::string{ "\x89PNG", 4 }), std::string::npos);
        EXPECT_NE(request.body.find("name=\"prompt\""), std::string::npos);
        EXPECT_NE(request.body.find("name=\"mask\""), std::string::npos);
        EXPECT_NE(request.body.find("name=\"response_format\""), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, R"({"created":1710000000,"data":[{"b64_json":"ZWRpdGVk"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, edit_executor, reader).body, R"({"created":1710000000,"data":[{"b64_json":"ZWRpdGVk"}]})");

    cfg.llm.api_path = "/images/edits";
    const hermit::public_api::HttpExecutor edit_alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/images/edits");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=edit");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_NE(request.body.find(std::string{ "\x89PNG", 4 }), std::string::npos);
        EXPECT_NE(request.body.find("name=\"prompt\""), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, R"({"created":1710000000,"data":[{"b64_json":"ZWRpdGVk"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, edit_alias_executor, reader).status_code, 200);
}

TEST(llm_backend_parameters, streams_koboldcpp_openai_routes_with_their_sse_framing)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_key = "server-password";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    struct stream_case
    {
        std::string path;
        std::string request_body;
        std::vector<std::string> chunks;
    };
    const std::vector<stream_case> routes{
        { "/v1/completions", R"({"model":"kcpp","prompt":"hello","stream":true})",
            { "data: {\"id\":\"cmpl-1\",\"object\":\"text_completion\",\"choices\":[{\"text\":\" world\",\"index\":0,\"finish_reason\":null}]}\n\n",
                "data: [DONE]\n\n" } },
        { "/v1/chat/completions", R"({"model":"kcpp","messages":[{"role":"user","content":"hello"}],"stream":true})",
            { "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"delta\":{\"content\":\"world\"},\"index\":0,\"finish_reason\":null}]}\n\n",
                "data: [DONE]\n\n" } },
        { "/v1/responses", R"({"model":"kcpp","input":"hello","stream":true})",
            { "event: response.created\ndata: {\"type\":\"response.created\"}\n\n",
                "event: response.output_text.delta\ndata: {\"type\":\"response.output_text.delta\",\"delta\":\"world\"}\n\n",
                "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" } }
    };
    for (const stream_case& route : routes)
    {
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        cfg.llm.api_content_type = "application/json";
        std::string received;
        const hermit::public_api::HttpStreamExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
            for (const std::string& chunk : route.chunks) EXPECT_TRUE(handler(chunk));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
        std::string expected;
        for (const std::string& chunk : route.chunks) expected += chunk;
        EXPECT_EQ(response.content_type, "text/event-stream") << route.path;
        EXPECT_EQ(received, expected) << route.path;
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_anthropic_and_ollama_compatibility_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "11434";
    cfg.llm.api_key = "server-password";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 12;

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/messages";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"model":"koboldcpp/model","max_tokens":32,"messages":[{"role":"user","content":"hello"}],"stream":true})";
    cfg.llm.api_headers = R"({"anthropic-version":"2023-06-01"})";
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
        cfg.llm.api_headers.clear();
        const bool protected_route{ path != "/api/show" };
        cfg.llm.api_key = protected_route ? "server-password" : "";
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
    cfg.llm.api_key.clear();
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

    cfg.llm.api_key = "server-password";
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
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "ollama-host";
    cfg.llm.port = "11434";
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

TEST(llm_backend_parameters, forwards_koboldcpp_a1111_comfyui_and_xtts_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_key.clear();
    cfg.llm.api_content_type = "application/json";
    struct public_post_route
    {
        std::string path;
        std::string request_body;
        std::string response_body;
        std::string response_content_type;
    };
    const std::string xtts_wav_response{ "RIFF\x04\0\0\0WAVE", 12 };
    const std::vector<public_post_route> public_post_routes{
        { "/sdapi/v1/txt2img", R"({"prompt":"blue square","steps":2})",
            R"({"images":["aW1hZ2U="],"parameters":{},"info":"{}","animated":false,"extra_data":"","final_frame":""})", "application/json" },
        { "/sdapi/v1/img2img", R"({"prompt":"blue square","init_images":["aW1hZ2U="]})",
            R"({"images":["aW1hZ2U="],"parameters":{},"info":"{}","animated":false,"extra_data":"","final_frame":""})", "application/json" },
        { "/sdapi/v1/upscale", R"({"image":"aW1hZ2U=","upscaling_resize":2})",
            R"({"html_info":"","image":"aW1hZ2U="})", "application/json" },
        { "/sdapi/v1/extra-single-image", R"({"image":"aW1hZ2U=","upscaler_1":"Lanczos","upscaling_resize":2})",
            R"({"html_info":"","image":"aW1hZ2U="})", "application/json" },
        { "/sdapi/v1/interrogate", R"({"image":"aW1hZ2U=","model":"clip"})",
            R"({"caption":"A blue square."})", "application/json" },
        { "/prompt", R"({"prompt":{"1":{"class_type":"EmptyLatentImage","inputs":{"width":512,"height":512}}},"client_id":"test-client"})",
            R"({"prompt_id":"job-1","number":1,"node_errors":{}})", "application/json" },
        { "/tts_to_audio", R"({"text":"Hello","speaker_id":"speaker-1","language":"en"})", xtts_wav_response, "audio/wav" },
        { "/tts_to_audio", R"({"text":"Hello","speaker_id":"speaker-1","language":"en","response_format":"mp3"})",
            std::string{ "\x49\x44\x33", 3 }, "audio/mpeg" }
    };
    for (const public_post_route& route : public_post_routes)
    {
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        const hermit::public_api::HttpExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_FALSE(request.options.authorization.has_value());
            return hermit::public_api::HttpResponseData{ 200, route.response_body, route.response_content_type };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << route.path;
        EXPECT_EQ(response.content_type, route.response_content_type) << route.path;
        EXPECT_EQ(response.body, route.response_body) << route.path;
    }

    cfg.llm.api_path = "/upload/image";
    cfg.llm.api_options.clear();
    cfg.llm.api_body_file = "image-upload.multipart";
    cfg.llm.api_content_type = "multipart/form-data; boundary=upload";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios::openmode)
    {
        return std::string{ "--upload\r\nContent-Disposition: form-data; name=\"image\"; filename=\"input.png\"\r\n\r\n" }
            + std::string{ "\x89PNG", 4 } + "\r\n--upload--\r\n";
    } };
    const hermit::public_api::HttpExecutor upload_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/upload/image");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=upload");
        EXPECT_NE(request.body.find(std::string{ "\x89PNG", 4 }), std::string::npos);
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"name":"input.png","subfolder":"","type":"input"})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData upload_response{ hermit::llm::MakeApiRequest(cfg, upload_executor, reader) };
    EXPECT_EQ(upload_response.status_code, 200);
    EXPECT_EQ(upload_response.content_type, "application/json");
    EXPECT_EQ(upload_response.body, R"({"name":"input.png","subfolder":"","type":"input"})");

    cfg.llm.api_path = "/api/upload/image";
    const hermit::public_api::HttpExecutor upload_alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/upload/image");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=upload");
        EXPECT_NE(request.body.find(std::string{ "\x89PNG", 4 }), std::string::npos);
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"name":"input.png"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, upload_alias_executor, reader).status_code, 200);

    cfg.llm.api_body_file.clear();
    cfg.llm.api_options.clear();
    cfg.llm.api_content_type.clear();
    const std::vector<std::pair<std::string, std::string>> public_get_routes{
        { "GET", "/view?filename=image.png&type=output" }, { "GET", "/history" }, { "GET", "/speakers_list" }
    };
    const std::string expected_image{ "\x89PNG", 4 };
    for (const auto& route : public_get_routes)
    {
        cfg.llm.api_method = route.first;
        cfg.llm.api_path = route.second;
        const hermit::public_api::HttpExecutor executor{ [&route, &expected_image](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, route.second);
            EXPECT_FALSE(request.options.authorization.has_value());
            const bool image_response{ route.second.starts_with("/view") };
            const std::string response_body{ image_response ? expected_image :
                route.second == "/speakers_list" ? R"(["speaker-1"])" : "{}" };
            return hermit::public_api::HttpResponseData{ 200,
                response_body, image_response ? "image/png" : "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << route.second;
        EXPECT_EQ(response.content_type, route.second.starts_with("/view") ? "image/png" : "application/json") << route.second;
        if (route.second.starts_with("/view")) EXPECT_EQ(response.body, expected_image);
        else if (route.second == "/speakers_list") EXPECT_EQ(response.body, R"(["speaker-1"])");
        else EXPECT_EQ(response.body, "{}");
    }

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/extra/tts";
    cfg.llm.api_key = "server-password";
    const hermit::public_api::HttpExecutor tts_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/extra/tts");
        EXPECT_TRUE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, "WAVE", "audio/wav" };
    } };
    const hermit::public_api::HttpResponseData tts_response{ hermit::llm::MakeApiRequest(cfg, tts_executor) };
    EXPECT_EQ(tts_response.body, "WAVE");
    EXPECT_EQ(tts_response.content_type, "audio/wav");
}

TEST(llm_backend_parameters, streams_generic_backend_api_request_and_preserves_headers)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "127.0.0.1";
    cfg.llm.port = "5000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/chat/completions";
    cfg.llm.api_options = R"({"model":"loaded","messages":[{"role":"user","content":"hello"}],"stream":true,"stream_options":{"include_usage":true}})";
    cfg.llm.api_key = "test-key";
    cfg.llm.api_headers = R"({"X-Trace":"trace-1"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    std::string received;
    const std::vector<std::string> chunks{
        "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\",\"content\":\"\"},\"finish_reason\":null}]}\n\n",
        "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n",
        "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n",
        "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"loaded\",\"choices\":[],\"usage\":{\"prompt_tokens\":1,\"completion_tokens\":1,\"total_tokens\":2}}\n\n",
        "data: [DONE]\n\n"
    };
    std::string expected_stream;
    for (const std::string& chunk : chunks) expected_stream += chunk;
    const hermit::public_api::HttpStreamExecutor executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions");
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("stream"), true);
        EXPECT_EQ(body.at("stream_options").at("include_usage"), true);
        EXPECT_EQ(request.options.authorization, "Bearer test-key");
        EXPECT_EQ(request.headers.at("X-Trace"), "trace-1");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        for (const std::string& chunk : chunks) EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
    EXPECT_EQ(response.content_type, "text/event-stream");
    EXPECT_EQ(received, expected_stream);
}

TEST(llm_backend_parameters, forwards_textgen_chat_tool_calls_and_tool_stream_deltas_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/chat/completions";
    cfg.llm.api_key = "test-token";
    cfg.llm.api_options = R"({"model":"loaded","messages":[{"role":"user","content":"weather in Tokyo"},{"role":"assistant","content":null,"tool_calls":[{"id":"call_previous","type":"function","function":{"name":"get_weather","arguments":"{\"city\":\"Tokyo\"}"}}]},{"role":"tool","tool_call_id":"call_previous","name":"get_weather","content":"Sunny"}],"tools":[{"type":"function","function":{"name":"get_weather","description":"Get weather","parameters":{"type":"object","properties":{"city":{"type":"string"}},"required":["city"]}}}],"tool_choice":{"type":"function","function":{"name":"get_weather"}}})";
    const nlohmann::json request_body{ nlohmann::json::parse(cfg.llm.api_options) };
    const std::string response_body{ R"({"id":"chatcmpl-tools","object":"chat.completion","created":1,"model":"loaded","choices":[{"index":0,"message":{"role":"assistant","content":null,"tool_calls":[{"id":"call_1","type":"function","function":{"name":"get_weather","arguments":"{\"city\":\"Tokyo\"}"}}]},"finish_reason":"tool_calls"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&request_body, &response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(nlohmann::json::parse(request.body), request_body);
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(response.body, response_body);
    EXPECT_EQ(nlohmann::json::parse(response.body).at("choices").at(0).at("finish_reason"), "tool_calls");

    cfg.llm.api_options = request_body.dump();
    const std::vector<std::string> chunks{
        "data: {\"id\":\"chatcmpl-tools\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_1\",\"type\":\"function\",\"function\":{\"name\":\"get_weather\",\"arguments\":\"{\\\"city\\\":\"}}]},\"finish_reason\":null}]}\n\n",
        "data: {\"id\":\"chatcmpl-tools\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"Tokyo\\\"}\"}}]},\"finish_reason\":null}]}\n\n",
        "data: {\"id\":\"chatcmpl-tools\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n",
        "data: [DONE]\n\n"
    };
    std::string expected_stream;
    for (const std::string& chunk : chunks) expected_stream += chunk;
    std::string received;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&chunks, &request_body](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(nlohmann::json::parse(request.body), request_body);
        for (const std::string& chunk : chunks) EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamResponseData stream_response{ hermit::llm::StreamApiRequest(cfg, stream_executor, handler) };
    EXPECT_EQ(stream_response.content_type, "text/event-stream");
    EXPECT_EQ(received, expected_stream);
}

TEST(llm_backend_parameters, preserves_textgen_tool_choice_string_values_without_tools)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/chat/completions";
    const std::vector<std::string> tool_choices{ "auto", "none", "required" };
    for (const std::string& tool_choice : tool_choices)
    {
        const nlohmann::json request_body{
            { "model", "loaded" },
            { "messages", nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} }) },
            { "tool_choice", tool_choice }
        };
        cfg.llm.api_options = request_body.dump();
        const hermit::public_api::HttpExecutor executor{ [&request_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/v1/chat/completions");
            EXPECT_EQ(nlohmann::json::parse(request.body), request_body);
            return hermit::public_api::HttpResponseData{ 200, R"({"choices":[]})", "application/json" };
        } };

        EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, executor).body, R"({"choices":[]})") << tool_choice;
    }
}

TEST(llm_backend_parameters, streams_textgen_openai_completions_route)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "127.0.0.1";
    cfg.llm.port = "5000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_options = R"({"model":"loaded","prompt":"hello","stream":true,"stream_options":{"include_usage":true}})";
    cfg.llm.api_key = "api-key";
    std::string received;
    const std::vector<std::string> chunks{
        "data: {\"id\":\"cmpl-1\",\"object\":\"text_completion\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"text\":\"hello\",\"index\":0,\"finish_reason\":null}]}\n\n",
        "data: {\"id\":\"cmpl-1\",\"object\":\"text_completion\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"text\":\"\",\"index\":0,\"finish_reason\":\"stop\"}]}\n\n",
        "data: {\"id\":\"cmpl-1\",\"object\":\"text_completion\",\"created\":1,\"model\":\"loaded\",\"choices\":[],\"usage\":{\"prompt_tokens\":1,\"completion_tokens\":1,\"total_tokens\":2}}\n\n",
        "data: [DONE]\n\n"
    };
    std::string expected_stream;
    for (const std::string& chunk : chunks) expected_stream += chunk;
    const hermit::public_api::HttpStreamExecutor executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/completions");
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("stream"), true);
        EXPECT_EQ(body.at("stream_options").at("include_usage"), true);
        EXPECT_EQ(request.options.authorization, "Bearer api-key");
        for (const std::string& chunk : chunks) EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    EXPECT_EQ(hermit::llm::StreamApiRequest(cfg, executor, handler).content_type, "text/event-stream");
    EXPECT_EQ(received, expected_stream);
}

TEST(llm_backend_parameters, rejects_unsafe_generic_backend_api_requests_before_transport)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::string path : { "", "relative", "//remote/path", "/../admin", "/api/%2e%2e/admin", "/api#fragment", "/api\\admin" })
    {
        cfg.llm.api_path = path;
        EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, executor), std::invalid_argument) << path;
    }
    cfg.llm.api_path = "/v1/responses";
    cfg.llm.api_method = "TRACE";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, executor), std::invalid_argument);
    cfg.llm.api_method = "POST";
    cfg.llm.api_options = "[]";
    cfg.llm.api_body_file = "payload.bin";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, executor), std::invalid_argument);
    cfg.llm.api_options.clear();
    cfg.llm.api_body_file.clear();
    cfg.llm.api_headers = R"({"Host":"remote.example"})";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, executor), std::invalid_argument);
}

TEST(llm_backend_parameters, model_list_rejects_http_errors)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 401, R"({"error":"unauthorized"})" };
    } };

    EXPECT_THROW(hermit::llm::ListModels(cfg, executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, creates_openai_compatible_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.host = "embedding-host";
    cfg.llm.port = "8000";
    cfg.llm.model = "embed-model";
    cfg.llm.prompt = "text to embed";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.api_key = "secret-token";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "embedding-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/embeddings");
        EXPECT_EQ(request.options.authorization, "Bearer secret-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("input"), "text to embed");
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"embedding":[0.1]}]})", "application/json" };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), R"({"data":[{"embedding":[0.1]}]})");
}

TEST(llm_backend_parameters, creates_lmstudio_legacy_rest_v0_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lmstudio";
    cfg.llm.host = "lmstudio-host";
    cfg.llm.port = "1234";
    cfg.llm.model = "text-embedding-nomic-embed-text-v1.5";
    cfg.llm.prompt = "Some text to embed";
    cfg.llm.embedding_inputs = { "Some text to embed" };
    cfg.llm.embedding_target = "/api/v0/embeddings";
    cfg.llm.api_key = "test-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::string response{ R"({"object":"list","data":[{"object":"embedding","embedding":[-0.0167,0.0284,-0.1407],"index":0}],"model":"text-embedding-nomic-embed-text-v1.5@q4_k_m","usage":{"prompt_tokens":0,"total_tokens":0}})" };
    const hermit::public_api::HttpExecutor executor{ [&response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v0/embeddings");
        EXPECT_EQ(request.host, "lmstudio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("input"), "Some text to embed");
        EXPECT_EQ(body.at("model"), "text-embedding-nomic-embed-text-v1.5");
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200, response, "application/json", false };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), response);

    for (const std::string invalid_response : {
        R"({"object":"list","data":[{"object":"embedding","embedding":"not-a-vector","index":0}],"model":"embed-model","usage":{"prompt_tokens":1,"total_tokens":1}})",
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"usage":{"prompt_tokens":1,"total_tokens":1}})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, invalid_executor), hermit::CommandLineException);
    }

    cfg.llm.embedding_options = R"({"encoding_format":"float"})";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);

    cfg.llm.embedding_options.clear();
    cfg.llm.embedding_inputs = { "first", "second" };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_textgen_openai_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "tg";
    cfg.llm.port = "5000";
    cfg.llm.prompt = "text to embed";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.api_key = "api-token";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.port, "5000");
        EXPECT_EQ(request.target, "/v1/embeddings");
        EXPECT_EQ(request.options.authorization, "Bearer api-token");
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("input"), "text to embed");
        EXPECT_FALSE(body.contains("model"));
        EXPECT_EQ(body.at("encoding_format"), "float");
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"embedding":[0.1]}]})", "application/json" };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), R"({"data":[{"embedding":[0.1]}]})");
}

TEST(llm_backend_parameters, creates_ollama_embeddings_without_openai_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.port = "11434";
    cfg.llm.model = "embeddinggemma";
    cfg.llm.prompt = "text to embed";
    cfg.llm.embedding_target = "/api/embed";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.port, "11434");
        EXPECT_EQ(request.target, "/api/embed");
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("input"), "text to embed");
        EXPECT_EQ(body.at("model"), "embeddinggemma");
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200, R"({"embeddings":[[0.2]]})", "application/json" };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), R"({"embeddings":[[0.2]]})");
}

TEST(llm_backend_parameters, creates_batch_embeddings_with_backend_options)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.model = "embeddinggemma";
    cfg.llm.embedding_target = "/api/embed";
    cfg.llm.embedding_inputs = { "first", "second" };
    cfg.llm.embedding_options = R"({"truncate":false,"dimensions":256,"keep_alive":"5m"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("input"), nlohmann::json({ "first", "second" }));
        EXPECT_EQ(body.at("model"), "embeddinggemma");
        EXPECT_FALSE(body.at("truncate"));
        EXPECT_EQ(body.at("dimensions"), 256);
        EXPECT_EQ(body.at("keep_alive"), "5m");
        return hermit::public_api::HttpResponseData{ 200, R"({"embeddings":[[0.1],[0.2]]})", "application/json" };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), R"({"embeddings":[[0.1],[0.2]]})");
}

TEST(llm_backend_parameters, embedding_options_must_be_object_and_cannot_replace_required_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "embed-model";
    cfg.llm.embedding_options = R"({"input":"override"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);

    cfg.llm.embedding_options = "[]";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, tokenizes_with_llama_cpp_options_auth_and_timeouts)
{
    hermit::Config cfg;
    cfg.llm.host = "token-host";
    cfg.llm.port = "8080";
    cfg.llm.tokenize_target = "/Tokenize";
    cfg.llm.prompt = "hello";
    cfg.llm.api_key = "token-key";
    cfg.llm.tokenize_options = R"({"add_special":true,"parse_special":false,"with_pieces":true})";
    cfg.timeout_connect = 4;
    cfg.timeout_request = 12;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/Tokenize");
        EXPECT_EQ(request.options.authorization, "Bearer token-key");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 4 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 12 });
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("content"), "hello");
        EXPECT_TRUE(body.at("add_special"));
        EXPECT_FALSE(body.at("parse_special"));
        EXPECT_TRUE(body.at("with_pieces"));
        return hermit::public_api::HttpResponseData{ 200, R"({"tokens":[1,2]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Tokenize(cfg, executor), R"({"tokens":[1,2]})");
}

TEST(llm_backend_parameters, detokenizes_token_ids_and_rejects_http_errors)
{
    hermit::Config cfg;
    cfg.llm.detokenize_target = "/Detokenize";
    cfg.llm.token_ids = { 1, 2, 3 };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("tokens"), nlohmann::json({ 1, 2, 3 }));
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"hello"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Detokenize(cfg, executor), R"({"content":"hello"})");

    const hermit::public_api::HttpExecutor error_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 500, "failure" };
    } };
    EXPECT_THROW(hermit::llm::Detokenize(cfg, error_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, tokenizes_and_detokenizes_with_koboldcpp_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"use_cache":false})";
    cfg.llm.token_ids = { 1, 2 };
    cfg.llm.api_key = "password";
    cfg.timeout_connect = 1;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor tokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/Tokenize");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 1 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_FALSE(body.at("use_cache"));
        return hermit::public_api::HttpResponseData{ 200, R"({"value":2,"tokens":[1,2]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Tokenize(cfg, tokenize_executor), R"({"value":2,"tokens":[1,2]})");

    cfg.llm.tokenize_options.clear();
    for (const std::string& response_body : std::vector<std::string>{
             R"({"value":"2","tokens":[1,2]})", R"({"value":2,"tokens":[1,"bad"]})", R"({"value":2})" })
    {
        const hermit::public_api::HttpExecutor malformed_tokenize_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::Tokenize(cfg, malformed_tokenize_executor), hermit::CommandLineException);
    }

    const hermit::public_api::HttpExecutor detokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/Detokenize");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 1 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
        EXPECT_EQ(body.at("ids"), nlohmann::json({ 1, 2 }));
        return hermit::public_api::HttpResponseData{ 200, R"({"result":"hello","success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Detokenize(cfg, detokenize_executor), R"({"result":"hello","success":true})");

    for (const std::string& response_body : std::vector<std::string>{
             R"({"result":2,"success":true})", R"({"result":"hello"})", R"({"result":"hello","success":"true"})" })
    {
        const hermit::public_api::HttpExecutor malformed_detokenize_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::Detokenize(cfg, malformed_detokenize_executor), hermit::CommandLineException);
    }

    cfg.llm.tokenize_options = R"({"prompt":"override"})";
    EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, converts_koboldcpp_json_schema_to_grammar)
{
    hermit::Config cfg;
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_key = "password";
    cfg.llm.json_to_grammar_options = R"({"schema":{"type":"object","properties":{"answer":{"type":"string"}}}})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/json_to_grammar");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("schema").at("type"), "object");
        return hermit::public_api::HttpResponseData{ 200, R"({"grammar":"root ::= \"ok\""})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ConvertKcJsonToGrammar(cfg, executor), R"({"grammar":"root ::= \"ok\""})");

    cfg.llm.json_to_grammar_options = R"({"definition":{}})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "missing JSON schema must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::ConvertKcJsonToGrammar(cfg, unused_executor), hermit::CommandLineException);

    cfg.llm.json_to_grammar_options = R"({"schema":[]})";
    EXPECT_THROW(hermit::llm::ConvertKcJsonToGrammar(cfg, unused_executor), hermit::CommandLineException);
    cfg.llm.json_to_grammar_options = R"({"schema":{}})";
    for (const std::string& response_body : std::vector<std::string>{ R"({})", R"({"grammar":1})" })
    {
        const hermit::public_api::HttpExecutor malformed_grammar_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ConvertKcJsonToGrammar(cfg, malformed_grammar_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, streams_checks_and_aborts_koboldcpp_generation)
{
    hermit::Config cfg;
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_key = "password";
    cfg.llm.api_options = R"({"prompt":"hello","max_length":12,"genkey":"request-1"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 20;
    std::string received;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&received](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/generate/stream");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 20 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("genkey"), "request-1");
        EXPECT_TRUE(handler("event: message\ndata: {\"token\":\"hello\",\"finish_reason\":null}\n\n"));
        EXPECT_TRUE(handler("event: message\ndata: {\"token\":\"\",\"finish_reason\":\"length\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_EQ(hermit::llm::StreamKcGeneration(cfg, stream_executor, writer).content_type, "text/event-stream");
    EXPECT_EQ(received,
        "event: message\ndata: {\"token\":\"hello\",\"finish_reason\":null}\n\n"
        "event: message\ndata: {\"token\":\"\",\"finish_reason\":\"length\"}\n\n");

    cfg.llm.kc_generation_action = "check";
    const hermit::public_api::HttpExecutor check_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/generate/check");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("genkey"), "request-1");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 20 });
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[{"text":"partial"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageKcGeneration(cfg, check_executor), R"({"results":[{"text":"partial"}]})");

    cfg.llm.api_options.clear();
    const hermit::public_api::HttpExecutor check_get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/extra/generate/check");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer password");
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageKcGeneration(cfg, check_get_executor), R"({"results":[]})");

    cfg.llm.kc_generation_action = "abort";
    cfg.llm.api_options = R"({"prompt":"hello","max_length":12,"genkey":"request-1"})";
    const hermit::public_api::HttpExecutor abort_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/abort");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("genkey"), "request-1");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":"true","done":"true"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageKcGeneration(cfg, abort_executor), R"({"success":"true","done":"true"})");

    for (const std::string& response_body : std::vector<std::string>{
             R"({"success":"true"})", R"({"success":"invalid","done":"true"})",
             R"({"success":"true","done":false})" })
    {
        const hermit::public_api::HttpExecutor invalid_abort_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ManageKcGeneration(cfg, invalid_abort_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, gets_koboldcpp_last_generation_logprobs)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "kc";
    cfg.llm.kc_generation_action = "logprobs";
    cfg.llm.host = "kobold-host";
    cfg.llm.port = "5001";
    cfg.llm.api_key = "secret";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    for (const auto& [api_options, expected_method, expected_body, response_body] : std::vector<std::tuple<std::string,
        hermit::public_api::HttpMethod, std::string, std::string>>{
            { "", hermit::public_api::HttpMethod::kGet, "",
                R"({"logprobs":{"content":[{"token":" hi","logprob":-0.02,"bytes":[32,104,105],"top_logprobs":[{"token":" hi","logprob":-0.02}]}]}})" },
            { R"({"genkey":"request-1"})", hermit::public_api::HttpMethod::kPost, R"({"genkey":"request-1"})",
                R"({"logprobs":null})" }
        })
    {
        cfg.llm.api_options = api_options;
        const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, expected_method);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, "/api/extra/last_logprobs");
            EXPECT_EQ(request.body, expected_body);
            EXPECT_EQ(request.options.authorization, "Bearer secret");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::ManageKcGeneration(cfg, executor), response_body);
    }

    for (const std::string& api_options : std::vector<std::string>{ R"({"genkey":""})", R"({"genkey":1})", R"({"other":"value"})" })
    {
        cfg.llm.api_options = api_options;
        const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
        {
            ADD_FAILURE() << "invalid last_logprobs options must be rejected before transport";
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ManageKcGeneration(cfg, unused_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, encodes_and_decodes_text_generation_web_ui_tokens)
{
    hermit::Config cfg;
    cfg.llm.host = "tg-host";
    cfg.llm.port = "5000";
    cfg.llm.prompt = "hello";
    cfg.llm.api_key = "tg-key";
    cfg.llm.token_ids = { 7, 8 };
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor encode_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/internal/encode");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer tg-key");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json({ { "text", "hello" } }));
        return hermit::public_api::HttpResponseData{ 200, R"({"tokens":[7,8],"length":2})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::EncodeTgTokens(cfg, encode_executor), R"({"tokens":[7,8],"length":2})");

    cfg.llm.prompt.clear();
    const hermit::public_api::HttpExecutor empty_encode_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("text"), "");
        return hermit::public_api::HttpResponseData{ 200, R"({"tokens":[],"length":0})" };
    } };
    EXPECT_EQ(hermit::llm::EncodeTgTokens(cfg, empty_encode_executor), R"({"tokens":[],"length":0})");

    const hermit::public_api::HttpExecutor decode_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/internal/decode");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json({ { "tokens", { 7, 8 } } }));
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"hello"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::DecodeTgTokens(cfg, decode_executor), R"({"text":"hello"})");

    cfg.llm.token_ids.clear();
    const hermit::public_api::HttpExecutor empty_decode_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("tokens").empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"text":""})" };
    } };
    EXPECT_EQ(hermit::llm::DecodeTgTokens(cfg, empty_decode_executor), R"({"text":""})");
}

TEST(llm_backend_parameters, rejects_malformed_text_generation_web_ui_token_responses)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor invalid_encode{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"tokens":[1],"length":2})" };
    } };
    EXPECT_THROW(hermit::llm::EncodeTgTokens(cfg, invalid_encode), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor invalid_decode{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"tokens":[1]})" };
    } };
    EXPECT_THROW(hermit::llm::DecodeTgTokens(cfg, invalid_decode), hermit::CommandLineException);
}

TEST(llm_backend_parameters, embedding_requires_model_and_rejects_http_errors)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "unavailable" };
    } };

    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    cfg.llm.model = "embed-model";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, builds_and_parses_openai_compatible_requests)
{
    hermit::TgParameters parameters;
    parameters.openai_compatible = true;
    parameters.common.model = "local-model";
    parameters.common.max_tokens = 80;
    parameters.common.temperature = 0.4;
    parameters.common.top_p = 0.9;
    parameters.common.stop = { "END" };
    parameters.common.seed = 12;

    const nlohmann::json completion{ parameters.GetRequestForCompletions("prompt", 20) };
    EXPECT_EQ(completion.at("model"), "local-model");
    EXPECT_EQ(completion.at("prompt"), "prompt");
    EXPECT_EQ(completion.at("max_tokens"), 20);
    EXPECT_EQ(completion.at("stop").at(0), "END");
    EXPECT_FALSE(completion.contains("stop_sequence"));
    EXPECT_EQ(parameters.ParseResponseForCompletions(R"({"choices":[{"text":"answer"}]})"), "answer");

    const nlohmann::json count{ parameters.GetRequestForTokenCount("prompt") };
    EXPECT_EQ(count.at("max_tokens"), 0);
    EXPECT_TRUE(count.at("echo"));
    EXPECT_EQ(parameters.ParseResponseForTokenCount(R"({"usage":{"prompt_tokens":5}})"), 5);

    const nlohmann::json messages{ nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} }) };
    const nlohmann::json chat{ parameters.GetRequestForChatCompletions(messages) };
    EXPECT_EQ(chat.at("model"), "local-model");
    EXPECT_EQ(chat.at("messages"), messages);
    EXPECT_FALSE(chat.contains("stop_sequence"));
    EXPECT_EQ(parameters.ParseResponseForChatCompletions(R"({"choices":[{"message":{"content":"reply"}}]})"), "reply");
}

TEST(llm_backend_parameters, builds_and_parses_ollama_native_requests)
{
    hermit::KcParameters parameters;
    parameters.ollama_compatible = true;
    parameters.model = "llama3.2:latest";
    parameters.common.max_length = 64;
    parameters.common.temperature = 0.3;
    parameters.common.top_p = 0.8;
    parameters.common.stop_sequence = { "END" };
    parameters.common.sampler_seed = 19;

    const nlohmann::json completion{ parameters.GetRequestForCompletions("prompt", 16) };
    EXPECT_EQ(completion.at("model"), "llama3.2:latest");
    EXPECT_EQ(completion.at("prompt"), "prompt");
    EXPECT_FALSE(completion.at("stream"));
    EXPECT_TRUE(completion.at("raw"));
    EXPECT_EQ(completion.at("options").at("num_predict"), 16);
    EXPECT_EQ(parameters.ParseResponseForCompletions(R"({"response":"answer"})"), "answer");

    const nlohmann::json count{ parameters.GetRequestForTokenCount("prompt") };
    EXPECT_EQ(count.at("options").at("num_predict"), 0);
    EXPECT_EQ(parameters.ParseResponseForTokenCount(R"({"prompt_eval_count":7})"), 7);

    const nlohmann::json messages{ nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} }) };
    const nlohmann::json chat{ parameters.GetRequestForChatCompletions(messages) };
    EXPECT_EQ(chat.at("model"), "llama3.2:latest");
    EXPECT_EQ(chat.at("messages"), messages);
    EXPECT_EQ(chat.at("options").at("num_predict"), 64);
    EXPECT_EQ(chat.at("options").at("stop").at(0), "END");
    EXPECT_EQ(chat.at("options").at("seed"), 19);
    EXPECT_EQ(parameters.ParseResponseForChatCompletions(R"({"message":{"content":"reply"}})"), "reply");
}

TEST(llm_backend_parameters, builds_and_parses_kobold_requests)
{
    hermit::KcParameters parameters;
    parameters.common.max_length = 64;
    parameters.common.max_context_length = 2048;
    parameters.common.temperature = 0.7;
    parameters.common.top_p = 0.9;
    parameters.common.sampler_seed = 42;
    parameters.common.stop_sequence = { "END" };
    const nlohmann::json request{ parameters.GetRequestForCompletions("hello", 12) };
    EXPECT_EQ(request.at("prompt"), "hello");
    EXPECT_EQ(request.at("max_length"), 12);
    EXPECT_EQ(request.at("max_context_length"), 2048);
    EXPECT_DOUBLE_EQ(request.at("temperature").get<double>(), 0.7);
    EXPECT_DOUBLE_EQ(request.at("top_p").get<double>(), 0.9);
    EXPECT_EQ(request.at("sampler_seed"), 42);
    EXPECT_EQ(request.at("stop_sequence"), nlohmann::json::array({ "END" }));
    EXPECT_FALSE(request.contains("max_tokens"));
    EXPECT_EQ(parameters.ParseResponseForCompletions(R"({"results":[{"text":"answer"}]})"), "answer");
    EXPECT_EQ(parameters.ParseResponseForTokenCount(R"({"value":9})"), 9);
    EXPECT_EQ(parameters.GetTruncationLength(), 2048);
}

TEST(llm_backend_parameters, rejects_malformed_kobold_generation_responses)
{
    hermit::KcParameters parameters;
    EXPECT_THROW(parameters.ParseResponseForCompletions(R"({})"), std::exception);
    EXPECT_THROW(parameters.ParseResponseForCompletions(R"({"results":[]})"), std::exception);
    EXPECT_THROW(parameters.ParseResponseForCompletions(R"({"results":[{}]})"), std::exception);
    EXPECT_THROW(parameters.ParseResponseForCompletions(R"({"results":[{"text":3}]})"), std::exception);
}

TEST(llm_backend_parameters, maps_kobold_chat_settings_to_openai_fields)
{
    hermit::KcParameters parameters;
    parameters.common.max_length = 64;
    parameters.common.sampler_seed = 19;
    parameters.common.stop_sequence = { "END" };
    const nlohmann::json messages{ nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} }) };

    const nlohmann::json request{ parameters.GetRequestForChatCompletions(messages) };
    EXPECT_EQ(request.at("max_tokens"), 64);
    EXPECT_EQ(request.at("seed"), 19);
    EXPECT_EQ(request.at("stop"), nlohmann::json::array({ "END", "{{[INPUT]}}", "{{[OUTPUT]}}" }));
    EXPECT_EQ(request.at("stop_sequence"), request.at("stop"));
}

TEST(llm_backend_parameters, attaches_kobold_images_to_chat_user_message)
{
    hermit::KcParameters parameters;
    parameters.chat_completions.images = { "iVBORw0KGgo=" };
    const nlohmann::json messages{ nlohmann::json::array({
        {{"role", "system"}, {"content", "rules"}},
        {{"role", "user"}, {"content", "look"}}
    }) };

    const nlohmann::json request{ parameters.GetRequestForChatCompletions(messages) };
    const nlohmann::json& content{ request.at("messages").at(1).at("content") };
    ASSERT_EQ(content.size(), 2);
    EXPECT_EQ(content.at(0), nlohmann::json({ { "type", "text" }, { "text", "look" } }));
    EXPECT_EQ(content.at(1).at("type"), "image_url");
    EXPECT_EQ(content.at(1).at("image_url").at("url"), "data:image/png;base64,iVBORw0KGgo=");
    EXPECT_FALSE(request.contains("images"));

    parameters.chat_completions.images = { "not-an-image" };
    EXPECT_THROW(parameters.GetRequestForChatCompletions(messages), std::invalid_argument);
}

TEST(llm_backend_parameters, attaches_kobold_images_to_ollama_user_message)
{
    hermit::KcParameters parameters;
    parameters.ollama_compatible = true;
    parameters.chat_completions.images = { "iVBORw0KGgo=" };
    const nlohmann::json messages{ nlohmann::json::array({ {{"role", "user"}, {"content", "look"}} }) };

    const nlohmann::json request{ parameters.GetRequestForChatCompletions(messages) };
    EXPECT_EQ(request.at("messages").at(0).at("content"), "look");
    EXPECT_EQ(request.at("messages").at(0).at("images"), nlohmann::json::array({ "iVBORw0KGgo=" }));
}

TEST(llm_backend_parameters, builds_token_count_requests_and_rejects_malformed_responses)
{
    hermit::TgParameters tg;
    hermit::KcParameters kc;
    EXPECT_EQ(tg.GetRequestForTokenCount("hello").at("text"), "hello");
    EXPECT_EQ(kc.GetRequestForTokenCount("hello").at("prompt"), "hello");
    EXPECT_THROW(tg.ParseResponseForCompletions("not-json"), std::exception);
    EXPECT_THROW(kc.ParseResponseForTokenCount(R"({"value":"not-an-int"})"), std::exception);
}

TEST(llm_backend_parameters, sends_tg_token_count_to_internal_route_with_api_auth)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.llm.backend_name = "tg";
    cfg.llm.host = "textgen-host";
    cfg.llm.port = "5000";
    cfg.llm.token_count_target = "/v1/internal/token-count";
    cfg.llm.api_key = "api-key";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;

    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/token-count");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer api-key");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("text"), "hello");
        return hermit::public_api::HttpResponseData{ 200, R"({"length":5})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SendTokenCountRequest(cfg, "hello", http_executor), 5);

    const hermit::public_api::HttpExecutor empty_text_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("text"), "");
        return hermit::public_api::HttpResponseData{ 200, R"({"length":0})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SendTokenCountRequest(cfg, "", empty_text_executor), 0);

    const hermit::Tcp::RequestExecutor tcp_executor{ [](std::string_view host, std::string_view port,
        const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(host, "textgen-host");
        EXPECT_EQ(port, "5000");
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/internal/token-count");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer api-key");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("text"), "world");
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = R"({"length":7})";
        response.prepare_payload();
        return response;
    } };
    EXPECT_EQ(hermit::llm::SendTokenCountRequest(cfg, "world", tcp_executor), 7);
}

TEST(llm_backend_parameters, rejects_responses_with_missing_required_fields)
{
    hermit::TgParameters tg;
    hermit::KcParameters kc;
    EXPECT_THROW(tg.ParseResponseForCompletions(R"({"choices":[]})"), std::exception);
    EXPECT_THROW(tg.ParseResponseForChatCompletions(R"({"choices":[{}]})"), std::exception);
    EXPECT_THROW(kc.ParseResponseForCompletions(R"({"results":[]})"), std::exception);
    EXPECT_THROW(kc.ParseResponseForChatCompletions(R"({"choices":[{"message":{}}]})"), std::exception);
}

TEST(llm_backend_parameters, builds_and_parses_chat_requests)
{
    const nlohmann::json messages{ nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} }) };

    hermit::TgParameters tg;
    tg.common.max_tokens = 32;
    const nlohmann::json tg_request{ tg.GetRequestForChatCompletions(messages) };
    EXPECT_EQ(tg_request.at("messages"), messages);
    EXPECT_EQ(tg_request.at("max_tokens"), 32);
    EXPECT_EQ(tg.ParseResponseForChatCompletions(R"({"choices":[{"message":{"content":"reply"}}]})"), "reply");

    hermit::KcParameters kc;
    kc.common.max_length = 48;
    const nlohmann::json kc_request{ kc.GetRequestForChatCompletions(messages) };
    EXPECT_EQ(kc_request.at("messages"), messages);
    EXPECT_EQ(kc_request.at("max_tokens"), 48);
    EXPECT_EQ(kc.ParseResponseForChatCompletions(R"({"choices":[{"message":{"content":"reply"}}]})"), "reply");
}

TEST(llm_backend_parameters, mock_contract_supports_all_backend_operations)
{
    testing::StrictMock<MockLlmBackendParameters> backend;
    const nlohmann::json messages{ nlohmann::json::array() };
    const nlohmann::json request{ {{"prompt", "hello"}} };

    EXPECT_CALL(backend, GetRequestForCompletions("hello", 16)).WillOnce(testing::Return(request));
    EXPECT_CALL(backend, ParseResponseForCompletions("response")).WillOnce(testing::Return("text"));
    EXPECT_CALL(backend, GetRequestForTokenCount("hello")).WillOnce(testing::Return(request));
    EXPECT_CALL(backend, ParseResponseForTokenCount("tokens")).WillOnce(testing::Return(3));
    EXPECT_CALL(backend, GetRequestForChatCompletions(messages)).WillOnce(testing::Return(request));
    EXPECT_CALL(backend, ParseResponseForChatCompletions("chat-response")).WillOnce(testing::Return("chat"));
    EXPECT_CALL(backend, GetMaxTokens()).WillOnce(testing::Return(128));
    EXPECT_CALL(backend, GetTruncationLength()).WillOnce(testing::Return(4096));

    EXPECT_EQ(backend.GetRequestForCompletions("hello", 16), request);
    EXPECT_EQ(backend.ParseResponseForCompletions("response"), "text");
    EXPECT_EQ(backend.GetRequestForTokenCount("hello"), request);
    EXPECT_EQ(backend.ParseResponseForTokenCount("tokens"), 3);
    EXPECT_EQ(backend.GetRequestForChatCompletions(messages), request);
    EXPECT_EQ(backend.ParseResponseForChatCompletions("chat-response"), "chat");
    EXPECT_EQ(backend.GetMaxTokens(), 128);
    EXPECT_EQ(backend.GetTruncationLength(), 4096);
}

TEST(llm_backend_parameters, rejects_non_success_status_from_injected_executors)
{
    hermit::Config cfg;
    hermit::TgParameters parameters;
    const nlohmann::json messages{ nlohmann::json::array() };
    const hermit::Tcp::RequestExecutor tcp_executor{ [](std::string_view, std::string_view, const hermit::Tcp::Request&)
    {
        return hermit::Tcp::Response{ boost::beast::http::status::internal_server_error, 0 };
    } };
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 500, "server error" };
    } };

    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, "prompt", parameters, 16, tcp_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::llm::SendChatCompletionsRequest(cfg, parameters, messages, tcp_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, "prompt", parameters, 16, http_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::llm::SendChatCompletionsRequest(cfg, parameters, messages, http_executor), hermit::HttpStatusException);
}
