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
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "string_utils.hpp"
#include "tg_kc_config.hpp"
#include "test_support.hpp"

TEST(llm_backend_parameters, builds_and_parses_text_generation_requests)
{
    hermit::TgParameters parameters;
    parameters.common.model = "test-model";
    parameters.common.max_tokens = 128;
    parameters.common.explicitly_set_fields = { "max_tokens", "suffix", "echo", "n", "logprobs" };
    parameters.common.seed = 42;
    parameters.completions.suffix = "suffix";
    parameters.completions.echo = true;
    parameters.completions.n = 2;
    parameters.completions.logprobs = 1;
    const nlohmann::json request = parameters.GetRequestForCompletions("hello", 0) ;
    EXPECT_EQ(request.at("prompt"), "hello");
    EXPECT_EQ(request.at("max_tokens"), 0);
    EXPECT_EQ(request.at("seed"), 42);
    EXPECT_EQ(request.at("suffix"), "suffix");
    EXPECT_EQ(request.at("echo"), true);
    EXPECT_EQ(request.at("n"), 2);
    EXPECT_EQ(request.at("logprobs"), 1);
    EXPECT_EQ(parameters.ParseResponseForCompletions(R"({"choices":[{"text":"answer"}]})"), "answer");
    EXPECT_EQ(parameters.ParseResponseForTokenCount(R"({"length":7})"), 7);
    EXPECT_EQ(parameters.GetMaxTokens(), 128);
}

TEST(llm_backend_parameters, leaves_unspecified_generation_limits_to_backend_defaults)
{
    hermit::TgParameters textgen;
    const nlohmann::json textgen_completion = textgen.GetRequestForCompletions("prompt", 512);
    EXPECT_FALSE(textgen_completion.contains("max_tokens"));
    EXPECT_FALSE(textgen_completion.contains("truncation_length"));
    EXPECT_FALSE(textgen_completion.contains("auto_max_new_tokens"));
    EXPECT_FALSE(textgen_completion.contains("suffix"));
    EXPECT_FALSE(textgen_completion.contains("echo"));
    EXPECT_FALSE(textgen_completion.contains("n"));
    EXPECT_FALSE(textgen_completion.contains("logprobs"));
    EXPECT_FALSE(textgen_completion.contains("model"));
    EXPECT_FALSE(textgen_completion.contains("user"));
    EXPECT_FALSE(textgen_completion.contains("preset"));
    const nlohmann::json textgen_chat = textgen.GetRequestForChatCompletions(
        nlohmann::json::array({ {{"role", "user"}, {"content", "prompt"}} }));
    EXPECT_FALSE(textgen_chat.contains("max_tokens"));
    EXPECT_FALSE(textgen_chat.contains("truncation_length"));
    EXPECT_FALSE(textgen_chat.contains("auto_max_new_tokens"));
    EXPECT_FALSE(textgen_chat.contains("model"));
    EXPECT_FALSE(textgen_chat.contains("user"));
    EXPECT_FALSE(textgen_chat.contains("preset"));

    hermit::TgParameters openai;
    openai.openai_compatible = true;
    openai.common.model = "model";
    const nlohmann::json openai_completion = openai.GetRequestForCompletions("prompt", 512);
    const nlohmann::json openai_chat = openai.GetRequestForChatCompletions(
        nlohmann::json::array({ {{"role", "user"}, {"content", "prompt"}} }));
    EXPECT_FALSE(openai_completion.contains("max_tokens"));
    EXPECT_FALSE(openai_chat.contains("max_tokens"));
    EXPECT_EQ(openai.GetRequestForTokenCount("prompt").at("max_tokens"), 0);

    hermit::KcParameters kobold;
    const nlohmann::json kobold_completion = kobold.GetRequestForCompletions("prompt", 512);
    const nlohmann::json kobold_chat = kobold.GetRequestForChatCompletions(
        nlohmann::json::array({ {{"role", "user"}, {"content", "prompt"}} }));
    EXPECT_FALSE(kobold_completion.contains("max_length"));
    EXPECT_FALSE(kobold_chat.contains("max_tokens"));

    hermit::KcParameters ollama;
    ollama.ollama_compatible = true;
    const nlohmann::json ollama_completion = ollama.GetRequestForCompletions("prompt", 512);
    const nlohmann::json ollama_chat = ollama.GetRequestForChatCompletions(
        nlohmann::json::array({ {{"role", "user"}, {"content", "prompt"}} }));
    EXPECT_FALSE(ollama_completion.at("options").contains("num_predict"));
    EXPECT_FALSE(ollama_chat.at("options").contains("num_predict"));
    EXPECT_FALSE(ollama_completion.at("options").contains("seed"));
    EXPECT_FALSE(ollama_chat.at("options").contains("seed"));
    EXPECT_FALSE(ollama_completion.contains("stream"));
    EXPECT_FALSE(ollama_chat.contains("stream"));
    EXPECT_FALSE(ollama.GetRequestForTokenCount("prompt").at("stream").get<bool>());
    ollama.common.sampler_seed = 42;
    ollama.common.explicitly_set_fields = { "seed" };
    EXPECT_EQ(ollama.GetRequestForCompletions("prompt", 512).at("options").at("seed"), 42);
    EXPECT_EQ(ollama.GetRequestForChatCompletions(
        nlohmann::json::array({ { {"role", "user"}, {"content", "prompt"} } })).at("options").at("seed"), 42);
}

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

TEST(llm_backend_parameters, consumes_text_generation_webui_completion_sse)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "test-token";
    cfg.http_headers = R"({"X-Proxy-Token":"generate"})";
    cfg.llm.completions_target = "/v1/completions";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    cfg.tg.common.stream = true;
    cfg.tg.completions.n = 4;
    constexpr std::string_view kPrompt{ "hello" };
    std::size_t chunk_count{};
    const hermit::public_api::HttpStreamExecutor executor{ [&chunk_count](
        const hermit::public_api::HttpRequestData& request, const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "textgen-host");
        EXPECT_EQ(request.port, "5000");
        EXPECT_EQ(request.target, "/v1/completions");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "generate");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_TRUE(body.at("stream").get<bool>());
        EXPECT_FALSE(body.contains("n"));

        const std::string events{
            "data: {\"choices\":[{\"index\":0,\"text\":\"hel\",\"finish_reason\":null}]}\r\n\r\n"
            "data: {\"choices\":[{\"index\":0,\"text\":\"lo\",\"finish_reason\":\"stop\"}]}\r\n\r\n"
            "data: [DONE]\r\n\r\n" };
        for (std::size_t offset{}; offset < events.size(); offset += 7)
        {
            const std::size_t size{ std::min<std::size_t>(7, events.size() - offset) };
            EXPECT_TRUE(handler(std::string_view{ events }.substr(offset, size)));
            ++chunk_count;
        }
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };

    EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, kPrompt, cfg.tg, 16, executor), "hello");
    EXPECT_GT(chunk_count, 1);

    const hermit::public_api::HttpStreamExecutor missing_done{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_TRUE(handler("data: {\"choices\":[{\"index\":0,\"text\":\"partial\",\"finish_reason\":null}]}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, kPrompt, cfg.tg, 16, missing_done), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor non_stream_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json", false };
    } };
    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, kPrompt, cfg.tg, 16, non_stream_executor), std::invalid_argument);
}

TEST(llm_backend_parameters, lists_models_with_get_auth_and_timeout_options)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "1234";
    cfg.llm.models_target = "/api/v1/models";
    cfg.backend_connection.api_key = "test-token";
    cfg.http_headers = R"({"X-Proxy-Token":"models-list"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    std::string response_body{ R"({"models":[{"type":"llm","publisher":"google","key":"google/gemma-4","display_name":"Gemma 4","architecture":"gemma4","quantization":{"name":"Q4_K_M","bits_per_weight":4},"size_bytes":17990911801,"params_string":"26B","loaded_instances":[{"id":"instance-1","config":{"context_length":4096,"eval_batch_size":512,"parallel":4,"flash_attention":true,"num_experts":8,"offload_kv_cache_to_gpu":true}}],"max_context_length":262144,"format":"gguf","capabilities":{"vision":true,"trained_for_tool_use":true,"reasoning":{"allowed_options":["off","on"],"default":"on"}},"description":null,"variants":["google/gemma-4@q4_k_m"],"selected_variant":"google/gemma-4@q4_k_m"},{"type":"embedding","publisher":"gaianet","key":"embedding/model","display_name":"Embedding Model","quantization":{"name":"F16","bits_per_weight":16},"size_bytes":274290560,"params_string":null,"loaded_instances":[],"max_context_length":2048,"format":"gguf"},{"type":"decision","publisher":"local","key":"decision/model","display_name":"Decision Model","quantization":null,"size_bytes":100,"params_string":null,"loaded_instances":[],"max_context_length":null,"format":null,"decision_type":"choice","has_vision_adapter":false}]})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "localhost");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.target, "/api/v1/models");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "models-list");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };

    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), response_body);
    response_body = R"({"models":[]})";
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), response_body);

    for (const std::string& invalid_body : { R"({})", R"({"models":[{"type":"llm"}]})",
        R"({"models":[{"type":"llm","publisher":"p","key":"k","display_name":"d","quantization":null,"size_bytes":1,"params_string":null,"loaded_instances":[{"id":"i","config":{}}],"max_context_length":null,"format":"gguf"}]})",
        R"({"models":[{"type":"unknown","publisher":"p","key":"k","display_name":"d","quantization":null,"size_bytes":1,"params_string":null,"loaded_instances":[],"max_context_length":null,"format":"gguf"}]})",
        R"({"models":[{"type":"llm","publisher":"p","key":"k","display_name":"d","quantization":null,"size_bytes":1,"params_string":null,"loaded_instances":[],"max_context_length":null,"format":"other"}]})",
        R"({"models":[{"type":"llm","publisher":"p","key":"k","display_name":"d","quantization":null,"size_bytes":1,"params_string":null,"loaded_instances":[],"max_context_length":null,"format":"gguf","variants":["v1"]}]})" })
    {
        response_body = invalid_body;
        EXPECT_THROW(hermit::llm::ListModels(cfg, executor), hermit::CommandLineException) << invalid_body;
    }
}

TEST(llm_backend_parameters, executes_vllm_omni_sleep_and_wakeup_with_ack_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"server"})";
    cfg.llm.model_action = "omni-sleep";
    cfg.llm.api_options = R"({"stage_ids":[0,1],"level":2})";
    const hermit::public_api::HttpExecutor sleep_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/omni/sleep");
        EXPECT_EQ(request.body, R"({"level":2,"stage_ids":[0,1]})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "server");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"task_id":"sleep-0","status":"SUCCESS","stage_id":0,"rank":0,"freed_bytes":1024,"metadata":{}},{"task_id":"sleep-1","status":"SUCCESS","stage_id":1,"rank":0,"freed_bytes":2048,"metadata":{"device":"cuda"}}])",
            "application/json" };
    } };
    const std::string sleep_response{ hermit::llm::ExecuteVllmServerAction(cfg, sleep_executor) };
    EXPECT_EQ(nlohmann::json::parse(sleep_response).size(), 2U);

    cfg.llm.model_action = "omni-wake-up";
    cfg.llm.api_options = R"({"stage_ids":[0]})";
    const hermit::public_api::HttpExecutor wake_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/omni/wakeup");
        EXPECT_EQ(request.body, R"({"stage_ids":[0]})");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "server");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"task_id":"wake-0","status":"SUCCESS","stage_id":0,"rank":1,"freed_bytes":0,"metadata":{}}])",
            "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::ExecuteVllmServerAction(cfg, wake_executor)).at(0).at("status"), "SUCCESS");

    cfg.llm.model_action = "omni-sleep";
    cfg.llm.api_options = R"({"stage_ids":[0],"level":1})";
    for (const std::string malformed_response : { "{}", "[]", R"([{}])",
        R"([{"task_id":"t","status":"ERROR","stage_id":0,"rank":0,"freed_bytes":1,"metadata":{}}])",
        R"([{"task_id":"t","status":"SUCCESS","stage_id":2,"rank":0,"freed_bytes":1,"metadata":{}}])",
        R"([{"task_id":"t","status":"SUCCESS","stage_id":0,"rank":-1,"freed_bytes":1,"metadata":{}}])",
        R"([{"task_id":"t","status":"SUCCESS","stage_id":0,"rank":0,"freed_bytes":-1,"metadata":{}}])",
        R"([{"task_id":"t","status":"SUCCESS","stage_id":0,"rank":0,"freed_bytes":1,"metadata":[]}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
    for (const std::string invalid_request : { "[]", R"({"stage_ids":[]})", R"({"stage_ids":[-1],"level":1})",
        R"({"stage_ids":[2147483648],"level":1})", R"({"stage_ids":[0],"level":3})",
        R"({"stage_ids":[0],"level":1,"extra":true})" })
    {
        cfg.llm.api_options = invalid_request;
        const hermit::public_api::HttpExecutor unused_invalid_request_executor{ [](const hermit::public_api::HttpRequestData&)
        {
            ADD_FAILURE() << "Invalid request must fail before transport";
            return hermit::public_api::HttpResponseData{ 200, "[]" };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_invalid_request_executor), hermit::CommandLineException)
            << invalid_request;
    }
    cfg.llm.api_options = "not-json";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid request must fail before transport";
        return hermit::public_api::HttpResponseData{ 200, "[]" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_executor), nlohmann::json::exception);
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

TEST(llm_backend_parameters, lists_koboldcpp_native_and_openai_compatible_speakers)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"speakers"})";

    for (const std::pair<std::string, std::string> route_response : {
        std::pair{ std::string{ "/api/extra/speakers_list" }, std::string{ R"(["kobo","cheery"])" } },
        std::pair{ std::string{ "/v1/audio/voices" }, std::string{ R"({"status":"ok","voices":["kobo","cheery"]})" } },
        std::pair{ std::string{ "/audio/voices" }, std::string{ R"({"status":"ok","voices":[]})" } },
        std::pair{ std::string{ "/speakers_list" }, std::string{ R"(["speaker.wav","custom.mp3"])" } },
        std::pair{ std::string{ "/speakers" }, std::string{ R"([{"name":"kobo","voice_id":"kobo"}])" } } })
    {
        cfg.llm.api_path = route_response.first;
        const hermit::public_api::HttpExecutor executor{ [&route_response](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, route_response.first);
            EXPECT_TRUE(request.body.empty());
            EXPECT_FALSE(request.options.authorization.has_value());
            EXPECT_EQ(request.headers.count("X-Proxy-Token"), 1U);
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "speakers");
            return hermit::public_api::HttpResponseData{ 200, route_response.second, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::ListKcSpeakers(cfg, executor), route_response.second);
    }

    cfg.llm.api_path = "/v1/audio/voices";
    for (const std::string invalid_body : { R"({"status":"ok","voices":"kobo"})",
        R"({"status":"error","voices":[]})", R"({"voices":[]})", R"({"status":"ok","voices":[1]})" })
    {
        const hermit::public_api::HttpExecutor executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcSpeakers(cfg, executor), hermit::CommandLineException);
    }

    cfg.llm.api_path = "/speakers";
    for (const std::string invalid_body : { R"({})", R"(["kobo"])" })
    {
        const hermit::public_api::HttpExecutor executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcSpeakers(cfg, executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, lists_vllm_omni_builtin_and_uploaded_voices)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "secret";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-voice"})";
    const std::string json{ R"({"voices":["default"],"uploaded_voices":[{"name":"custom","consent":"yes","created_at":1738660000,"file_size":123,"mime_type":"audio/wav","ref_text":"hello"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&json](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "vllm-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/audio/voices");
        EXPECT_EQ(request.options.authorization, "Bearer secret");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-voice");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, json, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListVllmOmniVoices(cfg, executor), json);

    for (const std::string invalid_body : { R"({"voices":[]})", R"({"voices":[],"uploaded_voices":"custom"})",
        R"({"voices":[1],"uploaded_voices":[]})", R"({"voices":[],"uploaded_voices":[{}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListVllmOmniVoices(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, uploads_vllm_omni_voice_with_upstream_overwrite_semantics)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "secret";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-voice"})";
    cfg.vllm_omni_voice.name = "custom_voice";
    cfg.vllm_omni_voice.consent_record_id = "consent-1";
    cfg.vllm_omni_voice.reference_text = "hello";
    cfg.vllm_omni_voice.description = "warm voice";
    cfg.llm.audio_file = "sample.wav";
    const std::string registry{ R"({"voices":["default"],"uploaded_voices":[{"name":"custom_voice","consent":"consent-1","created_at":1738660000,"file_size":5,"mime_type":"audio/wav"}]})" };
    int requests{};
    bool expect_reference_text{ true };
    bool expect_description{ true };
    const hermit::public_api::HttpExecutor executor{ [&requests, &registry, &expect_reference_text, &expect_description, &cfg](const hermit::public_api::HttpRequestData& request)
    {
        ++requests;
        EXPECT_EQ(request.options.authorization, "Bearer secret");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-voice");
        if (requests == 1)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/v1/audio/voices");
            return hermit::public_api::HttpResponseData{ 200, registry, "application/json" };
        }
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/voices");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"audio_sample\"; filename=\"sample.wav\""));
        EXPECT_THAT(request.body, testing::HasSubstr("Content-Type: audio/wav\r\n\r\nAUDIO\r\n"));
        EXPECT_THAT(request.body, testing::Not(testing::HasSubstr("name=\"replace-voice\"")));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"consent\"\r\n\r\nconsent-1\r\n"));
        const bool has_reference_text{ request.body.find("name=\"ref_text\"") != std::string::npos };
        EXPECT_EQ(has_reference_text, expect_reference_text);
        if (expect_reference_text) EXPECT_THAT(request.body, testing::HasSubstr("name=\"ref_text\"\r\n\r\nhello\r\n"));
        const bool has_description{ request.body.find("name=\"speaker_description\"") != std::string::npos };
        EXPECT_EQ(has_description, expect_description);
        if (expect_description) EXPECT_THAT(request.body, testing::HasSubstr("name=\"speaker_description\"\r\n\r\nwarm voice\r\n"));
        const nlohmann::json response{ { "success", true }, { "voice", {
            { "name", cfg.vllm_omni_voice.name }, { "consent", "consent-1" }, { "created_at", 1738660001 },
            { "file_size", 5 }, { "mime_type", "audio/wav" } } } };
        return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
    } };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    { return std::string{ "AUDIO" }; } };
    std::string upload_response;
    try
    {
        upload_response = hermit::llm::UploadVllmOmniVoice(cfg, executor, reader);
    }
    catch (const std::exception& exception)
    {
        ADD_FAILURE() << "voice upload with an existing uploaded name failed: " << exception.what();
    }
    EXPECT_THAT(upload_response, testing::HasSubstr("\"success\":true"));
    EXPECT_EQ(requests, 2);

    cfg.vllm_omni_voice.reference_text.clear();
    cfg.vllm_omni_voice.description.clear();
    expect_reference_text = false;
    expect_description = false;
    requests = 0;
    EXPECT_THAT(hermit::llm::UploadVllmOmniVoice(cfg, executor, reader), testing::HasSubstr("\"success\":true"));
    EXPECT_EQ(requests, 2);

    cfg.vllm_omni_voice.name = "new_voice";
    requests = 0;
    EXPECT_THAT(hermit::llm::UploadVllmOmniVoice(cfg, executor, reader), testing::HasSubstr("\"success\":true"));
    EXPECT_EQ(requests, 2);
    cfg.vllm_omni_voice.name = "custom_voice";

    cfg.vllm_omni_voice.name = "bad/name";
    requests = 0;
    EXPECT_THROW(hermit::llm::UploadVllmOmniVoice(cfg, executor, reader), std::invalid_argument);
    EXPECT_EQ(requests, 0);

    cfg.vllm_omni_voice.name = "default";
    requests = 0;
    EXPECT_THROW(hermit::llm::UploadVllmOmniVoice(cfg, executor, reader), std::invalid_argument);
    EXPECT_EQ(requests, 1);

    cfg.vllm_omni_voice.name = "custom_voice";
    cfg.vllm_omni_voice.consent_record_id.clear();
    requests = 0;
    EXPECT_THROW(hermit::llm::UploadVllmOmniVoice(cfg, executor, reader), std::invalid_argument);
    EXPECT_EQ(requests, 0);
}

TEST(llm_backend_parameters, deletes_only_existing_vllm_omni_uploaded_voice)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-voice"})";
    cfg.vllm_omni_voice.name = "custom_voice";
    const std::string registry{ R"({"voices":["default","custom_voice"],"uploaded_voices":[{"name":"custom_voice","consent":"yes","created_at":1738660000,"file_size":5,"mime_type":"audio/wav"}]})" };
    int requests{};
    const hermit::public_api::HttpExecutor executor{ [&requests, &registry](const hermit::public_api::HttpRequestData& request)
    {
        ++requests;
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-voice");
        if (requests == 1)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            return hermit::public_api::HttpResponseData{ 200, registry, "application/json" };
        }
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/v1/audio/voices/custom_voice");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true,"message":"Voice deleted"})", "application/json" };
    } };
    EXPECT_THAT(hermit::llm::DeleteVllmOmniVoice(cfg, executor), testing::HasSubstr("\"success\":true"));
    EXPECT_EQ(requests, 2);

    cfg.vllm_omni_voice.name = "default";
    requests = 0;
    EXPECT_THROW(hermit::llm::DeleteVllmOmniVoice(cfg, executor), std::invalid_argument);
    EXPECT_EQ(requests, 1);

    cfg.vllm_omni_voice.name = "..";
    requests = 0;
    EXPECT_THROW(hermit::llm::DeleteVllmOmniVoice(cfg, executor), std::invalid_argument);
    EXPECT_EQ(requests, 0);
}

TEST(llm_backend_parameters, creates_koboldcpp_native_tts_with_schema_and_binary_response_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.api_path = "/api/extra/tts";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "configured-password";
    cfg.http_headers = R"({"X-Proxy-Token":"native-tts"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const std::string expected_audio{ "audio\0bytes", 11 };

    for (const std::pair<std::string, std::string> format_body : {
        std::pair{ std::string{ "wav" }, std::string{ R"({"input":"Hello","voice":"default","speaker_wav":"speaker.wav","speaker_json":"{\"speaker\":\"custom\"}","instructions":"Speak warmly","language":"en","reference_text":"Hello there","seed":42})" } },
        std::pair{ std::string{ "mp3" }, std::string{ R"({"input":"Hello","voice":"default","language":"en","use_mp3":true})" } } })
    {
        cfg.llm.api_options = format_body.second;
        const hermit::public_api::HttpExecutor executor{ [&format_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, "/api/extra/tts");
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer configured-password");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "native-tts");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(format_body.second));
            const bool is_mp3{ format_body.first == "mp3" };
            const std::string content_type{ is_mp3 ? "Audio/MPEG; codec=mp3" : "Audio/Wav; codec=pcm" };
            return hermit::public_api::HttpResponseData{ 200, std::string{ "audio\0bytes", 11 }, content_type, true };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::CreateKcTts(cfg, executor) };
        EXPECT_EQ(response.body, expected_audio);
        EXPECT_TRUE(response.is_binary);
    }

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid KoboldCpp native TTS request reached the HTTP executor";
        return hermit::public_api::HttpResponseData{ 200, "audio", "audio/wav", true };
    } };
    for (const std::string invalid_body : {
             R"({})", R"({"input":""})", R"({"input":42})",
             R"({"input":"Hello","voice":42})", R"({"input":"Hello","use_mp3":"true"})",
             R"({"input":"Hello","seed":1.5})", R"({"input":"Hello","reference_text":42})" })
    {
        cfg.llm.api_options = invalid_body;
        EXPECT_THROW(hermit::llm::CreateKcTts(cfg, unused_executor), hermit::CommandLineException) << invalid_body;
    }

    cfg.llm.api_options = R"({"input":"Hello","response_format":"wav"})";
    for (const hermit::public_api::HttpResponseData invalid_response : {
        hermit::public_api::HttpResponseData{ 200, "audio", "audio/mpeg", true },
        hermit::public_api::HttpResponseData{ 200, "", "audio/wav", true },
        hermit::public_api::HttpResponseData{ 200, "audio", "audio/wav", false } })
    {
        const hermit::public_api::HttpExecutor executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return invalid_response;
        } };
        EXPECT_THROW(hermit::llm::CreateKcTts(cfg, executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, creates_koboldcpp_xtts_audio_with_public_route_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_path = "/tts_to_audio";
    cfg.backend_connection.api_key = "configured-password";
    cfg.http_headers = R"({"X-Proxy-Token":"tts"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;

    for (const std::pair<std::string, std::string> format_body : {
        std::pair{ std::string{ "wav" }, std::string{ R"({"text":"Hello","speaker_wav":"kobo","language":"en"})" } },
        std::pair{ std::string{ "mp3" }, std::string{ R"({"text":"Hello","speaker_wav":"kobo","language":"en","response_format":"mp3"})" } } })
    {
        cfg.llm.api_options = format_body.second;
        const hermit::public_api::HttpExecutor executor{ [&format_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, "/tts_to_audio");
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "tts");
            EXPECT_EQ(nlohmann::json::parse(request.body).at("text"), "Hello");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_FALSE(request.options.authorization.has_value());
            const std::string content_type{ format_body.first == "mp3" ? "audio/mpeg" : "audio/wav" };
            return hermit::public_api::HttpResponseData{ 200, "audio-data", content_type, true };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::CreateKcTts(cfg, executor) };
        EXPECT_EQ(response.body, "audio-data");
        EXPECT_TRUE(response.is_binary);
    }

    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "WAVE", "audio/wav", true };
    } };
    for (const std::string invalid_body : { R"({"input":"Hello"})", R"({"text":""})",
        R"({"text":"Hello","speaker_wav":1})", R"({"text":"Hello","response_format":"pcm"})",
        R"({"text":"Hello","speaker_json":"{}"})" })
    {
        cfg.llm.api_options = invalid_body;
        EXPECT_THROW(hermit::llm::CreateKcTts(cfg, executor), hermit::CommandLineException) << invalid_body;
    }

    cfg.llm.api_options = R"({"text":"Hello","response_format":"mp3"})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "audio-data", "audio/wav", true };
    } };
    EXPECT_THROW(hermit::llm::CreateKcTts(cfg, invalid_response_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_koboldcpp_openai_compatible_speech)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "kobold-password";
    cfg.http_headers = R"({"X-Proxy-Token":"tts"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;

    for (const auto& [path, response_format] : std::vector<std::pair<std::string, std::string>>{
        { "/v1/audio/speech", "wav" }, { "/audio/speech", "mp3" } })
    {
        cfg.llm.api_path = path;
        cfg.llm.api_options = R"({"input":"Hello","voice":"alloy","response_format":"wav"})";
        if (response_format == "mp3") cfg.llm.api_options = R"({"input":"Hello","voice":"alloy","response_format":"mp3"})";
        const hermit::public_api::HttpExecutor executor{ [&path, &response_format](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "tts");
            EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at("input"), "Hello");
            EXPECT_EQ(body.at("voice"), "alloy");
            EXPECT_EQ(body.at("response_format"), response_format);
            return hermit::public_api::HttpResponseData{ 200, "audio-data",
                response_format == "mp3" ? "audio/mpeg" : "audio/wav", true };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::CreateKcTts(cfg, executor) };
        EXPECT_EQ(response.body, "audio-data");
        EXPECT_TRUE(response.is_binary);
    }

    cfg.llm.api_path = "/v1/audio/speech";
    cfg.llm.api_options = R"({"input":"Hello","response_format":"opus"})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid speech options must not execute an HTTP request";
        return hermit::public_api::HttpResponseData{};
    } };
    EXPECT_THROW(hermit::llm::CreateKcTts(cfg, unused_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, transcribes_koboldcpp_audio_with_typed_route_aliases)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "kobold-password";
    cfg.llm.audio_file = "speech.wav";
    cfg.llm.api_options = R"({"language":"ja","prompt":"names"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const std::string audio_data{ "RIFF\0WAVE\x01\x02", 12 };
    const hermit::filesystem::FileReader reader{ [&audio_data](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech.wav" });
        EXPECT_EQ(mode, std::ios::binary);
        return audio_data;
    } };

    for (const std::string& path : std::vector<std::string>{
        "/api/extra/transcribe", "/v1/audio/transcriptions", "/audio/transcriptions" })
    {
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor executor{ [&audio_data, &path](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, path);
            EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary="));
            EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_NE(request.body.find("name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n"), std::string::npos);
            EXPECT_NE(request.body.find(audio_data), std::string::npos);
            EXPECT_NE(request.body.find("name=\"language\"\r\n\r\nja\r\n"), std::string::npos);
            EXPECT_NE(request.body.find("name=\"prompt\"\r\n\r\nnames\r\n"), std::string::npos);
            return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized","words":[]})", "application/json" };
        } };
        EXPECT_EQ(hermit::llm::TranscribeKcAudio(cfg, executor, reader), R"({"text":"recognized","words":[]})");
    }

    cfg.llm.api_path = "/api/extra/transcribe";
    cfg.llm.audio_file.clear();
    cfg.llm.api_options = R"({"audio_data":"data:audio/wav;base64,UklGRg==","language":"ja","langcode":"ja","prompt":"names","suppress_non_speech":true})";
    const hermit::public_api::HttpExecutor json_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/transcribe");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("audio_data"), "data:audio/wav;base64,UklGRg==");
        EXPECT_EQ(body.at("language"), "ja");
        EXPECT_EQ(body.at("langcode"), "ja");
        EXPECT_TRUE(body.at("suppress_non_speech").get<bool>());
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized from JSON"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::TranscribeKcAudio(cfg, json_executor, reader), R"({"text":"recognized from JSON"})");

    cfg.llm.audio_file = "speech.wav";
    cfg.llm.api_options = R"({"audio_data":"UklGRg=="})";
    EXPECT_THROW(hermit::llm::TranscribeKcAudio(cfg, json_executor, reader), hermit::CommandLineException);
    cfg.llm.api_options = R"({"language":"ja","prompt":"names"})";

    cfg.llm.api_path = "/v1/audio/transcriptions";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"text":false})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeKcAudio(cfg, invalid_response_executor, reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, covers_koboldcpp_music_prepare_generate_and_transcribe)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "kobold-password";
    cfg.http_headers = R"({"X-Proxy-Token":"music-api"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;

    cfg.llm.api_options = R"({"caption":"calm piano","duration":30})";
    const hermit::public_api::HttpExecutor prepare_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/extra/music/prepare");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "music-api");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("caption"), "calm piano");
        return hermit::public_api::HttpResponseData{ 200, R"({"plan":"generated-plan"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::PrepareKcMusic(cfg, prepare_executor), R"({"plan":"generated-plan"})");

    for (const std::pair<std::string, std::string> format_body : {
        std::pair{ std::string{ "wav" }, std::string{ R"({"plan":"generated-plan"})" } },
        std::pair{ std::string{ "mp3" }, std::string{ R"({"plan":"generated-plan","response_format":"mp3"})" } } })
    {
        cfg.llm.api_options = format_body.second;
        const hermit::public_api::HttpExecutor generate_executor{ [&format_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/api/extra/music/generate");
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "music-api");
            EXPECT_EQ(nlohmann::json::parse(request.body).at("plan"), "generated-plan");
            const std::string content_type{ format_body.first == "mp3" ? "audio/mpeg" : "audio/wav" };
            return hermit::public_api::HttpResponseData{ 200, "audio-data", content_type, true };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::GenerateKcMusic(cfg, generate_executor, {}) };
        EXPECT_EQ(response.body, "audio-data");
        EXPECT_TRUE(response.is_binary);
    }

    cfg.llm.audio_file = "track.wav";
    cfg.llm.api_options = R"({"language":"en","prompt":"recognize notes"})";
    const std::string audio_data{ "wav-data" };
    const hermit::filesystem::FileReader reader{ [&audio_data](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "track.wav" });
        EXPECT_EQ(mode, std::ios::binary);
        return audio_data;
    } };
    const hermit::public_api::HttpExecutor transcribe_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/music/transcribe");
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary="));
        EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "music-api");
        EXPECT_NE(request.body.find("name=\"file\"; filename=\"track.wav\""), std::string::npos);
        EXPECT_NE(request.body.find("name=\"language\"\r\n\r\nen\r\n"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"prompt\"\r\n\r\nrecognize notes\r\n"), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"text":"recognized","abc":"C D E"})", "application/json" };
    } };
    const nlohmann::json transcription = nlohmann::json::parse(
        hermit::llm::TranscribeKcMusic(cfg, transcribe_executor, reader));
    EXPECT_EQ(transcription.at("text"), "recognized");
    EXPECT_EQ(transcription.at("abc"), "C D E");

    cfg.llm.audio_file.clear();
    cfg.llm.api_options = R"({"audio_data":"data:audio/wav;base64,d2F2LWRhdGE=","langcode":"en","suppress_non_speech":false})";
    const hermit::public_api::HttpExecutor json_transcribe_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/extra/music/transcribe");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "music-api");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("audio_data"), "data:audio/wav;base64,d2F2LWRhdGE=");
        EXPECT_EQ(body.at("langcode"), "en");
        EXPECT_FALSE(body.at("suppress_non_speech").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"text":"recognized from JSON","abc":"F G A"})", "application/json" };
    } };
    const nlohmann::json json_transcription = nlohmann::json::parse(
        hermit::llm::TranscribeKcMusic(cfg, json_transcribe_executor, reader));
    EXPECT_EQ(json_transcription.at("text"), "recognized from JSON");
    EXPECT_EQ(json_transcription.at("abc"), "F G A");
}

TEST(llm_backend_parameters, queries_koboldcpp_model_configuration_and_version)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "secret";
    cfg.http_headers = R"({"X-Proxy-Token":"model-info"})";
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
        const hermit::public_api::HttpExecutor executor{ [&action, &target](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, target);
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "model-info");
            EXPECT_TRUE(request.body.empty());
            if (action == "model") EXPECT_EQ(request.options.authorization, "Bearer secret");
            else EXPECT_FALSE(request.options.authorization.has_value());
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

    cfg.backend_connection.api_key.clear();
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

TEST(llm_backend_parameters, reads_and_validates_koboldcpp_server_context_length)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"context-length"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor valid_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/v1/config/max_context_length");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "context-length");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        return hermit::public_api::HttpResponseData{ 200, R"({"value":12288})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetKcMaxContextLength(cfg, valid_executor), 12288);

    for (const std::string body : { R"({})", R"({"value":"12288"})", R"({"value":0})",
        R"({"value":7})", R"({"value":2147483648})", "not-json" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::GetKcMaxContextLength(cfg, invalid_executor), hermit::CommandLineException) << body;
    }
    const hermit::public_api::HttpExecutor failed_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "unavailable", "text/plain" };
    } };
    EXPECT_THROW(hermit::llm::GetKcMaxContextLength(cfg, failed_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, lists_tg_models_with_admin_auth_and_validates_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.llm.models_target = "/v1/internal/model/list";
    cfg.backend_connection.api_key = "regular-key";
    cfg.tg.admin_api_key = "admin-key";
    cfg.http_headers = R"({"X-Proxy-Token":"models"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 10;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/internal/model/list");
        EXPECT_EQ(request.options.authorization, "Bearer admin-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "models");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 10 });
        return hermit::public_api::HttpResponseData{ 200, R"({"model_names":["model-a","model-b"]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), R"({"model_names":["model-a","model-b"]})");

    cfg.tg.admin_api_key.clear();
    cfg.backend_connection.api_key = "regular-key";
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
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.llm.model_action = "load";
    cfg.llm.model_action_options = R"({"model_name":"ExampleModel","args":{"n_gpu_layers":8},"instruction_template":"ChatML"})";
    cfg.tg.admin_api_key = "admin-key";
    cfg.http_headers = R"({"X-Proxy-Token":"models"})";
    cfg.backend_connection.api_key = "regular-key";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 12;
    const hermit::public_api::HttpExecutor load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/model/load");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer admin-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "models");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 12 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model_name"), "ExampleModel");
        EXPECT_EQ(body.at("args").at("n_gpu_layers"), 8);
        EXPECT_EQ(body.at("instruction_template"), "ChatML");
        return hermit::public_api::HttpResponseData{ 200, R"("OK")", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageTgModel(cfg, load_executor), R"("OK")");

    cfg.llm.model_action = "unload";
    cfg.llm.model_action_options.clear();
    cfg.tg.admin_api_key.clear();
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

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"range":"7d"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetOllamaUsage(cfg, invalid_executor), std::exception);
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
    const hermit::public_api::HttpExecutor invalid_fetch_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"title":"Ollama","content":"site","links":[1]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::FetchOllamaWeb(cfg, invalid_fetch_executor), std::exception);
    const hermit::public_api::HttpExecutor sparse_fetch_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"Readable body"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::FetchOllamaWeb(cfg, sparse_fetch_executor), R"({"content":"Readable body"})");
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

TEST(llm_backend_parameters, shows_lmstudio_model_through_legacy_rest_v0_endpoint)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.llm.model = "publisher/model";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "test-token";
    cfg.http_headers = R"({"X-Proxy-Token":"lm-model"})";
    const std::string body{ R"({"id":"publisher/model","type":"llm","publisher":"publisher","arch":"llama","compatibility_type":"gguf","quantization":"Q4_K_M","state":"not-loaded","max_context_length":32768})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/v0/models/publisher%2Fmodel");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-model");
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
        { "load", "/api/v1/models/load", hermit::public_api::HttpMethod::kPost,
            R"({"context_length":8192,"flash_attention":true,"model":"catalog/model"})",
            R"({"type":"llm","instance_id":"catalog/model","load_time_seconds":2.5,"status":"loaded","load_config":{"context_length":8192,"flash_attention":true}})" },
        { "unload", "/api/v1/models/unload", hermit::public_api::HttpMethod::kPost,
            R"({"instance_id":"instance-1"})", R"({"instance_id":"instance-1"})" },
        { "download", "/api/v1/models/download", hermit::public_api::HttpMethod::kPost,
            R"({"model":"catalog/model","quantization":"Q4_K_M"})",
            R"({"job_id":"job-1","status":"downloading","total_size_bytes":1200,"started_at":"2025-10-03T15:33:23.496Z"})" },
        { "download", "/api/v1/models/download", hermit::public_api::HttpMethod::kPost,
            R"({"model":"catalog/model"})", R"({"status":"already_downloaded"})" },
        { "download-status", "/api/v1/models/download/status/job%2Fpart", hermit::public_api::HttpMethod::kGet, "",
            R"({"job_id":"job/part","status":"completed","total_size_bytes":1200,"downloaded_bytes":1200,"completed_at":"2025-10-03T15:43:12.102Z"})" }
    };
    for (const ActionCase& action : actions)
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "lm-studio";
        cfg.llm.model_action = action.action;
        cfg.llm.model_action_options = action.action == "load" ? action.body
            : action.action == "unload" ? action.body
            : action.action == "download" ? action.body : R"({"job_id":"job/part"})";
        cfg.backend_connection.host = "lm-studio-host";
        cfg.backend_connection.port = "1234";
        cfg.backend_connection.api_key = "lm-token";
        cfg.http_headers = R"({"X-Proxy-Token":"lm-model"})";
        cfg.timeout_connect = 2;
        cfg.timeout_request = 7;
        const hermit::public_api::HttpExecutor executor{ [&action](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, action.method);
            EXPECT_EQ(request.target, action.target);
            EXPECT_EQ(request.options.authorization, "Bearer lm-token");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-model");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_EQ(request.body, action.body);
            return hermit::public_api::HttpResponseData{ 200, action.response };
        } };
        EXPECT_EQ(hermit::llm::ManageLmstudioModel(cfg, executor), action.response) << action.action;
    }
    const std::vector<std::pair<std::string, std::string>> invalid_responses
    {
        { "load", R"({"type":"llm","instance_id":"id","load_time_seconds":1,"status":"loading"})" },
        { "load", R"({"type":"embedding","instance_id":"id","load_time_seconds":1,"status":"loaded","load_config":{}})" },
        { "unload", R"({"instance_id":"another-instance"})" },
        { "download", R"({"status":"already_downloaded","job_id":"unexpected"})" },
        { "download", R"({"status":"already_downloaded","total_size_bytes":100})" },
        { "download-status", R"({"job_id":"different-job","status":"completed","completed_at":"now"})" },
        { "download-status", R"({"job_id":"job-1","status":"completed","downloaded_bytes":"all","completed_at":"now"})" }
    };
    for (const auto& [action, response_body] : invalid_responses)
    {
        hermit::Config cfg;
        cfg.llm.model_action = action;
        cfg.llm.model_action_options = action == "unload" ? R"({"instance_id":"instance-1"})"
            : action == "download-status" ? R"({"job_id":"job-1"})" : R"({"model":"catalog/model"})";
        const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException) << action << response_body;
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

TEST(llm_backend_parameters, sends_llama_cpp_router_model_load_and_unload)
{
    for (const std::string& action : std::vector<std::string>{ "load", "unload" })
    {
        hermit::Config cfg;
        cfg.llm.model_action = action;
        cfg.llm.model = "ggml-org/model:Q4_K_M";
        cfg.backend_connection.host = "llama-host";
        cfg.backend_connection.port = "8080";
        cfg.backend_connection.api_key = "llama-token";
        cfg.http_headers = R"({"X-Proxy-Token":"llama-model"})";
        cfg.timeout_connect = 2;
        cfg.timeout_request = 9;
        const hermit::public_api::HttpExecutor executor{ [&action](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, action == "load" ? "/models/load" : "/models/unload");
            EXPECT_EQ(request.body, R"({"model":"ggml-org/model:Q4_K_M"})");
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer llama-token");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-model");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            return hermit::public_api::HttpResponseData{ 200, R"({"success":true})" };
        } };
        EXPECT_EQ(hermit::llm::ManageLlamaCppModel(cfg, executor), R"({"success":true})");
    }
    hermit::Config cfg;
    cfg.llm.model_action = "load";
    cfg.llm.model = "model";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"success":false})" };
    } };
    EXPECT_THROW(hermit::llm::ManageLlamaCppModel(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, downloads_and_deletes_llama_cpp_router_models)
{
    hermit::Config cfg;
    cfg.llm.model_action = "download";
    cfg.llm.model_action_options = R"({"model":"ggml-org/model:Q4_K_M","sidecars":["mmproj","mtp"]})";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-model"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor download_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/models");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"model":"ggml-org/model:Q4_K_M","sidecars":["mmproj","mtp"]})"));
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-model");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::DownloadLlamaCppModel(cfg, download_executor), R"({"success":true})");
    cfg.llm.model_action_options = R"({"model":"catalog/model","sidecars":["unsupported"]})";
    EXPECT_THROW(hermit::llm::DownloadLlamaCppModel(cfg, download_executor), hermit::CommandLineException);
    cfg.llm.model_action_options = R"({"model":"catalog/model"})";
    const hermit::public_api::HttpExecutor unsuccessful_download{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"success":false})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::DownloadLlamaCppModel(cfg, unsuccessful_download), hermit::CommandLineException);

    cfg.llm.model_action = "delete";
    cfg.llm.model = "org/model:Q4&K_M";
    cfg.llm.model_action_options = R"({"sidecar":"mmproj"})";
    const hermit::public_api::HttpExecutor delete_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/models?model=org/model:Q4%26K_M&sidecar=mmproj");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-model");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::DeleteLlamaCppModel(cfg, delete_executor), R"({"success":true})");

    cfg.llm.model_action_options = R"({"sidecar":"unknown"})";
    EXPECT_THROW(hermit::llm::DeleteLlamaCppModel(cfg, delete_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_llama_cpp_slots_and_validates_slot_state)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-api"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 5;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/slots");
        EXPECT_EQ(request.body, "");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-api");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 5 });
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"id":0,"is_processing":false,"n_ctx":8192,"params":{}},{"id":1,"is_processing":true,"n_ctx":8192,"params":{}}])" };
    } };
    EXPECT_NE(hermit::llm::GetLlamaCppSlots(cfg, executor).find("is_processing"), std::string::npos);
    for (const std::string response_body : { "{}", R"([{"id":-1,"is_processing":false}])",
        R"([{"id":0,"is_processing":"false"}])" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::GetLlamaCppSlots(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, requests_llama_cpp_slots_with_fail_on_no_slot)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llama_cpp.fail_on_no_slot = true;
    const hermit::public_api::HttpExecutor available_slots{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/slots?fail_on_no_slot=1");
        return hermit::public_api::HttpResponseData{ 200, R"([{"id":0,"is_processing":false}])" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::GetLlamaCppSlots(cfg, available_slots)).at(0).at("id"), 0);

    const hermit::public_api::HttpExecutor no_available_slots{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/slots?fail_on_no_slot=1");
        return hermit::public_api::HttpResponseData{ 503, R"({"error":{"code":503,"message":"no slot available"}})" };
    } };
    EXPECT_THROW(hermit::llm::GetLlamaCppSlots(cfg, no_available_slots), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, saves_restores_and_erases_llama_cpp_slot_prompt_cache)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-api"})";
    cfg.llm.model = "router-model";
    cfg.llama_cpp.slot_id = 2;
    cfg.llama_cpp.slot_cache_file = "prompt-cache.bin";

    for (const std::string& action : { "save", "restore", "erase" })
    {
        cfg.llm.model_action = action;
        const std::string response_body{ action == "save"
            ? R"({"id_slot":2,"filename":"prompt-cache.bin","n_saved":20,"n_written":1024,"timings":{"save_ms":2.5}})"
            : action == "restore"
                ? R"({"id_slot":2,"filename":"prompt-cache.bin","n_restored":20,"n_read":1024,"timings":{"restore_ms":3.0}})"
                : R"({"id_slot":2,"n_erased":20})" };
        const hermit::public_api::HttpExecutor executor{ [&cfg, &action, &response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/slots/2?action=" + action);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer llama-token");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-api");
            const nlohmann::json sent = nlohmann::json::parse(request.body);
            EXPECT_EQ(sent.at("model"), "router-model");
            if (action == "save" || action == "restore") EXPECT_EQ(sent.at("filename"), "prompt-cache.bin");
            else EXPECT_FALSE(sent.contains("filename"));
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::ManageLlamaCppSlot(cfg, executor), response_body) << action;
    }

    cfg.llm.model_action = "save";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id_slot":4,"filename":"other.bin","n_saved":-1,"n_written":0})" };
    } };
    EXPECT_THROW(hermit::llm::ManageLlamaCppSlot(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_llama_cpp_speech_and_preserves_binary_audio)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.llm.model = "tts-model";
    cfg.llm.api_options = R"({"input":"Hello there.","voice":{"id":"speaker-a"},"response_format":"wav","stream_format":"audio","speed":1.1,"instructions":"ignored by llama.cpp"})";
    cfg.http_headers = R"({"X-Proxy-Token":"tts"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::string audio_data{ "RIFF\0WAVE\x01\x02", 11 };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&audio_data](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/speech");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "tts");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "tts-model");
        EXPECT_EQ(body.at("input"), "Hello there.");
        EXPECT_EQ(body.at("voice").at("id"), "speaker-a");
        EXPECT_EQ(body.at("response_format"), "wav");
        EXPECT_EQ(body.at("stream_format"), "audio");
        EXPECT_DOUBLE_EQ(body.at("speed").get<double>(), 1.1);
        EXPECT_TRUE(handler(std::string_view{ audio_data.data(), 5U }));
        EXPECT_TRUE(handler(std::string_view{ audio_data.data() + 5U, audio_data.size() - 5U }));
        return hermit::public_api::HttpStreamResponseData{ 200, "audio/wav;rate=24000" };
    } };
    const hermit::public_api::HttpResponseData response{ hermit::llm::CreateLlamaCppSpeech(cfg, {}, stream_executor) };
    EXPECT_EQ(response.body, audio_data);
    EXPECT_TRUE(response.is_binary);
    EXPECT_EQ(response.content_type, "audio/wav;rate=24000");

    cfg.llm.model.clear();
    cfg.llm.api_options = R"({"input":"Hello","voice":"female","response_format":"pcm"})";
    const std::string pcm_data{ "\x01\x02\0\x03", 4 };
    const hermit::public_api::HttpExecutor pcm_executor{ [&pcm_data](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_FALSE(body.contains("model"));
        EXPECT_EQ(body.at("response_format"), "pcm");
        return hermit::public_api::HttpResponseData{ 200, pcm_data, "audio/pcm;rate=24000", true };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppSpeech(cfg, pcm_executor, {}).body, pcm_data);

    cfg.llm.api_path = "/audio/speech";
    const hermit::public_api::HttpExecutor alias_executor{ [&pcm_data](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/audio/speech");
        return hermit::public_api::HttpResponseData{ 200, pcm_data, "audio/pcm", true };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppSpeech(cfg, alias_executor, {}).body, pcm_data);
    cfg.llm.api_path.clear();

    for (const std::string& request_body : { "{}", R"({"input":2})", R"({"input":"Hello","voice":{}})",
        R"({"input":"Hello","response_format":"mp3"})", R"({"input":"Hello","stream_format":"sse"})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::CreateLlamaCppSpeech(cfg, pcm_executor, stream_executor), hermit::CommandLineException) << request_body;
    }
    cfg.llm.api_options = R"({"input":"Hello","response_format":"wav"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not audio", "application/json", false };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppSpeech(cfg, invalid_response, {}), hermit::CommandLineException);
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
        return hermit::public_api::HttpResponseData{ 200, "RIFFwave", "audio/wav", true };
    } };
    cfg.llm.api_options = R"({"input":"Hello"})";
    cfg.llm.model = "configured-tts-model";
    EXPECT_EQ(hermit::llm::CreateOllamaSpeech(cfg, executor, {}).body, "RIFFwave");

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

TEST(llm_backend_parameters, creates_vllm_omni_speech_and_streams_raw_audio)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"tts"})";
    cfg.llm.model = "Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice";
    cfg.llm.api_options = R"({"input":"Hello there.","voice":"vivian","response_format":"wav","language":"English"})";
    const std::string wav{ "RIFF\0WAVE\x01\x02", 10 };
    const hermit::public_api::HttpExecutor executor{ [&wav](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.target, "/v1/audio/speech");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "tts");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice");
        EXPECT_EQ(body.at("input"), "Hello there.");
        EXPECT_EQ(body.at("voice"), "vivian");
        return hermit::public_api::HttpResponseData{ 200, wav, "audio/wav;rate=24000", true };
    } };
    const auto response{ hermit::llm::CreateVllmOmniSpeech(cfg, executor, {}) };
    EXPECT_EQ(response.body, wav);
    EXPECT_TRUE(response.is_binary);

    const hermit::public_api::HttpExecutor format_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const auto body = nlohmann::json::parse(request.body);
        const std::string& format{ body.at("response_format").get_ref<const std::string&>() };
        const std::string content_type{ format == "mp3" ? "audio/mpeg" : format == "flac" ? "audio/flac" : "audio/ogg" };
        return hermit::public_api::HttpResponseData{ 200, "audio", content_type, true };
    } };
    for (const auto& format : { "mp3", "flac", "opus" })
    {
        cfg.llm.api_options = nlohmann::json{ {"input", "Hello"}, {"response_format", format} }.dump();
        EXPECT_EQ(hermit::llm::CreateVllmOmniSpeech(cfg, format_executor, {}).body, "audio");
    }

    cfg.llm.api_options = R"({"input":"Hello","response_format":"pcm","stream_format":"audio"})";
    const std::string pcm{ "\x01\x02\x03\x04", 4 };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&pcm](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("stream_format"), "audio");
        EXPECT_TRUE(handler(std::string_view{ pcm.data(), pcm.size() }));
        return hermit::public_api::HttpStreamResponseData{ 200, "audio/pcm;rate=24000" };
    } };
    EXPECT_EQ(hermit::llm::CreateVllmOmniSpeech(cfg, {}, stream_executor).body, pcm);

    cfg.llm.api_options = R"({"input":"Hello","response_format":"pcm","stream":true})";
    const std::string sse{
        "event: speech.audio.delta\r\ndata: {\"type\":\"speech.audio.delta\",\"audio\":\"AQIDBA==\",\"response_format\":\"pcm\",\"sample_rate\":24000,\"channels\":1}\r\n\r\n"
        "event: speech.audio.done\r\ndata: {\"type\":\"speech.audio.done\",\"duration\":1.2,\"usage\":{\"input_tokens\":1,\"output_tokens\":2,\"total_tokens\":3}}\r\n\r\n" };
    const hermit::public_api::HttpStreamExecutor sse_executor{ [&sse](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_TRUE(body.at("stream").get<bool>());
        EXPECT_EQ(body.at("response_format"), "pcm");
        EXPECT_TRUE(handler(std::string_view{ sse.data(), 73U }));
        EXPECT_TRUE(handler(std::string_view{ sse.data() + 73U, sse.size() - 73U }));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const auto sse_response{ hermit::llm::CreateVllmOmniSpeech(cfg, {}, sse_executor) };
    EXPECT_EQ(sse_response.body, pcm);
    EXPECT_EQ(sse_response.content_type, "audio/pcm");
    EXPECT_TRUE(sse_response.is_binary);

    for (const auto& invalid_sse : {
        "event: speech.audio.delta\ndata: {\"type\":\"speech.audio.delta\",\"audio\":\"%%%\",\"response_format\":\"pcm\",\"sample_rate\":24000,\"channels\":1}\n\n",
        "event: speech.audio.error\ndata: {\"type\":\"speech.audio.error\",\"error\":{\"message\":\"failed\"}}\n\n",
        "event: speech.audio.delta\ndata: {\"type\":\"speech.audio.delta\",\"audio\":\"AQIDBA==\",\"response_format\":\"pcm\",\"sample_rate\":24000,\"channels\":1}\n\n" })
    {
        const hermit::public_api::HttpStreamExecutor invalid_sse_executor{ [&invalid_sse](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            EXPECT_TRUE(handler(invalid_sse));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmOmniSpeech(cfg, {}, invalid_sse_executor), hermit::CommandLineException);
    }

    const std::string error_sse{
        "event: speech.audio.error\ndata: {\"type\":\"speech.audio.error\",\"error\":{\"message\":\"speech-server-secret-sentinel\"}}\n\n" };
    const hermit::public_api::HttpStreamExecutor error_sse_executor{ [&error_sse](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_TRUE(handler(error_sse));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    try
    {
        (void)hermit::llm::CreateVllmOmniSpeech(cfg, {}, error_sse_executor);
        FAIL() << "vLLM-Omni speech error events should terminate the request";
    }
    catch (const hermit::CommandLineException& error)
    {
        const std::string* description{ boost::get_error_info<hermit::error_info::Description>(error) };
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(*description, "vLLM-Omni speech generation failed");
        EXPECT_EQ(description->find("speech-server-secret-sentinel"), std::string::npos);
    }

    for (const auto& request_body : { "{}", R"({"input":3})", R"({"input":"Hello","speed":5})",
        R"({"input":"Hello","response_format":"aac"})", R"({"input":"Hello","stream":true,"speed":1.5})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::CreateVllmOmniSpeech(cfg, executor, stream_executor), hermit::CommandLineException)
            << request_body;
    }
}

TEST(llm_backend_parameters, generates_vllm_omni_audio_and_validates_binary_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"audio"})";
    cfg.llm.model = "stabilityai/stable-audio-open-1.0";
    cfg.llm.api_options = R"({"input":"Ocean waves","audio_length":5,"seed":42,"extra_params":{"steps":12}})";
    const std::string audio{ "RIFF\0WAVE\x01\x02", 10 };
    const hermit::public_api::HttpExecutor executor{ [&audio](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.target, "/v1/audio/generate");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "audio");
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "stabilityai/stable-audio-open-1.0");
        EXPECT_EQ(body.at("input"), "Ocean waves");
        EXPECT_EQ(body.at("audio_length"), 5);
        EXPECT_EQ(body.at("seed"), 42);
        EXPECT_EQ(body.at("extra_params").at("steps"), 12);
        return hermit::public_api::HttpResponseData{ 200, audio, "audio/wav;rate=44100", true };
    } };
    const auto response{ hermit::llm::GenerateVllmOmniAudio(cfg, executor) };
    EXPECT_EQ(response.body, audio);
    EXPECT_TRUE(response.is_binary);

    const hermit::public_api::HttpExecutor format_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const auto body = nlohmann::json::parse(request.body);
        const std::string& format{ body.at("response_format").get_ref<const std::string&>() };
        const std::string content_type{ format == "mp3" ? "audio/mpeg" : format == "flac" ? "audio/flac"
            : format == "pcm" ? "audio/pcm" : format == "opus" ? "audio/opus" : "audio/wav" };
        return hermit::public_api::HttpResponseData{ 200, "audio", content_type, true };
    } };
    for (const auto& format : { "wav", "mp3", "flac", "pcm", "opus" })
    {
        cfg.llm.api_options = nlohmann::json{ {"input", "Ocean waves"}, {"response_format", format} }.dump();
        EXPECT_EQ(hermit::llm::GenerateVllmOmniAudio(cfg, format_executor).body, "audio");
    }

    for (const auto& request_body : { "{}", R"({"input":3})", R"({"input":"sound","speed":5})",
        R"({"input":"sound","response_format":"aac"})",
        R"({"input":"sound","seed":"42"})", R"({"input":"sound","num_inference_steps":1.5})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::GenerateVllmOmniAudio(cfg, executor), hermit::CommandLineException) << request_body;
    }

    cfg.llm.api_options = R"({"input":"sound","response_format":"mp3"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "", "audio/mpeg", true };
    } };
    EXPECT_THROW(hermit::llm::GenerateVllmOmniAudio(cfg, invalid_response), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::GenerateVllmOmniAudio(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, creates_vllm_omni_batch_speech_and_validates_results)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"batch"})";
    cfg.llm.model = "Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice";
    cfg.llm.api_options = R"({"items":[{"input":"Hello","voice":"vivian"},{"input":""}],"language":"English","response_format":"wav"})";
    const std::string response_body{
        R"({"id":"speech-batch-1","total":2,"succeeded":1,"failed":1,"results":[)"
        R"({"index":0,"status":"success","audio_data":"AQIDBA==","media_type":"audio/wav",)"
        R"("usage":{"input_tokens":3,"output_tokens":2,"total_tokens":5,"input_token_details":{"text_tokens":2,"audio_tokens":1}}},)"
        R"({"index":1,"status":"error","error":"Input text cannot be empty"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.target, "/v1/audio/speech/batch");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "batch");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice");
        EXPECT_EQ(body.at("items").size(), 2U);
        EXPECT_EQ(body.at("language"), "English");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json; charset=utf-8" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateVllmOmniSpeechBatch(cfg, executor));
    EXPECT_EQ(response.at("succeeded"), 1U);
    EXPECT_EQ(response.at("failed"), 1U);
    EXPECT_EQ(response.at("results").at(0).at("audio_data"), "AQIDBA==");

    for (const std::string malformed_request : {
        "{}", R"({"items":[]})", R"({"items":[{}]})", R"({"items":[{"input":1}]})",
        R"({"items":[{"input":"hello","speed":5}]})",
        R"({"items":[{"input":"hello","response_format":"aac"}]})" })
    {
        cfg.llm.api_options = malformed_request;
        EXPECT_THROW(hermit::llm::CreateVllmOmniSpeechBatch(cfg, executor), hermit::CommandLineException)
            << malformed_request;
    }
    cfg.llm.api_options = R"({"items":[{"input":"hello"}]})";

    for (const std::string malformed_response : {
        "{}",
        R"({"id":"batch","total":1,"succeeded":1,"failed":0,"results":[{"index":0,"status":"success","audio_data":"%%%","media_type":"audio/wav","usage":{"input_tokens":0,"output_tokens":0,"total_tokens":0,"input_token_details":{"text_tokens":0,"audio_tokens":0}}}]})",
        R"({"id":"batch","total":1,"succeeded":1,"failed":0,"results":[{"index":0,"status":"success","audio_data":"AQIDBA==","media_type":"audio/aac","usage":{"input_tokens":0,"output_tokens":0,"total_tokens":0,"input_token_details":{"text_tokens":0,"audio_tokens":0}}}]})",
        R"({"id":"batch","total":1,"succeeded":1,"failed":0,"results":[{"index":0,"status":"success","audio_data":"AQIDBA==","media_type":"audio/wav","usage":{"input_tokens":4,"output_tokens":0,"total_tokens":4,"input_token_details":{"text_tokens":1,"audio_tokens":1}}}]})",
        R"({"id":"batch","total":1,"succeeded":0,"failed":1,"results":[{"index":1,"status":"error","error":"failed"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmOmniSpeechBatch(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
}

TEST(llm_backend_parameters, creates_native_llama_cpp_tts_from_json_or_multipart)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.api_path = "/tts";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-tts"})";
    cfg.llm.model = "tts-model";
    cfg.llm.api_options = R"({"prompt":"Hello","lang":"en","raw_prompt":false,"speaker_ref_b64":"base64","speaker_ref_text":"Hello","top_k":4,"top_p":0.9,"temperature":0.7,"repeat_penalty":1.05,"seed":42,"speed":1.1,"loudness":-14.0,"cfg_scale":1.0,"flow_steps":12,"n_predict":128,"response_format":"pcm16"})";
    const std::string pcm16_data{ "\x01\x02\x03\x04", 4 };
    const hermit::public_api::HttpExecutor executor{ [&pcm16_data](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tts");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-tts");
        const nlohmann::json options = nlohmann::json::parse(request.body);
        EXPECT_EQ(options.at("prompt"), "Hello");
        EXPECT_EQ(options.at("model"), "tts-model");
        EXPECT_EQ(options.at("response_format"), "pcm16");
        EXPECT_EQ(options.at("flow_steps"), 12);
        return hermit::public_api::HttpResponseData{ 200, pcm16_data, "audio/pcm;rate=24000;encoding=signed-int;bits=16", true };
    } };
    const hermit::filesystem::FileReader unused_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "JSON TTS must not read a request body file";
        return std::string{};
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppTts(cfg, executor, {}, unused_reader).body, pcm16_data);

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid native TTS options must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "", "audio/wav", true };
    } };
    for (const std::string& options : { R"({"input":"Hello","response_format":"mp3"})",
        R"({"input":"Hello","flow_steps":1025})", R"({"input":"Hello","speed":0})",
        R"({"input":2})", R"({"prompt":"Hello","raw_prompt":"false"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLlamaCppTts(cfg, unused_executor, {}, unused_reader), hermit::CommandLineException) << options;
    }

    cfg.llm.api_options = R"({"input":"Hello","stream":true,"response_format":"wav"})";
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/tts");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-tts");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        EXPECT_TRUE(handler("WAVE"));
        return hermit::public_api::HttpStreamResponseData{ 200, "audio/wav" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppTts(cfg, unused_executor, stream_executor, unused_reader).body, "WAVE");

    cfg.llm.api_options.clear();
    cfg.llm.api_body_file = "speaker-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=HermitBoundary";
    const std::string multipart_body{ "--HermitBoundary\r\nContent-Disposition: form-data; name=\"input\"\r\n\r\nHello\r\n--HermitBoundary\r\nContent-Disposition: form-data; name=\"speaker_ref\"; filename=\"voice.wav\"\r\n\r\nAUDIO\r\n--HermitBoundary--\r\n" };
    const hermit::filesystem::FileReader reader{ [&multipart_body](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speaker-form.bin" });
        EXPECT_EQ(mode, std::ios::binary);
        return multipart_body;
    } };
    const hermit::public_api::HttpExecutor multipart_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/tts");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-tts");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=HermitBoundary");
        EXPECT_TRUE(request.body.find("name=\"speaker_ref\"") != std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, "WAVE", "audio/wav", true };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppTts(cfg, multipart_executor, {}, reader), hermit::CommandLineException);
    cfg.llm.model.clear();
    EXPECT_EQ(hermit::llm::CreateLlamaCppTts(cfg, multipart_executor, {}, reader).content_type, "audio/wav");
}

TEST(llm_backend_parameters, transcribes_audio_with_llama_cpp_multipart_contract)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.llm.api_body_file = "audio-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=HermitBoundary";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    std::string multipart_body{ "--HermitBoundary\r\nContent-Disposition: form-data; name=\"file\"; filename=\"audio.wav\"\r\n\r\nAUDIO" };
    multipart_body.push_back('\0');
    multipart_body += "BYTES\r\n--HermitBoundary--\r\n";
    const hermit::filesystem::FileReader reader{ [&multipart_body](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "audio-form.bin" });
        EXPECT_EQ(mode, std::ios::binary);
        return multipart_body;
    } };
    const hermit::public_api::HttpExecutor executor{ [&multipart_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=HermitBoundary");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_EQ(request.body, multipart_body);
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized words"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppTranscription(cfg, executor, reader), R"({"text":"recognized words"})");

    cfg.llm.api_path = "/audio/transcriptions";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/audio/transcriptions");
        return hermit::public_api::HttpResponseData{ 200, "recognized words", "text/plain" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppTranscription(cfg, alias_executor, reader), "recognized words");

    cfg.llm.api_path = "/";
    cfg.llm.api_content_type = "multipart/form-data";
    EXPECT_THROW(hermit::llm::CreateLlamaCppTranscription(cfg, executor, reader), hermit::CommandLineException);
    cfg.llm.api_content_type = "multipart/form-data; boundary=HermitBoundary";
    const hermit::public_api::HttpExecutor invalid_json{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"text":3})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppTranscription(cfg, invalid_json, reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, builds_vllm_audio_transcription_and_translation_multipart)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "asr-model";
    cfg.llm.audio_file = "speech.wav";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Trace":"speech-1"})";
    cfg.llm.api_options = R"({"language":"ja","response_format":"verbose_json","temperature":0.2,"stream":false,"timestamp_granularities":["word","segment"]})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::string audio_data{ "RIFF\0WAVE\x01\x02", 12 };
    const hermit::filesystem::FileReader reader{ [&audio_data](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech.wav" });
        EXPECT_EQ(mode, std::ios::binary);
        return audio_data;
    } };
    const auto expect_request = [&audio_data](const hermit::public_api::HttpRequestData& request,
        std::string_view target)
    {
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, target);
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary=HermitBoundary"));
        const std::string_view boundary{ request.content_type.data() + std::string_view{ "multipart/form-data; boundary=" }.size(),
            request.content_type.size() - std::string_view{ "multipart/form-data; boundary=" }.size() };
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "speech-1");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_NE(request.body.find("name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n"), std::string::npos);
        EXPECT_NE(request.body.find(audio_data), std::string::npos);
        EXPECT_NE(request.body.find("name=\"model\"\r\n\r\nasr-model\r\n"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"language\"\r\n\r\nja\r\n"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"temperature\"\r\n\r\n0.2\r\n"), std::string::npos);

        EXPECT_NE(request.body.find("name=\"timestamp_granularities[]\"\r\n\r\nsegment\r\n"), std::string::npos);
        EXPECT_NE(request.body.find("--" + std::string{ boundary } + "--\r\n"), std::string::npos);
    };
    const hermit::public_api::HttpExecutor transcription_executor{ [&expect_request](const hermit::public_api::HttpRequestData& request)
    {
        expect_request(request, "/v1/audio/transcriptions");
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized words"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::TranscribeVllmAudio(cfg, transcription_executor, reader), R"({"text":"recognized words"})");

    const hermit::public_api::HttpExecutor translation_executor{ [&expect_request](const hermit::public_api::HttpRequestData& request)
    {
        expect_request(request, "/v1/audio/translations");
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"translated words"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::TranslateVllmAudio(cfg, translation_executor, reader), R"({"text":"translated words"})");

    cfg.llm.api_options = R"({"file":"other.wav"})";
    EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, transcription_executor, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, streams_vllm_audio_translation_as_chat_completion_sse)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "whisper-model";
    cfg.llm.audio_file = "speech.wav";
    cfg.backend_connection.api_key = "api-token";
    cfg.llm.api_options = R"({"language":"it","stream":true,"stream_include_usage":true})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech.wav" });
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "audio-bytes" };
    } };
    const std::string content_chunk{ "data: {\"id\":\"tr-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"whisper-model\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Hello\"},\"finish_reason\":null}]}\r\n\r\n" };
    const std::string finish_chunk{ "data: {\"id\":\"tr-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"whisper-model\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n" };
    const std::string usage_chunk{ "data: {\"id\":\"tr-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"whisper-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":4,\"completion_tokens\":2,\"total_tokens\":6}}\n\n" };
    const std::string done{ "data: [DONE]\n\n" };
    std::string received;
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming translation must use the stream executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/translations");
        EXPECT_EQ(request.options.authorization, "Bearer api-token");
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_NE(request.body.find("name=\"file\"; filename=\"speech.wav\""), std::string::npos);
        EXPECT_NE(request.body.find("name=\"model\"\r\n\r\nwhisper-model"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"language\"\r\n\r\nit"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"stream\"\r\n\r\ntrue"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"stream_include_usage\"\r\n\r\ntrue"), std::string::npos);
        EXPECT_TRUE(stream_handler(std::string_view{ content_chunk }.substr(0, 37)));
        EXPECT_TRUE(stream_handler(std::string_view{ content_chunk }.substr(37)));
        EXPECT_TRUE(stream_handler(finish_chunk));
        EXPECT_TRUE(stream_handler(usage_chunk));
        EXPECT_TRUE(stream_handler(done));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    EXPECT_TRUE(hermit::llm::TranslateVllmAudio(cfg, http_executor, stream_executor, reader, handler));
    EXPECT_EQ(received, content_chunk + finish_chunk + usage_chunk + done);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_audio_translation_streams)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "whisper-model";
    cfg.llm.audio_file = "speech.wav";
    cfg.llm.api_options = R"({"stream":true})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "audio-bytes" };
    } };
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming translation must use the stream executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    const std::string valid_chunk{ "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"}}]}\n\n" };

    const std::vector<std::pair<std::string, std::string>> responses{
        { "text/event-stream", valid_chunk },
        { "text/event-stream", "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":4}}]}\n\ndata: [DONE]\n\n" },
        { "application/json", valid_chunk + "data: [DONE]\n\n" }
    };
    for (const auto& [content_type, body] : responses)
    {
        SCOPED_TRACE(content_type + ": " + body);
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&content_type, &body](
            const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_TRUE(stream_handler(body));
            return hermit::public_api::HttpStreamResponseData{ 200, content_type };
        } };
        EXPECT_THROW(hermit::llm::TranslateVllmAudio(cfg, http_executor, stream_executor, reader, handler),
            hermit::CommandLineException);
    }

    cfg.llm.api_options = R"({"stream":"true"})";
    const hermit::public_api::HttpStreamExecutor unused_stream_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        ADD_FAILURE() << "invalid stream options must be rejected before sending the request";
        return hermit::public_api::HttpStreamResponseData{};
    } };
    EXPECT_THROW(hermit::llm::TranslateVllmAudio(cfg, http_executor, unused_stream_executor, reader, handler),
        std::invalid_argument);
}

TEST(llm_backend_parameters, builds_textgen_audio_transcription_multipart)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.llm.audio_file = "speech.wav";
    cfg.backend_connection.api_key = "text-generation-webui-token";
    cfg.http_headers = R"({"X-Trace":"transcription-1"})";
    cfg.llm.api_options = R"({"language":"ja"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::string audio_data{ "RIFF\0WAVE", 9 };
    const hermit::filesystem::FileReader reader{ [&audio_data](const std::filesystem::path& path,
        std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech.wav" });
        EXPECT_EQ(mode, std::ios::binary);
        return audio_data;
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "textgen-host");
        EXPECT_EQ(request.port, "5000");
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_EQ(request.options.authorization, "Bearer text-generation-webui-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "transcription-1");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_NE(request.body.find("name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav"), std::string::npos);
        EXPECT_NE(request.body.find(std::string{ "RIFF\0WAVE", 9 }), std::string::npos);
        EXPECT_NE(request.body.find("name=\"model\"\r\n\r\ntiny\r\n"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"language\"\r\n\r\nja\r\n"), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized words"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::TranscribeTgAudio(cfg, executor, reader), R"({"text":"recognized words"})");

    cfg.llm.model = "large-v3";
    cfg.llm.api_options = "{}";
    const hermit::public_api::HttpExecutor explicit_model_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_NE(request.body.find("name=\"model\"\r\n\r\nlarge-v3\r\n"), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized words"})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::TranscribeTgAudio(cfg, explicit_model_executor, reader));

    cfg.llm.api_options = R"({"model":"duplicate"})";
    EXPECT_THROW(hermit::llm::TranscribeTgAudio(cfg, explicit_model_executor, reader), std::invalid_argument);
    cfg.llm.api_options = "{}";
    const hermit::public_api::HttpExecutor invalid_content_type_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized words"})", "text/plain" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeTgAudio(cfg, invalid_content_type_executor, reader), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor invalid_schema_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"text":2})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeTgAudio(cfg, invalid_schema_executor, reader), hermit::CommandLineException);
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
}

TEST(llm_backend_parameters, transcribes_pcm_with_llama_cpp_realtime_session)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "https://llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.model = "router model";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Trace":"realtime-1"})";
    cfg.llm.audio_file = "speech.pcm";
    cfg.llama_cpp.realtime_sample_rate = 8000;
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech.pcm" });
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "\x01\x02\x03\x04", 4 };
    } };
    std::vector<nlohmann::json> sent_events;
    std::string transcript;
    const hermit::public_api::HttpStreamHandler writer{ [&transcript](std::string_view delta)
    {
        transcript.append(delta);
        return true;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [&sent_events](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/v1/realtime?intent=transcription&model=router+model");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "realtime-1");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        std::string outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"type":"session.created"})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        sent_events.push_back(nlohmann::json::parse(outgoing));
        EXPECT_EQ(sent_events.back().at("type"), "session.update");
        EXPECT_EQ(sent_events.back().at("session").at("audio").at("input").at("format").at("rate"), 8000);
        EXPECT_TRUE(handler({ R"({"type":"session.updated","session":{"audio":{"input":{"format":{"rate":8000}}}}})", false }));
        while (source(outgoing) == hermit::public_api::WebsocketMessageSourceResult::kMessage)
            sent_events.push_back(nlohmann::json::parse(outgoing));
        EXPECT_EQ(sent_events.size(), 3U);
        EXPECT_EQ(sent_events[1].at("type"), "input_audio_buffer.append");
        EXPECT_EQ(sent_events[1].at("audio"), "AQIDBA==");
        EXPECT_EQ(sent_events[2], nlohmann::json({ { "type", "input_audio_buffer.commit" }, { "final", true } }));
        EXPECT_TRUE(handler({ R"({"type":"conversation.item.input_audio_transcription.delta","delta":"hello "})", false }));
        EXPECT_FALSE(handler({ R"({"type":"conversation.item.input_audio_transcription.completed","transcript":"hello world"})", false }));
    } };
    hermit::llm::TranscribeLlamaCppRealtime(cfg, executor, reader, writer);
    EXPECT_EQ(transcript, "hello ");

    cfg.llama_cpp.realtime_sample_rate = 7999;
    EXPECT_THROW(hermit::llm::TranscribeLlamaCppRealtime(cfg, executor, reader, writer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, transcribes_pcm_with_vllm_realtime_session)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "https://vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "realtime-asr";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Trace":"realtime-2"})";
    cfg.llm.audio_file = "speech.pcm";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech.pcm" });
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "\x01\x02\x03\x04", 4 };
    } };
    std::vector<nlohmann::json> sent_events;
    std::string transcript;
    const hermit::public_api::HttpStreamHandler writer{ [&transcript](std::string_view delta)
    {
        transcript.append(delta);
        return true;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [&sent_events](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/realtime");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "realtime-2");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        std::string outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"type":"session.created","id":"session-1"})", false }));
        auto result{ source(outgoing) };
        while (result == hermit::public_api::WebsocketMessageSourceResult::kMessage)
        {
            sent_events.push_back(nlohmann::json::parse(outgoing));
            result = source(outgoing);
        }
        EXPECT_EQ(result, hermit::public_api::WebsocketMessageSourceResult::kWait);
        ASSERT_EQ(sent_events.size(), 4U);
        EXPECT_EQ(sent_events[0], nlohmann::json({ { "type", "session.update" }, { "model", "realtime-asr" } }));
        EXPECT_EQ(sent_events[1], nlohmann::json({ { "type", "input_audio_buffer.commit" } }));
        EXPECT_EQ(sent_events[2], nlohmann::json({ { "type", "input_audio_buffer.append" }, { "audio", "AQIDBA==" } }));
        EXPECT_EQ(sent_events[3], nlohmann::json({ { "type", "input_audio_buffer.commit" }, { "final", true } }));
        EXPECT_TRUE(handler({ R"({"type":"transcription.delta","delta":"hello "})", false }));
        EXPECT_FALSE(handler({ R"({"type":"transcription.done","text":"hello world","usage":{"input_tokens":2}})", false }));
    } };
    hermit::llm::TranscribeVllmRealtime(cfg, executor, reader, writer);
    EXPECT_EQ(transcript, "hello ");

    const hermit::public_api::WebsocketSessionExecutor invalid_event_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        std::string outgoing;
        EXPECT_TRUE(handler({ R"({"type":"session.created"})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        ASSERT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.update");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        ASSERT_EQ(nlohmann::json::parse(outgoing).at("type"), "input_audio_buffer.commit");
        EXPECT_THROW(handler({ R"({"type":"transcription.delta","delta":4})", false }), std::runtime_error);
    } };
    EXPECT_THROW(hermit::llm::TranscribeVllmRealtime(cfg, invalid_event_executor, reader, writer), hermit::CommandLineException);

    const hermit::filesystem::FileReader odd_size_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "abc" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeVllmRealtime(cfg, executor, odd_size_reader, writer), hermit::CommandLineException);

    cfg.llm.model.clear();
    EXPECT_THROW(hermit::llm::TranscribeVllmRealtime(cfg, executor, reader, writer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_vllm_omni_speech_over_text_input_websocket)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_path = "/";
    cfg.backend_connection.host = "https://omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.llm.model = "tts-model";
    cfg.llm.prompt = std::string(4095U, 'a') + "音声";
    cfg.llm.api_options = R"({"voice":"vivian","response_format":"pcm","stream_audio":true})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "an inline prompt must not read a file";
        return std::string{};
    } };
    const std::string audio{ "\x01\x02\x03\x04", 4 };
    std::string sent_text;
    const hermit::public_api::WebsocketSessionExecutor executor{ [&sent_text, &audio](
        const hermit::public_api::HttpRequestData& request, const hermit::public_api::WebsocketMessageSource& source,
        const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/audio/speech/stream");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        sent_text.clear();
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const auto config = nlohmann::json::parse(outgoing);
        EXPECT_EQ(config.at("type"), "session.config");
        EXPECT_EQ(config.at("model"), "tts-model");
        EXPECT_EQ(config.at("response_format"), "pcm");
        EXPECT_TRUE(config.at("stream_audio").get<bool>());
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        auto text_event = nlohmann::json::parse(outgoing);
        EXPECT_EQ(text_event.at("type"), "input.text");
        sent_text += text_event.at("text").get<std::string>();
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        text_event = nlohmann::json::parse(outgoing);
        EXPECT_EQ(text_event.at("type"), "input.text");
        sent_text += text_event.at("text").get<std::string>();
        EXPECT_EQ(sent_text, std::string(4095U, 'a') + "音声");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "input.done");
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);

        EXPECT_TRUE(handler({ R"({"type":"audio.start","utterance_index":0,"sentence_index":0,"format":"pcm","sample_rate":24000,"channels":1})", false }));
        EXPECT_TRUE(handler({ audio, true }));
        EXPECT_TRUE(handler({ R"({"type":"audio.done","utterance_index":0,"sentence_index":0,"total_bytes":4,"error":false})", false }));
        EXPECT_FALSE(handler({ R"({"type":"session.done","utterance_index":0,"total_sentences":1})", false }));
    } };
    const std::vector<std::string> segments{ hermit::llm::CreateVllmOmniSpeechStream(cfg, executor, reader) };
    ASSERT_EQ(segments.size(), 1U);
    EXPECT_EQ(segments.front(), audio);

    cfg.llm.prompt.clear();
    cfg.llm.prompt_file = "speech-prompt";
    const std::string file_prompt{ std::string(4095U, 'a') + "音声" };
    const hermit::filesystem::FileReader prompt_reader{ [&file_prompt](const std::filesystem::path& path, std::ios_base::openmode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech-prompt.txt" });
        return file_prompt;
    } };
    const std::vector<std::string> file_prompt_segments{
        hermit::llm::CreateVllmOmniSpeechStream(cfg, executor, prompt_reader) };
    ASSERT_EQ(file_prompt_segments.size(), 1U);
    EXPECT_EQ(file_prompt_segments.front(), audio);

    cfg.llm.prompt = std::string(4095U, 'a') + "音声";
    cfg.llm.prompt_file.clear();
    cfg.llm.api_options = R"({"split_granularity":"sentence","response_format":"pcm","stream_audio":true})";
    const auto split_segments{ hermit::llm::CreateVllmOmniSpeechStream(cfg, executor, reader) };
    ASSERT_EQ(split_segments.size(), 1U);
    EXPECT_EQ(split_segments.front(), audio);
}

TEST(llm_backend_parameters, runs_vllm_omni_duplex_session_until_graceful_close)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "https://duplex-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "duplex-token";
    cfg.llm.model = "Qwen/Qwen3-Omni";
    cfg.llm.api_options = R"({"modalities":["text","audio"]})";
    cfg.llm.api_websocket_messages = {
        R"({"type":"response.create","response":{"instructions":"hello"}})",
        R"({"type":"input_audio_buffer.append","audio":"AQID"})",
        R"({"type":"input.text.append","text":"and tomorrow?"})",
        R"({"type":"barge_in"})",
        R"({"type":"playback.ack","played_ms":10,"committed_ms":10,"truncate":true})",
        R"({"type":"response.create","response":{"instructions":"follow-up"}})" };
    cfg.vllm_omni_duplex.response_count = 2;
    cfg.http_headers = R"({"X-Trace":"duplex"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    std::string output;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "duplex session configuration must not read a file";
        return std::string{};
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&output](std::string_view chunk)
    {
        output.append(chunk);
        return true;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "duplex-host");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/realtime?duplex=1");
        EXPECT_EQ(request.options.authorization, "Bearer duplex-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "duplex");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const nlohmann::json update = nlohmann::json::parse(outgoing);
        EXPECT_EQ(update.at("type"), "session.update");
        EXPECT_EQ(update.at("session").at("model"), "Qwen/Qwen3-Omni");
        EXPECT_EQ(update.at("session").at("modalities"), nlohmann::json::array({ "text", "audio" }));
        EXPECT_TRUE(handler({ R"({"type":"session.created","server_event_seq":0,"session":{"id":"session-1","capabilities":{"text":true,"audio":true,"optional_input_modalities":["text"],"supports_barge_in":true,"supports_audio_truncate":true}}})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("server_event_seq"), 0U);
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "response.create");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "input_audio_buffer.append");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "input.text.append");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "barge_in");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_TRUE(nlohmann::json::parse(outgoing).at("truncate").get<bool>());
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":1})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("server_event_seq"), 1U);
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("response").at("instructions"), "follow-up");
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":2})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("server_event_seq"), 2U);
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.close");
        EXPECT_FALSE(handler({ R"({"type":"session.closed","server_event_seq":3})", false }));
    } };

    hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer);
    EXPECT_EQ(std::count(output.begin(), output.end(), '\n'), 4);
    EXPECT_NE(output.find(R"("type":"session.created")"), std::string::npos);
    EXPECT_NE(output.find(R"("type":"session.closed")"), std::string::npos);
}

TEST(llm_backend_parameters, closes_vllm_omni_duplex_before_sending_events_after_response_limit)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "duplex-host";
    cfg.llm.model = "Qwen/Qwen3-Omni";
    cfg.llm.api_options = R"({"modalities":["text"]})";
    cfg.llm.api_websocket_messages = {
        R"({"type":"response.create","response":{"instructions":"first"}})",
        R"({"type":"response.create","response":{"instructions":"must not be sent"}})" };
    cfg.vllm_omni_duplex.response_count = 1;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "duplex session configuration must not read a file";
        return std::string{};
    } };
    const hermit::public_api::HttpStreamHandler writer{ [](std::string_view) { return true; } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.update");
        EXPECT_TRUE(handler({ R"({"type":"session.created","server_event_seq":0,"session":{"id":"session-1","capabilities":{"text":true}}})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("response").at("instructions"), "first");
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":1})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.close");
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_FALSE(handler({ R"({"type":"session.closed","server_event_seq":2})", false }));
    } };

    hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer);
}

TEST(llm_backend_parameters, resumes_vllm_omni_duplex_session_and_validates_replayed_events)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "duplex-host";
    cfg.backend_connection.port = "8000";
    cfg.vllm_omni_duplex.resume_mode = true;
    cfg.vllm_omni_duplex.resume_session_id = "duplex-session-1";
    cfg.vllm_omni_duplex.resume_token = "resume-secret";
    cfg.vllm_omni_duplex.last_received_server_event_seq = 40;
    cfg.vllm_omni_duplex.response_count = 1;
    std::string output;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "duplex resume must not read a session configuration file";
        return std::string{};
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&output](std::string_view chunk)
    {
        output.append(chunk);
        return true;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.target, "/v1/realtime?duplex=1&autostart=0");
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const nlohmann::json resume = nlohmann::json::parse(outgoing);
        EXPECT_EQ(resume.at("type"), "session.resume");
        EXPECT_EQ(resume.at("session_id"), "duplex-session-1");
        EXPECT_EQ(resume.at("resume_token"), "resume-secret");
        EXPECT_EQ(resume.at("last_received_server_event_seq"), 40U);
        EXPECT_TRUE(handler({ R"({"type":"session.resumed","server_event_seq":41,"session_id":"duplex-session-1","session":{"id":"duplex-session-1","state":"open"},"attachment_generation":2,"resume_token":"rotated-secret"})", false }));
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":42,"response":{"id":"response-1"}})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("server_event_seq"), 42U);
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.close");
        EXPECT_FALSE(handler({ R"({"type":"session.closed","server_event_seq":43})", false }));
    } };

    hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer);
    EXPECT_NE(output.find(R"("type":"session.resumed")"), std::string::npos);
    EXPECT_NE(output.find(R"("resume_token":"rotated-secret")"), std::string::npos);
    EXPECT_NE(output.find(R"("type":"response.done")"), std::string::npos);
    EXPECT_NE(output.find(R"("type":"session.closed")"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_vllm_omni_duplex_events_without_advertised_capabilities)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "duplex-host";
    cfg.llm.model = "Qwen/Qwen3-Omni";
    cfg.llm.api_options = R"({"modalities":["text"]})";
    cfg.vllm_omni_duplex.response_count = 1;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "duplex session configuration must not read a file";
        return std::string{};
    } };
    const hermit::public_api::HttpStreamHandler writer{ [](std::string_view) { return true; } };
    const std::vector<std::string> unsupported_events{
        R"({"type":"barge_in"})",
        R"({"type":"turn.signal","event":"barge_in"})",
        R"({"type":"input.text.append","text":"unsupported"})",
        R"({"type":"conversation.item.truncate","item_id":"item-1","audio_end_ms":10})",
        R"({"type":"playback.ack","played_ms":10,"committed_ms":10,"truncate":true})" };
    for (const std::string& client_event : unsupported_events)
    {
        cfg.llm.api_websocket_messages = { client_event };
        const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::WebsocketMessageSource& source,
            const hermit::public_api::WebsocketMessageHandler& handler)
        {
            std::string outgoing;
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
            EXPECT_TRUE(handler({ R"({"type":"session.created","server_event_seq":0,"session":{"id":"session-1","capabilities":{"supports_barge_in":false,"supports_audio_truncate":false}}})", false }));
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
            EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
            source(outgoing);
        } };
        EXPECT_THROW(hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer), hermit::CommandLineException)
            << client_event;
    }
    cfg.llm.api_options = R"({"modalities":["text"],"extra_body":{"auto_response":false}})";
    cfg.llm.api_websocket_messages = { R"({"type":"input.text.append","text":"not enabled"})" };
    const hermit::public_api::WebsocketSessionExecutor text_input_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketMessageSource& source,
        const hermit::public_api::WebsocketMessageHandler& handler)
    {
        std::string outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_TRUE(handler({ R"({"type":"session.created","server_event_seq":0,"session":{"id":"session-1","capabilities":{"optional_input_modalities":["text"]}}})", false }));
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        source(outgoing);
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniDuplexSession(cfg, text_input_executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_options = R"({"modalities":["text"],"extra_body":{"auto_response":true}})";
    cfg.llm.api_websocket_messages = { R"({"type":"input.text.append","text":""})" };
    EXPECT_THROW(hermit::llm::RunVllmOmniDuplexSession(cfg, text_input_executor, reader, writer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, runs_vllm_omni_openpi_binary_policy_session)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "openpi-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "openpi-token";
    cfg.llm.api_options = R"({"requests":[{"observation":{"image":{"__ndarray__":true,"dtype":"|u1","shape":[2],"data_base64":"AQI="}}},{"endpoint":"reset"}]})";
    cfg.http_headers = R"({"X-Trace":"openpi"})";
    cfg.timeout_connect = 4;
    cfg.timeout_request = 19;
    std::string output;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "inline OpenPI requests must not read files";
        return std::string{};
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&output](std::string_view chunk)
    {
        output.append(chunk);
        return true;
    } };
    const hermit::public_api::WebsocketFrameSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "openpi-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.target, "/v1/realtime/robot/openpi");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.options.authorization, "Api-Key openpi-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "openpi");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 4 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 19 });

        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object({
            { "action_space", "joint_position" }, { "action_horizon", 8 } })) };
        ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));

        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        ASSERT_TRUE(outgoing.binary);
        const nlohmann::json inference = nlohmann::json::from_msgpack(outgoing.data);
        EXPECT_EQ(inference.at("endpoint"), "infer");
        const nlohmann::json& image{ inference.at("observation").at("image") };
        EXPECT_TRUE(image.at("__ndarray__").get<bool>());
        EXPECT_EQ(image.at("dtype"), "|u1");
        EXPECT_EQ(image.at("shape"), nlohmann::json::array({ 2 }));
        ASSERT_TRUE(image.at("data").is_binary());
        EXPECT_EQ(image.at("data").get_binary(), (std::vector<std::uint8_t>{ 1U, 2U }));
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);

        std::vector<std::uint8_t> action_data(32U, 0U);
        action_data[2] = 0x80U;
        action_data[3] = 0x3fU;
        std::vector<std::uint8_t> action_bytes{ 0x84U,
            0xc4U, 0x0bU, 0x5fU, 0x5fU, 0x6eU, 0x64U, 0x61U, 0x72U, 0x72U, 0x61U, 0x79U, 0x5fU, 0x5fU, 0xc3U,
            0xc4U, 0x04U, 0x64U, 0x61U, 0x74U, 0x61U, 0xc4U, 0x20U };
        action_bytes.insert(action_bytes.end(), action_data.begin(), action_data.end());
        const std::vector<std::uint8_t> action_metadata{ 0xc4U, 0x05U, 0x64U, 0x74U, 0x79U, 0x70U, 0x65U,
            0xa3U, 0x3cU, 0x66U, 0x34U, 0xc4U, 0x05U, 0x73U, 0x68U, 0x61U, 0x70U, 0x65U, 0x92U, 0x08U, 0x01U };
        action_bytes.insert(action_bytes.end(), action_metadata.begin(), action_metadata.end());
        ASSERT_TRUE(handler({ std::string{ action_bytes.begin(), action_bytes.end() }, true }));

        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        ASSERT_TRUE(outgoing.binary);
        const nlohmann::json reset = nlohmann::json::from_msgpack(outgoing.data);
        EXPECT_EQ(reset.at("endpoint"), "reset");
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const std::vector<std::uint8_t> reset_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object({ { "status", "reset successful" } })) };
        EXPECT_FALSE(handler({ std::string{ reset_bytes.begin(), reset_bytes.end() }, true }));
    } };

    hermit::llm::RunVllmOmniOpenPiSession(cfg, executor, reader, writer);
    std::vector<nlohmann::json> events;
    std::size_t offset{};
    while (offset < output.size())
    {
        const std::size_t end{ output.find('\n', offset) };
        ASSERT_NE(end, std::string::npos);
        events.push_back(nlohmann::json::parse(std::string_view{ output }.substr(offset, end - offset)));
        offset = end + 1U;
    }
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(events[0].at("type"), "policy_server_config");
    EXPECT_EQ(events[0].at("config").at("action_horizon"), 8);
    EXPECT_EQ(events[1].at("endpoint"), "infer");
    EXPECT_EQ(events[1].at("result").at("shape"), nlohmann::json::array({ 8, 1 }));
    EXPECT_EQ(events[1].at("result").at("data_base64").get<std::string>().size(), 44U);
    EXPECT_EQ(events[2].at("endpoint"), "reset");

    const hermit::public_api::WebsocketFrameSessionExecutor unavailable_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const nlohmann::json unavailable{ nlohmann::json::object({
            { "type", "error" }, { "message", "openpi-server-secret-sentinel" } }) };
        const std::vector<std::uint8_t> error_bytes{ nlohmann::json::to_msgpack(unavailable) };
        try
        {
            handler({ std::string{ error_bytes.begin(), error_bytes.end() }, true });
            ADD_FAILURE() << "OpenPI server error should terminate the session";
        }
        catch (const hermit::CommandLineException& error)
        {
            const std::string* description{ boost::get_error_info<hermit::error_info::Description>(error) };
            ASSERT_NE(description, nullptr);
            EXPECT_EQ(*description, "OpenPI server MessagePack frame must contain an object");
            EXPECT_EQ(description->find("openpi-server-secret-sentinel"), std::string::npos);
        }
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, unavailable_executor, reader, writer), hermit::CommandLineException);

    const hermit::public_api::WebsocketFrameSessionExecutor text_error_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        handler({ "openpi-text-error-secret-sentinel", false });
    } };
    try
    {
        hermit::llm::RunVllmOmniOpenPiSession(cfg, text_error_executor, reader, writer);
        FAIL() << "OpenPI text error frame should terminate the session";
    }
    catch (const hermit::CommandLineException& error)
    {
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(*description, "OpenPI server returned a text error frame");
        EXPECT_EQ(description->find("openpi-text-error-secret-sentinel"), std::string::npos);
    }

    cfg.llm.api_options = R"({"requests":[{}]})";
    const hermit::public_api::WebsocketFrameSessionExecutor empty_array_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object()) };
        ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const nlohmann::json empty_array{ nlohmann::json::object({
            { "__ndarray__", true }, { "data", nlohmann::json::binary(std::vector<std::uint8_t>{}) },
            { "dtype", "|u1" }, { "shape", nlohmann::json::array({ 0 }) } }) };
        const std::vector<std::uint8_t> response_bytes{ nlohmann::json::to_msgpack(empty_array) };
        EXPECT_THROW(handler({ std::string{ response_bytes.begin(), response_bytes.end() }, true }), hermit::CommandLineException);
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, empty_array_executor, reader, writer), hermit::CommandLineException);

    const auto make_action_array = [](const std::vector<std::size_t>& shape)
    {
        std::size_t element_count{ 1U };
        for (const std::size_t dimension : shape) element_count *= dimension;
        nlohmann::json shape_value = nlohmann::json::array();
        for (const std::size_t dimension : shape) shape_value.push_back(dimension);
        return nlohmann::json::object({ { "__ndarray__", true },
            { "data", nlohmann::json::binary(std::vector<std::uint8_t>(element_count * sizeof(float))) },
            { "dtype", "<f4" }, { "shape", std::move(shape_value) } });
    };
    const auto expect_invalid_action = [&](const nlohmann::json& policy_config, const nlohmann::json& action)
    {
        const hermit::public_api::WebsocketFrameSessionExecutor invalid_action_executor{ [&](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
        {
            hermit::public_api::WebsocketMessage outgoing;
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
            const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(policy_config) };
            ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));
            ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
            const std::vector<std::uint8_t> action_bytes{ nlohmann::json::to_msgpack(action) };
            handler({ std::string{ action_bytes.begin(), action_bytes.end() }, true });
        } };
        EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, invalid_action_executor, reader, writer),
            hermit::CommandLineException);
    };

    cfg.llm.api_options = R"({"requests":[{}]})";
    expect_invalid_action(nlohmann::json::object({ { "action_horizon", 8 } }), make_action_array({ 7U, 2U }));
    expect_invalid_action(nlohmann::json::object({ { "max_action_horizon", 8 } }), make_action_array({ 9U, 1U }));
    expect_invalid_action(nlohmann::json::object({ { "action_dim", 2 } }), make_action_array({ 8U, 1U }));
    expect_invalid_action(nlohmann::json::object({ { "action_keys", nlohmann::json::array({ "left", "right" }) } }),
        nlohmann::json::object({ { "left", make_action_array({ 8U, 1U }) } }));
    expect_invalid_action(nlohmann::json::object({ { "action_keys", nlohmann::json::array({ "left", "right" }) } }),
        nlohmann::json::object({ { "left", make_action_array({ 8U, 1U }) }, { "right", make_action_array({ 2U, 8U, 1U }) } }));

    cfg.llm.api_options = R"({"requests":[{"observation":{"image":{"__ndarray__":true,"dtype":"|u1","shape":[3],"data_base64":"AQI="}}}]})";
    const hermit::public_api::WebsocketFrameSessionExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource&, const hermit::public_api::WebsocketMessageHandler&)
    {
        ADD_FAILURE() << "invalid OpenPI ndarray must be rejected before connecting";
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, unused_executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_options = R"({"requests":[{"image":{"__ndarray__":true,"dtype":"|u1","shape":[1],"data_base64":"AQI"}}]})";
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, unused_executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_options = R"({"requests":[{"image":{"__ndarray__":true,"dtype":"|u1","shape":[1],"data_base64":"AB=="}}]})";
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, unused_executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_options = R"({"requests":[{"image":{"__ndarray__":true,"dtype":"|f4","shape":[1],"data_base64":"AAAAAA=="}}]})";
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, unused_executor, reader, writer), hermit::CommandLineException);

    cfg.llm.api_options = R"({"requests":[{"endpoint":"reset"}]})";
    const hermit::public_api::WebsocketFrameSessionExecutor invalid_reset_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object()) };
        ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const std::vector<std::uint8_t> reset_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object({ { "status", "failed" } })) };
        handler({ std::string{ reset_bytes.begin(), reset_bytes.end() }, true });
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, invalid_reset_executor, reader, writer), hermit::CommandLineException);

    cfg.llm.api_options = R"({"requests":[{}]})";
    const hermit::public_api::WebsocketFrameSessionExecutor binary_key_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object()) };
        ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const std::vector<std::uint8_t> binary_key_message{ 0x81U, 0xc4U, 0x01U, 0x61U, 0xc0U };
        handler({ std::string{ binary_key_message.begin(), binary_key_message.end() }, true });
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, binary_key_executor, reader, writer), hermit::CommandLineException);

    const hermit::public_api::WebsocketFrameSessionExecutor deeply_nested_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        std::vector<std::uint8_t> nested_message(257U, 0x91U);
        nested_message.push_back(0xc0U);
        handler({ std::string{ nested_message.begin(), nested_message.end() }, true });
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, deeply_nested_executor, reader, writer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_vllm_omni_openpi_requested_sample_count)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "openpi-host";
    cfg.llm.api_options = R"({"requests":[{"sampling_params":{"n":2},"observation":{"state":[1,2,3]}}]})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode) { return std::string{}; } };
    std::string output;
    const hermit::public_api::HttpStreamHandler writer{ [&output](std::string_view chunk)
    {
        output.append(chunk);
        return true;
    } };

    const auto run_with_shape = [&](const std::vector<std::size_t>& shape)
    {
        const hermit::public_api::WebsocketFrameSessionExecutor executor{ [&shape](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
        {
            hermit::public_api::WebsocketMessage outgoing;
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
            const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object({ { "action_horizon", 4 } })) };
            ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));
            ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
            const nlohmann::json request = nlohmann::json::from_msgpack(outgoing.data);
            EXPECT_EQ(request.at("sampling_params").at("n"), 2);
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);

            nlohmann::json response_shape = nlohmann::json::array();
            for (const std::size_t dimension : shape) response_shape.push_back(dimension);
            const nlohmann::json action = nlohmann::json::object({
                { "__ndarray__", true }, { "data", nlohmann::json::binary(std::vector<std::uint8_t>(shape[0] * shape[1] * shape[2] * 4U, 0U)) },
                { "dtype", "<f4" }, { "shape", std::move(response_shape) } });
            const std::vector<std::uint8_t> response_bytes{ nlohmann::json::to_msgpack(action) };
            handler({ std::string{ response_bytes.begin(), response_bytes.end() }, true });
        } };
        hermit::llm::RunVllmOmniOpenPiSession(cfg, executor, reader, writer);
    };

    run_with_shape({ 2U, 4U, 1U });
    EXPECT_THROW(run_with_shape({ 1U, 4U, 1U }), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_vllm_omni_video_events_and_validates_session_lifecycle)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "Qwen/Qwen3-Omni";
    cfg.llm.api_path = "/";
    cfg.llm.api_options = R"({"modalities":["text"],"num_frames":4})";
    cfg.vllm_omni_video.stream_events_file = "video-events.json";
    cfg.backend_connection.host = "omni-video-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "omni-video-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-output-token"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 17;
    std::string input_events{ R"([{"type":"video.frame","data":"aGVsbG8=","frame_id":"frame-1","pts_ms":0},)"
        R"({"type":"audio.chunk","data":"AQIDBA=="},{"type":"video.query","text":"Describe this scene"}])" };
    const hermit::filesystem::FileReader reader{ [&input_events](const std::filesystem::path& path, std::ios_base::openmode)
    {
        EXPECT_EQ(path.filename(), "video-events.json");
        return input_events;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "omni-video-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/video/chat/stream");
        EXPECT_EQ(request.options.authorization, "Bearer omni-video-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-output-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 17 });
        std::vector<nlohmann::json> outgoing;
        std::string message;
        auto result{ source(message) };
        while (result == hermit::public_api::WebsocketMessageSourceResult::kMessage)
        {
            outgoing.push_back(nlohmann::json::parse(message));
            result = source(message);
        }
        ASSERT_EQ(result, hermit::public_api::WebsocketMessageSourceResult::kWait);
        ASSERT_EQ(outgoing.size(), 5U);
        EXPECT_EQ(outgoing[0].at("type"), "session.config");
        EXPECT_EQ(outgoing[0].at("model"), "Qwen/Qwen3-Omni");
        EXPECT_EQ(outgoing[0].at("modalities"), nlohmann::json::array({ "text" }));
        EXPECT_EQ(outgoing[1].at("type"), "video.frame");
        EXPECT_EQ(outgoing[1].at("data"), "aGVsbG8=");
        EXPECT_EQ(outgoing[2].at("type"), "audio.chunk");
        EXPECT_EQ(outgoing[3].at("type"), "video.query");
        EXPECT_EQ(outgoing[4].at("type"), "video.done");
        EXPECT_EQ(source(message), hermit::public_api::WebsocketMessageSourceResult::kWait);

        EXPECT_TRUE(handler({ R"({"type":"response.start"})", false }));
        EXPECT_TRUE(handler({ R"({"type":"response.text.delta","delta":"A person"})", false }));
        EXPECT_TRUE(handler({ R"({"type":"response.text.done","text":"A person walks."})", false }));
        EXPECT_TRUE(handler({ R"({"type":"response.output_audio.delta","data":"UklGRg==","format":"wav"})", false }));
        EXPECT_TRUE(handler({ R"({"type":"response.output_audio.done"})", false }));
        EXPECT_FALSE(handler({ R"({"type":"session.done"})", false }));
    } };
    std::vector<std::string> response_events;
    const hermit::public_api::HttpStreamHandler writer{ [&response_events](std::string_view event)
    {
        response_events.emplace_back(event);
        return true;
    } };
    try
    {
        hermit::llm::StreamVllmOmniVideo(cfg, executor, reader, writer);
    }
    catch (const hermit::Exception& exception)
    {
        FAIL() << boost::diagnostic_information(exception);
    }
    ASSERT_EQ(response_events.size(), 6U);
    EXPECT_EQ(nlohmann::json::parse(response_events[1]).at("delta"), "A person");
    EXPECT_EQ(nlohmann::json::parse(response_events[3]).at("data"), "UklGRg==");
    EXPECT_EQ(nlohmann::json::parse(response_events.back()).at("type"), "session.done");

    const hermit::public_api::WebsocketSessionExecutor unused_executor{
        [](const hermit::public_api::HttpRequestData&, const hermit::public_api::WebsocketMessageSource&,
            const hermit::public_api::WebsocketMessageHandler&)
        {
            ADD_FAILURE() << "invalid video stream events must be rejected before transport";
        } };
    const auto rejects_events = [&](const std::string& events)
    {
        input_events = events;
        EXPECT_THROW(hermit::llm::StreamVllmOmniVideo(cfg, unused_executor, reader, writer), hermit::CommandLineException)
            << events;
    };
    rejects_events("{}");
    rejects_events("[]");
    rejects_events(R"([{"type":"video.frame","data":"!!!!"},{"type":"video.query","text":"Describe this scene"}])");
    rejects_events(R"([{"type":"video.frame","data":"aGVsbG8="}])");
    rejects_events(R"([{"type":"video.query","text":"Describe this scene"},{"type":"video.frame","data":"aGVsbG8="}])");
    rejects_events(R"([{"type":"video.frame","data":"aGVsbG8="},{"type":"video.query","text":""}])");
    rejects_events(R"([{"type":"video.frame","data":"aGVsbG8="},{"type":"unknown"}])");
    input_events = "not-json";
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideo(cfg, unused_executor, reader, writer), nlohmann::json::exception);
    input_events = R"([{"type":"video.frame","data":"aGVsbG8="},{"type":"video.query","text":"Describe this scene"}])";

    cfg.llm.api_options = R"({"num_frames":0})";
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideo(cfg, executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_options = R"({"modalities":["text"],"num_frames":4})";

    const hermit::public_api::WebsocketSessionExecutor error_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        std::string outgoing;
        while (source(outgoing) == hermit::public_api::WebsocketMessageSourceResult::kMessage) {}
        EXPECT_TRUE(handler({ R"({"type":"error","message":"bad frame"})", false }));
        EXPECT_FALSE(handler({ R"({"type":"session.done"})", false }));
    } };
    std::vector<std::string> error_events;
    const hermit::public_api::HttpStreamHandler error_writer{ [&error_events](std::string_view event)
    {
        error_events.emplace_back(event);
        return true;
    } };
    hermit::llm::StreamVllmOmniVideo(cfg, error_executor, reader, error_writer);
    ASSERT_EQ(error_events.size(), 2U);
    EXPECT_EQ(nlohmann::json::parse(error_events.front()).at("message"), "bad frame");
}

TEST(llm_backend_parameters, streams_vllm_omni_video_output_to_fragmented_mp4)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "BestWishYsh/Helios-Distilled";
    cfg.llm.api_path = "/";
    cfg.llm.api_options = R"({"prompt":"A serene sunrise","width":640,"height":384,"fps":16,"num_frames":99,"streaming_pacing":{"enabled":true,"mode":"client_playhead"}})";
    cfg.llm.output_file = "generated.mp4";
    cfg.vllm_omni_video.output_controls_file = "video-controls.json";
    cfg.backend_connection.host = "omni-video-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-video-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-output-token"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 180;
    std::string controls_json{ R"([{"at":0,"event":{"type":"session.playback","position_seconds":0.5}},)"
        R"({"at":0,"event":{"type":"session.interaction","interaction":{"event_id":"sunlight","event":{"prompt":"Sunlight breaks through"}}}},)"
        R"({"at":0,"event":{"type":"session.ping"}},{"at":0,"event":{"type":"session.stop"}}])" };
    const hermit::filesystem::FileReader controls_reader{ [&controls_json](const std::filesystem::path& path, std::ios_base::openmode)
    {
        EXPECT_EQ(path.filename(), "video-controls.json");
        return controls_json;
    } };

    std::vector<std::pair<std::string, std::ios_base::openmode>> writes;
    std::string media;
    const hermit::filesystem::FileWriter file_writer{ [&writes, &media](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename(), "generated.mp4");
        writes.emplace_back(std::string{ data, size }, mode);
        if ((mode & std::ios_base::trunc) != 0) media.clear();
        media.append(data, size);
    } };
    std::vector<std::string> events;
    const hermit::public_api::HttpStreamHandler event_writer{ [&events](std::string_view event)
    {
        events.emplace_back(event);
        return true;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "omni-video-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/realtime/video");
        EXPECT_EQ(request.options.authorization, "Bearer omni-video-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-output-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 180 });
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const nlohmann::json start = nlohmann::json::parse(outgoing);
        EXPECT_EQ(start.at("type"), "session.start");
        EXPECT_EQ(start.at("format"), "m4s");
        EXPECT_EQ(start.at("model"), "BestWishYsh/Helios-Distilled");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"type":"video.start","request_id":"req-1","format":"m4s"})", false }));
        std::vector<nlohmann::json> outgoing_controls;
        auto control_result{ source(outgoing) };
        while (control_result == hermit::public_api::WebsocketMessageSourceResult::kMessage)
        {
            outgoing_controls.push_back(nlohmann::json::parse(outgoing));
            control_result = source(outgoing);
        }
        ASSERT_EQ(outgoing_controls.size(), 4U);
        EXPECT_EQ(outgoing_controls.at(0).at("type"), "session.playback");
        EXPECT_EQ(outgoing_controls.at(0).at("position_seconds"), 0.5);
        EXPECT_EQ(outgoing_controls.at(1).at("type"), "session.interaction");
        EXPECT_EQ(outgoing_controls.at(2).at("type"), "session.ping");
        EXPECT_EQ(outgoing_controls.at(3).at("type"), "session.stop");
        EXPECT_EQ(control_result, hermit::public_api::WebsocketMessageSourceResult::kDone);
        EXPECT_TRUE(handler({ R"({"type":"video.chunk_metadata","request_id":"req-1","byte_length":3,"num_frames":1})", false }));
        EXPECT_TRUE(handler({ "abc", true }));
        EXPECT_TRUE(handler({ R"({"type":"video.chunk_metadata","request_id":"req-1","byte_length":0,"num_frames":0})", false }));
        EXPECT_TRUE(handler({ "", true }));
        EXPECT_FALSE(handler({ R"({"type":"session.done","request_id":"req-1","chunks":2,"stopped":true})", false }));
    } };

    hermit::llm::StreamVllmOmniVideoOutput(cfg, executor, controls_reader, file_writer, event_writer);
    EXPECT_EQ(media, "abc");
    ASSERT_EQ(writes.size(), 3U);
    EXPECT_NE((writes.front().second & std::ios_base::trunc), std::ios_base::openmode{});
    EXPECT_NE((writes.at(1).second & std::ios_base::app), std::ios_base::openmode{});
    EXPECT_EQ(events.size(), 4U);
    EXPECT_EQ(nlohmann::json::parse(events.at(1)).at("byte_length"), 3);
    EXPECT_EQ(nlohmann::json::parse(events.at(2)).at("byte_length"), 0);
    EXPECT_EQ(nlohmann::json::parse(events.back()).at("type"), "session.done");

    cfg.llm.api_options = R"({"prompt":"test","streaming_pacing":{"enabled":true}})";
    cfg.vllm_omni_video.output_controls_file.clear();
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideoOutput(cfg, executor, controls_reader, file_writer, event_writer), hermit::CommandLineException);

    cfg.llm.api_options = R"({"prompt":"test"})";
    cfg.vllm_omni_video.output_controls_file = "video-controls.json";
    const hermit::public_api::WebsocketSessionExecutor unused_executor{
        [](const hermit::public_api::HttpRequestData&, const hermit::public_api::WebsocketMessageSource&,
            const hermit::public_api::WebsocketMessageHandler&)
        {
            ADD_FAILURE() << "invalid video output controls must be rejected before transport";
        } };
    const auto rejects_controls = [&](const std::string& schedule)
    {
        controls_json = schedule;
        EXPECT_THROW(hermit::llm::StreamVllmOmniVideoOutput(
            cfg, unused_executor, controls_reader, file_writer, event_writer), hermit::CommandLineException) << schedule;
    };
    rejects_controls("{}");
    rejects_controls(R"([{"at":-1,"event":{"type":"session.ping"}}])");
    rejects_controls(R"([{"at":2,"event":{"type":"session.ping"}},{"at":1,"event":{"type":"session.ping"}}])");
    rejects_controls(R"([{"at":0,"event":{"type":"unknown"}}])");
    rejects_controls(R"([{"at":0,"event":{"type":"session.playback","position_seconds":-1}}])");
    rejects_controls(R"([{"at":0,"event":{"type":"session.ping","unexpected":true}}])");
    rejects_controls(R"([{"at":0,"event":{"type":"session.stop"}},{"at":1,"event":{"type":"session.ping"}}])");

    controls_json = "not-json";
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideoOutput(
        cfg, unused_executor, controls_reader, file_writer, event_writer), nlohmann::json::exception);
}

TEST(llm_backend_parameters, controls_llama_cpp_chat_reasoning)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-generation"})";
    cfg.llm.model = "router-model";
    cfg.llm.api_options = R"({"id":"chatcmpl-123","action":"reasoning_end"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::string response_body{ R"({"success":false,"message":"completion is no longer active"})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions/control");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        const nlohmann::json request_body = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_body.at("id"), "chatcmpl-123");
        EXPECT_EQ(request_body.at("action"), "reasoning_end");
        EXPECT_EQ(request_body.at("model"), "router-model");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ControlLlamaCppChatCompletion(cfg, executor), response_body);

    cfg.llm.api_options = R"({"id":"chatcmpl-123","action":"stop"})";
    EXPECT_THROW(hermit::llm::ControlLlamaCppChatCompletion(cfg, executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"id":3,"action":"reasoning_end"})";
    EXPECT_THROW(hermit::llm::ControlLlamaCppChatCompletion(cfg, executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"id":"chatcmpl-123","action":"reasoning_end"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"success":"yes"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ControlLlamaCppChatCompletion(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_lmstudio_responses_request_and_validates_json_contract)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"lm-native-chat"})";
    cfg.llm.api_options = R"({"model":"test-model","input":[{"role":"user","content":"hello"}],"previous_response_id":"resp-previous"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(
            R"({"model":"test-model","input":[{"role":"user","content":"hello"}],"previous_response_id":"resp-previous"})"));
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-native-chat");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"resp-1","object":"response","status":"completed","output":[]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateOpenAiResponse(cfg, executor),
        R"({"id":"resp-1","object":"response","status":"completed","output":[]})");
}

TEST(llm_backend_parameters, preserves_lmstudio_responses_remote_mcp_tool_request_and_result)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-token";
    cfg.llm.api_options = R"({"model":"ibm/granite-4-micro","input":"Find Qwen3 on Hugging Face","tools":[{"type":"mcp","server_label":"huggingface","server_url":"https://huggingface.co/mcp","allowed_tools":["model_search"]}]})";
    const std::string response_body{ R"({"id":"resp-mcp-1","object":"response","status":"completed","output":[{"type":"mcp_call","id":"mc-1","server_label":"huggingface","name":"model_search","arguments":"{\"query\":\"Qwen3\"}","output":"Found Qwen3 models"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("tools").at(0).at("type"), "mcp");
        EXPECT_EQ(sent.at("tools").at(0).at("server_url"), "https://huggingface.co/mcp");
        EXPECT_EQ(sent.at("tools").at(0).at("allowed_tools").at(0), "model_search");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };

    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateOpenAiResponse(cfg, executor));
    EXPECT_EQ(response.at("output").at(0).at("type"), "mcp_call");
    EXPECT_EQ(response.at("output").at(0).at("server_label"), "huggingface");
    EXPECT_EQ(response.at("output").at(0).at("name"), "model_search");
    EXPECT_EQ(response.at("output").at(0).at("output"), "Found Qwen3 models");
}

TEST(llm_backend_parameters, sends_llama_cpp_responses_request_with_extra_params)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.api_key = "local-key";
    cfg.llm.api_options = R"({"model":"local-model","instructions":"Be concise.","input":"hello","extra_params":{"seed":42,"min_p":0.05}})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer local-key");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("extra_params").at("min_p"), 0.05);
        EXPECT_EQ(sent.at("input"), "hello");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"resp-llama-1","object":"response","status":"completed","output":[{"type":"message","role":"assistant","content":[{"type":"output_text","text":"hello"}]}]})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateOpenAiResponse(cfg, executor).find("resp-llama-1"), std::string::npos);
}

TEST(llm_backend_parameters, counts_llama_cpp_openai_response_input_tokens)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.api_key = "local-key";
    cfg.http_headers = R"({"X-Proxy-Token":"response-count"})";
    cfg.llm.api_options = R"({"model":"local-model","input":[{"role":"user","content":[{"type":"input_text","text":"hello"}]}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "9931");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses/input_tokens");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer local-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "response-count");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "local-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"response.input_tokens","input_tokens":11})", "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CountOpenAiResponseInputTokens(cfg, executor));
    EXPECT_EQ(response.at("input_tokens"), 11);
}

TEST(llm_backend_parameters, counts_llama_cpp_chat_completion_input_tokens)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.llm.backend_name = "llama-cpp";
    cfg.http_headers = R"({"X-Proxy-Token":"chat-count"})";
    cfg.llm.api_options = R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/chat/completions/input_tokens");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "chat-count");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "local-model");
        EXPECT_EQ(sent.at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"response.input_tokens","input_tokens":7})", "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CountOpenAiChatCompletionInputTokens(cfg, executor));
    EXPECT_EQ(response.at("input_tokens"), 7);

    cfg.llm.api_path = "/chat/completions/input_tokens";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/chat/completions/input_tokens");
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"response.input_tokens","input_tokens":7})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CountOpenAiChatCompletionInputTokens(cfg, alias_executor));
}

TEST(llm_backend_parameters, uses_llama_cpp_openai_responses_unversioned_alias)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_path = "/responses";
    cfg.llm.api_options = R"({"model":"local-model","input":"hello"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/responses");
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"resp-alias","output":[]})" };
    } };
    EXPECT_NE(hermit::llm::CreateOpenAiResponse(cfg, executor).find("resp-alias"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_llama_cpp_openai_response_input_token_count)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_options = R"({"model":"local-model","input":"hello"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"wrong","input_tokens":-1})" };
    } };
    EXPECT_THROW(hermit::llm::CountOpenAiResponseInputTokens(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, uses_llama_cpp_responses_route_aliases)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_path = "/responses/input_tokens";
    cfg.llm.api_options = R"({"model":"local-model","input":"hello"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/responses/input_tokens");
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"response.input_tokens","input_tokens":5})" };
    } };
    EXPECT_NE(hermit::llm::CountOpenAiResponseInputTokens(cfg, executor).find("\"input_tokens\":5"), std::string::npos);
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

TEST(llm_backend_parameters, sends_lmstudio_native_chat_request_and_validates_response)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"lm-native-chat"})";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-token";
    cfg.llm.api_options = R"({"model":"ibm/granite-4-micro","input":"hello","store":false,"context_length":4096})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v1/chat");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-native-chat");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("context_length"), 4096);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model_instance_id":"ibm/granite-4-micro","output":[{"type":"message","content":"hello"},{"type":"reasoning","content":"thinking"},{"type":"tool_call","tool":"search","arguments":{"q":"hello"},"output":"result","provider_info":{"type":"ephemeral_mcp","server_label":"search"}},{"type":"invalid_tool_call","reason":"bad arguments","metadata":{"type":"invalid_arguments","tool_name":"search","arguments":{"q":1}}}],"stats":{"input_tokens":1,"total_output_tokens":2,"reasoning_output_tokens":1,"tokens_per_second":3.5,"time_to_first_token_seconds":0.25,"model_load_time_seconds":1.5},"response_id":"resp-1"})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateLmstudioChat(cfg, executor));
    EXPECT_EQ(response.at("output").size(), 4U);
    EXPECT_EQ(response.at("response_id"), "resp-1");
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
    const auto make_invalid_response_executor{ [](std::size_t variant)
    {
        return hermit::public_api::HttpExecutor{ [variant](const hermit::public_api::HttpRequestData&)
        {
            nlohmann::json response = nlohmann::json::parse(
                R"({"model_instance_id":"m","output":[],"stats":{"input_tokens":1,"total_output_tokens":1,"reasoning_output_tokens":0,"tokens_per_second":1,"time_to_first_token_seconds":0}})");
            switch (variant)
            {
            case 0: response["output"] = 1; break;
            case 1: response["output"] = nlohmann::json::array({ nlohmann::json::object({ { "type", "unknown" } }) }); break;
            case 2: response["output"] = nlohmann::json::array({ nlohmann::json::object({ { "type", "message" }, { "content", 1 } }) }); break;
            case 3: response["output"] = nlohmann::json::array({ nlohmann::json::object({ { "type", "reasoning" } }) }); break;
            case 4: response["output"] = nlohmann::json::array({ nlohmann::json::object({ { "type", "tool_call" }, { "tool", "search" }, { "arguments", nlohmann::json::array() } }) }); break;
            case 5: response["output"] = nlohmann::json::array({ nlohmann::json::object({ { "type", "invalid_tool_call" }, { "reason", "bad" }, { "metadata", nlohmann::json::object({ { "type", "unknown" }, { "tool_name", "search" } }) } }) }); break;
            case 6: response["stats"].erase("total_output_tokens"); break;
            case 7: response["stats"]["input_tokens"] = -1; break;
            case 8: response["response_id"] = 1; break;
            case 9: response["output"] = nlohmann::json::array({ nlohmann::json::object({
                { "type", "tool_call" }, { "tool", "search" }, { "arguments", nlohmann::json::object() },
                { "output", "result" }, { "provider_info", nlohmann::json::object({ { "type", "unknown" } }) } }) }); break;
            default: ADD_FAILURE() << "Unexpected response schema case"; break;
            }
            return hermit::public_api::HttpResponseData{ 200, response.dump() };
        } };
    } };
    for (std::size_t variant{}; variant < 10; ++variant)
    {
        const hermit::public_api::HttpExecutor executor_for_variant{ make_invalid_response_executor(variant) };
        EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, executor_for_variant), hermit::CommandLineException)
            << variant;
    }
}

TEST(llm_backend_parameters, streams_lmstudio_native_chat_events_as_received)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"lm-native-chat-stream"})";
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
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-native-chat-stream");
        const std::vector<std::pair<std::string, std::string>> events{
            { "chat.start", R"({"type":"chat.start","model_instance_id":"m"})" },
            { "model_load.start", R"({"type":"model_load.start","model_instance_id":"m"})" },
            { "model_load.progress", R"({"type":"model_load.progress","model_instance_id":"m","progress":0.5})" },
            { "model_load.end", R"({"type":"model_load.end","model_instance_id":"m","load_time_seconds":1.5})" },
            { "prompt_processing.start", R"({"type":"prompt_processing.start"})" },
            { "prompt_processing.progress", R"({"type":"prompt_processing.progress","progress":0.5})" },
            { "prompt_processing.end", R"({"type":"prompt_processing.end"})" },
            { "reasoning.start", R"({"type":"reasoning.start"})" },
            { "reasoning.delta", R"({"type":"reasoning.delta","content":"thinking"})" },
            { "reasoning.end", R"({"type":"reasoning.end"})" },
            { "tool_call.start", R"({"type":"tool_call.start","tool":"lookup","provider_info":{"type":"ephemeral_mcp"}})" },
            { "tool_call.arguments", R"({"type":"tool_call.arguments","tool":"lookup","arguments":{"query":"x"},"provider_info":{"type":"ephemeral_mcp"}})" },
            { "tool_call.success", R"({"type":"tool_call.success","tool":"lookup","arguments":{"query":"x"},"output":"found","provider_info":{"type":"ephemeral_mcp"}})" },
            { "tool_call.failure", R"({"type":"tool_call.failure","reason":"invalid tool","metadata":{"type":"invalid_name","tool_name":"missing"}})" },
            { "message.start", R"({"type":"message.start"})" },
            { "message.delta", R"({"type":"message.delta","content":"hello"})" },
            { "message.end", R"({"type":"message.end"})" },
            { "chat.end", R"({"type":"chat.end","result":{"model_instance_id":"m","output":[],"stats":{"input_tokens":1,"total_output_tokens":1,"reasoning_output_tokens":0,"tokens_per_second":1,"time_to_first_token_seconds":0}}})" }
        };
        std::string stream;
        for (const auto& [name, payload] : events)
        {
            stream += "event: " + name + "\ndata: " + payload + "\n\n";
        }
        EXPECT_TRUE(handler(std::string_view{ stream }.substr(0, 73)));
        EXPECT_TRUE(handler(std::string_view{ stream }.substr(73)));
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

TEST(llm_backend_parameters, rejects_invalid_lmstudio_native_chat_stream_events)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","input":"hello","stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming request must use the streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamHandler output_handler{ [](std::string_view) { return true; } };
    const std::string start{ "event: chat.start\ndata: {\"type\":\"chat.start\",\"model_instance_id\":\"m\"}\n\n" };
    const std::string end{ "event: chat.end\ndata: {\"type\":\"chat.end\",\"result\":{\"model_instance_id\":\"m\",\"output\":[],\"stats\":{\"input_tokens\":1,\"total_output_tokens\":1,\"reasoning_output_tokens\":0,\"tokens_per_second\":1,\"time_to_first_token_seconds\":0}}}\n\n" };
    for (const std::string stream : {
        std::string{ "event: message.start\ndata: {\"type\":\"message.start\"}\n\n" },
        start + "event: message.delta\ndata: {\"type\":\"reasoning.delta\",\"content\":\"x\"}\n\n" + end,
        start + "event: model_load.progress\ndata: {\"type\":\"model_load.progress\",\"model_instance_id\":\"m\",\"progress\":1.5}\n\n" + end,
        start + "event: prompt_processing.progress\ndata: {\"type\":\"prompt_processing.progress\",\"progress\":-0.1}\n\n" + end,
        start + "event: reasoning.delta\ndata: {\"type\":\"reasoning.delta\",\"content\":1}\n\n" + end,
        start + "event: tool_call.arguments\ndata: {\"type\":\"tool_call.arguments\",\"tool\":\"lookup\",\"arguments\":[],\"provider_info\":{\"type\":\"plugin\"}}\n\n" + end,
        start + "event: tool_call.failure\ndata: {\"type\":\"tool_call.failure\",\"reason\":\"bad\",\"metadata\":{\"type\":\"unknown\",\"tool_name\":\"lookup\"}}\n\n" + end,
        start + "event: future.event\ndata: {\"type\":\"future.event\"}\n\n" + end,
        start + "event: chat.end\ndata: {\"type\":\"chat.end\",\"result\":{\"model_instance_id\":\"m\",\"output\":[],\"stats\":{}}}\n\n",
        start + "event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"model_not_found\",\"message\":\"missing\"}}\n\n" + end,
        start + "event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"unknown_error\",\"message\":\"missing\"}}\n\n" + end })
    {
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&stream](
            const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& validator)
        {
            EXPECT_TRUE(validator(stream));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, unused_executor, stream_executor, output_handler),
            hermit::CommandLineException) << stream;
    }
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
        EXPECT_THROW(hermit::llm::CreateOpenAiResponse(cfg, executor), hermit::CommandLineException) << options;
    }

    cfg.llm.api_options = R"({"model":"m","input":"hello"})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"resp-1"})" };
    } };
    EXPECT_THROW(hermit::llm::CreateOpenAiResponse(cfg, invalid_response_executor), hermit::CommandLineException);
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
    EXPECT_TRUE(hermit::llm::CreateOpenAiResponse(cfg, unused_executor, stream_executor, writer).empty());
    EXPECT_EQ(chunk_count, 2);
    EXPECT_NE(received.find("response.created"), std::string::npos);
    EXPECT_NE(received.find("response.completed"), std::string::npos);
}

TEST(llm_backend_parameters, validates_openai_responses_sse_event_contract_and_terminal_state)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","input":"hello","stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming Responses must use the stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::string backend : { "ollama", "lm-studio", "llama-cpp", "koboldcpp" })
    {
        cfg.llm.backend_name = backend;
        std::string forwarded;
        const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& validator)
        {
            const std::string events{ "event: response.created\r\ndata: {\"type\":\"response.created\"}\r\n\r\n"
                "event: response.output_text.delta\ndata: {\"type\":\"response.output_text.delta\",\"delta\":\"hi\"}\n\n"
                "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" };
            for (std::size_t offset{}; offset < events.size();)
            {
                const std::size_t count{ std::min(std::size_t{ 7U }, events.size() - offset) };
                EXPECT_TRUE(validator(std::string_view{ events }.substr(offset, count)));
                offset += count;
            }
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
        } };
        const hermit::public_api::HttpStreamHandler writer{ [&forwarded](const std::string_view chunk)
        {
            forwarded.append(chunk);
            return true;
        } };
        EXPECT_TRUE(hermit::llm::CreateOpenAiResponse(cfg, unused_executor, stream_executor, writer).empty()) << backend;
        EXPECT_NE(forwarded.find("response.completed"), std::string::npos) << backend;
    }

    cfg.llm.backend_name = "lm-studio";
    for (const std::string invalid_stream : {
        R"(event: response.created
data: {

)",
        R"(event: response.created
data: {}

)",
        R"(event: response.created
data: {"type":"response.in_progress"}

)",
        R"(event: response.completed
data: {"type":"response.completed"}

event: response.output_text.delta
data: {"type":"response.output_text.delta","delta":"late"}

)",
        "event: response.completed\ndata: {\"type\":\"response.completed\"}",
        R"(event: response.created
data: {"type":"response.created"}

)" })
    {
        const hermit::public_api::HttpStreamExecutor invalid_executor{ [&invalid_stream](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& validator)
        {
            EXPECT_TRUE(validator(invalid_stream));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler discard{ [](const std::string_view) { return true; } };
        EXPECT_THROW(hermit::llm::CreateOpenAiResponse(cfg, unused_executor, invalid_executor, discard),
            hermit::CommandLineException) << invalid_stream;
    }

    const std::string incomplete_event{ "event: response.incomplete\ndata: {\"type\":\"response.incomplete\"}\n\n" };
    const hermit::public_api::HttpStreamExecutor incomplete_executor{ [&incomplete_event](
        const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& validator)
    {
        EXPECT_TRUE(validator(incomplete_event));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler discard{ [](const std::string_view) { return true; } };
    EXPECT_TRUE(hermit::llm::CreateOpenAiResponse(cfg, unused_executor, incomplete_executor, discard).empty());

    const std::string error_event{ "event: error\ndata: {\"type\":\"error\",\"message\":\"failed\"}\n\n" };
    const hermit::public_api::HttpStreamExecutor error_executor{ [&error_event](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& validator)
    {
        EXPECT_TRUE(validator(error_event));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::CreateOpenAiResponse(cfg, unused_executor, error_executor, discard),
        hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_lmstudio_decisions_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"lm-decisions"})";
    cfg.llm.api_options = R"({"model":"decision-model","input":"I was charged twice.","questions":[{"type":"predicate","name":"angry","instructions":"Is the customer angry?"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/decisions");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer lm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-decisions");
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

TEST(llm_backend_parameters, sends_vllm_decisions_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    cfg.http_headers = R"({"X-Proxy-Token":"decision"})";
    cfg.llm.api_options = R"({"model":"Qwen/Qwen3-0.6B","input":[{"role":"user","content":[{"type":"input_text","text":"The package arrived broken."}]}],"questions":[{"type":"predicate","name":"damaged","instructions":"Is the item damaged?"},{"type":"choice","name":"team","instructions":"Which team?","choices":[{"value":"returns"},{"value":"billing"}]},{"type":"score","instructions":"How severe?","levels":[{"label":"minor"},{"label":"major"}]}],"joint":false,"safety_identifier":"request-42"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/decisions");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_TRUE(request.headers.contains("X-Proxy-Token"));
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "decision");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("questions").size(), 3U);
        EXPECT_EQ(sent.at("input").at(0).at("content").at(0).at("text"), "The package arrived broken.");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"decision-1","object":"decision","created":1790000000,"model":"Qwen/Qwen3-0.6B","answers":[{"type":"predicate","name":"damaged","value":true},{"type":"choice","name":"team","value":"returns"},{"type":"score","value":0.8}],"usage":{"input_tokens":24,"output_tokens":3}})" };
    } };
    const std::string response{ hermit::llm::CreateVllmDecision(cfg, executor) };
    EXPECT_NE(response.find("\"answers\""), std::string::npos);

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid vLLM Decisions request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":[]})" };
    } };
    for (const std::string options : {
        R"({"model":"m","input":4,"questions":[{"type":"predicate","instructions":"q"}]})",
        R"({"model":"m","input":"text","questions":[]})",
        R"({"model":"m","input":"text","questions":[{"type":"unknown","instructions":"q"}]})",
        R"({"model":"m","input":"text","questions":[{"type":"choice","instructions":"q","choices":[{"value":"only one"}]}]})",
        R"({"model":"m","input":"text","questions":[{"type":"score","instructions":"q","levels":[{"label":"one"}]}]})",
        R"({"model":"m","input":[{"role":"assistant","content":"text"}],"questions":[{"type":"predicate","instructions":"q"}]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmDecision(cfg, unused_executor), hermit::CommandLineException) << options;
    }

    cfg.llm.api_options = R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":"q"}]})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":[]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmDecision(cfg, invalid_response_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_lmstudio_anthropic_messages_request_and_validates_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-token";
    cfg.llm.api_options = R"({"model":"m","max_tokens":64,"messages":[{"role":"user","content":"hello"}],"stream":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("x-api-key"), "lm-token");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("max_tokens"), 64);
        EXPECT_EQ(sent.at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"m","stop_reason":"end_turn"})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, executor).find("msg_1"), std::string::npos);
}

TEST(llm_backend_parameters, sends_llama_cpp_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.llm.api_options = R"({"model":"m","max_tokens":64,"messages":[{"role":"user","content":"hello"}],"stream":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "m");
        EXPECT_EQ(sent.at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"m","stop_reason":"end_turn"})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, executor).find("msg_1"), std::string::npos);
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

TEST(llm_backend_parameters, streams_llama_cpp_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.api_key = "llama-token";
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    std::string received;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        const std::string chunk{ "event: message_start\ndata: {\"type\":\"message_start\"}\n\n" };
        EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_NE(received.find("message_start"), std::string::npos);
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
        const std::string chunk{ "event: message_start\ndata: {\"type\":\"message_start\"}\n\nevent: message_stop\ndata: {\"type\":\"message_stop\"}\n\n" };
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

TEST(llm_backend_parameters, sends_textgen_anthropic_messages_with_x_api_key)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "anthropic-token";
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
            R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":3,"output_tokens":1}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, executor).find("msg_1"), std::string::npos);
}

TEST(llm_backend_parameters, preserves_textgen_anthropic_messages_request_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "anthropic-token";
    const nlohmann::json api_options = nlohmann::json::parse(R"({
        "max_tokens":64,
        "system":[{"type":"text","text":"Follow the tool policy."}],
        "messages":[
            {"role":"user","content":[
                {"type":"text","text":"Inspect this image and query."},
                {"type":"image","source":{"type":"base64","media_type":"image/png","data":"aGVsbG8="}}
            ]},
            {"role":"assistant","content":[
                {"type":"thinking","thinking":"I should call the lookup tool."},
                {"type":"tool_use","id":"toolu_1","name":"lookup","input":{"query":"Hermit"}}
            ]},
            {"role":"user","content":[{"type":"tool_result","tool_use_id":"toolu_1","content":"Found Hermit."}]}
        ],
        "tools":[{"name":"lookup","description":"Search records.","input_schema":{"type":"object","properties":{"query":{"type":"string"}},"required":["query"]}}],
        "tool_choice":{"type":"tool","name":"lookup"},
        "thinking":{"type":"enabled","budget_tokens":1024},
        "metadata":{"user_id":"contract-test"},
        "stop_sequences":["<END>"],
        "temperature":0.2,
        "top_p":0.9,
        "top_k":20
    })");
    cfg.llm.api_options = api_options.dump();
    const hermit::public_api::HttpExecutor executor{ [&api_options](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.headers.at("x-api-key"), "anthropic-token");
        EXPECT_EQ(nlohmann::json::parse(request.body), api_options);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"complete"}],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":12,"output_tokens":3}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, executor).find("msg_1"), std::string::npos);
}

TEST(llm_backend_parameters, validates_textgen_anthropic_messages_response_blocks_and_usage)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.llm.api_options = R"({"max_tokens":32,"messages":[{"role":"user","content":"hello"}]})";
    std::string response_body{ R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"},{"type":"thinking","thinking":"reasoning"},{"type":"tool_use","id":"toolu_1","name":"lookup","input":{"query":"x"}}],"model":"model-a","stop_reason":"tool_use","stop_sequence":null,"usage":{"input_tokens":3,"output_tokens":1}})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateAnthropicMessages(cfg, executor));
    EXPECT_EQ(response.at("content").size(), 3);
    EXPECT_EQ(response.at("usage").at("input_tokens"), 3);

    for (const std::string invalid_response : {
        R"({"id":"msg_1","type":"message","role":"assistant","content":[],"model":"model-a","stop_reason":"end_turn","stop_sequence":null})",
        R"({"id":"msg_1","type":"message","role":"assistant","content":[],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":-1,"output_tokens":1}})",
        R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":2}],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":1,"output_tokens":1}})",
        R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"tool_use","id":"toolu_1","name":"lookup","input":[]}],"model":"model-a","stop_reason":"tool_use","stop_sequence":null,"usage":{"input_tokens":1,"output_tokens":1}})",
        R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"unknown"}],"model":"model-a","stop_reason":"end_turn","stop_sequence":null,"usage":{"input_tokens":1,"output_tokens":1}})" })
    {
        response_body = invalid_response;
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException) << invalid_response;
    }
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
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","max_tokens":2,"messages":[{"role":"user","content":"x"}]})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"type":"not_message","content":[]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_lmstudio_anthropic_messages_sse_as_received)
{
    hermit::Config cfg;
    cfg.backend_connection.api_key = "secret";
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
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, writer).empty());
    EXPECT_NE(received.find("message_start"), std::string::npos);
}

TEST(llm_backend_parameters, streams_textgen_anthropic_messages_sse_as_received)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "anthropic-token";
    cfg.llm.api_options = R"({"max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
    std::string received;
    const std::vector<std::string> chunks{
        "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"content\":[],\"model\":\"model-a\",\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":1,\"output_tokens\":1}}}\n\n",
        "event: ping\ndata: {\"type\":\"ping\"}\n\n",
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"hello\"}}\n\n",
        "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":0}\n\n",
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"reason\"}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"signed\"}}\n\n",
        "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":1}\n\n",
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":2,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_1\",\"name\":\"lookup\",\"input\":{}}}\n\n",
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"query\\\":\\\"x\\\"}\"}}\n\n",
        "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":2}\n\n",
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
        for (const std::string& chunk : chunks)
        {
            const std::size_t midpoint{ chunk.size() / 2 };
            EXPECT_TRUE(handler(std::string_view{ chunk }.substr(0, midpoint)));
            EXPECT_TRUE(handler(std::string_view{ chunk }.substr(midpoint)));
        }
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_EQ(received, expected_stream);
}

TEST(llm_backend_parameters, rejects_invalid_textgen_anthropic_sse_lifecycle)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.llm.api_options = R"({"max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
    const std::string message_start{
        "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"content\":[],\"model\":\"m\",\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":1,\"output_tokens\":0}}}\n\n" };
    const std::string block_start{
        "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n" };
    const std::string block_delta{
        "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"x\"}}\n\n" };
    const std::string block_stop{
        "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":0}\n\n" };
    const std::string message_delta{
        "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\",\"stop_sequence\":null},\"usage\":{\"output_tokens\":1}}\n\n" };
    std::vector<std::string> chunks;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&chunks](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    const std::vector<std::vector<std::string>> invalid_streams{
        { "event: ping\ndata: {\"type\":\"ping\"}\n\n" },
        { message_start, block_start,
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":\"x\"}}\n\n" },
        { message_start, block_start,
            "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":1}\n\n" },
        { message_start, block_start, block_delta, block_stop, message_delta }
    };
    for (const std::vector<std::string>& invalid_stream : invalid_streams)
    {
        chunks = invalid_stream;
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler),
            hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, forwards_textgen_anthropic_sse_error_event)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.llm.api_options = R"({"max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
    const std::string error_event{
        "event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"api_error\",\"message\":\"inference failed\"}}\n\n" };
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&error_event](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler(error_event));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_EQ(received, error_event);
}

TEST(llm_backend_parameters, rejects_invalid_textgen_anthropic_stream_messages_before_transport)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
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
        EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, unused_stream_executor, unused_handler),
            hermit::CommandLineException) << options;
    }
}

TEST(llm_backend_parameters, sends_vllm_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.api_options = R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "test-model");
        EXPECT_EQ(sent.at("max_tokens"), 32);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_vllm_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"test-model","stop_reason":"end_turn"})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateAnthropicMessages(cfg, executor));
    EXPECT_EQ(response.at("id"), "msg_vllm_1");
}

TEST(llm_backend_parameters, explains_rust_frontend_501_for_vllm_messages_and_render)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"model":"m","max_tokens":16,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor rust_frontend{ [](const hermit::public_api::HttpRequestData& request)
    {
        const std::string message{ "POST " + request.target + " is not supported by the Rust frontend yet. "
            "Set VLLM_USE_RUST_FRONTEND=0 to use the Python frontend. rust-server-secret-sentinel" };
        return hermit::public_api::HttpResponseData{ 501,
            nlohmann::json{ { "error", { { "message", message }, { "type", "NotImplementedError" }, { "code", 501 } } } }.dump(),
            "application/json" };
    } };
    const auto expect_python_frontend_hint = [](auto&& operation)
    {
        try
        {
            operation();
            FAIL() << "Rust frontend 501 should produce an actionable error";
        }
        catch (const hermit::CommandLineException& error)
        {
            const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
            ASSERT_NE(description, nullptr);
            EXPECT_NE(description->find("VLLM_USE_RUST_FRONTEND=0"), std::string::npos);
            EXPECT_EQ(description->find("rust-server-secret-sentinel"), std::string::npos);
        }
    };
    expect_python_frontend_hint([&] { (void)hermit::llm::CreateAnthropicMessages(cfg, rust_frontend); });

    cfg.llm.api_path = "/v1/messages/render";
    expect_python_frontend_hint([&] { (void)hermit::llm::CreateVllmRender(cfg, rust_frontend); });
}

TEST(llm_backend_parameters, sends_koboldcpp_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "kobold-token";
    cfg.llm.api_options = R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer kobold-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_kobold_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"test-model","stop_reason":"end_turn"})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateAnthropicMessages(cfg, executor));
    EXPECT_EQ(response.at("id"), "msg_kobold_1");
}

TEST(llm_backend_parameters, streams_koboldcpp_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.api_key = "kobold-token";
    cfg.llm.api_options = R"({"model":"test-model","max_tokens":10,"messages":[{"role":"user","content":"hello"}],"stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    std::string received;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer kobold-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        const std::string event{ "event: message_start\ndata: {\"type\":\"message_start\"}\n\n" };
        EXPECT_TRUE(handler(event));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_EQ(received, "event: message_start\ndata: {\"type\":\"message_start\"}\n\n");
}

TEST(llm_backend_parameters, streams_vllm_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.api_options = R"({"model":"test-model","max_tokens":10,"messages":[{"role":"user","content":"hello"}],"stream":true})";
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
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const std::string chunk{ "event: message_start\ndata: {\"type\":\"message_start\"}\n\n" };
        EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_NE(received.find("message_start"), std::string::npos);
}

TEST(llm_backend_parameters, counts_anthropic_message_tokens_for_vllm_and_llama_cpp)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"messages-count"})";
    cfg.llm.api_options = R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/messages/count_tokens");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "messages-count");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"input_tokens":17,"context_management":{"original_input_tokens":17}})", "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CountAnthropicMessageTokens(cfg, executor));
    EXPECT_EQ(response.at("input_tokens"), 17);
    EXPECT_EQ(response.at("context_management").at("original_input_tokens"), 17);

    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"messages-count"})";
    const hermit::public_api::HttpExecutor llama_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/v1/messages/count_tokens");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "messages-count");
        return hermit::public_api::HttpResponseData{ 200, R"({"input_tokens":23})", "application/json" };
    } };
    const nlohmann::json llama_response = nlohmann::json::parse(hermit::llm::CountAnthropicMessageTokens(cfg, llama_executor));
    EXPECT_EQ(llama_response.at("input_tokens"), 23);
}

TEST(llm_backend_parameters, rejects_invalid_anthropic_token_count_contracts)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid count-tokens request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"input_tokens":0})" };
    } };
    for (const std::string options : { "[]", R"({"messages":[]})", R"({"model":"m","messages":[{}]})",
        R"({"model":"","messages":[{"role":"user","content":"x"}]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CountAnthropicMessageTokens(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"x"}]})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"input_tokens":-1})" };
    } };
    EXPECT_THROW(hermit::llm::CountAnthropicMessageTokens(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, predicts_llama_cpp_vertex_ai_instances_and_validates_envelope)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/custom-predict";
    cfg.backend_connection.api_key = "vertex-token";
    cfg.http_headers = R"({"X-Proxy-Token":"vertex-ai"})";
    cfg.llm.api_content_type = "application/json; charset=utf-8";
    cfg.llm.api_options = R"({"instances":[{"@requestFormat":"chatCompletions","messages":[{"role":"user","content":"first"}]},{"@requestFormat":"chatCompletions","messages":[{"role":"user","content":"second"}]}],"parameters":{"temperature":0.2}})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/custom-predict");
        EXPECT_EQ(request.content_type, "application/json; charset=utf-8");
        EXPECT_EQ(request.options.authorization, "Bearer vertex-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vertex-ai");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("instances").size(), 2);
        EXPECT_EQ(body.at("parameters").at("temperature"), 0.2);
        return hermit::public_api::HttpResponseData{ 200, R"({"predictions":[{"choices":[]},{"choices":[]}]})", "application/json" };
    } };
    const std::string response{ hermit::llm::PredictLlamaCppVertexAi(cfg, executor, {}, {}) };
    const nlohmann::json response_json = nlohmann::json::parse(response);
    EXPECT_EQ(response_json.at("predictions").size(), 2);
    cfg.llm.api_content_type = "text/plain";
    const hermit::public_api::HttpExecutor reject_invalid_content_type{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Vertex AI predict must reject a non-JSON Content-Type before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::PredictLlamaCppVertexAi(cfg, reject_invalid_content_type, {}, {}), hermit::CommandLineException);
    cfg.llm.api_content_type = "application/json; charset=utf-8";
    const hermit::public_api::HttpExecutor invalid_envelope_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"predictions":[{}]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::PredictLlamaCppVertexAi(cfg, invalid_envelope_executor, {}, {}), hermit::CommandLineException);

    cfg.llm.api_options = R"({"model":"chat-model","messages":[{"role":"user","content":"direct chat"}]})";
    const hermit::public_api::HttpExecutor direct_chat_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/custom-predict");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("messages").at(0).at("content"), "direct chat");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"choices":[{"message":{"role":"assistant","content":"reply"}}]})", "application/json" };
    } };
    const nlohmann::json direct_chat_response = nlohmann::json::parse(
        hermit::llm::PredictLlamaCppVertexAi(cfg, direct_chat_executor, {}, {}));
    EXPECT_EQ(direct_chat_response.at("choices").at(0).at("message").at("content"), "reply");

    cfg.llm.api_options = R"({"instances":[{"@requestFormat":"chatCompletions","stream":true},{"@requestFormat":"chatCompletions","stream":false}]})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "multiple streaming instances must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::PredictLlamaCppVertexAi(cfg, unused_executor, {}, {}), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_llama_cpp_vertex_ai_prediction)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/predict";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"instances":[{"@requestFormat":"responses","input":"hello","stream":true}]})";
    cfg.http_headers = R"({"X-Proxy-Token":"vertex-ai"})";
    std::string streamed;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming prediction must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&streamed](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/predict");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vertex-ai");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("instances").at(0).at("@requestFormat"), "responses");
        handler("data: {\"type\":\"response.completed\"}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&streamed](std::string_view chunk)
    {
        streamed.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::PredictLlamaCppVertexAi(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_NE(streamed.find("response.completed"), std::string::npos);
}

TEST(llm_backend_parameters, sends_lmstudio_jev_systemone_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "jev-token";
    cfg.http_headers = R"({"X-Proxy-Token":"lm-systemone"})";
    cfg.llm.api_options = R"({"model":"decision-model","state":"charged twice","questions":{"angry":{"type":"noul","instructions":"Is the customer angry?"},"severity":{"type":"score","instructions":"Rate severity","criteria":["low","medium","high"]},"cause":{"type":"choice","instructions":"Choose cause","criteria":{"billing":"billing issue","other":"other"}}}})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/systemone");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer jev-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "lm-systemone");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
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

TEST(llm_backend_parameters, sends_vllm_systemone_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    cfg.http_headers = R"({"X-Proxy-Token":"systemone"})";
    cfg.llm.api_options = R"({"model":"Qwen/Qwen3-0.6B","state":{"ticket":"charged twice"},"questions":{"team":{"type":"choice","instructions":"Which team?","criteria":{"billing":"payments and refunds","shipping":"deliveries"}},"urgent":{"type":"noul","instructions":"Is a reply urgent?","criteria":{"true":"account locked"}},"tone":{"type":"score","instructions":"How upset?","criteria":["calm","annoyed","furious"]}},"joint":false,"cache_salt":"test-salt"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/systemone");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        EXPECT_TRUE(request.headers.contains("X-Proxy-Token"));
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "systemone");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("state").at("ticket"), "charged twice");
        EXPECT_EQ(sent.at("questions").size(), 3U);
        EXPECT_FALSE(sent.at("joint").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"answers":{"team":{"type":"choice","choice":"billing","probabilities":{"billing":0.97,"shipping":0.03},"confidence":0.90},"urgent":{"type":"noul","noul":0.02},"tone":{"type":"score","score":0.6,"legend":{"0":"calm","1":"annoyed","2":"furious"}}},"usage":{"input_tokens":24,"output_tokens":3}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmSystemOne(cfg, executor).find("urgent"), std::string::npos);

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid vLLM System One request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":{}})" };
    } };
    for (const std::string options : { R"({"model":"m","questions":{"q":{"type":"noul"}}})",
        R"({"model":"m","state":"x","questions":[]})",
        R"({"model":"m","state":"x","joint":"yes","questions":{"q":{"type":"noul"}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"choice","criteria":{}}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"score","criteria":["only"]}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"noul","criteria":{"maybe":"bad"}}}})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmSystemOne(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","state":"x","questions":{"q":{"type":"noul"}}})";
    const hermit::public_api::HttpExecutor missing_answer_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":{}})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmSystemOne(cfg, missing_answer_executor), hermit::CommandLineException);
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
}

TEST(llm_backend_parameters, sends_vllm_batched_chat_and_checks_choice_count)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-batch-model";
    cfg.llm.api_options = R"({"model":"test-model","messages":[[{"role":"user","content":"one"}],[{"role":"user","content":"two"}]],"max_tokens":12})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions/batch");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "cli-batch-model");
        EXPECT_EQ(body.at("messages").size(), 2U);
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

TEST(llm_backend_parameters, explains_how_to_enable_vllm_batch_chat_on_rust_frontend)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","messages":[[{"role":"user","content":"x"}]]})";
    const hermit::public_api::HttpExecutor rust_frontend{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 501,
            R"({"error":{"message":"POST /v1/chat/completions/batch is not supported by the Rust frontend yet. Set VLLM_USE_RUST_FRONTEND=0 to use the Python frontend.","type":"NotImplementedError","code":501}})",
            "application/json" };
    } };
    try
    {
        (void)hermit::llm::CreateVllmBatchChat(cfg, rust_frontend);
        FAIL() << "Rust frontend's unsupported route should produce an actionable error";
    }
    catch (const hermit::CommandLineException& error)
    {
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_NE(description->find("VLLM_USE_RUST_FRONTEND=0"), std::string::npos);
        EXPECT_NE(description->find("Python frontend"), std::string::npos);
    }
}

TEST(llm_backend_parameters, sends_vllm_rerank_request_and_validates_results)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-rerank-model";
    cfg.llm.api_options = R"({"model":"BAAI/bge-reranker-base","query":"capital of France","documents":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"top_n":1,"return_documents":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_TRUE(request.target == "/rerank" || request.target == "/v1/rerank" || request.target == "/v2/rerank");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("query"), "capital of France");
        EXPECT_EQ(request_json.at("model"), "cli-rerank-model");
        EXPECT_EQ(request_json.at("documents").size(), 2U);
        EXPECT_EQ(request_json.at("top_n"), 1);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"rerank-1","model":"BAAI/bge-reranker-base","usage":{"total_tokens":20},"results":[{"index":1,"relevance_score":0.99}]})",
            "application/json" };
    } };
    for (const std::string& path : { "/rerank", "/v1/rerank", "/v2/rerank" })
    {
        cfg.llm.api_path = path;
        EXPECT_NE(hermit::llm::CreateVllmRerank(cfg, executor).find("relevance_score"), std::string::npos);
    }

    cfg.llm.model.clear();
    cfg.llm.api_options = R"({"query":"query","documents":["document"]})";
    cfg.llm.api_path.clear();
    const hermit::public_api::HttpExecutor with_document{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"results":[{"index":0,"document":{"text":"document"},"relevance_score":0.9}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmRerank(cfg, with_document));
}

TEST(llm_backend_parameters, rejects_invalid_vllm_rerank_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid rerank request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[]})" };
    } };
    for (const std::string options : { "[]", R"({"documents":["x"]})", R"({"query":"x"})",
        R"({"query":null,"documents":["x"]})", R"({"query":"x","documents":5})",
        R"({"query":"x","documents":["x"],"top_n":-1})",
        R"({"query":"x","documents":["x"],"return_documents":"false"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmRerank(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"query":"x","documents":["x"]})";
    cfg.llm.api_path = "/unsupported/rerank";
    EXPECT_THROW(hermit::llm::CreateVllmRerank(cfg, unused_executor), hermit::CommandLineException);
    cfg.llm.api_path.clear();
    for (const std::string body : { "[]", R"({"results":{}})",
        R"({"results":[{"index":-1,"relevance_score":0.2}]})",
        R"({"results":[{"index":0,"relevance_score":"high"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmRerank(cfg, invalid_response), hermit::CommandLineException) << body;
    }
}

TEST(llm_backend_parameters, sends_llama_cpp_rerank_requests_and_accepts_tei_and_jina_responses)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "router-token";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    cfg.llm.model = "cli-llama-rerank-model";
    const std::vector<std::string> paths{ "/reranking", "/rerank", "/v1/rerank", "/v1/reranking" };
    for (const std::string& path : paths)
    {
        cfg.llm.api_path = path;
        cfg.llm.api_options = R"({"model":"reranker","query":{"text":"what is AI?","image":"data:image/png;base64,abc"},"documents":["first",{"text":"second","image":"https://example.test/image.png"}],"top_n":2})";
        const hermit::public_api::HttpExecutor jina_executor{ [&path](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
            EXPECT_EQ(request.options.authorization, "Bearer router-token");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at("model"), "cli-llama-rerank-model");
            EXPECT_EQ(body.at("documents").size(), 2U);
            EXPECT_EQ(body.at("query").at("image"), "data:image/png;base64,abc");
            return hermit::public_api::HttpResponseData{ 200,
                R"({"model":"reranker","results":[{"index":1,"relevance_score":0.99,"document":{"text":"second"}}]})",
                "application/json" };
        } };
        EXPECT_NE(hermit::llm::CreateLlamaCppRerank(cfg, jina_executor).find("relevance_score"), std::string::npos);
    }

    cfg.llm.api_options = R"({"query":"query","texts":["first","second"],"return_text":true})";
    const hermit::public_api::HttpExecutor tei_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/reranking");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("texts").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200, R"([{"index":1,"score":0.9,"text":"second"}])", "application/json" };
    } };
    cfg.llm.api_path = "/v1/reranking";
    EXPECT_NE(hermit::llm::CreateLlamaCppRerank(cfg, tei_executor).find("\"score\""), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_llama_cpp_rerank_request_or_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_path = "/reranking";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid llama.cpp rerank request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"([])" };
    } };
    for (const std::string& options : { "[]", R"({"documents":["x"]})", R"({"query":"x"})",
        R"({"query":"x","documents":[]})", R"({"query":"x","documents":[["nested"]]})",
        R"({"query":["nested"],"documents":["x"]})", R"({"query":"x","texts":["x"],"documents":["y"]})",
        R"({"query":"x","texts":["x"],"top_n":-1})", R"({"query":"x","texts":["x"],"return_text":"yes"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLlamaCppRerank(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"query":"x","texts":["x"]})";
    for (const std::string& body : { "{}", R"({"results":{}})", R"([{"index":-1,"score":0.2}])",
        R"([{"index":0,"score":1.2}])", R"([{"index":0,"score":"high"}])",
        R"({"results":[{"index":0,"score":0.5}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [&body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body };
        } };
        EXPECT_THROW(hermit::llm::CreateLlamaCppRerank(cfg, invalid_response), hermit::CommandLineException) << body;
    }
}

TEST(llm_backend_parameters, sends_vllm_pooling_request_and_preserves_nested_output)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-pooling-model";
    cfg.llm.api_options = R"({"model":"intfloat/e5-small","input":["first text","second text"],"task":"token_embed"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/pooling");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "cli-pooling-model");
        EXPECT_EQ(request_json.at("task"), "token_embed");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"data":[{"index":0,"data":[[0.1,0.2],[0.3,0.4]]},{"index":1,"data":[[0.5,0.6]]}]})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmPooling(cfg, executor).find("[[0.1,0.2],[0.3,0.4]]"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_pooling_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid pooling request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"input":null})", R"({"input":[]})",
        R"({"input":"x","model":3})", R"({"input":"x","task":false})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmPooling(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"input":"x"})";
    for (const std::string response_body : { "[]", R"({"data":{}})",
        R"({"data":[{"index":0}]})", R"({"data":[{"index":-1,"data":[0.1]}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmPooling(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, sends_vllm_classification_request_and_validates_probabilities)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-classify-model";
    cfg.llm.api_options = R"({"model":"jason9693/Qwen2.5-1.5B-apeach","input":["loved it","hated it"],"user":"review-import","truncate_prompt_tokens":-1})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/classify");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "cli-classify-model");
        EXPECT_EQ(request_json.at("input").size(), 2U);
        EXPECT_EQ(request_json.at("user"), "review-import");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"classify-1","object":"list","model":"jason9693/Qwen2.5-1.5B-apeach","data":[{"index":0,"label":"Default","probs":[0.2,0.8],"num_classes":2},{"index":1,"label":"Spoiled","probs":[0.9,0.1],"num_classes":2}],"usage":{"total_tokens":12}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmClassify(cfg, executor).find("Spoiled"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_classification_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid classification request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"input":null})", R"({"input":[]})",
        R"({"input":5})", R"({"input":"x","model":false})", R"({"input":"x","user":3})",
        R"({"input":"x","truncate_prompt_tokens":-2})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmClassify(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"input":"x"})";
    for (const std::string response_body : { "[]", R"({"data":{}})",
        R"({"data":[{"index":0,"label":"a","probs":[0.5]}]})",
        R"({"data":[{"index":-1,"label":"a","probs":[0.5],"num_classes":1}]})",
        R"({"data":[{"index":0,"label":1,"probs":[0.5],"num_classes":1}]})",
        R"({"data":[{"index":0,"label":"a","probs":["high"],"num_classes":1}]})",
        R"({"data":[{"index":0,"label":"a","probs":[0.5],"num_classes":2}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmClassify(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, sends_vllm_score_to_both_aliases_and_validates_scores)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-score-model";
    cfg.llm.api_options = R"({"model":"BAAI/bge-reranker-v2-m3","queries":"capital of France","documents":["Brasilia","Paris"],"max_tokens_per_doc":128})";
    for (const std::string target : { "/score", "/v1/score" })
    {
        cfg.llm.api_path = target;
        const hermit::public_api::HttpExecutor executor{ [target](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, target);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
            EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
            const nlohmann::json request_json = nlohmann::json::parse(request.body);
            EXPECT_EQ(request_json.at("model"), "cli-score-model");
            EXPECT_EQ(request_json.at("queries"), "capital of France");
            EXPECT_EQ(request_json.at("documents").size(), 2U);
            return hermit::public_api::HttpResponseData{ 200,
                R"({"id":"score-1","object":"list","model":"BAAI/bge-reranker-v2-m3","data":[{"index":0,"object":"score","score":0.1},{"index":1,"object":"score","score":0.9}],"usage":{}})",
                "application/json" };
        } };
        EXPECT_NE(hermit::llm::CreateVllmScore(cfg, executor).find("0.9"), std::string::npos);
    }
}

TEST(llm_backend_parameters, rejects_invalid_vllm_score_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid score request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"queries":null,"documents":"x"})",
        R"({"queries":"x","documents":[]})", R"({"queries":"x","documents":"d","truncate_prompt_tokens":-2})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmScore(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"queries":"x","documents":["d"]})";
    for (const std::string response_body : { "[]", R"({"data":{}})",
        R"({"data":[{"index":-1,"object":"score","score":0.5}]})",
        R"({"data":[{"index":0,"object":"other","score":0.5}]})",
        R"({"data":[{"index":0,"object":"score","score":"high"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmScore(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, sends_vllm_generative_score_and_validates_results)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-generative-score-model";
    cfg.llm.api_options = R"({"model":"Qwen/Qwen3-0.6B","query":"capital of France?","items":["Paris","London"],"label_token_ids":[9454,2753],"item_first":false,"apply_softmax":true})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/generative_scoring");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "cli-generative-score-model");
        EXPECT_EQ(request_json.at("label_token_ids").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"generative-scoring-1","object":"list","model":"Qwen/Qwen3-0.6B","data":[{"index":0,"object":"score","score":0.95},{"index":1,"object":"score","score":0.08}],"usage":{"total_tokens":8}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmGenerativeScore(cfg, executor).find("0.95"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_generative_score_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid generative score request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"query":"q","items":[],"label_token_ids":[1]})",
        R"({"query":"q","items":["x"],"label_token_ids":[]})",
        R"({"query":"q","items":["x"],"label_token_ids":[-1]})",
        R"({"query":"q","items":["x"],"label_token_ids":[1],"apply_softmax":"yes"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmGenerativeScore(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"query":"q","items":["x"],"label_token_ids":[1]})";
    for (const std::string response_body : { "[]", R"({"data":[]})", R"({"data":[{"index":-1,"object":"score","score":0.5}]})",
        R"({"data":[{"index":0,"object":"other","score":0.5}]})", R"({"data":[{"index":0,"object":"score","score":"high"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmGenerativeScore(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, renders_vllm_chat_and_completion_requests_with_token_ids)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-render";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "render-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "override-model";
    cfg.llm.api_path = "/v1/chat/completions/render";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"max_tokens":8})";
    const hermit::public_api::HttpExecutor chat_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/chat/completions/render");
        EXPECT_EQ(request.options.authorization, "Bearer render-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"token_ids":[1,2,3],"sampling_params":{"max_tokens":8},"features":{"mm_hashes":{},"kwargs_data":{}}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, chat_executor).find("features"), std::string::npos);

    cfg.llm.api_path = "/v1/messages/render";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"max_tokens":8})";
    const hermit::public_api::HttpExecutor messages_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/messages/render");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"token_ids":[7,8],"parse_context":{"messages":[]},"sampling_params":{"max_tokens":8}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, messages_executor).find("parse_context"), std::string::npos);

    cfg.llm.api_path = "/v1/completions/render";
    cfg.llm.api_options = R"({"model":"m","prompt":["one","two"]})";
    const hermit::public_api::HttpExecutor completion_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/completions/render");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"token_ids":[4]},{"token_ids":[5,6]}])" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, completion_executor).find("token_ids"), std::string::npos);

    cfg.llm.api_path = "/cohere/v2/chat/render";
    cfg.backend_connection.api_key = "cohere-render-token";
    cfg.llm.api_options = R"({"model":"command-a","messages":[{"role":"user","content":[{"type":"text","text":"hello"}]}]})";
    const hermit::public_api::HttpExecutor cohere_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/cohere/v2/chat/render");
        EXPECT_EQ(request.options.authorization, "Bearer cohere-render-token");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"token_ids":[12,13],"sampling_params":{},"features":{"kwargs_data":{}}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, cohere_executor).find("token_ids"), std::string::npos);
}

TEST(llm_backend_parameters, derenders_vllm_token_responses_and_validates_context)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-render";
    cfg.backend_connection.port = "8000";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.api_path = "/v1/chat/completions/derender";
    cfg.llm.api_options = R"({"generate_response":{"outputs":[{"token_ids":[10,11],"finish_reason":"stop"}],"output_mode":"tokens"},"prompt_tokens":3,"prompt_token_ids":[1,2,3],"chat_request":{"messages":[{"role":"user","content":"hello"}]}})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/chat/completions/derender");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0,"message":{"role":"assistant","content":"hello"}}]})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmDerender(cfg, executor).find("assistant"), std::string::npos);

    cfg.llm.api_path = "/v1/completions/derender";
    cfg.llm.api_options = R"({"generate_responses":[{"outputs":[{"token_ids":[10]}],"output_mode":"tokens"}],"prompt_tokens":[1],"prompt_token_ids":[[1,2]],"completion_request":{"prompt":"hello"}})";
    const hermit::public_api::HttpExecutor completion_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/completions/derender");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0,"text":"hello"}]})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmDerender(cfg, completion_executor));
}

TEST(llm_backend_parameters, rejects_invalid_vllm_render_or_derender_contracts)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid renderer request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"token_ids":[1]})" };
    } };
    cfg.llm.api_path = "/v1/chat/completions/render";
    for (const std::string options : { "[]", "{}", R"({"messages":[]})", R"({"messages":[{"role":"user"}],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_path = "/v1/messages/render";
    for (const std::string options : { "{}", R"({"messages":[]})", R"({"messages":[{"content":"missing role"}]})",
        R"({"messages":[{"role":"user"}],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"messages":[{"role":"user","content":"hi"}]})";
    for (const std::string response_body : { "[]", R"({"token_ids":[]})", R"({"token_ids":[-1]})",
        R"([{"token_ids":[1]},{}])" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }

    cfg.llm.api_path = "/v1/chat/completions/derender";
    for (const std::string options : { "{}", R"({"generate_response":{"outputs":[],"output_mode":"text"}})",
        R"({"generate_response":{"outputs":[{"token_ids":[-1]}]}})",
        R"({"generate_response":{"outputs":[{"token_ids":[1]}]},"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmDerender(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"generate_response":{"outputs":[{"token_ids":[1]}]}})";
    for (const std::string response_body : { R"({"choices":[]})", R"({"choices":[{"index":-1,"message":{"role":"assistant"}}]})",
        R"({"choices":[{"index":0,"message":null}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmDerender(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, sends_vllm_token_generation_and_validates_token_id_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.api_options = R"({"token_ids":[151644,872,198],"sampling_params":{"max_tokens":16,"temperature":0.2},"output_mode":"tokens"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/inference/v1/generate");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("token_ids"), (nlohmann::json{ 151644, 872, 198 }));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"request_id":"req-1","output_mode":"tokens","choices":[{"index":0,"token_ids":[42,43],"finish_reason":"length","stop_reason":null}],"usage":{"completion_tokens":2}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmTokenGeneration(cfg, executor).find("token_ids"), std::string::npos);

    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{"max_tokens":4},"output_mode":"text"})";
    const hermit::public_api::HttpExecutor text_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"output_mode":"text","choices":[{"index":0,"token_ids":[42],"text":"hello","finish_reason":"stop"}]})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, text_executor));

    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{"max_tokens":4},"output_mode":"derender","parse_context":{"tools":[]}})";
    const hermit::public_api::HttpExecutor derender_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("parse_context"), (nlohmann::json{ { "tools", nlohmann::json::array() } }));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"assistant","content":"hello","reasoning":"reasoned","tool_calls":[]},"finish_reason":"stop"}]})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmTokenGeneration(cfg, derender_executor).find("reasoning"), std::string::npos);
    for (const std::string response_body : {
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42]}]})",
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"user","content":"hello"}}]})",
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"assistant","content":false}}]})",
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"assistant","reasoning":[]}}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"output_mode":"text"})";
    const hermit::public_api::HttpExecutor missing_text{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"token_ids":[2]}]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, missing_text), hermit::CommandLineException);
    for (const std::string options : { R"({"token_ids":[],"sampling_params":{}})",
        R"({"token_ids":[-1],"sampling_params":{}})", R"({"token_ids":[1],"sampling_params":[],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{}})";
    for (const std::string response_body : { R"({"choices":[]})",
        R"({"choices":[{"index":0,"token_ids":[-1]}]})",
        R"({"output_mode":"text","choices":[{"index":0,"token_ids":[]}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, streams_vllm_token_generation_sse_and_preserves_chunks)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{"max_tokens":2},"output_mode":"tokens","stream":true})";
    const std::string first{ "data: {\"output_mode\":\"tokens\",\"choices\":[{\"index\":0,\"token_ids\":[42],\"finish_reason\":null}]}\r\n\r\n" };
    const std::string usage{ "data: {\"output_mode\":\"tokens\",\"choices\":[],\"usage\":{\"completion_tokens\":2}}\r\n\r\n" };
    const std::string final{ "data: {\"output_mode\":\"tokens\",\"choices\":[{\"index\":0,\"token_ids\":[43],\"finish_reason\":\"length\"}]}\r\n\r\n" };
    const std::string done{ "data: [DONE]\r\n\r\n" };
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming token generation must use the streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& validator)
    {
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/inference/v1/generate");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        const std::string chunks{ first + usage + final + done };
        EXPECT_TRUE(validator(std::string_view{ chunks }.substr(0, 41)));
        EXPECT_TRUE(validator(std::string_view{ chunks }.substr(41)));
        return hermit::public_api::HttpStreamResponseData{ 200, "Text/Event-Stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler output_handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateVllmTokenGeneration(cfg, unused_executor, stream_executor, output_handler).empty());
    EXPECT_EQ(received, first + usage + final + done);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_token_generation_stream_contracts)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming token generation must not use the non-streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamHandler output_handler{ [](std::string_view) { return true; } };
    for (const std::pair<std::string, std::string> response : {
        std::pair{ std::string{ "text/event-stream" }, std::string{ "data: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"choices\":[{\"index\":0,\"token_ids\":[-1]}]}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "application/json" }, std::string{
            "data: {\"choices\":[{\"index\":0,\"token_ids\":[1]}]}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"choices\":[{\"index\":0,\"token_ids\":[1]}]}\n\n" } } })
    {
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&response](
            const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& validator)
        {
            EXPECT_TRUE(validator(response.second));
            return hermit::public_api::HttpStreamResponseData{ 200, response.first };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, unused_executor, stream_executor, output_handler),
            hermit::CommandLineException);
    }
    const hermit::public_api::HttpExecutor valid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0,"token_ids":[2]}]})" };
    } };
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{}})";
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, valid_executor, {}, output_handler));
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"stream":false})";
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, valid_executor, {}, output_handler));
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"stream":"yes"})";
    EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, valid_executor, {}, output_handler),
        hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_vllm_token_generation_text_and_derender_modes)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming token generation must use the streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::pair<std::string, std::string> mode : {
        std::pair{ std::string{ "text" }, std::string{
            R"({"output_mode":"text","choices":[{"index":0,"token_ids":[2],"text":"hi","finish_reason":"stop"}]})" } },
        std::pair{ std::string{ "derender" }, std::string{
            R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[2],"delta":{"role":"assistant","content":"hi","reasoning":"think","tool_calls":[]},"finish_reason":null}]})" } } })
    {
        cfg.llm.api_options = "{\"token_ids\":[1],\"sampling_params\":{},\"output_mode\":\""
            + mode.first + "\",\"stream\":true}";
        const std::string stream{ "data: " + mode.second + "\n\ndata: [DONE]\n\n" };
        std::string received;
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&stream](
            const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& validator)
        {
            EXPECT_TRUE(validator(stream));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler output_handler{ [&received](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        EXPECT_TRUE(hermit::llm::CreateVllmTokenGeneration(cfg, unused_executor, stream_executor, output_handler).empty());
        EXPECT_EQ(received, stream);
    }
}

TEST(llm_backend_parameters, sends_vllm_cohere_embed_and_validates_each_embedding_type)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "override-embed-model";
    cfg.llm.api_options = R"({"model":"Snowflake/snowflake-arctic-embed-m-v1.5","input_type":"query","texts":["hello","world"],"embedding_types":["float","binary"],"truncate":"END","output_dimension":2})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v2/embed");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "override-embed-model");
        EXPECT_EQ(request_json.at("input_type"), "query");
        EXPECT_EQ(request_json.at("embedding_types").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"embd-1","embeddings":{"float":[[0.1,0.2],[0.3,0.4]],"binary":[[42,-117],[7,2]]},"texts":["hello","world"],"meta":{"api_version":{"version":"2"},"billed_units":{"input_tokens":4}}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmCohereEmbed(cfg, executor).find("embd-1"), std::string::npos);

    cfg.llm.api_options = R"({"model":"multimodal-model","inputs":[{"content":[{"type":"text","text":"cat"},{"type":"image_url","image_url":{"url":"data:image/png;base64,AA=="}}]}],"embedding_types":["base64"]})";
    const hermit::public_api::HttpExecutor multimodal_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "override-embed-model");
        EXPECT_TRUE(request_json.at("inputs").at(0).contains("content"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"embd-2","embeddings":{"base64":["AAAAAA=="]},"meta":{}})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmCohereEmbed(cfg, multimodal_executor));
}

TEST(llm_backend_parameters, sends_vllm_cohere_chat_and_validates_response_envelope)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    cfg.llm.model = "override-model";
    cfg.http_headers = R"({"x-client-name":"Hermit"})";
    cfg.llm.api_options = R"({"model":"command-a","messages":[{"role":"user","content":[{"type":"text","text":"hello"}]}],"documents":["reference"],"stream":false})";
    const std::string response_body{ R"({"id":"chat-1","finish_reason":"COMPLETE","message":{"role":"assistant","content":[{"type":"text","text":"hello"}]},"usage":{"billed_units":{"input_tokens":1,"output_tokens":1}},"logprobs":[]})" };
    std::string expected_model{ "override-model" };
    const hermit::public_api::HttpExecutor executor{ [&response_body, &expected_model](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/cohere/v2/chat");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.count("x-client-name"), 1U);
        EXPECT_EQ(request.headers.at("x-client-name"), "Hermit");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), expected_model);
        EXPECT_TRUE(sent.at("messages").is_array());
        EXPECT_EQ(sent.at("documents").size(), 1U);
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateVllmCohereChat(cfg, executor), response_body);
    cfg.llm.model.clear();
    expected_model = "command-a";
    EXPECT_EQ(hermit::llm::CreateVllmCohereChat(cfg, executor), response_body);

    for (const std::string options : { "[]", "{}", R"({"model":"m","messages":[]})",
        R"({"model":"m","messages":[{}],"stream":true})", R"({"model":"m","messages":[{}],"stream":"true"})",
        R"({"model":"m","messages":[{"role":"unknown"}]})",
        R"({"model":"m","messages":[{"role":"user"}],"max_tokens":-1})",
        R"({"model":"m","messages":[{"role":"user"}],"temperature":"warm"})",
        R"({"model":"m","messages":[{"role":"user"}],"stop_sequences":[1]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmCohereChat(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hi"}]})";
    for (const std::string response : { "[]", R"({"finish_reason":"COMPLETE","message":{}})",
        R"({"id":"chat-1","finish_reason":"COMPLETE","message":[],"usage":{}})",
        R"({"id":"chat-1","finish_reason":"COMPLETE","message":{},"logprobs":{}})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmCohereChat(cfg, invalid_response), hermit::CommandLineException) << response;
    }
}

TEST(llm_backend_parameters, streams_vllm_cohere_chat_events_and_validates_lifecycle)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    cfg.llm.model = "override-model";
    cfg.http_headers = R"({"x-client-name":"Hermit"})";
    cfg.llm.api_options = R"({"model":"chat-model","messages":[{"role":"user","content":"hello"}],"stream":true})";
    const std::string body{
        "data: {\"type\":\"message-start\",\"id\":\"chat-1\"}\n\n"
        "data: {\"type\":\"content-start\",\"index\":0}\n\n"
        "data: {\"type\":\"content-delta\",\"index\":0,\"delta\":{\"message\":{\"content\":{\"text\":\"hello\"}}}}\n\n"
        "data: {\"type\":\"content-end\",\"index\":0}\n\n"
        "data: {\"type\":\"message-end\",\"delta\":{\"finish_reason\":\"COMPLETE\"}}\n\n" };
    std::string forwarded;
    const hermit::public_api::HttpStreamExecutor executor{ [&body, &forwarded](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/cohere/v2/chat");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.count("x-client-name"), 1U);
        EXPECT_EQ(request.headers.at("x-client-name"), "Hermit");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        for (std::size_t offset = 0; offset < body.size();)
        {
            const std::size_t size = std::min<std::size_t>(13, body.size() - offset);
            const std::string_view chunk{ body.data() + offset, size };
            EXPECT_TRUE(handler(chunk));
            forwarded.append(chunk);
            offset += size;
        }
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    EXPECT_TRUE(hermit::llm::StreamVllmCohereChat(cfg, executor, [](std::string_view) { return true; }).empty());
    EXPECT_EQ(forwarded, body);

    cfg.llm.api_options = "[]";
    const hermit::public_api::HttpStreamExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        ADD_FAILURE() << "non-object Cohere streaming request must fail before transport";
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamVllmCohereChat(cfg, unused_executor, [](std::string_view) { return true; }),
        hermit::CommandLineException);

    for (const std::string invalid_body : {
        "data: {\"type\":\"content-delta\"}\n\n",
        "data: {\"type\":\"message-start\",\"id\":\"chat-1\"}\n\n",
        "data: {\"type\":\"unknown\"}\n\n" })
    {
        const hermit::public_api::HttpStreamExecutor invalid_executor{ [invalid_body](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            handler(invalid_body);
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        EXPECT_THROW(hermit::llm::StreamVllmCohereChat(cfg, invalid_executor, [](std::string_view) { return true; }),
            hermit::CommandLineException) << invalid_body;
    }
    const hermit::public_api::HttpStreamExecutor wrong_media_type{ [&body](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        handler(body);
        return hermit::public_api::HttpStreamResponseData{ 200, "application/json" };
    } };
    EXPECT_THROW(hermit::llm::StreamVllmCohereChat(cfg, wrong_media_type, [](std::string_view) { return true; }),
        hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_cohere_embed_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Cohere embed request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"x","embeddings":{},"meta":{}})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"texts":["x"]})",
        R"({"model":"m","texts":[]})", R"({"model":"m","texts":["x"],"images":["data:image/png;base64,AA=="]})",
        R"({"model":"m","texts":[3]})", R"({"model":"m","texts":["x"],"embedding_types":["int8"]})",
        R"({"model":"m","inputs":["not-an-object"]})", R"({"model":"m","images":["data:image/png;base64,AA=="],"truncate":"middle"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmCohereEmbed(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","texts":["x"],"embedding_types":["float"]})";
    for (const std::string response_body : { "[]", R"({"embeddings":{},"meta":{}})",
        R"({"id":"x","embeddings":{"float":[]},"meta":{}})",
        R"({"id":"x","embeddings":{"float":[["bad"]]},"meta":{}})",
        R"({"id":"x","embeddings":{"float":[[0.1]]}})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmCohereEmbed(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, sends_tg_moderation_request_and_validates_results)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "test-key";
    cfg.http_headers = R"({"X-Proxy-Token":"moderation"})";
    cfg.llm.api_options = R"({"input":["first text","second text"]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/moderations");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer test-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "moderation");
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
        const nlohmann::json sent = nlohmann::json::parse(request.body);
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
    cfg.http_headers = R"({"X-Proxy-Token":"health"})";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "health-key";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/internal/health");
        EXPECT_EQ(request.options.authorization, "Bearer health-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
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
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "model-info-key";
    cfg.http_headers = R"({"X-Proxy-Token":"model-info"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/internal/model/info");
        EXPECT_EQ(request.body, "");
        EXPECT_EQ(request.options.authorization, "Bearer model-info-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "model-info");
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
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "test-key";
    cfg.http_headers = R"({"X-Proxy-Token":"generation-stop"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/stop-generation");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer test-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "generation-stop");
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
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "logits-key";
    cfg.http_headers = R"({"X-Proxy-Token":"logits"})";
    cfg.llm.api_options = R"({"prompt":"hello","top_logits":2})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/logits");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer logits-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "logits");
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
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "prompt-key";
    cfg.http_headers = R"({"X-Proxy-Token":"chat-prompt"})";
    cfg.llm.api_options = R"({"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/chat-prompt");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer prompt-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "chat-prompt");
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
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "fallback-key";
    cfg.tg.admin_api_key = "admin-key";
    cfg.http_headers = R"({"X-Proxy-Token":"loras"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/internal/lora/list");
        EXPECT_EQ(request.options.authorization, "Bearer admin-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "loras");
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
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.tg.admin_api_key = "admin-key";
    cfg.http_headers = R"({"X-Proxy-Token":"loras"})";
    cfg.llm.model_action = "load";
    cfg.llm.model_action_options = R"({"lora_names":["style-a","style-b"]})";
    const hermit::public_api::HttpExecutor load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/lora/load");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer admin-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "loras");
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
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "loras");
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
        return hermit::public_api::HttpResponseData{ 200, "Success: LoRA adapter added" };
    } };
    EXPECT_EQ(hermit::llm::ManageVllmLora(cfg, load_executor), "Success: LoRA adapter added");

    cfg.llm.model_action = "unload";
    cfg.llm.model_action_options = R"({"lora_name":"sql-adapter"})";
    const hermit::public_api::HttpExecutor unload_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/unload_lora_adapter");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-lora-manage");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("lora_name"), "sql-adapter");
        return hermit::public_api::HttpResponseData{ 200, "Success: LoRA adapter removed" };
    } };
    EXPECT_EQ(hermit::llm::ManageVllmLora(cfg, unload_executor), "Success: LoRA adapter removed");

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

TEST(llm_backend_parameters, lists_and_sets_llama_cpp_lora_adapters)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-lora"})";
    cfg.llm.model = "catalog/model with space";
    const std::string adapters_body{
        R"([{"id":0,"path":"adapters/math.gguf","scale":0.0,"task_name":"math","prompt_prefix":"solve:",)"
        R"("alora_invocation_string":"<|math|>","alora_invocation_tokens":[123,456]}])" };
    const hermit::public_api::HttpExecutor list_executor{ [&adapters_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/lora-adapters?model=catalog/model+with+space");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-lora");
        return hermit::public_api::HttpResponseData{ 200, adapters_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListLlamaCppLoras(cfg, list_executor), adapters_body);

    cfg.llm.api_options = R"([{"id":0,"scale":0.35},{"id":1,"scale":0}])";
    const hermit::public_api::HttpExecutor set_executor{ [&cfg](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/lora-adapters");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-lora");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(cfg.llm.api_options));
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SetLlamaCppLoras(cfg, set_executor), R"({"success":true})");

    cfg.llm.api_options = "[]";
    const hermit::public_api::HttpExecutor clear_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-lora");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::array());
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})" };
    } };
    EXPECT_EQ(hermit::llm::SetLlamaCppLoras(cfg, clear_executor), R"({"success":true})");
}

TEST(llm_backend_parameters, rejects_invalid_llama_cpp_lora_request_or_response)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"([{"id":0,"scale":0.2}])";
    const hermit::public_api::HttpExecutor invalid_list{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"([{"id":-1,"path":"adapter.gguf","scale":1}])" };
    } };
    EXPECT_THROW(hermit::llm::ListLlamaCppLoras(cfg, invalid_list), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid LoRA settings must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})" };
    } };
    for (const std::string options : { "{}", R"([{"id":-1,"scale":1}])", R"([{"id":0,"scale":"high"}])",
        R"([{"scale":1}])" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::SetLlamaCppLoras(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = "[]";
    for (const std::string response : { R"({"success":false})", R"({})", R"([])" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [&response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response };
        } };
        EXPECT_THROW(hermit::llm::SetLlamaCppLoras(cfg, invalid_response), hermit::CommandLineException) << response;
    }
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
        EXPECT_THAT(*description, testing::HasSubstr("sleeping"));
        EXPECT_THAT(*description, testing::HasSubstr("engine rank 1 is paused"));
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
        EXPECT_THAT(*description, testing::HasSubstr("elastic scaling is active"));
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

TEST(llm_backend_parameters, checks_llama_cpp_health_without_authentication)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"health"})";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "configured-but-not-sent";
    const hermit::public_api::HttpExecutor health_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/health");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"ok"})" };
    } };
    EXPECT_EQ(hermit::llm::CheckLlamaCppHealth(cfg, health_executor), R"({"status":"ok"})");

    cfg.llm.api_path = "/v1/health";
    const hermit::public_api::HttpExecutor versioned_health_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/health");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"ok"})" };
    } };
    EXPECT_EQ(hermit::llm::CheckLlamaCppHealth(cfg, versioned_health_executor), R"({"status":"ok"})");

    const hermit::public_api::HttpExecutor loading_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503,
            R"({"error":{"code":503,"message":"Loading model","type":"unavailable_error"}})" };
    } };
    EXPECT_THROW(hermit::llm::CheckLlamaCppHealth(cfg, loading_executor), hermit::HttpStatusException);

    const hermit::public_api::HttpExecutor malformed_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"loading"})" };
    } };
    EXPECT_THROW(hermit::llm::CheckLlamaCppHealth(cfg, malformed_executor), hermit::CommandLineException);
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

TEST(llm_backend_parameters, checks_koboldcpp_ping_status)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"health"})";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/ping");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        EXPECT_FALSE(request.headers.contains("Authorization"));
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        return hermit::public_api::HttpResponseData{ 200, "pong" };
    } };
    EXPECT_EQ(hermit::llm::CheckKcHealth(cfg, executor), "pong");

    const hermit::public_api::HttpExecutor unavailable_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "not ready" };
    } };
    EXPECT_THROW(hermit::llm::CheckKcHealth(cfg, unavailable_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, gets_llama_cpp_prometheus_metrics)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.model = "catalog/model + test";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-api"})";
    const std::string metrics_body{
        "# HELP llamacpp:prompt_tokens_total Number of prompt tokens processed.\n"
        "# TYPE llamacpp:prompt_tokens_total counter\n"
        "llamacpp:prompt_tokens_total 12\n"
        "# HELP llamacpp:requests_processing Number of requests processing.\n"
        "# TYPE llamacpp:requests_processing gauge\n"
        "llamacpp:requests_processing 0\n" };
    const hermit::public_api::HttpExecutor metrics_executor{ [&cfg, &metrics_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        boost::urls::url expected_url{ "/metrics" };
        expected_url.params().set("model", cfg.llm.model);
        EXPECT_EQ(request.target, expected_url.encoded_target());
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-api");
        return hermit::public_api::HttpResponseData{ 200, metrics_body, "text/plain; version=0.0.4" };
    } };
    EXPECT_EQ(hermit::llm::GetLlamaCppMetrics(cfg, metrics_executor), metrics_body);

    cfg.llm.model.clear();
    const hermit::public_api::HttpExecutor single_model_executor{ [&metrics_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/metrics");
        return hermit::public_api::HttpResponseData{ 200, metrics_body, "text/plain" };
    } };
    EXPECT_EQ(hermit::llm::GetLlamaCppMetrics(cfg, single_model_executor), metrics_body);

    const hermit::public_api::HttpExecutor disabled_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 501,
            R"({"error":{"code":501,"message":"This server does not support metrics endpoint.","type":"not_supported_error"}})" };
    } };
    EXPECT_THROW(hermit::llm::GetLlamaCppMetrics(cfg, disabled_executor), hermit::HttpStatusException);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "# TYPE unrelated_metric gauge\nunrelated_metric 1\n" };
    } };
    EXPECT_THROW(hermit::llm::GetLlamaCppMetrics(cfg, invalid_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_llama_cpp_server_properties)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.model = "catalog/model + test";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-api"})";
    const std::string properties_body{
        R"({"default_generation_settings":{"params":{"temperature":0.7}},"total_slots":2,)"
        R"("model_path":"models/model.gguf","chat_template":"template",)"
        R"("modalities":{"vision":true,"audio":false},"is_sleeping":false,"build_info":"revision"})" };
    const hermit::public_api::HttpExecutor executor{ [&cfg, &properties_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        boost::urls::url expected_url{ "/props" };
        expected_url.params().set("model", cfg.llm.model);
        EXPECT_EQ(request.target, expected_url.encoded_target());
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-api");
        return hermit::public_api::HttpResponseData{ 200, properties_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetLlamaCppProperties(cfg, executor), properties_body);

    cfg.llm.model.clear();
    const hermit::public_api::HttpExecutor single_model_executor{ [&properties_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/props");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        return hermit::public_api::HttpResponseData{ 200, properties_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetLlamaCppProperties(cfg, single_model_executor), properties_body);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"default_generation_settings":{},"total_slots":0})" };
    } };
    EXPECT_THROW(hermit::llm::GetLlamaCppProperties(cfg, invalid_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_koboldcpp_server_properties_without_password_auth)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "must-not-be-sent";
    cfg.http_headers = R"({"X-Proxy-Token":"properties-token"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::string properties_body{ R"({"n_ctx":8192,"chat_template":"template","vision":true,"audio":false})" };
    const hermit::public_api::HttpExecutor executor{ [&properties_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/props");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "properties-token");
        return hermit::public_api::HttpResponseData{ 200, properties_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetKcProperties(cfg, executor), properties_body);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "[]", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetKcProperties(cfg, invalid_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor invalid_json_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not-json", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetKcProperties(cfg, invalid_json_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_llama_cpp_native_completion_and_streams_sse)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-generation"})";
    cfg.llm.api_options = R"({"prompt":["first",[12,34]],"n_predict":8,"return_tokens":true})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/completion");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("prompt").size(), 2);
        EXPECT_EQ(request_json.at("n_predict"), 8);
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"content":"one","tokens":[1],"stop":true},{"content":"two"}])", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppCompletion(cfg, executor, {}, {}),
        R"([{"content":"one","tokens":[1],"stop":true},{"content":"two"}])");

    cfg.llm.api_path = "/completions";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/completions");
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"alias"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppCompletion(cfg, alias_executor, {}, {}), R"({"content":"alias"})");

    cfg.llm.api_options = R"({"prompt":"stream this","stream":true,"n_predict":3})";
    cfg.llm.api_path = "/completions";
    cfg.llama_cpp.conversation_id = "conversation-1";
    std::string streamed;
    const hermit::public_api::HttpStreamHandler handler{ [&streamed](std::string_view chunk)
    {
        streamed.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.target, "/completions");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_EQ(request.headers.at("X-Conversation-Id"), "conversation-1");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        EXPECT_TRUE(stream_handler("data: {\"content\":\"hello\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    EXPECT_TRUE(hermit::llm::CreateLlamaCppCompletion(cfg, executor, stream_executor, handler).empty());
    EXPECT_EQ(streamed, "data: {\"content\":\"hello\"}\n\n");
}

TEST(llm_backend_parameters, rejects_non_streaming_llama_cpp_completion_conversation_id)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"prompt":"one shot"})";
    cfg.llama_cpp.conversation_id = "conversation-1";
    const hermit::public_api::HttpExecutor unexpected_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "non-streaming completion with a conversation ID must be rejected before transport";
        return hermit::public_api::HttpResponseData{};
    } };

    EXPECT_THROW(hermit::llm::CreateLlamaCppCompletion(cfg, unexpected_executor, {}, {}), hermit::CommandLineException);
}

TEST(llm_backend_parameters, completes_llama_cpp_code_infill_and_streams_sse)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-generation"})";
    cfg.llm.api_options = R"({"model":"code-model","input_prefix":"int add(int a, int b) { return ",)"
        R"("input_suffix":"; }","input_extra":[{"filename":"math.h","text":"int clamp(int);"}],)"
        R"("prompt":"complete the expression","n_predict":24})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/infill");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "code-model");
        EXPECT_EQ(sent.at("input_prefix"), "int add(int a, int b) { return ");
        EXPECT_EQ(sent.at("input_suffix"), "; }");
        EXPECT_EQ(sent.at("input_extra").at(0).at("filename"), "math.h");
        EXPECT_EQ(sent.at("input_extra").at(0).at("text"), "int clamp(int);");
        EXPECT_EQ(sent.at("n_predict"), 24);
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"a + b","stop":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppInfill(cfg, executor, {}, {}), R"({"content":"a + b","stop":true})");

    cfg.llm.api_options = R"({"input_prefix":"let value = ","input_suffix":";","stream":true})";
    std::string streamed;
    const hermit::public_api::HttpStreamHandler handler{ [&streamed](std::string_view chunk)
    {
        streamed.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.target, "/infill");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        EXPECT_TRUE(stream_handler("data: {\"content\":\"42\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    EXPECT_TRUE(hermit::llm::CreateLlamaCppInfill(cfg, executor, stream_executor, handler).empty());
    EXPECT_EQ(streamed, "data: {\"content\":\"42\"}\n\n");

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid infill request must not reach the HTTP executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::string options : { "[]", R"({})", R"({"input_prefix":4,"input_suffix":"x"})",
        R"({"input_prefix":"x"})", R"({"input_prefix":"x","input_suffix":"y","input_extra":{}})",
        R"({"input_prefix":"x","input_suffix":"y","input_extra":[{"text":4}]})",
        R"({"input_prefix":"x","input_suffix":"y","stream":"yes"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLlamaCppInfill(cfg, unused_executor, {}, {}), hermit::CommandLineException) << options;
    }
}

TEST(llm_backend_parameters, applies_llama_cpp_chat_template_without_generation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-api"})";
    cfg.llm.api_options = R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/apply-template");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-api");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "test-model");
        EXPECT_EQ(sent.at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":"<|user|>hello<|assistant|>"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppApplyTemplate(cfg, executor), R"({"prompt":"<|user|>hello<|assistant|>"})");

    for (const std::string options : { "[]", R"({})", R"({"messages":{}})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLlamaCppApplyTemplate(cfg, executor), hermit::CommandLineException) << options;
    }

    cfg.llm.api_options = R"({"messages":[]})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":12})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppApplyTemplate(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_llama_cpp_native_completion_contract)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"prompt":{"prompt_string":"hello","multimodal_data":["aW1hZ2U="]}})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"content":4})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppCompletion(cfg, invalid_response_executor, {}, {}), hermit::CommandLineException);

    cfg.llm.api_options = R"({"prompt":5})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid prompt must not reach the HTTP executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppCompletion(cfg, unused_executor, {}, {}), hermit::CommandLineException);
}

TEST(llm_backend_parameters, manages_llama_cpp_resumable_stream_sessions)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-generation"})";
    cfg.llama_cpp.conversation_id = "session 1";
    cfg.llama_cpp.stream_offset = 17;
    cfg.llm.api_options = R"({"prompt":"hello","stream":true})";
    const hermit::public_api::HttpStreamExecutor completion_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.headers.at("X-Conversation-Id"), "session 1");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_EQ(request.target, "/completion");
        EXPECT_TRUE(handler("data: hello\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    EXPECT_TRUE(hermit::llm::CreateLlamaCppCompletion(cfg, {}, completion_executor, handler).empty());

    const hermit::public_api::HttpStreamExecutor resume_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/stream?conv_id=session+1&from=17");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_TRUE(stream_handler("data: resumed\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    EXPECT_EQ(hermit::llm::ResumeLlamaCppStream(cfg, resume_executor, handler).status_code, 200);

    cfg.llm.api_options = R"({"conversation_ids":["session 1"]})";
    cfg.llama_cpp.conversation_id.clear();
    const hermit::public_api::HttpExecutor lookup_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/streams/lookup");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_EQ(request.body, R"({"conversation_ids":["session 1"]})");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"conversation_id":"session 1","is_done":true,"total_bytes":20,"started_at":1,"completed_at":2}])" };
    } };
    EXPECT_FALSE(hermit::llm::LookupLlamaCppStreams(cfg, lookup_executor).empty());

    cfg.llm.api_options.clear();
    cfg.llama_cpp.conversation_id = "session 1";
    const hermit::public_api::HttpExecutor cancel_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/v1/stream?conv_id=session+1");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        return hermit::public_api::HttpResponseData{ 204, "" };
    } };
    EXPECT_NO_THROW(hermit::llm::CancelLlamaCppStream(cfg, cancel_executor));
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
        const hermit::public_api::HttpExecutor pause_executor{ [mode](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/pause?mode=" + mode);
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
TEST(llm_backend_parameters, sends_generic_backend_api_request_with_method_body_auth_and_headers)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "backend-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "test-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/responses";
    cfg.llm.api_options = R"({"model":"test-model","input":"hello"})";
    cfg.llm.api_content_type = "application/json";
    cfg.http_headers = R"({"X-Trace":"trace-1"})";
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

TEST(llm_backend_parameters, forwards_style_bert_vits2_openapi_and_extension_routes_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "style-bert-vits2";
    cfg.backend_connection.host = "speech-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/openapi.json";
    const std::string schema{ R"({"openapi":"3.0.0","paths":{"/voice":{"get":{}},"/custom":{"post":{}}}})" };
    const hermit::public_api::HttpExecutor executor{ [&schema](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "speech-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/openapi.json");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, schema, "application/json" };
    } };

    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(response.body, schema);

    const std::vector<std::pair<std::string, std::string>> docs_routes{
        { "/docs", "<!doctype html><title>Swagger UI</title>" },
        { "/redoc", "<!doctype html><title>ReDoc</title>" }
    };
    for (const auto& [path, html] : docs_routes)
    {
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor docs_executor{ [&path, &html](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, path);
            EXPECT_TRUE(request.body.empty());
            return hermit::public_api::HttpResponseData{ 200, html, "text/html; charset=utf-8" };
        } };
        const hermit::public_api::HttpResponseData docs_response{ hermit::llm::MakeApiRequest(cfg, docs_executor) };
        EXPECT_EQ(docs_response.body, html) << path;
        EXPECT_EQ(docs_response.content_type, "text/html; charset=utf-8") << path;
        EXPECT_FALSE(docs_response.is_binary) << path;
    }
}

TEST(llm_backend_parameters, forwards_style_bert_vits2_editor_api_routes_generically)
{
    struct EditorOperation
    {
        std::string method;
        std::string path;
        std::string json_body;
    };
    const std::vector<EditorOperation> operations{
        { "GET", "/api/version", "" },
        { "POST", "/api/g2p", R"({"text":"こんにちは"})" },
        { "POST", "/api/normalize", R"({"text":"こんにちは"})" },
        { "GET", "/api/models_info", "" },
        { "POST", "/api/synthesis", R"({"model":"voice","modelFile":"G_1000.safetensors","text":"こんにちは","moraToneList":[{"mora":"コ","tone":0}]})" },
        { "POST", "/api/multi_synthesis", R"({"lines":[{"model":"voice","modelFile":"G_1000.safetensors","text":"こんにちは","moraToneList":[{"mora":"コ","tone":1}]}]})" },
        { "GET", "/api/user_dict", "" },
        { "POST", "/api/user_dict_word", R"({"surface":"Hermit","pronunciation":"ヘルミット","accent_type":0,"priority":5})" },
        { "PUT", "/api/user_dict_word/550e8400-e29b-41d4-a716-446655440000", R"({"surface":"Hermit","pronunciation":"ヘルミット","accent_type":0,"priority":5})" },
        { "DELETE", "/api/user_dict_word/550e8400-e29b-41d4-a716-446655440000", "" }
    };
    hermit::Config cfg{};
    cfg.llm.backend_name = "style-bert-vits2";
    cfg.backend_connection.host = "editor-host";
    cfg.backend_connection.port = "8000";
    const hermit::public_api::HttpExecutor executor{ [&operations](const hermit::public_api::HttpRequestData& request)
    {
        const auto operation = std::find_if(operations.begin(), operations.end(), [&request](const EditorOperation& candidate)
        {
            const bool method_matches{ candidate.method == "GET" ? request.method == hermit::public_api::HttpMethod::kGet
                : candidate.method == "POST" ? request.method == hermit::public_api::HttpMethod::kPost
                : candidate.method == "PUT" ? request.method == hermit::public_api::HttpMethod::kPut
                : request.method == hermit::public_api::HttpMethod::kDelete };
            return candidate.path == request.target && method_matches;
        });
        if (operation == operations.end())
        {
            ADD_FAILURE() << "Unexpected Style-Bert-VITS2 editor route: " << request.target;
            return hermit::public_api::HttpResponseData{ 500, "unexpected route" };
        }
        EXPECT_EQ(request.host, "editor-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.method, operation->method == "GET" ? hermit::public_api::HttpMethod::kGet
            : operation->method == "POST" ? hermit::public_api::HttpMethod::kPost
            : operation->method == "PUT" ? hermit::public_api::HttpMethod::kPut
            : hermit::public_api::HttpMethod::kDelete);
        const std::string expected_body{ operation->json_body.empty() ? ""
            : nlohmann::json::parse(operation->json_body).dump() };
        EXPECT_EQ(request.body, expected_body);
        if (expected_body.empty()) EXPECT_TRUE(request.content_type.empty());
        else EXPECT_EQ(request.content_type, "application/json");
int status_code{ 200 };
        std::string response_body;
        std::string response_content_type{ "application/json" };
        if (operation->path == "/api/version" || operation->path == "/api/normalize")
            response_body = R"("ok")";
        else if (operation->path == "/api/g2p" || operation->path == "/api/models_info")
            response_body = "[]";
        else if (operation->path == "/api/user_dict")
            response_body = "{}";
        else if (operation->path == "/api/synthesis" || operation->path == "/api/multi_synthesis")
        {
            response_body = std::string{ "RIFF\0\0\0\0WAVE", 12 };
            response_content_type = "audio/wav";
        }
        else if (operation->path == "/api/user_dict_word")
        {
            status_code = 201;
            response_body = R"({"uuid":"550e8400-e29b-41d4-a716-446655440000"})";
        }
        else
            response_body = R"({"uuid":"550e8400-e29b-41d4-a716-446655440000"})";
        return hermit::public_api::HttpResponseData{ status_code, std::move(response_body), response_content_type };
    } };

    for (const EditorOperation& operation : operations)
    {
        cfg.llm.api_method = operation.method;
        cfg.llm.api_path = operation.path;
        cfg.llm.api_options = operation.json_body;
        cfg.llm.api_content_type = operation.json_body.empty() ? "" : "application/json";
        const auto response{ hermit::llm::MakeApiRequest(cfg, executor) };
        const int expected_status{ operation.path == "/api/user_dict_word" ? 201 : 200 };
        EXPECT_EQ(response.status_code, expected_status) << operation.path;
    }
}

TEST(llm_backend_parameters, validates_style_bert_vits2_editor_json_request_schemas)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "style-bert-vits2";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        ADD_FAILURE() << "Invalid Style-Bert-VITS2 Editor request reached executor: " << request.target;
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const std::vector<std::tuple<std::string, std::string, std::string>> invalid_requests{
        { "POST", "/api/g2p", R"({"text":3})" },
        { "POST", "/api/normalize", R"({})" },
        { "POST", "/api/synthesis", R"({"model":"voice","modelFile":"model","text":"hello","moraToneList":[{"mora":"x","tone":"0"}]})" },
        { "POST", "/api/synthesis", R"({"model":"voice","modelFile":"model","text":"hello","moraToneList":[{"mora":"x","tone":2}]})" },
        { "POST", "/api/synthesis", R"({"model":"voice","modelFile":"model","text":"hello","moraToneList":[],"speed":"fast"})" },
        { "POST", "/api/synthesis", R"({"model":"voice","modelFile":"model","text":"hello","moraToneList":[],"speed":0})" },
        { "POST", "/api/multi_synthesis", R"({"lines":[{"model":"voice","modelFile":"model","text":"hello","moraToneList":[],"silenceAfter":-0.1},{"model":"voice","modelFile":"model","text":"world","moraToneList":[]}]})" },
        { "POST", "/api/multi_synthesis", R"({"lines":[{"model":"voice","modelFile":"model","text":"hello","moraToneList":[],"speed":0}]})" },
        { "POST", "/api/synthesis", R"({"model":"voice","modelFile":"model","text":"hello","moraToneList":[],"language":"FR"})" },
        { "POST", "/api/multi_synthesis", R"({"lines":[{}]})" },
        { "POST", "/api/multi_synthesis", R"({"lines":[]})" },
        { "POST", "/api/user_dict_word", R"({"surface":"word","pronunciation":"ワード"})" },
        { "POST", "/api/user_dict_word", R"({"surface":"word","pronunciation":"ワード","accent_type":0,"priority":11})" },
        { "POST", "/api/user_dict_word", R"({"surface":"word","pronunciation":"ワード","accent_type":-1,"priority":5})" },
        { "PUT", "/api/user_dict_word/id", R"({"surface":"word","pronunciation":"ワード","accent_type":0})" },
        { "DELETE", "/api/user_dict_word/not-a-uuid", "" }
    };
    for (const auto& [method, path, body] : invalid_requests)
    {
        cfg.llm.api_method = method;
        cfg.llm.api_path = path;
        cfg.llm.api_options = body;
        EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, executor), std::invalid_argument) << path;
    }

    const hermit::public_api::HttpExecutor valid_synthesis_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, std::string{ "RIFF\0\0\0\0WAVE", 12 }, "audio/wav" };
    } };
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/synthesis";
    cfg.llm.api_options = R"({"model":"voice","modelFile":"model","text":"hello","moraToneList":[],"silenceAfter":-0.1})";
    EXPECT_NO_THROW(hermit::llm::MakeApiRequest(cfg, valid_synthesis_executor));
    cfg.llm.api_path = "/api/multi_synthesis";
    cfg.llm.api_options = R"({"lines":[{"model":"voice","modelFile":"model","text":"hello","moraToneList":[]},{"model":"voice","modelFile":"model","text":"world","moraToneList":[],"silenceAfter":-0.1}]})";
    EXPECT_NO_THROW(hermit::llm::MakeApiRequest(cfg, valid_synthesis_executor));

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/models_info";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, executor), std::invalid_argument);

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/user_dict_word";
    const hermit::public_api::HttpExecutor valid_dictionary_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        return hermit::public_api::HttpResponseData{ 201, R"({"uuid":"550e8400-e29b-41d4-a716-446655440000"})", "application/json" };
    } };
    for (const int priority : { 0, 10 })
    {
        cfg.llm.api_options = nlohmann::json{ { "surface", "word" }, { "pronunciation", "ワード" },
            { "accent_type", 0 }, { "priority", priority } }.dump();
        EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, valid_dictionary_executor).status_code, 201);
    }
}

TEST(llm_backend_parameters, validates_style_bert_vits2_editor_read_response_schemas)
{
    const std::vector<std::tuple<std::string, std::string, std::string, std::string>> response_cases{
        { "/api/version", "GET", R"("2.7.0")", R"({"version":"2.7.0"})" },
        { "/api/g2p", "POST", R"([{"mora":"コ","tone":0,"future":true}])", R"([{"mora":[],"tone":"0"}])" },
        { "/api/normalize", "POST", R"("こんにちは")", R"({"text":"こんにちは"})" },
        { "/api/models_info", "GET", R"([{"name":"voice","files":["G_1000.safetensors"],"styles":["Neutral"],"speakers":["speaker"],"future":1}])",
            R"([{"name":"voice","files":[],"styles":["Neutral"]}])" }
    };
    hermit::Config cfg{};
    cfg.llm.backend_name = "style-bert-vits2";

    for (const auto& [path, method, valid_body, invalid_body] : response_cases)
    {
        cfg.llm.api_path = path;
        cfg.llm.api_method = method;
        cfg.llm.api_options = method == "POST" ? R"({"text":"hello"})" : "";
        std::string response_body{ valid_body };
        const hermit::public_api::HttpExecutor valid_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, valid_executor).body, valid_body) << path;

        response_body = invalid_body;
        EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, valid_executor), std::invalid_argument) << path;
    }
}

TEST(llm_backend_parameters, validates_style_bert_vits2_editor_synthesis_and_user_dictionary_responses)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "style-bert-vits2";
    cfg.llm.api_method = "POST";
    const std::string wav_body{ "RIFF\0\0\0\0WAVE", 12 };
    const hermit::public_api::HttpExecutor wav_executor{ [&wav_body](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, wav_body, "audio/wav; charset=binary" };
    } };
    for (const std::string_view path : { "/api/synthesis", "/api/multi_synthesis" })
    {
        cfg.llm.api_path = path;
        cfg.llm.api_options = path == "/api/synthesis"
            ? R"({"model":"voice","modelFile":"model","text":"hello","moraToneList":[]})"
            : R"({"lines":[{"model":"voice","modelFile":"model","text":"hello","moraToneList":[]}]})";
        EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, wav_executor).body, wav_body) << path;
    }

    cfg.llm.api_path = "/api/synthesis";
    cfg.llm.api_options = R"({"model":"voice","modelFile":"model","text":"hello","moraToneList":[]})";
    const hermit::public_api::HttpExecutor invalid_wav_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not-wav", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, invalid_wav_executor), std::invalid_argument);

    cfg.llm.api_path = "/api/user_dict_word";
    cfg.llm.api_options = R"({"surface":"word","pronunciation":"ワード","accent_type":0})";
    const hermit::public_api::HttpExecutor create_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 201, R"({"uuid":"550e8400-e29b-41d4-a716-446655440000"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, create_executor).status_code, 201);
    const hermit::public_api::HttpExecutor invalid_create_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 201, R"({"uuid":"not-a-uuid"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, invalid_create_executor), std::invalid_argument);

    cfg.llm.api_method = "PUT";
    cfg.llm.api_options = R"({"surface":"word","pronunciation":"ワード","accent_type":0})";
    cfg.llm.api_path = "/api/user_dict_word/550e8400-e29b-41d4-a716-446655440000";
    const hermit::public_api::HttpExecutor update_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"uuid":"550e8400-e29b-41d4-a716-446655440000"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, update_executor).status_code, 200);
    const hermit::public_api::HttpExecutor mismatched_uuid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"uuid":"550e8400-e29b-41d4-a716-446655440001"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, mismatched_uuid_executor), std::invalid_argument);

    cfg.llm.api_method = "DELETE";
    cfg.llm.api_options.clear();
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, update_executor).status_code, 200);
}

TEST(llm_backend_parameters, validates_style_bert_vits2_editor_user_dictionary_read_schema)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "style-bert-vits2";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/api/user_dict";
    const std::string valid_body{ R"({"550e8400-e29b-41d4-a716-446655440000":{"surface":"テスト","priority":5,"context_id":1348,"part_of_speech":"名詞","part_of_speech_detail_1":"固有名詞","part_of_speech_detail_2":"一般","part_of_speech_detail_3":"*","inflectional_type":"*","inflectional_form":"*","stem":"*","yomi":"テスト","pronunciation":"テスト","accent_type":0,"mora_count":3,"accent_associative_rule":"*","future_field":true}})" };
    const hermit::public_api::HttpExecutor valid_executor{ [&valid_body](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, valid_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, valid_executor).body, valid_body);

    for (const std::string response_body : { "[]", R"({"not-a-uuid":{}})",
        R"({"550e8400-e29b-41d4-a716-446655440000":{"surface":3}})",
        R"({"550e8400-e29b-41d4-a716-446655440000":{"surface":"word","priority":11,"context_id":1348,"part_of_speech":"名詞","part_of_speech_detail_1":"固有名詞","part_of_speech_detail_2":"一般","part_of_speech_detail_3":"*","inflectional_type":"*","inflectional_form":"*","stem":"*","yomi":"ワード","pronunciation":"ワード","accent_type":0,"mora_count":2,"accent_associative_rule":"*"}})",
        R"({"550e8400-e29b-41d4-a716-446655440000":{"surface":"word","priority":5,"context_id":1348,"part_of_speech":"名詞","part_of_speech_detail_1":"固有名詞","part_of_speech_detail_2":"一般","part_of_speech_detail_3":"*","inflectional_type":"*","inflectional_form":"*","stem":"*","yomi":"ワード","pronunciation":"ワード","accent_type":3,"mora_count":2,"accent_associative_rule":"*"}})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, invalid_executor), std::invalid_argument);
    }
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

TEST(llm_backend_parameters, forwards_llama_cpp_props_noop_with_empty_post)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.backend_connection.api_key = "server-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/props";

    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/props");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(response.body, R"({"success":true})");
}

TEST(llm_backend_parameters, forwards_llama_cpp_mcp_cors_proxy_requests_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.backend_connection.api_key = "server-token";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp";
    cfg.http_headers = R"({"X-Llama-Server-Proxy-Header-Authorization":"Bearer remote-token"})";
    const hermit::public_api::HttpExecutor get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        EXPECT_EQ(request.headers.at("X-Llama-Server-Proxy-Header-Authorization"), "Bearer remote-token");
        return hermit::public_api::HttpResponseData{ 200, R"({"jsonrpc":"2.0","result":{}})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, get_executor).body, R"({"jsonrpc":"2.0","result":{}})");

    cfg.llm.api_method = "POST";
    cfg.llm.api_options = R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})";
    cfg.llm.api_content_type = "application/json";
    const hermit::public_api::HttpExecutor post_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("method"), "tools/list");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Llama-Server-Proxy-Header-Authorization"), "Bearer remote-token");
        return hermit::public_api::HttpResponseData{ 200, R"({"jsonrpc":"2.0","id":1,"result":{}})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, post_executor).status_code, 200);
}

TEST(llm_backend_parameters, forwards_llama_cpp_background_tool_task_routes_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.backend_connection.api_key = "server-token";
    struct ToolTaskRequest
    {
        hermit::public_api::HttpMethod method;
        std::string path;
        std::string body;
        std::string response;
    };
    const std::vector<ToolTaskRequest> requests{
        { hermit::public_api::HttpMethod::kPost, "/tools/tasks", R"({"conv_id":"chat-1","from_exec_id":3})", "{}" },
        { hermit::public_api::HttpMethod::kGet, "/tools/tasks/output?conv_id=chat-1&id=3&from=0", "",
            R"({"id":3,"output":"hello","next":5,"skipped":false})" },
        { hermit::public_api::HttpMethod::kDelete, "/tools/tasks?conv_id=chat-1&id=3", "", "{}" }
    };
    for (const ToolTaskRequest& route : requests)
    {
        cfg.llm.api_method = route.method == hermit::public_api::HttpMethod::kPost ? "POST"
            : route.method == hermit::public_api::HttpMethod::kDelete ? "DELETE" : "GET";
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.body;
        cfg.llm.api_content_type = route.body.empty() ? "" : "application/json";
        const hermit::public_api::HttpExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, route.method);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(request.body, route.body);
            EXPECT_EQ(request.content_type, route.body.empty() ? "" : "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-token");
            return hermit::public_api::HttpResponseData{ 200, route.response, "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.body, route.response) << route.path;
    }

    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/tools/tasks/events?conv_ids=chat-1,chat-2";
    cfg.llm.api_options.clear();
    cfg.llm.api_content_type.clear();
    std::string streamed_events;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&streamed_events](
        const hermit::public_api::HttpRequestData& request, const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/tools/tasks/events?conv_ids=chat-1,chat-2");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        EXPECT_TRUE(handler("event: task_output\ndata: {\"id\":3,\"offset\":0,\"output\":\"hello\\n\"}\n\n"));
        EXPECT_TRUE(handler("event: task_exited\ndata: {\"id\":3,\"exit_code\":0}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&streamed_events](std::string_view chunk)
    {
        streamed_events.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamResponseData stream_response{ hermit::llm::StreamApiRequest(cfg, stream_executor, writer) };
    EXPECT_EQ(stream_response.status_code, 200);
    EXPECT_EQ(stream_response.content_type, "text/event-stream");
    EXPECT_NE(streamed_events.find("event: task_output"), std::string::npos);
    EXPECT_NE(streamed_events.find("event: task_exited"), std::string::npos);
}

TEST(llm_backend_parameters, forwards_llama_cpp_internal_server_tool_routes_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.backend_connection.api_key = "server-token";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/tools";
    const hermit::public_api::HttpExecutor list_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/tools");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"tool":"sh_echo","display_name":"Echo","type":"mcp","permissions":{},"definition":{"type":"function"}}])",
            "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, list_executor).body,
        R"([{"tool":"sh_echo","display_name":"Echo","type":"mcp","permissions":{},"definition":{"type":"function"}}])");

    cfg.llm.api_method = "POST";
    cfg.llm.api_options = R"({"tool":"sh_echo","params":{"text":"hello"}})";
    cfg.llm.api_content_type = "application/json";
    const hermit::public_api::HttpExecutor invoke_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tools");
        EXPECT_EQ(nlohmann::json::parse(request.body),
            (nlohmann::json{ { "tool", "sh_echo" }, { "params", { { "text", "hello" } } } }));
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        return hermit::public_api::HttpResponseData{ 200, R"({"plain_text_response":"hello"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, invoke_executor).body, R"({"plain_text_response":"hello"})");

    cfg.llm.api_options = R"({"tool":"sh_echo","params":{"text":"hello"},"stream":true})";
    std::string streamed_result;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&streamed_result](
        const hermit::public_api::HttpRequestData& request, const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tools");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("stream"), true);
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        EXPECT_TRUE(handler("data: {\"chunk\":\"hello\\n\"}\n\n"));
        EXPECT_TRUE(handler("data: {\"done\":true}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&streamed_result](std::string_view chunk)
    {
        streamed_result.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamResponseData stream_response{ hermit::llm::StreamApiRequest(cfg, stream_executor, writer) };
    EXPECT_EQ(stream_response.status_code, 200);
    EXPECT_EQ(stream_response.content_type, "text/event-stream");
    EXPECT_NE(streamed_result.find("hello"), std::string::npos);
    EXPECT_NE(streamed_result.find("\"done\":true"), std::string::npos);

    cfg.llm.api_options = R"({"tool":"exec_shell_command","params":{"command":"false"},"stream":true})";
    const hermit::public_api::HttpStreamExecutor error_stream_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_TRUE(handler("data: {\"done\":true,\"error\":\"exit status 1\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_NO_THROW(hermit::llm::StreamApiRequest(cfg, error_stream_executor, writer));

}

TEST(llm_backend_parameters, forwards_textgen_api_options_preflight_route)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.api_key = "test-token";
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
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "test-token";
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
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "test-token";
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
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "test-token";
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
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "test-token";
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
        std::pair{ std::string{ "text/event-stream" }, valid_chunk + "data: [DONE]\n\ndata: [DONE]\n\n" },
        std::pair{ std::string{ "application/json" }, valid_chunk + "data: [DONE]\n\n" },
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

TEST(llm_backend_parameters, validates_textgen_image_generation_request_and_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "test-token";
    cfg.http_headers = R"({"X-Proxy-Token":"image-generation"})";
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
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "image-generation");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(request.content_type, "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body);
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

TEST(llm_backend_parameters, generates_koboldcpp_png_and_validates_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_options = R"({"model":"kcpp","prompt":"blue square","n":4,"size":"512x512","response_format":"b64_json"})";
    cfg.http_headers = R"({"x-proxy-token":"secret"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/generations");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.size(), 1U);
        EXPECT_TRUE(request.headers.contains("x-proxy-token"));
        if (request.headers.contains("x-proxy-token")) EXPECT_EQ(request.headers.at("x-proxy-token"), "secret");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), "blue square");
        EXPECT_EQ(body.at("n"), 4);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1730000000,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData image{ hermit::llm::CreateKcImageGeneration(cfg, executor) };
    EXPECT_EQ(image.content_type, "image/png");
    EXPECT_TRUE(image.is_binary);
    const std::string expected_png{ "\x89PNG\r\n\x1a\n", 8 };
    EXPECT_EQ(image.body, expected_png);

    cfg.llm.api_path = "/images/generations";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/images/generations");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1730000000,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateKcImageGeneration(cfg, alias_executor));

    cfg.llm.api_path = "/sdapi/v1/txt2img";
    cfg.llm.api_options = R"({"prompt":"blue square","width":512,"steps":20,"custom_extension":true})";
    const hermit::public_api::HttpExecutor a1111_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/sdapi/v1/txt2img");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("x-proxy-token"), "secret");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), "blue square");
        EXPECT_EQ(body.at("custom_extension"), true);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":["iVBORw0KGgo="],"parameters":{},"info":"{}","animated":false,"extra_data":"","final_frame":""})",
            "application/json" };
    } };
    const hermit::public_api::HttpResponseData a1111_image{ hermit::llm::CreateKcImageGeneration(cfg, a1111_executor) };
    EXPECT_EQ(a1111_image.content_type, "image/png");
    EXPECT_TRUE(a1111_image.is_binary);

    const hermit::public_api::HttpExecutor animated_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":["iVBORw0KGgo="],"parameters":{},"info":"{}","animated":true,"extra_data":"video","final_frame":"iVBORw0KGgo="})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateKcImageGeneration(cfg, animated_executor), hermit::CommandLineException);

    cfg.llm.api_path.clear();
    for (const std::string& options : { "{}", R"({"prompt":""})", R"({"prompt":"ok","response_format":"url"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateKcImageGeneration(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"prompt":"blue square"})";
    for (const std::string& response_body : { R"({"data":[]})", R"({"created":0,"data":[{}]})",
        R"({"created":0,"data":[{"b64_json":"aW1hZ2U="}]})",
        R"({"created":0,"data":[{"b64_json":"aW1hZ2U="},{"b64_json":"aW1hZ2U="}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateKcImageGeneration(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, generates_vllm_omni_images_and_validates_json_and_file_responses)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"image-token"})";
    cfg.llm.model = "Qwen/Qwen-Image";
    cfg.llm.api_options = R"({"prompt":"blue square","n":2,"size":"512x512","negative_prompt":"text","num_inference_steps":12,"guidance_scale":4.5,"true_cfg_scale":2,"seed":42})";
    const std::string png{ "\x89PNG\r\n\x1a\n", 8 };
    const hermit::public_api::HttpExecutor json_executor{ [&png](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/generations");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "image-token");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "Qwen/Qwen-Image");
        EXPECT_EQ(body.at("n"), 2);
        EXPECT_EQ(body.at("seed"), 42);
        EXPECT_EQ(body.at("negative_prompt"), "text");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1701234567,"data":[{"b64_json":"iVBORw0KGgo="},{"b64_json":"iVBORw0KGgo="}]})",
            "application/json" };
    } };
    const std::vector<hermit::public_api::HttpResponseData> images{ hermit::llm::CreateVllmOmniImageGeneration(cfg, json_executor) };
    ASSERT_EQ(images.size(), 2U);
    for (const auto& image : images)
    {
        EXPECT_EQ(image.body, png);
        EXPECT_EQ(image.content_type, "image/png");
        EXPECT_TRUE(image.is_binary);
    }

    cfg.llm.api_options = R"({"prompt":"blue square","response_format":"file"})";
    const hermit::public_api::HttpExecutor file_executor{ [&png](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("response_format"), "file");
        return hermit::public_api::HttpResponseData{ 200, png, "IMAGE/PNG; charset=binary", true };
    } };
    const auto file_image{ hermit::llm::CreateVllmOmniImageGeneration(cfg, file_executor) };
    ASSERT_EQ(file_image.size(), 1U);
    EXPECT_EQ(file_image.front().body, png);

    cfg.llm.api_options = R"({"prompt":"blue square","n":2,"response_format":"file"})";
    const std::string zip{ "PK\x03\x04", 4 };
    const hermit::public_api::HttpExecutor zip_executor{ [&zip](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, zip, "application/zip", true };
    } };
    const auto zip_image{ hermit::llm::CreateVllmOmniImageGeneration(cfg, zip_executor) };
    ASSERT_EQ(zip_image.size(), 1U);
    EXPECT_EQ(zip_image.front().body, zip);

    const std::string jpeg{ "\xff\xd8\xff\xe0", 4 };
    const std::string webp{ "RIFFxxxxWEBP", 12 };
    for (const auto& [format, bytes, media_type, base64] : {
        std::tuple<std::string_view, std::string_view, std::string_view, std::string_view>{
            "jpeg", jpeg, "image/jpeg", "/9j/4A==" },
        { "webp", webp, "image/webp", "UklGRnh4eHhXRUJQ" } })
    {
        cfg.llm.api_options = "{\"prompt\":\"image\",\"output_format\":\"" + std::string{ format }
            + "\",\"output_compression\":80}";
        const hermit::public_api::HttpExecutor formatted_executor{ [&, base64](const hermit::public_api::HttpRequestData& request)
        {
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at("output_format"), format);
            EXPECT_EQ(body.at("output_compression"), 80);
            const std::string response_body{ "{\"created\":1,\"data\":[{\"b64_json\":\"" + std::string{ base64 } + "\"}]}" };
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        const auto formatted_images{ hermit::llm::CreateVllmOmniImageGeneration(cfg, formatted_executor) };
        ASSERT_EQ(formatted_images.size(), 1U);
        EXPECT_EQ(formatted_images.front().body, bytes);
        EXPECT_EQ(formatted_images.front().content_type, media_type);

        cfg.llm.api_options = "{\"prompt\":\"image\",\"output_format\":\"" + std::string{ format }
            + "\",\"response_format\":\"file\"}";
        const hermit::public_api::HttpExecutor file_format_executor{ [&, bytes, media_type](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, std::string{ bytes }, std::string{ media_type }, true };
        } };
        const auto formatted_file{ hermit::llm::CreateVllmOmniImageGeneration(cfg, file_format_executor) };
        ASSERT_EQ(formatted_file.size(), 1U);
        EXPECT_EQ(formatted_file.front().content_type, media_type);
    }

    for (const std::string& request_body : { "{}", R"({"prompt":3})", R"({"prompt":"image","n":0})",
        R"({"prompt":"image","n":11})", R"({"prompt":"image","n":1.5})",
        R"({"prompt":"image","response_format":"url"})", R"({"prompt":"image","seed":"42"})",
        R"({"prompt":"image","guidance_scale":"high"})", R"({"prompt":"image","output_format":"gif"})",
        R"({"prompt":"image","output_compression":101})", R"({"prompt":"image","output_compression":1.5})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, json_executor), hermit::CommandLineException) << request_body;
    }
    cfg.llm.api_options = R"({"prompt":"image"})";
    for (const auto& invalid_response : {
        hermit::public_api::HttpResponseData{ 200, R"({"created":1,"data":[]})", "application/json" },
        hermit::public_api::HttpResponseData{ 200, R"({"created":1,"data":[{"b64_json":"aW1hZ2U="}]})", "application/json" },
        hermit::public_api::HttpResponseData{ 200, png, "application/json", true } })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return invalid_response;
        } };
        EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, invalid_executor), hermit::CommandLineException);
    }
    const hermit::public_api::HttpExecutor invalid_file_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not an image", "image/png", true };
    } };
    cfg.llm.api_options = R"({"prompt":"image","response_format":"file"})";
    EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, invalid_file_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, segments_vllm_omni_images_with_png_and_rle_contracts)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"segmentation-token"})";
    cfg.llm.model = "facebook/sam3";
    cfg.llm.image_file = "input.png";
    cfg.llm.api_options = R"({"prompt":"yellow taxi","score_threshold":0.6,"mask_format":"png"})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename(), "input.png");
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "input-image" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/segmentations");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "segmentation-token");
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompt\"\r\n\r\nyellow taxi"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\nfacebook/sam3"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1793201902,"model":"facebook/sam3","width":1280,"height":720,"mask_format":"png","data":[{"score":0.93,"box":[118.2,335,412.7,561.9],"mask":"iVBORw0KGgo="}]})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::SegmentVllmOmniImage(cfg, executor, reader));
    EXPECT_EQ(response.at("width"), 1280);
    ASSERT_EQ(response.at("data").size(), 1U);
    EXPECT_EQ(response.at("data").front().at("score"), 0.93);

    cfg.llm.api_options = R"({"boxes":[[1,2,9,10]],"box_labels":[0],"mask_format":"rle"})";
    const hermit::public_api::HttpExecutor rle_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"boxes\"\r\n\r\n[[1,2,9,10]]"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"width":10,"height":8,"mask_format":"rle","data":[{"score":0.5,"box":[1,2,9,7],"mask":{"size":[8,10],"counts":[4,76]}}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::SegmentVllmOmniImage(cfg, rle_executor, reader));

    for (const std::string& options : { R"({})", R"({"prompt":"","boxes":[]})",
        R"({"prompt":"taxi","score_threshold":1.1})", R"({"boxes":[[1,2,3]],"box_labels":[1]})",
        R"({"boxes":[[1,2,3,4]],"box_labels":[2]})", R"({"prompt":"taxi","mask_format":"gif"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::SegmentVllmOmniImage(cfg, executor, reader), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"prompt":"taxi"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"width":10,"height":8,"mask_format":"png","data":[{"score":0.5,"box":[1,2,3,4],"mask":"aW1hZ2U="}]})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SegmentVllmOmniImage(cfg, invalid_response, reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::SegmentVllmOmniImage(cfg, {}, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, edits_vllm_omni_images_with_multipart_and_sse_contracts)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"proxy-token"})";
    cfg.llm.image_file = "input.png";
    cfg.llm.image_mask_file = "mask.png";
    cfg.llm.api_options = R"({"prompt":"make it blue","output_format":"png","stream":true})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        return path.filename() == "input.png" ? "input-image" : "mask-data";
    } };
    std::string streamed_text;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "stream=true must use the streaming executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const std::string png_base64{ "iVBORw0KGgo=" };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/edits");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "proxy-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"mask_image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompt\"\r\n\r\nmake it blue"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"stream\"\r\n\r\ntrue"));
        const std::string events{ "data: {\"object\":\"image.edit.chunk\",\"type\":\"ar_delta\",\"delta\":\"edited text\"}\n\n"
            "data: {\"object\":\"image.edit.chunk\",\"type\":\"image\",\"data\":[{\"b64_json\":\"" + png_base64
            + "\"}]}\n\n"
            "data: [DONE]\n\n" };
        EXPECT_FALSE(handler(events));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler text_handler{ [&streamed_text](std::string_view chunk)
    {
        streamed_text.append(chunk);
        return true;
    } };
    const std::vector<hermit::public_api::HttpResponseData> images{
        hermit::llm::EditVllmOmniImage(cfg, executor, stream_executor, reader, text_handler) };
    ASSERT_EQ(images.size(), 1U);
    EXPECT_EQ(images.front().content_type, "image/png");
    const std::string png_signature{ "\x89PNG\r\n\x1a\n", 8 };
    EXPECT_EQ(images.front().body, png_signature);
    EXPECT_EQ(streamed_text, "edited text");

    cfg.llm.image_mask_file.clear();
    cfg.llm.api_options = R"({"prompt":"make it blue","n":1})";
    const hermit::public_api::HttpExecutor json_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/images/edits");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "proxy-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    const std::vector<hermit::public_api::HttpResponseData> json_images{
        hermit::llm::EditVllmOmniImage(cfg, json_executor, stream_executor, reader, {}) };
    ASSERT_EQ(json_images.size(), 1U);
    EXPECT_EQ(json_images.front().body, png_signature);

    cfg.llm.api_options = R"({"prompt":"edit","n":0})";
    EXPECT_THROW(hermit::llm::EditVllmOmniImage(cfg, json_executor, stream_executor, reader, text_handler),
        hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::EditVllmOmniImage(cfg, {}, stream_executor, reader, text_handler), std::invalid_argument);
}

TEST(llm_backend_parameters, manages_vllm_omni_video_jobs_and_content)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-token"})";
    cfg.llm.model = "Wan-AI/video-model";
    cfg.llm.api_options = R"({"prompt":"cinematic lake","num_frames":80,"extra_params":{"seed":42}})";
    cfg.vllm_omni_video.upload_files = { "input_reference=still.png", "guide_files=guide.mp4" };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        return path.filename() == "still.png" ? "still-image" : "guide-video";
    } };
    const hermit::public_api::HttpExecutor create_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/videos");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompt\"\r\n\r\ncinematic lake"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\nWan-AI/video-model"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"extra_params\"\r\n\r\n{\"seed\":42}"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"input_reference\"; filename=\"still.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"guide_files\"; filename=\"guide.mp4\""));
        return hermit::public_api::HttpResponseData{ 202,
            R"({"id":"video-123","object":"video","status":"queued","created_at":1793201902})", "application/json" };
    } };
    const nlohmann::json created = nlohmann::json::parse(hermit::llm::CreateVllmOmniVideo(cfg, create_executor, reader));
    EXPECT_EQ(created.at("id"), "video-123");
    EXPECT_EQ(created.at("status"), "queued");

    const hermit::public_api::HttpExecutor sync_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/videos/sync");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        std::string bytes(12U, 'x');
        bytes.replace(4U, 4U, "ftyp");
        return hermit::public_api::HttpResponseData{ 200, std::move(bytes), "video/mp4", true };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateSyncVllmOmniVideo(cfg, sync_executor, reader));

    const hermit::public_api::HttpExecutor list_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/videos");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"id":"video-123","status":"completed","created_at":1}]})", "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::ListVllmOmniVideos(cfg, list_executor)).at("data").size(), 1U);

    cfg.vllm_omni_video.video_id = "video/123";
    const hermit::public_api::HttpExecutor get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/videos/video%2F123");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"video/123","status":"in_progress"})", "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::GetVllmOmniVideo(cfg, get_executor)).at("status"), "in_progress");

    const hermit::public_api::HttpExecutor content_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/videos/video%2F123/content");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        std::string bytes(12U, 'x');
        bytes.replace(4U, 4U, "ftyp");
        return hermit::public_api::HttpResponseData{ 200, std::move(bytes), "video/mp4", true };
    } };
    cfg.vllm_omni_video.content_variant = "video";
    EXPECT_NO_THROW(hermit::llm::DownloadVllmOmniVideo(cfg, content_executor));
    cfg.vllm_omni_video.content_variant = "lidar";
    const hermit::public_api::HttpExecutor lidar_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/videos/video%2F123/content?variant=lidar");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        return hermit::public_api::HttpResponseData{ 200, "PK\x03\x04lidar", "application/octet-stream", true };
    } };
    EXPECT_NO_THROW(hermit::llm::DownloadVllmOmniVideo(cfg, lidar_executor));

    const hermit::public_api::HttpExecutor delete_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/v1/videos/video%2F123");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        return hermit::public_api::HttpResponseData{ 204, {}, {}, false };
    } };
    EXPECT_TRUE(hermit::llm::DeleteVllmOmniVideo(cfg, delete_executor).empty());

    cfg.llm.api_options = R"({"prompt":""})";
    EXPECT_THROW(hermit::llm::CreateVllmOmniVideo(cfg, create_executor, reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateVllmOmniVideo(cfg, {}, reader), std::invalid_argument);

    cfg.llm.api_options = R"({"prompt":"cinematic lake"})";
    const hermit::public_api::HttpExecutor unused_upload_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid video upload specifications must be rejected before transport";
        return hermit::public_api::HttpResponseData{};
    } };
    for (const std::string& upload : { "input_reference", "=still.png", "input_reference=", "unsupported=still.png" })
    {
        cfg.vllm_omni_video.upload_files = { upload };
        EXPECT_THROW(hermit::llm::CreateVllmOmniVideo(cfg, unused_upload_executor, reader), hermit::CommandLineException) << upload;
    }
    cfg.llm.api_options = R"({"prompt":"cinematic lake","input_reference":"must-use-video-upload"})";
    cfg.vllm_omni_video.upload_files = { "input_reference=still.png" };
    EXPECT_THROW(hermit::llm::CreateVllmOmniVideo(cfg, unused_upload_executor, reader), hermit::CommandLineException);

    cfg.llm.api_options = R"({"prompt":"cinematic lake"})";
    const hermit::filesystem::FileReader empty_file_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{};
    } };
    EXPECT_THROW(hermit::llm::CreateVllmOmniVideo(cfg, unused_upload_executor, empty_file_reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, segments_vllm_omni_video_with_tracking_and_rle_contracts)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-token"})";
    cfg.llm.video_file = "walk.mp4";
    cfg.llm.model = "facebook/sam3";
    cfg.llm.api_options = R"({"prompt":"person","prompts":["bicycle","car"],"mask_video":true})";
    std::string mask_mp4(12U, 'x');
    mask_mp4.replace(4U, 4U, "ftyp");
    const std::string mask_video_base64{ hermit::string_utils::Base64Encode(mask_mp4) };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename(), "walk.mp4");
        EXPECT_EQ(mode, std::ios::binary);
        return std::string(16U, 'v');
    } };
    const std::string result_json{ R"({"created":1793201902,"model":"facebook/sam3","width":10,"height":8,"num_frames":2,"fps":24.0,"objects":[{"id":3,"prompt":"person","mask_video":")"
        + mask_video_base64 + R"("}],"frames":[{"frame_index":0,"instances":[{"id":3,"score":0.93,"box":[1,1,5,7],"mask":{"size":[8,10],"counts":[20,60]}}]},{"frame_index":1,"instances":[]}]})" };
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/videos/segmentations");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"video\"; filename=\"walk.mp4\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompt\"\r\n\r\nperson"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompts\"\r\n\r\n[\"bicycle\",\"car\"]"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"mask_video\"\r\n\r\ntrue"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\nfacebook/sam3"));
        return hermit::public_api::HttpResponseData{ 200, result_json, "application/json" };
    } };
    const nlohmann::json result = nlohmann::json::parse(hermit::llm::SegmentVllmOmniVideo(cfg, executor, reader));
    EXPECT_EQ(result.at("objects").size(), 1U);
    EXPECT_EQ(result.at("frames").size(), 2U);

    for (const std::string& options : { R"({})", R"({"prompt":"","prompts":[]})",
        R"({"prompt":"person","unknown":true})", R"({"prompt":"person","mask_video":"true"})",
        R"({"prompts":["p0","p1","p2","p3","p4","p5","p6","p7","p8","p9","p10","p11","p12","p13","p14","p15","p16"]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::SegmentVllmOmniVideo(cfg, executor, reader), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"prompt":"person"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"model":"sam3","width":10,"height":8,"num_frames":1,"fps":24,"objects":[{"id":2,"prompt":"person","mask_video":null}],"frames":[{"frame_index":0,"instances":[{"id":2,"score":0.7,"box":[0,0,5,7],"mask":{"size":[8,10],"counts":[79]}}]}]})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SegmentVllmOmniVideo(cfg, invalid_response, reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::SegmentVllmOmniVideo(cfg, {}, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, estimates_vllm_omni_video_depth_and_decodes_media)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-token"})";
    cfg.llm.video_file = "walk.mp4";
    cfg.llm.model = "depth-anything/DA3-LARGE-1.1";
    cfg.llm.api_options = R"({"input_size":518,"max_res":-1,"frame_stride":2,"colormap":"inferno","return_depth":true})";
    std::string video(12U, 'v');
    video.replace(4U, 4U, "ftyp");
    const std::string depth{ "PK\003\004npz" };
    const std::string video_base64{ hermit::string_utils::Base64Encode(video) };
    const std::string depth_base64{ hermit::string_utils::Base64Encode(depth) };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename(), "walk.mp4");
        EXPECT_EQ(mode, std::ios::binary);
        return std::string(16U, 'i');
    } };
    const std::string response_body{ R"({"created":1,"model":"depth-anything/DA3-LARGE-1.1","width":8,"height":6,"num_frames":2,"fps":12.0,"frame_indices":[0,2],"metric":false,"inverse":false,"depth_min":0.1,"depth_max":2.0,"video":")"
        + video_base64 + R"(","depth":")" + depth_base64
        + R"(","cameras":{"convention":"opencv_world_to_camera","intrinsics":[[[1,0,4],[0,1,3],[0,0,1]],[[1,0,4],[0,1,3],[0,0,1]]],"extrinsics":[[[1,0,0,0],[0,1,0,0],[0,0,1,0]],[[1,0,0,0],[0,1,0,0],[0,0,1,0]]]}})" };
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/videos/depth");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"video\"; filename=\"walk.mp4\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"input_size\"\r\n\r\n518"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"max_res\"\r\n\r\n-1"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"frame_stride\"\r\n\r\n2"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"colormap\"\r\n\r\ninferno"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"return_depth\"\r\n\r\ntrue"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\ndepth-anything/DA3-LARGE-1.1"));
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    const hermit::llm::VllmOmniVideoDepthResult result{ hermit::llm::EstimateVllmOmniVideoDepth(cfg, executor, reader) };
    EXPECT_EQ(result.video_data, video);
    EXPECT_EQ(result.depth_data, depth);
    EXPECT_EQ(result.metadata.at("frame_indices"), nlohmann::json::array({ 0, 2 }));
    EXPECT_FALSE(result.metadata.contains("video"));
    EXPECT_FALSE(result.metadata.contains("depth"));

    nlohmann::json no_depth_response = nlohmann::json::parse(response_body);
    no_depth_response["fps"] = nullptr;
    no_depth_response["depth"] = nullptr;
    no_depth_response["cameras"] = nullptr;
    cfg.llm.api_options = "{}";
    const hermit::public_api::HttpExecutor no_depth_executor{ [&](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, no_depth_response.dump(), "application/json" };
    } };
    const hermit::llm::VllmOmniVideoDepthResult no_depth_result{
        hermit::llm::EstimateVllmOmniVideoDepth(cfg, no_depth_executor, reader) };
    EXPECT_TRUE(no_depth_result.depth_data.empty());
    EXPECT_TRUE(no_depth_result.metadata.at("fps").is_null());
    EXPECT_TRUE(no_depth_result.metadata.at("cameras").is_null());

    for (const std::string& options : { R"({"input_size":15})", R"({"max_res":0})",
        R"({"frame_stride":0})", R"({"colormap":"viridis"})", R"({"return_depth":"true"})",
        R"({"unknown":true})", R"([])" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoDepth(cfg, executor, reader), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"return_depth":true})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"model":"da3","width":8,"height":6,"num_frames":1,"fps":24,"frame_indices":[0],"metric":false,"inverse":false,"depth_min":0,"depth_max":1,"video":"bm90LW1wNA==","depth":null,"cameras":null})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoDepth(cfg, invalid_response, reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoDepth(cfg, {}, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, estimates_vllm_omni_video_bodies_and_decodes_vertices)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-token"})";
    cfg.llm.video_file = "walk.mp4";
    cfg.llm.output_file = "body-result";
    cfg.llm.model = "facebook/sam-3d-body-dinov3";
    cfg.vllm_omni_video.frames_file = "frames.json";
    cfg.vllm_omni_video.intrinsics_file = "intrinsics.json";
    cfg.llm.api_options = R"({"return_vertices":true,"use_masks":false})";

    const std::string frames_json{ R"([{"frame_index":0,"instances":[{"id":7,"box":[1,2,8,9]}]}])" };
    const std::string intrinsics_json{ R"([[ [1000,0,320],[0,1000,240],[0,0,1] ]])" };
    const hermit::filesystem::FileReader reader{ [&](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        if (path.filename() == "walk.mp4")
        {
            std::string video(12U, 'v');
            video.replace(4U, 4U, "ftyp");
            return video;
        }
        if (path.filename() == "frames.json") return frames_json;
        if (path.filename() == "intrinsics.json") return intrinsics_json;
        ADD_FAILURE() << "Unexpected input file: " << path.string();
        return std::string{};
    } };

    const auto values = [](std::size_t size)
    {
        nlohmann::json result = nlohmann::json::array();
        for (std::size_t index{}; index < size; ++index) result.push_back(0.0);
        return result;
    };
    nlohmann::json names = nlohmann::json::array();
    for (std::size_t index{}; index < 70U; ++index) names.push_back("keypoint_" + std::to_string(index));
    nlohmann::json keypoints_3d = nlohmann::json::array();
    nlohmann::json keypoints_2d = nlohmann::json::array();
    for (std::size_t index{}; index < 70U; ++index)
    {
        keypoints_3d.push_back(values(3U));
        keypoints_2d.push_back(values(2U));
    }
    const std::string vertices{ "PK\003\004npz" };
    nlohmann::json response = nlohmann::json::object({
        { "created", 1 }, { "model", "facebook/sam-3d-body-dinov3" }, { "width", 640 }, { "height", 480 },
        { "num_frames", 1 }, { "fps", 24.0 }, { "keypoint_names", std::move(names) },
        { "skeleton", nlohmann::json::array({ nlohmann::json::array({ 0, 1 }) }) }, { "convention", "opencv" },
        { "frames", nlohmann::json::array({ nlohmann::json::object({ { "frame_index", 0 },
            { "bodies", nlohmann::json::array({ nlohmann::json::object({
                { "id", 7 }, { "box", nlohmann::json::array({ 1, 2, 8, 9 }) }, { "focal_length", 1000.0 },
                { "camera_translation", values(3U) }, { "keypoints_3d", std::move(keypoints_3d) },
                { "keypoints_2d", std::move(keypoints_2d) }, { "global_rotation", values(3U) },
                { "body_pose", values(133U) }, { "hand_pose", values(108U) },
                { "shape", values(45U) }, { "scale", values(28U) } }) }) } }) }) },
        { "vertices", hermit::string_utils::Base64Encode(vertices) } });
    const std::string response_body{ response.dump() };
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/videos/bodies");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"frames\"; filename=\"frames.json\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"intrinsics\"; filename=\"intrinsics.json\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"use_masks\"\r\n\r\nfalse"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"return_vertices\"\r\n\r\ntrue"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\nfacebook/sam-3d-body-dinov3"));
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    const hermit::llm::VllmOmniVideoBodiesResult result{
        hermit::llm::EstimateVllmOmniVideoBodies(cfg, executor, reader) };
    EXPECT_EQ(result.vertices_data, vertices);
    EXPECT_EQ(result.metadata.at("frames").at(0).at("bodies").at(0).at("id"), 7);
    EXPECT_FALSE(result.metadata.contains("vertices"));

    cfg.llm.api_options = R"({"return_vertices":true,"use_masks":false})";
    cfg.vllm_omni_video.intrinsics_file.clear();
    const hermit::public_api::HttpExecutor unused_invalid_frames_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid video frames input must be rejected before transport";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::filesystem::FileReader empty_frames_reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        return path.filename() == "walk.mp4" ? std::string{ "video-bytes" } : std::string{};
    } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(cfg, unused_invalid_frames_executor, empty_frames_reader),
        hermit::CommandLineException);

    const hermit::filesystem::FileReader malformed_frames_reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        return path.filename() == "walk.mp4" ? std::string{ "video-bytes" } : std::string{ "not-json" };
    } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(cfg, unused_invalid_frames_executor, malformed_frames_reader),
        nlohmann::json::exception);

    cfg.llm.api_options = R"({"frames":[],"return_vertices":true,"use_masks":false})";
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(cfg, unused_invalid_frames_executor, malformed_frames_reader),
        hermit::CommandLineException);

    hermit::Config invalid_intrinsics_cfg;
    invalid_intrinsics_cfg.backend_connection.host = "omni-host";
    invalid_intrinsics_cfg.backend_connection.port = "8091";
    invalid_intrinsics_cfg.llm.video_file = "walk.mp4";
    invalid_intrinsics_cfg.vllm_omni_video.frames_file = "frames.json";
    invalid_intrinsics_cfg.vllm_omni_video.intrinsics_file = "intrinsics.json";
    invalid_intrinsics_cfg.llm.api_options = R"({"return_vertices":false})";
    const hermit::filesystem::FileReader asymmetric_intrinsics_reader{
        [](const std::filesystem::path& path, std::ios_base::openmode)
        {
            if (path.filename() == "walk.mp4") return std::string{ "video-bytes" };
            if (path.filename() == "frames.json")
                return std::string{ R"([{"frame_index":0,"instances":[]}])" };
            if (path.filename() == "intrinsics.json")
                return std::string{ R"([[1000,0,320],[0,900,240],[0,0,1]])" };
            return std::string{};
        } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(
        invalid_intrinsics_cfg, unused_invalid_frames_executor, asymmetric_intrinsics_reader), hermit::CommandLineException);

    const hermit::filesystem::FileReader empty_intrinsics_reader{
        [](const std::filesystem::path& path, std::ios_base::openmode)
        {
            if (path.filename() == "walk.mp4") return std::string{ "video-bytes" };
            if (path.filename() == "frames.json") return std::string{ R"([{"frame_index":0,"instances":[]}])" };
            return std::string{};
        } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(
        invalid_intrinsics_cfg, unused_invalid_frames_executor, empty_intrinsics_reader), hermit::CommandLineException);

    const hermit::filesystem::FileReader malformed_intrinsics_reader{
        [](const std::filesystem::path& path, std::ios_base::openmode)
        {
            if (path.filename() == "walk.mp4") return std::string{ "video-bytes" };
            if (path.filename() == "frames.json") return std::string{ R"([{"frame_index":0,"instances":[]}])" };
            return std::string{ "not-json" };
        } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(
        invalid_intrinsics_cfg, unused_invalid_frames_executor, malformed_intrinsics_reader), nlohmann::json::exception);

    invalid_intrinsics_cfg.llm.api_options = R"({"intrinsics":[[1000,0,320],[0,1000,240],[0,0,1]]})";
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(
        invalid_intrinsics_cfg, unused_invalid_frames_executor, asymmetric_intrinsics_reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, edits_koboldcpp_images_with_openai_multipart_contract)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.image_file = "input.png";
    cfg.llm.image_files = { "reference.jpg" };
    cfg.llm.image_mask_file = "mask.png";
    cfg.llm.api_options = R"({"prompt":"make it blue","model":"kcpp","size":"512x512","response_format":"b64_json"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    std::vector<std::string> read_paths;
    const hermit::filesystem::FileReader reader{ [&read_paths](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        read_paths.push_back(path.filename().string());
        return path.filename() == "input.png" ? "input-image"
            : path.filename() == "reference.jpg" ? "reference-image" : "mask-image";
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/edits");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary=HermitBoundary"));
        const std::string boundary{ request.content_type.substr(request.content_type.find("boundary=") + 9U) };
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"image\"; filename=\"image.jpg\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"mask\"; filename=\"image.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("Content-Type: image/jpeg\r\n\r\nreference-image"));
        EXPECT_THAT(request.body, testing::HasSubstr("\r\n\r\ninput-image\r\n"));
        EXPECT_THAT(request.body, testing::HasSubstr("\r\n\r\nmask-image\r\n"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompt\"\r\n\r\nmake it blue\r\n"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\nkcpp\r\n"));
        EXPECT_THAT(request.body, testing::EndsWith("--" + boundary + "--\r\n"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1730000000,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData image{ hermit::llm::EditKcImage(cfg, executor, reader) };
    EXPECT_EQ(image.content_type, "image/png");
    EXPECT_TRUE(image.is_binary);
    const std::string expected_png{ "\x89PNG\r\n\x1a\n", 8 };
    EXPECT_EQ(image.body, expected_png);
    EXPECT_EQ(read_paths, (std::vector<std::string>{ "input.png", "reference.jpg", "mask.png" }));

    cfg.llm.api_path = "/sdapi/v1/img2img";
    cfg.llm.api_options = R"({"prompt":"make it blue","denoising_strength":0.6,"extension_field":{"enabled":true}})";
    const hermit::public_api::HttpExecutor a1111_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/sdapi/v1/img2img");
        EXPECT_EQ(request.content_type, "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), "make it blue");
        EXPECT_EQ(body.at("denoising_strength"), 0.6);
        EXPECT_EQ(body.at("extension_field").at("enabled"), true);
        EXPECT_EQ(body.at("init_images"), nlohmann::json::array({ "aW5wdXQtaW1hZ2U=", "cmVmZXJlbmNlLWltYWdl" }));
        EXPECT_EQ(body.at("mask"), "bWFzay1pbWFnZQ==");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":["iVBORw0KGgo="],"parameters":{},"info":"{}","animated":false,"extra_data":"","final_frame":""})",
            "application/json" };
    } };
    const hermit::public_api::HttpResponseData a1111_image{ hermit::llm::EditKcImage(cfg, a1111_executor, reader) };
    EXPECT_EQ(a1111_image.content_type, "image/png");
    EXPECT_EQ(read_paths, (std::vector<std::string>{ "input.png", "reference.jpg", "mask.png", "input.png", "reference.jpg", "mask.png" }));

    cfg.llm.api_options = R"({"prompt":"edit","init_images":["already-base64"]})";
    EXPECT_THROW(hermit::llm::EditKcImage(cfg, a1111_executor, reader), hermit::CommandLineException);
    cfg.llm.api_options = R"({"prompt":"edit"})";

    cfg.llm.api_path = "/images/edits";
    cfg.http_headers = R"({"x-request-id":"edit-1"})";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/images/edits");
        const auto request_id{ std::find_if(request.headers.begin(), request.headers.end(), [](const auto& header)
        {
            return header.first == "x-request-id";
        }) };
        EXPECT_NE(request_id, request.headers.end());
        EXPECT_EQ(request_id->second, "edit-1");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1730000000,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::EditKcImage(cfg, alias_executor, reader));

    cfg.http_headers.clear();
    for (const std::string& options : { "{}", R"({"prompt":""})", R"({"prompt":"ok","response_format":"url"})",
        R"({"prompt":"ok","image":"not-a-file"})", R"({"prompt":"ok","mask":"not-a-file"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::EditKcImage(cfg, executor, reader), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"prompt":"edit"})";
    cfg.llm.image_files.clear();
    cfg.llm.image_file.clear();
    EXPECT_THROW(hermit::llm::EditKcImage(cfg, executor, reader), hermit::CommandLineException);
    cfg.llm.image_file = "input.png";
    cfg.llm.image_mask_file.clear();
    cfg.llm.api_options = R"({"prompt":"edit"})";
    const hermit::filesystem::FileReader absent_reader{};
    EXPECT_THROW(hermit::llm::EditKcImage(cfg, executor, absent_reader), std::invalid_argument);
}

TEST(llm_backend_parameters, interrogates_koboldcpp_images)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"image-proxy"})";
    cfg.llm.image_file = "input.png";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    std::vector<std::string> read_paths;
    const hermit::filesystem::FileReader reader{ [&read_paths](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        read_paths.push_back(path.filename().string());
        return std::string{ "image-bytes" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/sdapi/v1/interrogate");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "image-proxy");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("image"), "aW1hZ2UtYnl0ZXM=");
        EXPECT_EQ(body.at("model"), "clip");
        return hermit::public_api::HttpResponseData{ 200, R"({"caption":"A small blue square."})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::InterrogateKcImage(cfg, executor, reader), "A small blue square.");
    EXPECT_EQ(read_paths, (std::vector<std::string>{ "input.png" }));

    cfg.llm.api_options = R"({"model":"deepdanbooru"})";
    const hermit::public_api::HttpExecutor null_caption_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "deepdanbooru");
        return hermit::public_api::HttpResponseData{ 200, R"({"caption":null})", "application/json" };
    } };
    EXPECT_TRUE(hermit::llm::InterrogateKcImage(cfg, null_caption_executor, reader).empty());

    for (const std::string& response_body : { "{}", R"({"caption":1})" })
    {
        const hermit::public_api::HttpExecutor invalid_response_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::InterrogateKcImage(cfg, invalid_response_executor, reader), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"model":"unknown"})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid interrogation model must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::InterrogateKcImage(cfg, unused_executor, reader), hermit::CommandLineException);
    cfg.llm.api_options = "{}";
    cfg.llm.image_files = { "second.png" };
    EXPECT_THROW(hermit::llm::InterrogateKcImage(cfg, unused_executor, reader), hermit::CommandLineException);
    cfg.llm.image_files.clear();
    const hermit::filesystem::FileReader empty_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{};
    } };
    EXPECT_THROW(hermit::llm::InterrogateKcImage(cfg, unused_executor, empty_reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::InterrogateKcImage(cfg, {}, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, upscales_single_koboldcpp_images)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"upscale-proxy"})";
    cfg.llm.image_file = "input.png";
    cfg.llm.api_options = R"({"upscaler_1":"Lanczos","upscaling_resize":2})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        EXPECT_EQ(path.filename(), "input.png");
        return std::string{ "source-image" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/sdapi/v1/upscale");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "upscale-proxy");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("image"), "c291cmNlLWltYWdl");
        EXPECT_EQ(body.at("upscaler_1"), "Lanczos");
        EXPECT_EQ(body.at("upscaling_resize"), 2);
        EXPECT_EQ(body.at("show_extras_results"), true);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"image":"iVBORw0KGgo=","html_info":"upscaled"})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData png{ hermit::llm::UpscaleKcImage(cfg, executor, reader) };
    EXPECT_EQ(png.content_type, "image/png");
    EXPECT_TRUE(png.is_binary);
    const std::string expected_png{ "\x89PNG\r\n\x1a\n", 8 };
    EXPECT_EQ(png.body, expected_png);

    cfg.llm.api_path = "/sdapi/v1/extra-single-image";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/sdapi/v1/extra-single-image");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"image":"/9j/","html_info":"upscaled"})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData jpeg{ hermit::llm::UpscaleKcImage(cfg, alias_executor, reader) };
    EXPECT_EQ(jpeg.content_type, "image/jpeg");
    EXPECT_TRUE(jpeg.is_binary);
    const std::string expected_jpeg{ "\xff\xd8\xff", 3 };
    EXPECT_EQ(jpeg.body, expected_jpeg);

    for (const std::string& response_body : { "{}", R"({"image":"not-base64","html_info":"x"})",
        R"({"image":"eHl6","html_info":"x"})", R"({"image":"iVBORw0KGgo=","html_info":false})" })
    {
        const hermit::public_api::HttpExecutor invalid_response_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::UpscaleKcImage(cfg, invalid_response_executor, reader), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"upscaler_1":"Lanczos","upscaling_resize":0})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid upscale options must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::UpscaleKcImage(cfg, unused_executor, reader), hermit::CommandLineException);
    cfg.llm.api_options = R"({"upscaler_1":"Lanczos","upscaling_resize":2})";
    cfg.llm.image_files = { "second.png" };
    EXPECT_THROW(hermit::llm::UpscaleKcImage(cfg, unused_executor, reader), hermit::CommandLineException);
    cfg.llm.image_files.clear();
    const hermit::filesystem::FileReader empty_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{};
    } };
    EXPECT_THROW(hermit::llm::UpscaleKcImage(cfg, unused_executor, empty_reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::UpscaleKcImage(cfg, {}, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, upscales_koboldcpp_images_in_a_batch)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.image_file = "first.png";
    cfg.llm.image_files = { "second.jpg" };
    cfg.llm.output_file = "upscaled";
    cfg.llm.api_options = R"({"upscaler_1":"Lanczos","upscaling_resize":2})";
    cfg.http_headers = R"({"X-Proxy-Token":"proxy-token"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;

    std::vector<std::string> read_paths;
    const hermit::filesystem::FileReader reader{ [&read_paths](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        read_paths.push_back(path.filename().string());
        if (path.filename() == "first.png") return std::string{ "first-image" };
        if (path.filename() == "second.jpg") return std::string{ "second-image" };
        ADD_FAILURE() << "unexpected image file: " << path.string();
        return std::string{};
    } };

    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/sdapi/v1/extra-batch-images");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "proxy-token");

        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("imageList").size(), 2U);
        EXPECT_EQ(body.at("imageList").at(0), nlohmann::json::object({ { "name", "first.png" }, { "data", "Zmlyc3QtaW1hZ2U=" } }));
        EXPECT_EQ(body.at("imageList").at(1), nlohmann::json::object({ { "name", "second.jpg" }, { "data", "c2Vjb25kLWltYWdl" } }));
        EXPECT_EQ(body.at("upscaler_1"), "Lanczos");
        EXPECT_EQ(body.at("upscaling_resize"), 2);
        EXPECT_EQ(body.at("show_extras_results"), true);

        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":["iVBORw0KGgo=","/9j/"],"html_info":"upscaled"})", "application/json" };
    } };

    const std::vector<hermit::public_api::HttpResponseData> images{ hermit::llm::UpscaleKcImagesBatch(cfg, executor, reader) };
    ASSERT_EQ(images.size(), 2U);
    EXPECT_EQ(images[0].content_type, "image/png");
    EXPECT_TRUE(images[0].is_binary);
    const std::string expected_png{ "\x89PNG\r\n\x1a\n", 8 };
    EXPECT_EQ(images[0].body, expected_png);
    EXPECT_EQ(images[1].content_type, "image/jpeg");
    EXPECT_TRUE(images[1].is_binary);
    const std::string expected_jpeg{ "\xff\xd8\xff", 3 };
    EXPECT_EQ(images[1].body, expected_jpeg);
    EXPECT_EQ(read_paths, (std::vector<std::string>{ "first.png", "second.jpg" }));

    for (const std::string& response_body : {
        R"({"images":["iVBORw0KGgo="],"html_info":"upscaled"})",
        R"({"images":["iVBORw0KGgo=","/9j/"],"html_info":false})",
        R"({"images":["iVBORw0KGgo=","not-base64!"],"html_info":"upscaled"})",
        R"({"images":["iVBORw0KGgo=","eHl6"],"html_info":"upscaled"})"
    })
    {
        const hermit::public_api::HttpExecutor invalid_response_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::UpscaleKcImagesBatch(cfg, invalid_response_executor, reader), hermit::CommandLineException);
    }

    cfg.llm.image_files.clear();
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid batch input must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::UpscaleKcImagesBatch(cfg, unused_executor, reader), hermit::CommandLineException);

    cfg.llm.image_files = { "second.jpg" };
    cfg.llm.image_mask_file = "mask.png";
    EXPECT_THROW(hermit::llm::UpscaleKcImagesBatch(cfg, unused_executor, reader), hermit::CommandLineException);
    cfg.llm.image_mask_file.clear();
    cfg.llm.api_options = R"({"image":"caller-supplied"})";
    EXPECT_THROW(hermit::llm::UpscaleKcImagesBatch(cfg, unused_executor, reader), hermit::CommandLineException);

    cfg.llm.api_options = R"({"upscaler_1":"Lanczos"})";
    const hermit::filesystem::FileReader empty_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{};
    } };
    EXPECT_THROW(hermit::llm::UpscaleKcImagesBatch(cfg, unused_executor, empty_reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_textgen_openai_model_list_schema)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "test-token";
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

TEST(llm_backend_parameters, gets_textgen_billing_usage)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.backend_connection.api_key = "test-token";
    cfg.http_headers = R"({"X-Proxy-Token":"billing"})";
    const std::string response_body{ R"({"total_usage":0})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/billing/usage");
        EXPECT_EQ(request.host, "textgen-host");
        EXPECT_EQ(request.port, "5000");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization.value_or(std::string{}), "Bearer test-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "billing");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetTgBillingUsage(cfg, executor), response_body);

    cfg.tg.billing_start_date = "2026-11-01";
    cfg.tg.billing_end_date = "2026-11-28";
    const hermit::public_api::HttpExecutor dated_executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/billing/usage?start_date=2026-11-01&end_date=2026-11-28");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetTgBillingUsage(cfg, dated_executor), response_body);

    cfg.tg.billing_end_date.clear();
    const hermit::public_api::HttpExecutor start_only_executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/billing/usage?start_date=2026-11-01");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetTgBillingUsage(cfg, start_only_executor), response_body);

    cfg.tg.billing_start_date.clear();
    cfg.tg.billing_end_date = "2026-11-28";
    const hermit::public_api::HttpExecutor end_only_executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/billing/usage?end_date=2026-11-28");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetTgBillingUsage(cfg, end_only_executor), response_body);

    for (const std::string invalid_body : {
        R"({})",
        R"({"total_usage":"0"})",
        R"({"total_usage":-1})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::GetTgBillingUsage(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, gets_textgen_openai_model_detail)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.llm.model = "publisher/model";
    cfg.backend_connection.api_key = "test-token";
    cfg.http_headers = R"({"X-Proxy-Token":"model-detail"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::string body{ R"({"id":"publisher/model","object":"model","created":0,"owned_by":"user"})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models/publisher%2Fmodel");
        EXPECT_EQ(request.host, "textgen-host");
        EXPECT_EQ(request.port, "5000");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "model-detail");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetOpenaiModel(cfg, executor), body);

    cfg.llm.model.clear();
    EXPECT_THROW(hermit::llm::GetOpenaiModel(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, lists_lmstudio_models_through_openai_compatible_endpoint)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "test-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::string body{ R"({"object":"list","data":[{"id":"publisher/model"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.host, "lm-studio-host");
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

TEST(llm_backend_parameters, lists_koboldcpp_models_through_openai_compatible_endpoint)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    const std::string body{ R"({"object":"list","data":[{"id":"koboldcpp/model.gguf"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListOpenaiModels(cfg, executor), body);

    cfg.backend_connection.api_key.clear();
    const hermit::public_api::HttpExecutor public_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListOpenaiModels(cfg, public_executor), body);
}

TEST(llm_backend_parameters, omits_authentication_from_public_koboldcpp_model_list_but_keeps_custom_route_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.models_target = "/api/tags";
    cfg.backend_connection.api_key = "server-password";
    const std::string body{ R"({"models":[]})" };
    const hermit::public_api::HttpExecutor public_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/tags");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, public_executor), body);

    cfg.llm.models_target = "/api/tags?filter=loaded";
    const hermit::public_api::HttpExecutor public_query_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/tags?filter=loaded");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, public_query_executor), body);

    cfg.llm.models_target = "/api/v1/model";
    const hermit::public_api::HttpExecutor custom_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/v1/model");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        return hermit::public_api::HttpResponseData{ 200, R"({"result":"protected-model"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, custom_executor), R"({"result":"protected-model"})");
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

TEST(llm_backend_parameters, sends_lmstudio_legacy_rest_v0_chat_completions_contract)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "test-token";
    cfg.llm.chat_completions_target = "/api/v0/chat/completions";
    hermit::TgParameters parameters;
    parameters.openai_compatible = true;
    parameters.common.model = "granite-3.0-2b-instruct";
    parameters.common.max_tokens = 64;
    parameters.common.temperature = 0.7;
    parameters.common.explicitly_set_fields = { "max_tokens", "temperature" };
    const nlohmann::json messages = nlohmann::json::array({
        { {"role", "system"}, {"content", "Always answer in rhymes."} },
        { {"role", "user"}, {"content", "Introduce yourself."} }
    });
    const std::string response{ R"({"id":"chatcmpl-example","object":"chat.completion","created":1731990317,"model":"granite-3.0-2b-instruct","choices":[{"index":0,"logprobs":null,"finish_reason":"stop","message":{"role":"assistant","content":"Hello in rhyme."}}],"usage":{"prompt_tokens":24,"completion_tokens":5,"total_tokens":29},"stats":{"tokens_per_second":51.4,"time_to_first_token":0.1,"generation_time":0.2,"stop_reason":"eosFound"},"model_info":{"arch":"granite","quant":"Q4_K_M","format":"gguf","context_length":4096},"runtime":{"name":"llama.cpp","version":"1.3.0","supported_formats":["gguf"]}})" };
    const hermit::public_api::HttpExecutor executor{ [&response, &messages](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v0/chat/completions");
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        const nlohmann::json request_body = nlohmann::json::parse(request.body);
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
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "test-token";
    cfg.llm.completions_target = "/api/v0/completions";
    cfg.tg.openai_compatible = true;
    cfg.tg.common.model = "granite-3.0-2b-instruct";
    cfg.tg.common.temperature = 0.7;
    cfg.tg.common.top_p = 0.9;
    cfg.tg.common.stop = { "\n" };
    cfg.tg.common.frequency_penalty = 0.2;
    cfg.tg.common.presence_penalty = 0.1;
    cfg.tg.common.seed = 17;
    cfg.tg.common.explicitly_set_fields = { "temperature", "top_p", "stop", "frequency_penalty", "presence_penalty" };
    const std::string prompt{ "the meaning of life is" };
    const std::string response{ R"({"id":"cmpl-example","object":"text_completion","created":1731990488,"model":"granite-3.0-2b-instruct","choices":[{"index":0,"text":" to find your purpose","logprobs":null,"finish_reason":"length"}],"usage":{"prompt_tokens":5,"completion_tokens":5,"total_tokens":10},"stats":{"tokens_per_second":57.6,"time_to_first_token":0.3,"generation_time":0.16,"stop_reason":"maxPredictedTokensReached"},"model_info":{"arch":"granite","quant":"Q4_K_M","format":"gguf","context_length":4096},"runtime":{"name":"llama.cpp","version":"1.3.0","supported_formats":["gguf"]}})" };
    const hermit::public_api::HttpExecutor executor{ [&response, &prompt](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v0/completions");
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        const nlohmann::json request_body = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_body.at("model"), "granite-3.0-2b-instruct");
        EXPECT_EQ(request_body.at("prompt"), prompt);
        EXPECT_FALSE(request_body.contains("max_tokens"));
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
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.llm.models_target = "/api/v0/models";
    cfg.backend_connection.api_key = "test-token";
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

TEST(llm_backend_parameters, lists_llama_cpp_router_models_and_validates_model_ids)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.models_target = "/models?reload=1";
    cfg.backend_connection.api_key = "router-token";
    const std::string body{ R"({"data":[{"id":"model-a","status":{"value":"loaded"}},{"id":"model-b"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/models?reload=1");
        EXPECT_EQ(request.options.authorization, "Bearer router-token");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), body);

    for (const std::string& invalid_body : std::vector<std::string>{ R"({})", R"({"data":{}})",
        R"({"data":[{}]})", R"({"data":[{"id":42}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, lists_llama_cpp_openai_models_and_validates_model_ids)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.llm.models_target = "/v1/models";
    cfg.backend_connection.api_key = "model-token";
    const std::string body{ R"({"object":"list","data":[{"id":"model-a","object":"model","meta":null}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.options.authorization, "Bearer model-token");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), body);

    cfg.llm.models_target = "/v1/models?model=selected";
    const hermit::public_api::HttpExecutor query_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/models?model=selected");
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, query_executor), body);

    for (const std::string& invalid_body : std::vector<std::string>{ R"({})", R"({"object":"list","data":{}})",
        R"({"object":"list","data":[{}]})", R"({"object":"list","data":[{"id":42}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, lists_vllm_models_and_validates_openai_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.models_target = "/v1/models";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"models"})";
    const std::string body{ R"({"object":"list","data":[{"id":"model-a","object":"model","owned_by":"vllm"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "vllm-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "models");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), body);

    cfg.llm.models_target = "/v1/models?filter=ready";
    const hermit::public_api::HttpExecutor query_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/models?filter=ready");
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, query_executor), body);

    for (const std::string& invalid_body : std::vector<std::string>{ "{}", R"({"object":"model","data":[]})",
        R"({"object":"list","data":{}})", R"({"object":"list","data":[{}]})",
        R"({"object":"list","data":[{"id":42}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException) << invalid_body;
    }

    cfg.llm.models_target = "/custom/models";
    const std::string custom_body{ "backend-specific response" };
    const hermit::public_api::HttpExecutor custom_executor{ [&custom_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/custom/models");
        return hermit::public_api::HttpResponseData{ 200, custom_body, "text/plain", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, custom_executor), custom_body);
}

TEST(llm_backend_parameters, validates_llama_cpp_router_model_sse_envelopes_and_preserves_chunks)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "router-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/models/sse";
    cfg.backend_connection.api_key = "router-token";
    const std::vector<std::string> chunks{
        "data: {\"model\":\"model-a\",\"event\":\"model_status\",\"data\":{\"status\":\"loading\"}}\r",
        "\n\r\ndata: {\"model\":\"model-a\",\"event\":\"download_progress\",\"data\":{\"https://host/model.gguf\":{\"done\":10,\"total\":20}}}\n\n",
        "data: {\"model\":\"*\",\"event\":\"models_reload\"}\n\n"
    };
    std::string received;
    const hermit::public_api::HttpStreamExecutor executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/models/sse");
        EXPECT_EQ(request.options.authorization, "Bearer router-token");
        for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
    std::string expected;
    for (const std::string& chunk : chunks) expected += chunk;
    EXPECT_EQ(response.content_type, "text/event-stream; charset=utf-8");
    EXPECT_EQ(received, expected);

    const hermit::public_api::HttpStreamExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"model\":42,\"event\":\"model_status\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_executor, handler), hermit::CommandLineException);

    const hermit::public_api::HttpStreamExecutor invalid_content_type_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        return hermit::public_api::HttpStreamResponseData{ 200, "application/json" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_content_type_executor, handler), hermit::CommandLineException);
}

TEST(llm_backend_parameters, forwards_koboldcpp_optional_routes_with_their_json_bodies)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    struct RouteCase
    {
        std::string path;
        std::string body;
        std::string response_body;
        std::string response_content_type;
    };
    const std::vector<RouteCase> requests{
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
    for (const RouteCase& route : requests)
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
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "admin-password";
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
    cfg.backend_connection.api_key = "server-password";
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

TEST(llm_backend_parameters, reloads_koboldcpp_admin_config)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "admin-password";
    cfg.http_headers = R"({"X-Proxy-Token":"admin"})";
    cfg.kc.config_filename = "models/chat.kcpps";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/admin/reload_config");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"filename":"models/chat.kcpps"})"));
        EXPECT_EQ(request.options.authorization, "Bearer admin-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "admin");
        EXPECT_EQ(request.content_type, "application/json");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ReloadKcConfig(cfg, executor), R"({"success":true})");

    cfg.llm.model_action_options = R"({"baseconfig":"base.kcpps"})";
    const hermit::public_api::HttpExecutor base_config_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(
            R"({"filename":"models/chat.kcpps","baseconfig":"base.kcpps"})"));
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ReloadKcConfig(cfg, base_config_executor), R"({"success":true})");

    cfg.llm.model_action_options.clear();
    for (const std::string filename : { "initial_model", "unload_model" })
    {
        cfg.kc.config_filename = filename;
        const hermit::public_api::HttpExecutor special_target_executor{ [&filename](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(nlohmann::json::parse(request.body).at("filename"), filename);
            return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
        } };
        EXPECT_EQ(hermit::llm::ReloadKcConfig(cfg, special_target_executor), R"({"success":true})");
    }
    cfg.kc.config_filename = "models/chat.kcpps";

    for (const std::string invalid_options : { R"([])", R"({"other":"value"})", R"({"baseconfig":""})", R"({"baseconfig":3})" })
    {
        cfg.llm.model_action_options = invalid_options;
        EXPECT_THROW(hermit::llm::ReloadKcConfig(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.model_action_options.clear();
    cfg.kc.config_filename.clear();
    EXPECT_THROW(hermit::llm::ReloadKcConfig(cfg, executor), hermit::CommandLineException);
    cfg.kc.config_filename = "model.kcpps";
    const hermit::public_api::HttpExecutor failed_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"success":false})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ReloadKcConfig(cfg, failed_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, lists_koboldcpp_admin_config_options)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "admin-password";
    cfg.http_headers = R"({"X-Proxy-Token":"admin"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::string response_body{ R"(["chat.kcpps","models/vision.gguf","initial_model","unload_model"])" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/admin/list_options");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer admin-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "admin");
        EXPECT_EQ(request.options.connect_timeout.count(), 3000);
        EXPECT_EQ(request.options.request_timeout.count(), 8000);
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListKcAdminOptions(cfg, executor), response_body);

    for (const std::string invalid_response : { "{}", R"(["valid",""])", R"(["valid",2])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcAdminOptions(cfg, invalid_executor), hermit::CommandLineException);
    }
    cfg.backend_connection.api_key.clear();
    EXPECT_THROW(hermit::llm::ListKcAdminOptions(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, manages_koboldcpp_admin_kv_cache_states)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "admin-password";
    cfg.http_headers = R"({"X-Proxy-Token":"admin"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::vector<std::tuple<std::string, std::string, std::string, std::string>> actions{
        { "check", "/api/admin/check_state", "", R"({"success":true,"old_states":[{"tokens":10,"size":128}],"new_state_size":256,"new_tokens":20})" },
        { "save", "/api/admin/save_state", R"({"slot":0})", R"({"success":true,"new_state_size":256,"new_tokens":20})" },
        { "load", "/api/admin/load_state", R"({"slot":1})", R"({"success":true,"new_tokens":20})" },
        { "clear", "/api/admin/clear_state", "", R"({"success":true})" }
    };
    for (const auto& [action, target, request_body, response_body] : actions)
    {
        cfg.llm.model_action = action;
        cfg.llm.api_options = request_body;
        const hermit::public_api::HttpExecutor executor{ [&action, &target, &request_body, &response_body](
            const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, target);
            EXPECT_EQ(request.body, request_body);
            EXPECT_EQ(request.options.authorization, "Bearer admin-password");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "admin");
            EXPECT_EQ(request.options.connect_timeout.count(), 3000);
            EXPECT_EQ(request.options.request_timeout.count(), 8000);
            EXPECT_EQ(request.content_type, "application/json");
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::ManageKcAdminState(cfg, executor), response_body) << action;
    }

    cfg.llm.model_action = "save";
    for (const std::string invalid_options : { "[]", R"({"slot":-1})", R"({"slot":1.5})", R"({"slot":0,"extra":true})" })
    {
        cfg.llm.api_options = invalid_options;
        const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
        {
            ADD_FAILURE() << "invalid slot options must not reach the HTTP executor";
            return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ManageKcAdminState(cfg, unused_executor), hermit::CommandLineException);
    }

    cfg.llm.model_action = "check";
    cfg.llm.api_options.clear();
    for (const std::string invalid_response : { R"({"success":false})", R"({"success":true,"new_tokens":"20"})",
        R"({"success":true,"old_states":[{"tokens":10,"size":"128"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ManageKcAdminState(cfg, invalid_executor), hermit::CommandLineException);
    }
    cfg.backend_connection.api_key.clear();
    EXPECT_THROW(hermit::llm::ManageKcAdminState(cfg, {}), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_koboldcpp_mcp_json_rpc_methods_and_results)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/mcp";
    cfg.llm.api_content_type = "application/json";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"mcp"})";
    const std::vector<std::pair<std::string, std::string>> requests{
        { R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"Hermit test","version":"1"}}})",
            R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2024-11-05","capabilities":{},"serverInfo":{"name":"KoboldCpp","version":"1"}}})" },
        { R"({"jsonrpc":"2.0","id":"list-with-params","method":"tools/list","params":{"cursor":"next"}})",
            R"({"jsonrpc":"2.0","id":"list-with-params","result":{"tools":[{"name":"sample","inputSchema":{"type":"object"}}],"nextCursor":"next-2"}})" },
        { R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})",
            R"({"jsonrpc":"2.0","id":2,"result":{"tools":[]}})" },
        { R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"sample","arguments":{"value":"test"}}})",
            R"({"jsonrpc":"2.0","id":3,"result":{"content":[{"type":"text","text":"ok"}],"isError":false}})" }
    };
    for (const auto& [request_body, response_body] : requests)
    {
        cfg.llm.api_options = request_body;
        const hermit::public_api::HttpExecutor executor{ [&request_body, &response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, "/mcp");
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "mcp");
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::CallKcMcp(cfg, executor) };
        EXPECT_EQ(response.status_code, 200);
        EXPECT_EQ(response.body, response_body);
    }

    cfg.llm.api_options = R"({"jsonrpc":"2.0","id":"tool-error","method":"tools/call","params":{"name":"missing-tool"}})";
    const std::string error_body{ R"({"jsonrpc":"2.0","id":"tool-error","error":{"code":-32602,"message":"Unknown tool"}})" };
    const hermit::public_api::HttpExecutor error_executor{ [&error_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/mcp");
        return hermit::public_api::HttpResponseData{ 200, error_body, "application/json" };
    } };
    const hermit::public_api::HttpResponseData error_response{ hermit::llm::CallKcMcp(cfg, error_executor) };
    EXPECT_EQ(error_response.body, error_body);
}

TEST(llm_backend_parameters, searches_web_with_koboldcpp)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.web_query = "latest release";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"web-search"})";
    const std::string response_body{ R"([{"title":"Release","url":"https://example.test","snippet":"Details"}])" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/extra/websearch");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json({ { "q", "latest release" } }));
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "web-search");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SearchKcWeb(cfg, executor), response_body);

    cfg.llm.web_query.clear();
    EXPECT_THROW(hermit::llm::SearchKcWeb(cfg, executor), std::invalid_argument);
    cfg.llm.web_query = "query";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SearchKcWeb(cfg, invalid_response_executor), std::invalid_argument);
}

TEST(llm_backend_parameters, validates_koboldcpp_shared_story_and_server_saves)
{
    struct Case { std::string action; std::string path; std::string request; std::string response; std::string content_type; };
    const std::vector<Case> cases{
        { "shared-story-status", "/api/extra/multiplayer/status", R"({"sender":"client-1","senderbusy":false})",
            R"({"turn_major":1,"turn_minor":2,"idle":true,"data_format":"kcpp_lzma_b64"})", "application/json" },
        { "shared-story-get", "/api/extra/multiplayer/getstory", "", "Y29tcHJlc3NlZC1zdG9yeQ==", "text/plain" },
        { "shared-story-set", "/api/extra/multiplayer/setstory",
            R"({"full_update":true,"sender":"client-1","data_format":"kcpp_lzma_b64","data":"eA=="})",
            R"({"success":true,"turn_major":1,"turn_minor":3,"idle":true,"data_format":"kcpp_lzma_b64"})", "application/json" },
        { "server-saves-list", "/api/extra/data/list", "", R"(["Story 1",""])", "application/json" },
        { "server-saves-load", "/api/extra/data/load", R"({"slot":"1"})",
            R"({"success":true,"data":{"title":"Story 1","format":"kcpp_lzma_b64","data":"eA=="}})", "application/json" },
        { "server-saves-save", "/api/extra/data/save",
            R"({"slot":"1","format":"kcpp_lzma_b64","title":"Story 1","data":"eA=="})",
            R"({"success":true,"error":""})", "application/json" }
    };
    for (const auto& test_case : cases)
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "koboldcpp";
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = test_case.path;
        cfg.llm.api_content_type = "application/json";
        cfg.llm.api_options = test_case.request;
        cfg.llm.model_action = test_case.action;
        cfg.backend_connection.host = "kobold-host";
        cfg.backend_connection.port = "5001";
        cfg.backend_connection.api_key = "server-password";
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, test_case.path);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            if (test_case.request.empty()) EXPECT_TRUE(request.body.empty());
            else EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(test_case.request));
            return hermit::public_api::HttpResponseData{ 200, test_case.response, test_case.content_type };
        } };
        EXPECT_EQ(hermit::llm::ManageKcServerFeature(cfg, executor), test_case.response);
    }

    hermit::Config invalid_cfg;
    invalid_cfg.llm.backend_name = "koboldcpp";
    invalid_cfg.llm.api_method = "POST";
    invalid_cfg.llm.api_path = "/api/extra/data/save";
    invalid_cfg.llm.api_content_type = "application/json";
    invalid_cfg.llm.api_options = R"({"slot":"1","format":"json","title":"title"})";
    invalid_cfg.llm.model_action = "server-saves-save";
    bool request_sent{};
    const hermit::public_api::HttpExecutor tracking_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ManageKcServerFeature(invalid_cfg, tracking_executor), std::invalid_argument);
    EXPECT_FALSE(request_sent);
}

TEST(llm_backend_parameters, rejects_invalid_koboldcpp_mcp_requests_and_responses)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/mcp";
    cfg.llm.api_content_type = "application/json";
    const hermit::public_api::HttpExecutor response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"jsonrpc":"2.0","id":1,"result":{"tools":[]}})", "application/json" };
    } };

    bool request_sent{};
    const hermit::public_api::HttpExecutor tracking_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200, R"({"jsonrpc":"2.0","id":1,"result":{"tools":[]}})", "application/json" };
    } };
    for (const std::string request_body : {
        R"({"jsonrpc":"1.0","id":1,"method":"tools/list","params":{}})",
        R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":2}})",
        R"({"jsonrpc":"2.0","id":1,"method":"notifications/initialized","params":{}})"
    })
    {
        cfg.llm.api_options = request_body;
        request_sent = false;
        EXPECT_THROW(hermit::llm::CallKcMcp(cfg, tracking_executor), std::exception);
        EXPECT_FALSE(request_sent);
    }

    const std::vector<std::pair<std::string, std::string>> invalid_responses{
        { R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}})",
            R"({"jsonrpc":"2.0","id":2,"result":{"tools":[]}})" },
        { R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}})",
            R"({"jsonrpc":"2.0","id":1,"result":{"tools":[{"name":"sample"}]}})" },
        { R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"sample"}})",
            R"({"jsonrpc":"2.0","id":1,"result":{"content":[{"type":2}]}})" },
        { R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}})",
            R"({"jsonrpc":"2.0","id":1,"result":{"tools":[]},"error":{"code":-1,"message":"invalid"}})" }
    };
    for (const auto& [request_body, response_body] : invalid_responses)
    {
        cfg.llm.api_options = request_body;
        const hermit::public_api::HttpExecutor invalid_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CallKcMcp(cfg, invalid_executor), std::invalid_argument);
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_documentation_metadata_and_ui_get_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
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

TEST(llm_backend_parameters, shuts_down_local_koboldcpp_server)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/extra/shutdown";
    cfg.llm.api_options.clear();
    cfg.llm.api_content_type.clear();
    cfg.llm.model_action = "server-shutdown";
    cfg.backend_connection.api_key = "do-not-forward";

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
    EXPECT_EQ(hermit::llm::ManageKcServerFeature(cfg, executor), R"({"success":true})");

    const hermit::public_api::HttpExecutor failed_shutdown_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/extra/shutdown");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":false})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ManageKcServerFeature(cfg, failed_shutdown_executor), hermit::RuntimeException);
}

TEST(llm_backend_parameters, performs_backend_api_websocket_handshake_without_http_body)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/ws?clientId=client-1";
    cfg.backend_connection.api_key = "test-key";
    cfg.http_headers = R"({"X-Trace":"trace-1"})";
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
    cfg.http_headers = R"({"Upgrade":"websocket"})";
    EXPECT_THROW(hermit::llm::PerformApiWebsocketHandshake(cfg, executor), std::invalid_argument);
    EXPECT_EQ(handshake_count, 1);
}

TEST(llm_backend_parameters, sends_and_receives_backend_api_websocket_events_through_injected_executor)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = "8000";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/v1/realtime";
    cfg.backend_connection.api_key = "token";
    cfg.http_headers = R"({"X-Proxy-Token":"websocket"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 6;
    cfg.llm.api_websocket_receive_count = 2;
    cfg.llm.api_websocket_messages = { R"({"type":"session.update","model":"asr"})" };
    cfg.llm.api_websocket_binary_files = { "pcm.bin" };
    bool handled{};
    const hermit::public_api::WebsocketExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const std::vector<hermit::public_api::WebsocketMessage>& outgoing, std::size_t receive_count, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.target, "/v1/realtime");
        EXPECT_EQ(request.options.authorization, "Bearer token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "websocket");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 6 });
        ASSERT_EQ(outgoing.size(), 2U);
        EXPECT_EQ(nlohmann::json::parse(outgoing.front().data).at("type"), "session.update");
        EXPECT_FALSE(outgoing.front().binary);
        EXPECT_EQ(outgoing.back().data, (std::string{ "\x00\x01\xFE\xFF", 4 }));
        EXPECT_TRUE(outgoing.back().binary);
        EXPECT_EQ(receive_count, 2U);
        EXPECT_TRUE(handler({ R"({"type":"session.created"})", false }));
        EXPECT_TRUE(handler({ R"({"type":"transcription.done"})", false }));
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [&handled](const hermit::public_api::WebsocketMessage& message)
    {
        EXPECT_FALSE(message.binary);
        handled = true;
        return true;
    } };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "\x00\x01\xFE\xFF", 4 };
    } };
    hermit::llm::PerformApiWebsocket(cfg, executor, reader, handler);
    EXPECT_TRUE(handled);

    cfg.llm.api_websocket_messages = { "[]" };
    EXPECT_THROW(hermit::llm::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
    cfg.llm.api_websocket_messages = { R"({"type":"valid"})" };
    cfg.http_headers = R"({"Upgrade":"websocket"})";
    EXPECT_THROW(hermit::llm::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
}

TEST(llm_backend_parameters, forwards_koboldcpp_legacy_request_and_a1111_catalog_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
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
                R"([{"title":"stable_diffusion","model_name":"stable_diffusion","hash":"8888888888","sha256":"8888888888888888888888888888888888888888888888888888888888888888","filename":"model.safetensors","config":null}])",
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
    cfg.backend_connection.api_key = "server-password";
    cfg.llm.api_options = R"({"text":"hello","max":32})";
    const hermit::public_api::HttpResponseData legacy_response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(legacy_response.status_code, 200);
    EXPECT_EQ(legacy_response.content_type, "application/json");
    EXPECT_EQ(nlohmann::json::parse(legacy_response.body), nlohmann::json::parse(R"({"data":{"seqs":["reply"]}})"));

    cfg.llm.api_method = "GET";
    cfg.backend_connection.api_key.clear();
    cfg.llm.api_options.clear();
    struct CatalogRoute
    {
        std::string path;
        std::string expected_body;
    };
    const std::vector<CatalogRoute> routes{
        { "/sdapi/v1/sd-models",
            R"([{"title":"stable_diffusion","model_name":"stable_diffusion","hash":"8888888888","sha256":"8888888888888888888888888888888888888888888888888888888888888888","filename":"model.safetensors","config":null}])" },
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
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_content_type = "application/json";
    const std::string mp3_bytes{ "\x49\x44\x33", 3 };
    const std::string png_bytes{ "\x89PNG", 4 };
    const std::string audio_multipart{
        "--koboldcpp-audio\r\nContent-Disposition: form-data; name=\"file\"; filename=\"sample.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\nfake-wav-data\r\n--koboldcpp-audio\r\n"
        "Content-Disposition: form-data; name=\"language\"\r\n\r\nen\r\n--koboldcpp-audio--\r\n" };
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
        { "POST", "/api/extra/tokenize", R"({"prompt":"hello"})", true },
        { "POST", "/v1/completion", R"({"model":"m","prompt":"hello"})", true },
        { "POST", "/completions", R"({"model":"m","prompt":"hello"})", true },
        { "POST", "/chat/completions", R"({"model":"m","messages":[{"role":"user","content":"hello"}]})", true },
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
        { "POST", "/images/edits", R"({"image":"aW1hZ2U="})", false },
        { "POST", "/messages", R"({"model":"m","max_tokens":8,"messages":[{"role":"user","content":"hello"}]})", true },
        { "POST", "/api/upload/image", "", false, true },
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
        cfg.llm.api_content_type = alias.is_multipart ? "multipart/form-data; boundary=koboldcpp-audio"
            : (alias.body.empty() ? "" : "application/json");
        cfg.backend_connection.api_key = alias.needs_password ? "server-password" : "";
        const hermit::public_api::HttpExecutor executor{ [&alias, &mp3_bytes, &png_bytes, &audio_multipart](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.target, alias.path);
            EXPECT_EQ(request.method, alias.method == "GET" ? hermit::public_api::HttpMethod::kGet : hermit::public_api::HttpMethod::kPost);
            if (alias.is_multipart) EXPECT_EQ(request.body, audio_multipart);
            else if (alias.body.empty()) EXPECT_TRUE(request.body.empty());
            else EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(alias.body));
            EXPECT_EQ(request.content_type, alias.is_multipart ? "multipart/form-data; boundary=koboldcpp-audio"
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
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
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

TEST(llm_backend_parameters, gets_koboldcpp_cached_image_result_and_validates_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_options = R"({"genkey":"generation-42"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/get_last.json?genkey=generation-42");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_TRUE(request.content_type.empty());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":["aW1hZ2U="],"parameters":{"prompt":"kobold"},"info":"{}","future_field":true})",
            "application/json" };
    } };
    const nlohmann::json result = nlohmann::json::parse(hermit::llm::GetKcImageResult(cfg, executor));
    EXPECT_EQ(result.at("images"), nlohmann::json::array({ "aW1hZ2U=" }));
    EXPECT_TRUE(result.at("future_field").get<bool>());

    for (const std::string& invalid_options : {
        R"({"genkey":""})", R"({"genkey":1})", R"({"genkey":"generation-42","extra":true})" })
    {
        cfg.llm.api_options = invalid_options;
        EXPECT_THROW(hermit::llm::GetKcImageResult(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"genkey":"generation-42"})";

    const hermit::public_api::HttpExecutor malformed_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "[]", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetKcImageResult(cfg, malformed_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor missing_result_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 404, "", "" };
    } };
    EXPECT_THROW(hermit::llm::GetKcImageResult(cfg, missing_result_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, gets_koboldcpp_image_progress_and_validates_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"progress-proxy"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    cfg.llm.api_options = R"({"genkey":"generation-123","skip_current_image":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/sdapi/v1/progress?genkey=generation-123&skip_current_image=false");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "progress-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        return hermit::public_api::HttpResponseData{ 200,
            R"({"progress":0.25,"eta_relative":3.5,"state":{"skipped":false},"current_image":null,"textinfo":"sampling","future_field":true})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::GetKcImageProgress(cfg, executor));
    EXPECT_EQ(response.at("progress"), 0.25);
    EXPECT_EQ(response.at("eta_relative"), 3.5);
    EXPECT_FALSE(response.at("state").at("skipped").get<bool>());
    EXPECT_TRUE(response.at("current_image").is_null());
    EXPECT_EQ(response.at("textinfo"), "sampling");
    EXPECT_TRUE(response.at("future_field").get<bool>());

    cfg.llm.api_options.clear();
    const hermit::public_api::HttpExecutor default_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/sdapi/v1/progress");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"progress":0,"eta_relative":0,"state":{},"current_image":"aW1hZ2U=","textinfo":null})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::GetKcImageProgress(cfg, default_executor));

    for (const std::string& invalid_options : {
        R"([])", R"({"genkey":""})", R"({"genkey":1})", R"({"skip_current_image":"false"})",
        R"({"extra":true})", R"({"genkey":"x","skip_current_image":false,"extra":true})" })
    {
        cfg.llm.api_options = invalid_options;
        EXPECT_THROW(hermit::llm::GetKcImageProgress(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.api_options.clear();

    for (const std::string& invalid_response : {
        R"([])", R"({"eta_relative":0,"state":{}})", R"({"progress":1.1,"eta_relative":0,"state":{}})",
        R"({"progress":0,"eta_relative":-1,"state":{}})", R"({"progress":0,"eta_relative":0,"state":[]})",
        R"({"progress":0,"eta_relative":0,"state":{},"current_image":false})",
        R"({"progress":0,"eta_relative":0,"state":{},"textinfo":1})" })
    {
        const hermit::public_api::HttpExecutor malformed_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::GetKcImageProgress(cfg, malformed_executor), hermit::CommandLineException);
    }
    EXPECT_THROW(hermit::llm::GetKcImageProgress(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, forwards_koboldcpp_xtts_settings_and_legacy_voice_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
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
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    struct RouteCase
    {
        std::string path;
        std::string request_body;
        std::string response_body;
        std::string response_content_type;
        bool is_binary{};
    };
    const std::vector<RouteCase> json_requests{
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
    for (const RouteCase& route : json_requests)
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
    cfg.backend_connection.api_key.clear();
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
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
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
    cfg.backend_connection.api_key.clear();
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
    cfg.backend_connection.api_key = "server-password";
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
    cfg.backend_connection.api_key.clear();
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

TEST(llm_backend_parameters, validates_vllm_openai_completion_and_chat_sse_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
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
        { "/v1/completions",
            R"({"model":"m","prompt":"hello","stream":true,"stream_options":{"include_usage":true,"continuous_usage_stats":true}})",
            { "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1,\"total_tokens\":3}}\r",
                "\n\r\ndata: {\"choices\":[{\"index\":0,\"text\":\"!\",\"finish_reason\":\"stop\"}],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":2,\"total_tokens\":4}}\n\ndata: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":2,\"total_tokens\":4}}\n\ndata: [DONE]\n\n" } },
        { "/v1/chat/completions",
            R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":true,"stream_options":{"include_usage":true}})",
            { "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"world\"},\"finish_reason\":null}]}\n\ndata: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\ndata: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1,\"total_tokens\":3}}\n\ndata: [DONE]\n\n" } }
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
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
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

    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_options = R"({"prompt":"hello","stream":true,"stream_options":{"include_usage":true}})";
    const hermit::public_api::HttpStreamHandler unused_handler{ [](std::string_view) { return true; } };
    const auto expect_invalid_stream = [&cfg, &unused_handler](const std::vector<std::string>& chunks,
        std::string_view content_type = "text/event-stream")
    {
        const hermit::public_api::HttpStreamExecutor executor{ [&chunks, content_type](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
            return hermit::public_api::HttpStreamResponseData{ 200, std::string{ content_type } };
        } };
        EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, unused_handler), hermit::CommandLineException);
    };
    expect_invalid_stream({ "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
        "data: [DONE]\n\n" });
    expect_invalid_stream({ "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":null}]}\n\n",
        "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1,\"total_tokens\":4}}\n\n",
        "data: [DONE]\n\n" });
    expect_invalid_stream({ "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
        "data: [DONE]\n\n" }, "application/json");
    cfg.llm.api_options = R"({"prompt":"hello","stream":false})";
    bool executor_called{};
    const hermit::public_api::HttpStreamExecutor invalid_request_executor{ [&executor_called](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        executor_called = true;
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_request_executor, unused_handler), hermit::CommandLineException);
    EXPECT_FALSE(executor_called);
}

TEST(llm_backend_parameters, streams_lmstudio_rest_v0_completion_routes_with_openai_sse_validation)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.backend_connection.api_key = "lm-studio-token";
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
        { "/api/v0/completions", R"({"model":"m","prompt":"hello","stream":true})",
            { "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"text\":\"!\",\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n" } },
        { "/api/v0/chat/completions", R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":true})",
            { "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"world\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n" } }
    };
    for (const StreamCase& route : routes)
    {
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        std::string received{};
        const hermit::public_api::HttpStreamExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer lm-studio-token");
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
        std::string expected{};
        for (const std::string& chunk : route.chunks) expected += chunk;
        EXPECT_EQ(response.content_type, "text/event-stream; charset=utf-8");
        EXPECT_EQ(received, expected);
    }

    cfg.llm.api_path = "/api/v0/chat/completions";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":true})";
    const hermit::public_api::HttpStreamHandler unused_handler{ [](std::string_view) { return true; } };
    const hermit::public_api::HttpStreamExecutor invalid_stream_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_stream_executor, unused_handler), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_llama_cpp_unversioned_openai_sse_aliases)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    struct StreamCase
    {
        std::string path;
        std::string request_body;
        std::vector<std::string> chunks;
    };
    const std::vector<StreamCase> routes{
        { "/completions?model=small", R"({"prompt":"hello","stream":true})",
            { "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"text\":\"!\",\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n" } },
        { "/chat/completions?model=small", R"({"messages":[{"role":"user","content":"hello"}],"stream":true})",
            { "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n" } }
    };
    for (const StreamCase& route : routes)
    {
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        std::string received{};
        const hermit::public_api::HttpStreamExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            for (const std::string& chunk : route.chunks) EXPECT_TRUE(stream_handler(chunk));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
        std::string expected{};
        for (const std::string& chunk : route.chunks) expected += chunk;
        EXPECT_EQ(response.content_type, "text/event-stream; charset=utf-8");
        EXPECT_EQ(received, expected);
    }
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

TEST(llm_backend_parameters, streams_koboldcpp_openai_routes_with_their_sse_framing)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"streaming"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    struct StreamCase
    {
        std::string path;
        std::string request_body;
        std::vector<std::string> chunks;
    };
    const std::vector<StreamCase> routes{
        { "/v1/completions", R"({"model":"kcpp","prompt":"hello","stream":true})",
            { "data: {\"id\":\"cmpl-1\",\"object\":\"text_completion\",\"choices\":[{\"text\":\" world\",\"index\":0,\"finish_reason\":null}]}\n\n",
                "data: [DONE]\n\n" } },
        { "/v1/chat/completions", R"({"model":"kcpp","messages":[{"role":"user","content":"hello"}],"stream":true})",
            { "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"delta\":{\"content\":\"world\"},\"index\":0,\"finish_reason\":null}]}\n\n",
                "data: [DONE]\n\n" } },
        { "/chat/completions", R"({"model":"kcpp","messages":[{"role":"user","content":"hello"}],"stream":true})",
            { "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"delta\":{\"content\":\"world\"},\"index\":0,\"finish_reason\":null}]}\n\n",
                "data: [DONE]\n\n" } },
        { "/v1/responses", R"({"model":"kcpp","input":"hello","stream":true})",
            { "event: response.created\ndata: {\"type\":\"response.created\"}\n\n",
                "event: response.output_text.delta\ndata: {\"type\":\"response.output_text.delta\",\"delta\":\"world\"}\n\n",
                "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" } }
    };
    for (const StreamCase& route : routes)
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
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "streaming");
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

TEST(llm_backend_parameters, forwards_koboldcpp_a1111_comfyui_and_xtts_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key.clear();
    cfg.llm.api_content_type = "application/json";
    struct PublicPostRoute
    {
        std::string path;
        std::string request_body;
        std::string response_body;
        std::string response_content_type;
    };
    const std::string xtts_wav_response{ "RIFF\x04\0\0\0WAVE", 12 };
    const std::vector<PublicPostRoute> public_post_routes{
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
    for (const PublicPostRoute& route : public_post_routes)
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
    cfg.backend_connection.api_key = "server-password";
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
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = "5000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/chat/completions";
    cfg.llm.api_options = R"({"model":"loaded","messages":[{"role":"user","content":"hello"}],"stream":true,"stream_options":{"include_usage":true}})";
    cfg.llm.api_content_type = "application/json; charset=utf-8";
    cfg.backend_connection.api_key = "test-key";
    cfg.http_headers = R"({"X-Trace":"trace-1"})";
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
        EXPECT_EQ(request.content_type, "application/json; charset=utf-8");
        const nlohmann::json body = nlohmann::json::parse(request.body);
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

TEST(llm_backend_parameters, validates_openai_chat_tool_call_stream_deltas_and_preserves_chunks)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/chat/completions";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"model":"tool-model","messages":[{"role":"user","content":"weather in Tokyo"}],"tools":[{"type":"function","function":{"name":"get_weather","parameters":{"type":"object"}}}],"tool_choice":"auto","stream":true})";
    const std::vector<std::string> chunks{
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_1\",\"type\":\"function\",\"function\":{\"name\":\"get_weather\",\"arguments\":\"{\\\"city\\\":\"}}]},\"finish_reason\":null}]}\n\n",
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"Tokyo\\\"}\"}}]},\"finish_reason\":null}]}\n\n",
        "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n",
        "data: [DONE]\n\n"
    };
    std::string received{};
    const hermit::public_api::HttpStreamExecutor executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        for (const std::string& chunk : chunks) EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    EXPECT_EQ(hermit::llm::StreamApiRequest(cfg, executor, handler).content_type, "text/event-stream");
    EXPECT_EQ(received, chunks[0] + chunks[1] + chunks[2] + chunks[3]);
}

TEST(llm_backend_parameters, rejects_malformed_openai_chat_tool_call_stream_deltas)
{
    const std::vector<std::string> invalid_events{
        R"(data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":-1,"function":{"name":"f"}}]},"finish_reason":null}]})" "\n\n",
        R"(data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"function":{"arguments":{"not":"a fragment"}}}]},"finish_reason":null}]})" "\n\n"
    };
    for (const std::string& event : invalid_events)
    {
        hermit::Config cfg{};
        cfg.llm.backend_name = "vllm";
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = "/v1/chat/completions";
        cfg.llm.api_options = R"({"model":"tool-model","messages":[{"role":"user","content":"call a tool"}],"stream":true})";
        const hermit::public_api::HttpStreamExecutor executor{ [&event](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            EXPECT_TRUE(handler(event));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
        EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, forwards_textgen_chat_tool_calls_and_tool_stream_deltas_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/chat/completions";
    cfg.backend_connection.api_key = "test-token";
    cfg.llm.api_options = R"({"model":"loaded","messages":[{"role":"user","content":"weather in Tokyo"},{"role":"assistant","content":null,"tool_calls":[{"id":"call_previous","type":"function","function":{"name":"get_weather","arguments":"{\"city\":\"Tokyo\"}"}}]},{"role":"tool","tool_call_id":"call_previous","name":"get_weather","content":"Sunny"}],"tools":[{"type":"function","function":{"name":"get_weather","description":"Get weather","parameters":{"type":"object","properties":{"city":{"type":"string"}},"required":["city"]}}}],"tool_choice":{"type":"function","function":{"name":"get_weather"}}})";
    const nlohmann::json request_body = nlohmann::json::parse(cfg.llm.api_options);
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

    nlohmann::json stream_request_body = request_body ;
    stream_request_body["stream"] = true;
    cfg.llm.api_options = stream_request_body.dump();
    cfg.llm.api_content_type = "application/json";
    const std::vector<std::string> chunks{
        "data: {\"id\":\"chatcmpl-tools\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_1\",\"type\":\"function\",\"function\":{\"name\":\"get_weather\",\"arguments\":\"{\\\"city\\\":\"}}]},\"finish_reason\":null}]}\n\n",
        "data: {\"id\":\"chatcmpl-tools\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"Tokyo\\\"}\"}}]},\"finish_reason\":null}]}\n\n",
        "data: {\"id\":\"chatcmpl-tools\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n",
        "data: [DONE]\n\n"
    };
    std::string expected_stream;
    for (const std::string& chunk : chunks) expected_stream += chunk;
    std::string received;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&chunks, &stream_request_body](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(nlohmann::json::parse(request.body), stream_request_body);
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
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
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
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = "5000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_options = R"({"model":"loaded","prompt":"hello","stream":true,"stream_options":{"include_usage":true}})";
    cfg.llm.api_content_type = "application/json";
    cfg.backend_connection.api_key = "api-key";
    cfg.http_headers = R"({"X-Proxy-Token":"generate"})";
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
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("stream"), true);
        EXPECT_EQ(body.at("stream_options").at("include_usage"), true);
        EXPECT_EQ(request.options.authorization, "Bearer api-key");
        EXPECT_EQ(request.headers.count("X-Proxy-Token"), 1U);
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "generate");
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

TEST(llm_backend_parameters, rejects_textgen_openai_completion_stream_without_done)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = "5000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_options = R"({"model":"loaded","prompt":"hello","stream":true})";
    cfg.llm.api_content_type = "application/json";
    const std::string chunk{
        "data: {\"id\":\"cmpl-1\",\"object\":\"text_completion\",\"created\":1,\"model\":\"loaded\",\"choices\":[{\"text\":\"hello\",\"index\":0,\"finish_reason\":null}]}\n\n" };
    const hermit::public_api::HttpStreamExecutor executor{ [&chunk](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler), hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_continuous_usage_for_backends_without_documented_support)
{
    hermit::Config cfg{};
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"prompt":"hello","stream":true,"stream_options":{"include_usage":true,"continuous_usage_stats":true}})";
    const std::vector<std::string> backends{ "text-generation-webui", "lm-studio", "ollama" };
    for (const std::string& backend : backends)
    {
        cfg.llm.backend_name = backend;
        bool executor_called{};
        const hermit::public_api::HttpStreamExecutor executor{ [&executor_called](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler&)
        {
            executor_called = true;
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
        EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler), hermit::CommandLineException) << backend;
        EXPECT_FALSE(executor_called) << backend;
    }
}

TEST(llm_backend_parameters, forwards_continuous_usage_extension_for_koboldcpp_and_llama_cpp)
{
    hermit::Config cfg{};
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"prompt":"hello","stream":true,"stream_options":{"include_usage":true,"continuous_usage_stats":true}})";
    for (const std::string& backend : { "koboldcpp", "llama-cpp" })
    {
        cfg.llm.backend_name = backend;
        bool executor_called{};
        const hermit::public_api::HttpStreamExecutor executor{ [&executor_called](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            executor_called = true;
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_TRUE(body.at("stream_options").at("continuous_usage_stats").get<bool>());
            EXPECT_TRUE(stream_handler("data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":\"stop\"}]}\n\n"));
            EXPECT_TRUE(stream_handler("data: {\"choices\":[],\"usage\":{\"prompt_tokens\":1,\"completion_tokens\":1,\"total_tokens\":2}}\n\n"));
            EXPECT_TRUE(stream_handler("data: [DONE]\n\n"));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
        EXPECT_NO_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler)) << backend;
        EXPECT_TRUE(executor_called) << backend;
    }
}

TEST(llm_backend_parameters, accepts_nullable_openai_stream_usage_options)
{
    hermit::Config cfg{};
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"prompt":"hello","stream":true,"stream_options":{"include_usage":null,"continuous_usage_stats":null}})";
    for (const std::string& backend : { "text-generation-webui", "vllm" })
    {
        cfg.llm.backend_name = backend;
        bool executor_called{};
        const hermit::public_api::HttpStreamExecutor executor{ [&executor_called](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            executor_called = true;
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_TRUE(body.at("stream_options").at("include_usage").is_null());
            EXPECT_TRUE(body.at("stream_options").at("continuous_usage_stats").is_null());
            EXPECT_TRUE(stream_handler("data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":\"stop\"}]}\n\n"));
            EXPECT_TRUE(stream_handler("data: [DONE]\n\n"));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
        EXPECT_NO_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler)) << backend;
        EXPECT_TRUE(executor_called) << backend;
    }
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
    cfg.http_headers = R"({"Host":"remote.example"})";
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
    cfg.backend_connection.host = "embedding-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "embed-model";
    cfg.llm.prompt = "text to embed";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.backend_connection.api_key = "secret-token";
    cfg.http_headers = R"({"X-Proxy-Token":"embedding"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "embedding-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/embeddings");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "embedding");
        EXPECT_EQ(request.options.authorization, "Bearer secret-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), "text to embed");
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"embed-model","usage":{"prompt_tokens":2,"total_tokens":2}})",
            "application/json" };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor),
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"embed-model","usage":{"prompt_tokens":2,"total_tokens":2}})");

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[],"model":"embed-model","usage":{"prompt_tokens":0,"total_tokens":0}})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, invalid_executor), hermit::CommandLineException);

    cfg.llm.embedding_options = R"({"encoding_format":"base64"})";
    const std::string base64_response{
        R"({"object":"list","data":[{"object":"embedding","embedding":"AAAAAA==","index":0}],"model":"embed-model","usage":{"prompt_tokens":2,"total_tokens":2}})" };
    const hermit::public_api::HttpExecutor base64_executor{ [&base64_response](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("encoding_format"), "base64");
        return hermit::public_api::HttpResponseData{ 200, base64_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, base64_executor), base64_response);

    cfg.llm.embedding_options.clear();
    cfg.llm.prompt.clear();
    cfg.llm.embedding_token_ids = "[[11,12],[21,22,23]]";
    const std::string token_id_response{
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0},{"object":"embedding","embedding":[0.2],"index":1}],"model":"embed-model","usage":{"prompt_tokens":5,"total_tokens":5}})" };
    const hermit::public_api::HttpExecutor token_id_executor{ [&token_id_response](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ nlohmann::json::array({ 11, 12 }),
            nlohmann::json::array({ 21, 22, 23 }) }));
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        return hermit::public_api::HttpResponseData{ 200, token_id_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, token_id_executor), token_id_response);

    cfg.llm.embedding_inputs = { "conflicting text" };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, token_id_executor), hermit::CommandLineException);

    cfg.llm.embedding_inputs.clear();
    cfg.llm.embedding_token_ids.clear();
    const nlohmann::json messages = nlohmann::json::parse(
        R"([{"role":"user","content":[{"type":"image_url","image_url":{"url":"data:image/png;base64,AA=="}},{"type":"text","text":"Describe this image"}]}])");
    cfg.llm.embedding_options = nlohmann::json{ { "input", messages }, { "dimensions", 128 } }.dump();
    const hermit::public_api::HttpExecutor multimodal_executor{ [&messages](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), messages);
        EXPECT_EQ(body.at("dimensions"), 128);
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_FALSE(body.contains("messages"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"embed-model","usage":{"prompt_tokens":3,"total_tokens":3}})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_executor));

    cfg.llm.prompt = "conflicting typed text";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_executor), hermit::CommandLineException);
    cfg.llm.prompt.clear();
    cfg.llm.embedding_inputs = { "conflicting batch text" };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_executor), hermit::CommandLineException);
    cfg.llm.embedding_inputs.clear();
    cfg.llm.embedding_token_ids = "[11,12]";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_executor), hermit::CommandLineException);

}

TEST(llm_backend_parameters, creates_llama_cpp_multimodal_openai_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "embedding-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.model = "vision-embed-model";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.embedding_options = R"({"input":[{"content":[{"type":"image_url","image_url":{"url":"data:image/png;base64,AA=="}},{"type":"text","text":"describe this image"},{"type":"input_audio","input_audio":{"data":"AQID"}},{"type":"input_video","input_video":{"url":"data:video/mp4;base64,BAUG"}}]}]})";
    cfg.backend_connection.api_key = "router-token";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/embeddings");
        EXPECT_EQ(request.options.authorization, "Bearer router-token");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "vision-embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_EQ(body.at("input").size(), 1);
        EXPECT_EQ(body.at("input").at(0).at("content").at(0).at("type"), "image_url");
        EXPECT_EQ(body.at("input").at(0).at("content").at(1).at("text"), "describe this image");
        EXPECT_EQ(body.at("input").at(0).at("content").at(2).at("input_audio").at("data"), "AQID");
        EXPECT_EQ(body.at("input").at(0).at("content").at(3).at("input_video").at("url"), "data:video/mp4;base64,BAUG");
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"embedding":[0.1]}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), R"({"data":[{"embedding":[0.1]}]})");

    cfg.llm.embedding_options = R"({"input":[{"content":[]}]})";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_llama_cpp_native_and_token_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.port = "8080";
    cfg.llm.model = "embed-model";
    cfg.llm.prompt = "text to embed";
    cfg.llm.embedding_target = "/embedding";
    cfg.llm.embedding_options = R"({"embd_normalize":2})";
    const hermit::public_api::HttpExecutor native_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/embedding");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("content"), "text to embed");
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("embd_normalize"), 2);
        EXPECT_FALSE(body.contains("input"));
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200, R"({"embedding":[0.1,0.2]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, native_executor), R"({"embedding":[0.1,0.2]})");

    cfg.llm.prompt.clear();
    cfg.llm.embedding_options = R"({"content":{"prompt_string":"<__media__> Describe this image","multimodal_data":["AA=="]},"embd_normalize":2})";
    const hermit::public_api::HttpExecutor native_multimodal_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("content").at("prompt_string"), "<__media__> Describe this image");
        EXPECT_EQ(body.at("content").at("multimodal_data"), nlohmann::json::array({ "AA==" }));
        EXPECT_EQ(body.at("embd_normalize"), 2);
        EXPECT_FALSE(body.contains("input"));
        return hermit::public_api::HttpResponseData{ 200, R"({"embedding":[0.3]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, native_multimodal_executor), R"({"embedding":[0.3]})");

    cfg.llm.prompt.clear();
    cfg.llm.embedding_options.clear();
    cfg.llm.embedding_inputs = { "first", "second" };
    cfg.llm.embedding_target = "/embeddings";
    const hermit::public_api::HttpExecutor token_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json({ "first", "second" }));
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        return hermit::public_api::HttpResponseData{ 200, R"([{"index":0,"embedding":[[0.1],[0.2]]}])", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, token_executor), R"([{"index":0,"embedding":[[0.1],[0.2]]}])");
}

TEST(llm_backend_parameters, creates_lmstudio_legacy_rest_v0_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.backend_connection.host = "lm-studio-host";
    cfg.backend_connection.port = "1234";
    cfg.llm.model = "text-embedding-nomic-embed-text-v1.5";
    cfg.llm.prompt = "Some text to embed";
    cfg.llm.embedding_inputs = { "Some text to embed" };
    cfg.llm.embedding_target = "/api/v0/embeddings";
    cfg.backend_connection.api_key = "test-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::string response{ R"({"object":"list","data":[{"object":"embedding","embedding":[-0.0167,0.0284,-0.1407],"index":0}],"model":"text-embedding-nomic-embed-text-v1.5@q4_k_m","usage":{"prompt_tokens":0,"total_tokens":0}})" };
    const hermit::public_api::HttpExecutor executor{ [&response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/v0/embeddings");
        EXPECT_EQ(request.host, "lm-studio-host");
        EXPECT_EQ(request.port, "1234");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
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
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.port = "5000";
    cfg.llm.model = "unused-model-field";
    cfg.llm.prompt = "text to embed";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.backend_connection.api_key = "api-token";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.port, "5000");
        EXPECT_EQ(request.target, "/v1/embeddings");
        EXPECT_EQ(request.options.authorization, "Bearer api-token");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), "text to embed");
        EXPECT_FALSE(body.contains("model"));
        EXPECT_EQ(body.at("encoding_format"), "float");
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"embedding":[0.1]}]})", "application/json" };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), R"({"data":[{"embedding":[0.1]}]})");

    cfg.llm.embedding_options = R"({"encoding_format":"base64"})";
    const std::string base64_response{ R"({"object":"list","data":[{"object":"embedding","embedding":"AAAAAA==","index":0}],"model":"sentence-transformers/all-mpnet-base-v2","usage":{"prompt_tokens":0,"total_tokens":0}})" };
    const hermit::public_api::HttpExecutor base64_executor{ [&base64_response](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("encoding_format"), "base64");
        EXPECT_EQ(body.at("input"), "text to embed");
        EXPECT_FALSE(body.contains("model"));
        return hermit::public_api::HttpResponseData{ 200, base64_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, base64_executor), base64_response);
}

TEST(llm_backend_parameters, creates_textgen_embeddings_from_token_id_inputs)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.port = "5000";
    cfg.llm.embedding_target = "/v1/embeddings";

    for (const auto& [token_ids, expected_input] : std::vector<std::pair<std::string, nlohmann::json>>{
        { "[11,12,13]", nlohmann::json::array({ 11, 12, 13 }) },
        { "[[11,12],[21,22,23]]", nlohmann::json::array({ nlohmann::json::array({ 11, 12 }),
            nlohmann::json::array({ 21, 22, 23 }) }) } })
    {
        cfg.llm.embedding_token_ids = token_ids;
        const hermit::public_api::HttpExecutor executor{ [&expected_input](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/v1/embeddings");
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at("input"), expected_input);
            EXPECT_FALSE(body.contains("model"));
            EXPECT_EQ(body.at("encoding_format"), "float");
            return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"embedding":[0.1]}]})", "application/json" };
        } };

        EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), R"({"data":[{"embedding":[0.1]}]})");
    }
}

TEST(llm_backend_parameters, rejects_invalid_embedding_token_id_inputs)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.port = "5000";
    cfg.llm.embedding_target = "/v1/embeddings";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid embedding input must be rejected before sending a request";
        return hermit::public_api::HttpResponseData{};
    } };

    for (const std::string invalid_input : { "not-json", "[]", "[1,\"two\"]", "[-1]", "[[1,-2]]", "[[1],[]]", "[[],[2]]" })
    {
        cfg.llm.embedding_token_ids = invalid_input;
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException) << invalid_input;
    }

    cfg.llm.embedding_token_ids = "[1,2]";
    cfg.llm.prompt = "text input";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);

    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "embed-model";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.prompt.clear();
    for (const std::string invalid_input : { "[-1]", "[[1,-2]]" })
    {
        cfg.llm.embedding_token_ids = invalid_input;
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException) << invalid_input;
    }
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

    for (const std::string invalid_response : {
        R"({"embeddings":[[0.2]]})",
        R"({"model":"embeddinggemma","embeddings":[]})",
        R"({"model":"embeddinggemma","embeddings":[["invalid"]]})",
        R"({"model":"embeddinggemma","embeddings":[[0.2]],"total_duration":-1})" })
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
    cfg.llm.embedding_options = R"({"input":[{"text":"describe this","image":"iVBORw0KGgo="},{"audio":"UklGRg=="},"plain text"],"truncate":false,"dimensions":256})";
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
        EXPECT_EQ(body.at("dimensions"), 256);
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

TEST(llm_backend_parameters, creates_koboldcpp_native_and_openai_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.llm.model = "koboldcpp/embed-model";
    cfg.llm.prompt = "single input";
    cfg.llm.embedding_target = "/api/extra/embeddings";
    const std::string native_response{ R"({"object":"list","data":[{"object":"embedding","embedding":[0.1,0.2],"index":0}],"model":"embed-model","usage":{"prompt_tokens":2,"total_tokens":2}})" };
    const hermit::public_api::HttpExecutor native_executor{ [&native_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/extra/embeddings");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), "single input");
        EXPECT_EQ(body.at("model"), "koboldcpp/embed-model");
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200, native_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, native_executor), native_response);

    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.prompt.clear();
    cfg.llm.embedding_inputs = { "first", "second" };
    const std::string openai_response{ R"({"object":"list","data":[{"object":"embedding","embedding":[0.3,0.4],"index":0},{"object":"embedding","embedding":[0.5,0.6],"index":1}],"model":"koboldcpp/embed-model","usage":{"prompt_tokens":4,"total_tokens":4}})" };
    const hermit::public_api::HttpExecutor openai_executor{ [&openai_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/embeddings");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first", "second" }));
        EXPECT_EQ(body.at("model"), "koboldcpp/embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        return hermit::public_api::HttpResponseData{ 200, openai_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, openai_executor), openai_response);

    cfg.llm.embedding_inputs.clear();
    cfg.llm.embedding_options = R"({"input":[{"content":[{"type":"text","text":"multimodal input"}]}]})";
    const hermit::public_api::HttpExecutor multimodal_openai_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input").at(0).at("content").at(0).at("text"), "multimodal input");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"koboldcpp/embed-model","usage":{"prompt_tokens":1,"total_tokens":1}})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_openai_executor));

    cfg.llm.embedding_inputs = { "first", "second" };
    cfg.llm.embedding_options = R"({"encoding_format":"base64"})";
    const std::string base64_response{
        R"({"object":"list","data":[{"object":"embedding","embedding":"AAAAAA==","index":0},{"object":"embedding","embedding":"AACAPw==","index":1}],"model":"koboldcpp/embed-model","usage":{"prompt_tokens":4,"total_tokens":4}})" };
    const hermit::public_api::HttpExecutor base64_executor{ [&base64_response](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first", "second" }));
        EXPECT_EQ(body.at("encoding_format"), "base64");
        return hermit::public_api::HttpResponseData{ 200, base64_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, base64_executor), base64_response);

    const hermit::public_api::HttpExecutor mismatched_format_executor{ [&openai_response](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, openai_response, "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, mismatched_format_executor), hermit::CommandLineException);

    cfg.llm.embedding_target = "/api/embed";
    cfg.llm.embedding_options = R"({"dimensions":2})";
    const std::string ollama_compatible_response{
        R"({"model":"koboldcpp/embed-model","embeddings":[[0.1,0.2],[0.3,0.4]],"total_duration":12,"prompt_eval_count":4})" };
    const hermit::public_api::HttpExecutor ollama_compatible_executor{ [&ollama_compatible_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/embed");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first", "second" }));
        EXPECT_EQ(body.at("model"), "koboldcpp/embed-model");
        EXPECT_EQ(body.at("dimensions"), 2);
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200, ollama_compatible_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, ollama_compatible_executor), ollama_compatible_response);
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
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json({ "first", "second" }));
        EXPECT_EQ(body.at("model"), "embeddinggemma");
        EXPECT_FALSE(body.at("truncate"));
        EXPECT_EQ(body.at("dimensions"), 256);
        EXPECT_EQ(body.at("keep_alive"), "5m");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"embeddinggemma","embeddings":[[0.1],[0.2]],"total_duration":2,"load_duration":1,"prompt_eval_count":2})",
            "application/json" };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor),
        R"({"model":"embeddinggemma","embeddings":[[0.1],[0.2]],"total_duration":2,"load_duration":1,"prompt_eval_count":2})");

    for (const std::string invalid_response : {
        R"({"model":"embeddinggemma","embeddings":[[0.1]]})",
        R"({"model":"embeddinggemma","embeddings":[[0.1],[0.2,0.3]]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, embedding_options_must_be_object_and_cannot_replace_required_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "embed-model";
    cfg.llm.embedding_options = R"({"input":"override"})";
    bool request_sent{};
    const hermit::public_api::HttpExecutor executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"embed-model","usage":{"prompt_tokens":1,"total_tokens":1}})" };
    } };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    EXPECT_FALSE(request_sent);

    cfg.llm.embedding_options = R"({"input":[{"content":[{"type":"text","text":"multimodal"}]}]})";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    EXPECT_FALSE(request_sent);

    cfg.llm.embedding_options = R"({"model":"override-model"})";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    EXPECT_FALSE(request_sent);

    cfg.llm.embedding_options = "[]";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    EXPECT_FALSE(request_sent);
}

TEST(llm_backend_parameters, tokenizes_with_llama_cpp_options_auth_and_timeouts)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "token-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.tokenize_target = "/tokenize";
    cfg.llm.prompt = "hello";
    cfg.backend_connection.api_key = "token-key";
    cfg.http_headers = R"({"X-Proxy-Token":"token-proxy"})";
    cfg.llm.tokenize_options = R"({"add_special":true,"parse_special":false,"with_pieces":true})";
    cfg.timeout_connect = 4;
    cfg.timeout_request = 12;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tokenize");
        EXPECT_EQ(request.options.authorization, "Bearer token-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 4 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 12 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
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
    cfg.llm.detokenize_target = "/detokenize";
    cfg.llm.token_ids = { 1, 2, 3 };
    cfg.http_headers = R"({"X-Proxy-Token":"token-proxy"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/detokenize");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        const nlohmann::json body = nlohmann::json::parse(request.body);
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
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"use_cache":false})";
    cfg.llm.token_ids = { 1, 2 };
    cfg.backend_connection.api_key = "password";
    cfg.http_headers = R"({"X-Proxy-Token":"token-proxy"})";
    cfg.timeout_connect = 1;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor tokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/tokencount");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 1 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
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
        EXPECT_EQ(request.target, "/api/extra/detokenize");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 1 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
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

TEST(llm_backend_parameters, tokenizes_and_detokenizes_with_vllm_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "served-model";
    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"add_special_tokens":false,"return_token_strs":true})";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"token-proxy"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor tokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tokenize");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "served-model");
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_FALSE(body.at("add_special_tokens").get<bool>());
        EXPECT_TRUE(body.at("return_token_strs").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"count":2,"max_model_len":4096,"tokens":[1,2],"token_strs":["hello"," world"]})", "application/json" };
    } };
    EXPECT_NE(hermit::llm::Tokenize(cfg, tokenize_executor).find("token_strs"), std::string::npos);

    cfg.llm.prompt.clear();
    cfg.llm.tokenize_options = R"({"messages":[{"role":"system","content":"Be concise."},{"role":"user","content":[{"type":"text","text":"Hello"}]}],"add_generation_prompt":false,"chat_template_kwargs":{"enable_thinking":false},"return_token_strs":true})";
    const hermit::public_api::HttpExecutor chat_tokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "served-model");
        EXPECT_FALSE(body.contains("prompt"));
        EXPECT_EQ(body.at("messages").size(), 2);
        EXPECT_EQ(body.at("messages").at(1).at("content").at(0).at("text"), "Hello");
        EXPECT_FALSE(body.at("add_generation_prompt").get<bool>());
        EXPECT_FALSE(body.at("chat_template_kwargs").at("enable_thinking").get<bool>());
        EXPECT_TRUE(body.at("return_token_strs").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"count":2,"max_model_len":4096,"tokens":[1,2],"token_strs":["Hello"," world"]})", "application/json" };
    } };
    EXPECT_NE(hermit::llm::Tokenize(cfg, chat_tokenize_executor).find("token_strs"), std::string::npos);

    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"add_special_tokens":false,"return_token_strs":true})";

    for (const std::string& response_body : std::vector<std::string>{
        R"({"count":3,"max_model_len":4096,"tokens":[1,2]})",
        R"({"count":2,"max_model_len":4096,"tokens":[1,-2]})",
        R"({"count":2,"max_model_len":4096,"tokens":[1,2],"token_strs":["one",3]})",
        R"({"count":2,"max_model_len":0,"tokens":[1,2]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::Tokenize(cfg, invalid_executor), hermit::CommandLineException) << response_body;
    }
    cfg.llm.tokenize_options = R"({"return_token_strs":"yes"})";
    EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
    cfg.llm.tokenize_options = R"({"prompt":"override"})";
    EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
    cfg.llm.prompt.clear();
    for (const std::string& invalid_messages : std::vector<std::string>{ R"({"messages":[]})", R"({"messages":[{"content":"missing role"}]})" })
    {
        cfg.llm.tokenize_options = invalid_messages;
        EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
    }
    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"add_special_tokens":true,"return_token_strs":true})";

    cfg.llm.token_ids = { 1, 2 };
    const hermit::public_api::HttpExecutor detokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/detokenize");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "served-model");
        EXPECT_EQ(body.at("tokens"), nlohmann::json({ 1, 2 }));
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":"hello world"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Detokenize(cfg, detokenize_executor), R"({"prompt":"hello world"})");

    const hermit::public_api::HttpExecutor malformed_detokenize_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"hello world"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::Detokenize(cfg, malformed_detokenize_executor), hermit::CommandLineException);

    cfg.llm.token_ids = { -1 };
    EXPECT_THROW(hermit::llm::Detokenize(cfg, detokenize_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, converts_koboldcpp_json_schema_to_grammar)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "password";
    cfg.http_headers = R"({"X-Proxy-Token":"grammar"})";
    cfg.kc.json_to_grammar_options = R"({"schema":{"type":"object","properties":{"answer":{"type":"string"}}}})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/json_to_grammar");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "grammar");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("schema").at("type"), "object");
        return hermit::public_api::HttpResponseData{ 200, R"({"grammar":"root ::= \"ok\""})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ConvertKcJsonToGrammar(cfg, executor), R"({"grammar":"root ::= \"ok\""})");

    cfg.kc.json_to_grammar_options = R"({"definition":{}})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "missing JSON schema must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::ConvertKcJsonToGrammar(cfg, unused_executor), hermit::CommandLineException);

    cfg.kc.json_to_grammar_options = R"({"schema":[]})";
    EXPECT_THROW(hermit::llm::ConvertKcJsonToGrammar(cfg, unused_executor), hermit::CommandLineException);
    cfg.kc.json_to_grammar_options = R"({"schema":{}})";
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
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "password";
    cfg.http_headers = R"({"X-Proxy-Token":"kobold-generation"})";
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
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "kobold-generation");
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

    cfg.kc.generation_action = "check";
    const hermit::public_api::HttpExecutor check_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/generate/check");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("genkey"), "request-1");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "kobold-generation");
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
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "kobold-generation");
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageKcGeneration(cfg, check_get_executor), R"({"results":[]})");

    cfg.kc.generation_action = "abort";
    cfg.llm.api_options = R"({"prompt":"hello","max_length":12,"genkey":"request-1"})";
    const hermit::public_api::HttpExecutor abort_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/abort");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("genkey"), "request-1");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "kobold-generation");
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
    cfg.llm.backend_name = "koboldcpp";
    cfg.kc.generation_action = "logprobs";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "secret";
    cfg.http_headers = R"({"X-Proxy-Token":"kobold-generation"})";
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
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "kobold-generation");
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

    cfg.llm.api_options.clear();
    for (const std::string& response_body : std::vector<std::string>{ "[]", R"({"logprobs":[]})", R"({"logprobs":"none"})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [&response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ManageKcGeneration(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, encodes_and_decodes_text_generation_web_ui_tokens)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "text-generation-webui-host";
    cfg.backend_connection.port = "5000";
    cfg.llm.prompt = "hello";
    cfg.backend_connection.api_key = "text-generation-webui-key";
    cfg.http_headers = R"({"X-Proxy-Token":"token-proxy"})";
    cfg.llm.token_ids = { 7, 8 };
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor encode_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/internal/encode");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer text-generation-webui-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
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
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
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
    parameters.common.explicitly_set_fields = { "max_tokens", "temperature", "top_p", "stop" };

    const nlohmann::json completion = parameters.GetRequestForCompletions("prompt", 20) ;
    EXPECT_EQ(completion.at("model"), "local-model");
    EXPECT_EQ(completion.at("prompt"), "prompt");
    EXPECT_EQ(completion.at("max_tokens"), 20);
    EXPECT_EQ(completion.at("seed"), 12);
    EXPECT_EQ(completion.at("stop").at(0), "END");
    EXPECT_FALSE(completion.contains("stop_sequence"));
    EXPECT_EQ(parameters.ParseResponseForCompletions(R"({"choices":[{"text":"answer"}]})"), "answer");

    const nlohmann::json count = parameters.GetRequestForTokenCount("prompt") ;
    EXPECT_EQ(count.at("max_tokens"), 0);
    EXPECT_TRUE(count.at("echo"));
    EXPECT_EQ(parameters.ParseResponseForTokenCount(R"({"usage":{"prompt_tokens":5}})"), 5);

    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} });
    const nlohmann::json chat = parameters.GetRequestForChatCompletions(messages) ;
    EXPECT_EQ(chat.at("model"), "local-model");
    EXPECT_EQ(chat.at("messages"), messages);
    EXPECT_FALSE(chat.contains("stop_sequence"));
    EXPECT_EQ(parameters.ParseResponseForChatCompletions(R"({"choices":[{"message":{"content":"reply"}}]})"), "reply");
}

TEST(llm_backend_parameters, omits_unspecified_server_default_textgen_fields)
{
    hermit::TgParameters parameters;
    const nlohmann::json completion = parameters.GetRequestForCompletions("prompt", 16);
    const nlohmann::json messages = nlohmann::json::array({ { { "role", "user" }, { "content", "hello" } } });
    const nlohmann::json chat = parameters.GetRequestForChatCompletions(messages);
    for (const auto* field : { "temperature", "top_p", "top_k", "frequency_penalty", "presence_penalty",
             "repetition_penalty", "encoder_repetition_penalty", "no_repeat_ngram_size", "repetition_penalty_range",
             "penalty_alpha", "dynamic_temperature", "dynatemp_low", "dynatemp_high", "dynatemp_exponent",
             "smoothing_factor", "min_p", "typical_p", "xtc_threshold", "tfs", "top_a", "top_n_sigma",
             "dry_multiplier", "mirostat_mode", "guidance_scale", "stop" })
    {
        EXPECT_FALSE(completion.contains(field)) << field;
        EXPECT_FALSE(chat.contains(field)) << field;
    }

    parameters.common.temperature = 1.0;
    parameters.common.explicitly_set_fields = { "temperature" };
    const nlohmann::json explicit_default = parameters.GetRequestForCompletions("prompt", 16);
    EXPECT_DOUBLE_EQ(explicit_default.at("temperature").get<double>(), 1.0);

    hermit::TgParameters openai;
    openai.openai_compatible = true;
    const nlohmann::json openai_completion = openai.GetRequestForCompletions("prompt", 16);
    const nlohmann::json openai_chat = openai.GetRequestForChatCompletions(messages);
    for (const auto* field : { "temperature", "top_p", "stop", "frequency_penalty", "presence_penalty" })
    {
        EXPECT_FALSE(openai_completion.contains(field)) << field;
        EXPECT_FALSE(openai_chat.contains(field)) << field;
    }
}

TEST(llm_backend_parameters, includes_tfs_in_textgen_native_payload)
{
    hermit::TgParameters parameters;
    parameters.common.tfs = 0.65;
    parameters.common.guidance_scale = 1.5;
    parameters.common.explicitly_set_fields = { "tfs", "guidance_scale" };

    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_DOUBLE_EQ(request.at("tfs").get<double>(), 0.65);
    EXPECT_DOUBLE_EQ(request.at("guidance_scale").get<double>(), 1.5);
    EXPECT_FALSE(request.contains("seed"));
}

TEST(llm_backend_parameters, preserves_kobold_server_seed_default)
{
    hermit::KcParameters parameters;
    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_FALSE(request.contains("sampler_seed"));
    parameters.common.sampler_seed = 42;
    EXPECT_EQ(parameters.GetRequestForCompletions("prompt", 20).at("sampler_seed"), 42);
}

TEST(llm_backend_parameters, includes_top_a_and_top_n_sigma_in_textgen_native_payload)
{
    hermit::TgParameters parameters;
    parameters.common.top_a = 0.35;
    parameters.common.top_n_sigma = 2.5;
    parameters.common.explicitly_set_fields = { "top_a", "top_n_sigma" };

    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_DOUBLE_EQ(request.at("top_a").get<double>(), 0.35);
    EXPECT_DOUBLE_EQ(request.at("top_n_sigma").get<double>(), 2.5);
}

TEST(llm_backend_parameters, includes_xtc_controls_in_textgen_native_payload)
{
    hermit::TgParameters parameters;
    parameters.common.xtc_threshold = 0.25;
    parameters.common.xtc_probability = 0.75;
    parameters.common.explicitly_set_fields = { "xtc_threshold", "xtc_probability" };

    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_DOUBLE_EQ(request.at("xtc_threshold").get<double>(), 0.25);
    EXPECT_DOUBLE_EQ(request.at("xtc_probability").get<double>(), 0.75);
}

TEST(llm_backend_parameters, includes_dry_controls_in_textgen_native_payload)
{
    hermit::TgParameters parameters;
    parameters.common.dry_multiplier = 0.8;
    parameters.common.dry_allowed_length = 4;
    parameters.common.dry_base = 1.9;
    parameters.common.explicitly_set_fields = { "dry_multiplier", "dry_allowed_length", "dry_base" };

    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_DOUBLE_EQ(request.at("dry_multiplier").get<double>(), 0.8);
    EXPECT_EQ(request.at("dry_allowed_length").get<int>(), 4);
    EXPECT_DOUBLE_EQ(request.at("dry_base").get<double>(), 1.9);
}

TEST(llm_backend_parameters, includes_mirostat_mode_in_textgen_native_payload)
{
    hermit::TgParameters parameters;
    parameters.common.mirostat_mode = 2;
    parameters.common.mirostat_tau = 8.0;
    parameters.common.mirostat_eta = 0.05;
    parameters.common.explicitly_set_fields = { "mirostat_mode", "mirostat_tau", "mirostat_eta" };

    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_EQ(request.at("mirostat_mode"), 2);
    EXPECT_DOUBLE_EQ(request.at("mirostat_tau").get<double>(), 8.0);
    EXPECT_DOUBLE_EQ(request.at("mirostat_eta").get<double>(), 0.05);
}

TEST(llm_backend_parameters, includes_top_k_in_textgen_native_payload)
{
    hermit::TgParameters parameters;
    parameters.common.top_k = 40;
    parameters.common.explicitly_set_fields = { "top_k" };

    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_DOUBLE_EQ(request.at("top_k").get<double>(), 40.0);
}

TEST(llm_backend_parameters, includes_min_p_in_textgen_native_payload)
{
    hermit::TgParameters parameters;
    parameters.common.min_p = 0.35;
    parameters.common.explicitly_set_fields = { "min_p" };

    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_DOUBLE_EQ(request.at("min_p").get<double>(), 0.35);
}

TEST(llm_backend_parameters, includes_repetition_penalty_range_in_textgen_native_payload)
{
    hermit::TgParameters parameters;
    parameters.common.repetition_penalty_range = 128;
    parameters.common.explicitly_set_fields = { "repetition_penalty_range" };

    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_EQ(request.at("repetition_penalty_range"), 128);
}

TEST(llm_backend_parameters, includes_repetition_penalty_in_textgen_native_payload)
{
    hermit::TgParameters parameters;
    parameters.common.repetition_penalty = 0.8;
    parameters.common.explicitly_set_fields = { "repetition_penalty" };

    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_DOUBLE_EQ(request.at("repetition_penalty").get<double>(), 0.8);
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

TEST(llm_backend_parameters, builds_and_parses_kobold_requests)
{
    hermit::KcParameters parameters;
    parameters.common.max_length_explicit = true;
    parameters.common.max_length = 64;
    parameters.common.max_context_length = 2048;
    parameters.common.temperature = 0.7;
    parameters.common.top_p = 0.9;
    parameters.common.top_k = 40.0;
    parameters.common.min_p = 0.35;
    parameters.common.mirostat = 2.0;
    parameters.common.mirostat_tau = 8.0;
    parameters.common.mirostat_eta = 0.05;
    parameters.common.dry_multiplier = 0.8;
    parameters.common.dry_allowed_length = 4;
    parameters.common.dry_base = 1.9;
    parameters.common.xtc_threshold = 0.25;
    parameters.common.xtc_probability = 0.75;
    parameters.common.smoothing_factor = 0.45;
    parameters.common.tfs = 0.65;
    parameters.common.top_a = 0.35;
    parameters.common.nsigma = 2.5;
    parameters.common.sampler_seed = 42;
    parameters.common.stop_sequence = { "END" };
    parameters.common.rep_pen = 1.15;
    parameters.common.rep_pen_range = 128;
    parameters.common.explicitly_set_fields = {
        "temperature", "top_p", "top_k", "min_p", "mirostat", "mirostat_tau", "mirostat_eta",
        "dry_multiplier", "dry_allowed_length", "dry_base", "xtc_threshold", "xtc_probability",
        "smoothing_factor", "tfs", "top_a", "nsigma", "stop_sequence", "rep_pen", "rep_pen_range"
    };
    const nlohmann::json request = parameters.GetRequestForCompletions("hello", 12) ;
    EXPECT_EQ(request.at("prompt"), "hello");
    EXPECT_EQ(request.at("max_length"), 12);
    EXPECT_EQ(request.at("max_context_length"), 2048);
    EXPECT_DOUBLE_EQ(request.at("temperature").get<double>(), 0.7);
    EXPECT_DOUBLE_EQ(request.at("top_p").get<double>(), 0.9);
    EXPECT_DOUBLE_EQ(request.at("min_p").get<double>(), 0.35);
    EXPECT_DOUBLE_EQ(request.at("tfs").get<double>(), 0.65);
    EXPECT_DOUBLE_EQ(request.at("top_a").get<double>(), 0.35);
    EXPECT_DOUBLE_EQ(request.at("nsigma").get<double>(), 2.5);
    EXPECT_EQ(request.at("top_k"), 40);
    EXPECT_EQ(request.at("sampler_seed"), 42);
    EXPECT_DOUBLE_EQ(request.at("rep_pen").get<double>(), 1.15);
    EXPECT_EQ(request.at("rep_pen_range"), 128);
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
    parameters.common.max_length_explicit = true;
    parameters.common.sampler_seed = 19;
    parameters.common.stop_sequence = { "END" };
    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} });

    const nlohmann::json request = parameters.GetRequestForChatCompletions(messages) ;
    EXPECT_EQ(request.at("max_tokens"), 64);
    EXPECT_EQ(request.at("seed"), 19);
    EXPECT_EQ(request.at("stop"), nlohmann::json::array({ "END", "{{[INPUT]}}", "{{[OUTPUT]}}" }));
    EXPECT_EQ(request.at("stop_sequence"), request.at("stop"));
}

TEST(llm_backend_parameters, maps_kobold_common_generation_options_to_chat_request)
{
    hermit::KcParameters parameters;
    auto& common{ parameters.common };
    common.max_context_length = 8192;
    common.temperature = 0.7;
    common.tfs = 0.65;
    common.top_a = 0.35;
    common.top_k = 40.0;
    common.top_p = 0.9;
    common.min_p = 0.35;
    common.typical = 0.8;
    common.frequency_penalty = 0.3;
    common.presence_penalty = -0.2;
    common.dynatemp_range = 0.4;
    common.smoothing_factor = 0.45;
    common.dynatemp_exponent = 1.4;
    common.mirostat = 2.0;
    common.mirostat_tau = 8.0;
    common.mirostat_eta = 0.05;
    common.dry_multiplier = 0.8;
    common.dry_base = 1.9;
    common.dry_allowed_length = 4;
    common.dry_penalty_last_n = 12;
    common.dry_sequence_breakers = { "STOP", "END" };
    common.xtc_threshold = 0.25;
    common.xtc_probability = 0.75;
    common.nsigma = 2.5;
    common.rep_pen = 1.15;
    common.rep_pen_range = 128;
    common.use_default_badwordsids = true;
    common.banned_tokens = { "bad word", "forbidden" };
    common.sampler_order = { 0, 1, 2, 3, 4, 5 };
    common.sampler_seed = 42;
    common.stop_sequence = { "END" };
    common.genkey = "gen-42";
    common.grammar = R"(root ::= "hello")";
    common.grammar_retain_state = true;
    common.trim_stop = false;
    common.render_special = true;
    common.bypass_eos = true;
    common.logprobs = true;
    common.explicitly_set_fields = {
        "temperature", "tfs", "top_a", "top_k", "top_p", "min_p", "typical", "presence_penalty",
        "dynatemp_range", "smoothing_factor", "dynatemp_exponent", "mirostat", "mirostat_tau", "mirostat_eta",
        "dry_multiplier", "dry_base", "dry_allowed_length", "dry_penalty_last_n", "dry_sequence_breakers",
        "xtc_threshold", "xtc_probability", "nsigma", "rep_pen", "rep_pen_range", "use_default_badwordsids",
        "banned_tokens", "sampler_order", "stop_sequence", "grammar", "grammar_retain_state", "trim_stop",
        "render_special", "bypass_eos", "logprobs"
    };
    const nlohmann::json messages = nlohmann::json::array({ { { "role", "user" }, { "content", "hello" } } });

    const nlohmann::json request = parameters.GetRequestForChatCompletions(messages);
    EXPECT_EQ(request.at("messages"), messages);
    EXPECT_EQ(request.at("max_context_length"), 8192);
    EXPECT_DOUBLE_EQ(request.at("temperature").get<double>(), 0.7);
    EXPECT_DOUBLE_EQ(request.at("tfs").get<double>(), 0.65);
    EXPECT_DOUBLE_EQ(request.at("top_a").get<double>(), 0.35);
    EXPECT_EQ(request.at("top_k"), 40);
    EXPECT_DOUBLE_EQ(request.at("top_p").get<double>(), 0.9);
    EXPECT_DOUBLE_EQ(request.at("min_p").get<double>(), 0.35);
    EXPECT_DOUBLE_EQ(request.at("typical").get<double>(), 0.8);
    EXPECT_FALSE(request.contains("frequency_penalty"));
    EXPECT_DOUBLE_EQ(request.at("presence_penalty").get<double>(), -0.2);
    EXPECT_DOUBLE_EQ(request.at("dynatemp_range").get<double>(), 0.4);
    EXPECT_DOUBLE_EQ(request.at("smoothing_factor").get<double>(), 0.45);
    EXPECT_DOUBLE_EQ(request.at("dynatemp_exponent").get<double>(), 1.4);
    EXPECT_EQ(request.at("mirostat"), 2);
    EXPECT_DOUBLE_EQ(request.at("mirostat_tau").get<double>(), 8.0);
    EXPECT_DOUBLE_EQ(request.at("mirostat_eta").get<double>(), 0.05);
    EXPECT_DOUBLE_EQ(request.at("dry_multiplier").get<double>(), 0.8);
    EXPECT_DOUBLE_EQ(request.at("dry_base").get<double>(), 1.9);
    EXPECT_EQ(request.at("dry_allowed_length"), 4);
    EXPECT_EQ(request.at("dry_penalty_last_n"), 12);
    EXPECT_EQ(request.at("dry_sequence_breakers"), nlohmann::json::array({ "STOP", "END" }));
    EXPECT_DOUBLE_EQ(request.at("xtc_threshold").get<double>(), 0.25);
    EXPECT_DOUBLE_EQ(request.at("xtc_probability").get<double>(), 0.75);
    EXPECT_DOUBLE_EQ(request.at("nsigma").get<double>(), 2.5);
    EXPECT_DOUBLE_EQ(request.at("rep_pen").get<double>(), 1.15);
    EXPECT_EQ(request.at("rep_pen_range"), 128);
    EXPECT_TRUE(request.at("use_default_badwordsids").get<bool>());
    EXPECT_EQ(request.at("banned_tokens"), nlohmann::json::array({ "bad word", "forbidden" }));
    EXPECT_EQ(request.at("sampler_order"), nlohmann::json::array({ 0, 1, 2, 3, 4, 5 }));
    EXPECT_EQ(request.at("sampler_seed"), 42);
    EXPECT_EQ(request.at("seed"), 42);
    EXPECT_EQ(request.at("stop"), nlohmann::json::array({ "END", "{{[INPUT]}}", "{{[OUTPUT]}}" }));
    EXPECT_EQ(request.at("stop_sequence"), request.at("stop"));
    EXPECT_EQ(request.at("genkey"), "gen-42");
    EXPECT_EQ(request.at("grammar"), R"(root ::= "hello")");
    EXPECT_TRUE(request.at("grammar_retain_state").get<bool>());
    EXPECT_FALSE(request.at("trim_stop").get<bool>());
    EXPECT_TRUE(request.at("render_special").get<bool>());
    EXPECT_TRUE(request.at("bypass_eos").get<bool>());
    EXPECT_TRUE(request.at("logprobs").get<bool>());
}

TEST(llm_backend_parameters, omits_unspecified_optional_kobold_fields)
{
    hermit::KcParameters parameters;
    const nlohmann::json messages = nlohmann::json::array({ { { "role", "user" }, { "content", "hello" } } });

    const nlohmann::json completion_request = parameters.GetRequestForCompletions("hello", 16);
    const nlohmann::json chat_request = parameters.GetRequestForChatCompletions(messages);
    for (const auto* field : { "temperature", "tfs", "top_a", "top_k", "top_p", "min_p", "typical",
             "dynatemp_range", "mirostat", "dry_multiplier", "xtc_threshold", "nsigma", "rep_pen",
             "rep_pen_range" })
    {
        EXPECT_FALSE(completion_request.contains(field)) << field;
        EXPECT_FALSE(chat_request.contains(field)) << field;
    }
    EXPECT_FALSE(completion_request.contains("max_tokens"));
    EXPECT_FALSE(chat_request.contains("max_tokens"));
    EXPECT_FALSE(completion_request.contains("max_length"));
    EXPECT_FALSE(chat_request.contains("max_length"));
    EXPECT_EQ(chat_request.at("stop_sequence"), nlohmann::json::array({ "{{[INPUT]}}", "{{[OUTPUT]}}" }));
    EXPECT_FALSE(completion_request.contains("sampler_order"));
    EXPECT_FALSE(chat_request.contains("sampler_order"));
    EXPECT_FALSE(completion_request.contains("genkey"));
    EXPECT_FALSE(chat_request.contains("genkey"));

    parameters.common.sampler_order = { 6, 0, 1, 3, 4, 2, 5 };
    parameters.common.genkey = "request-42";
    parameters.common.explicitly_set_fields = { "sampler_order", "genkey" };
    const nlohmann::json configured_completion_request = parameters.GetRequestForCompletions("hello", 16);
    const nlohmann::json configured_chat_request = parameters.GetRequestForChatCompletions(messages);
    const nlohmann::json expected_order{ 6, 0, 1, 3, 4, 2, 5 };
    EXPECT_EQ(configured_completion_request.at("sampler_order"), expected_order);
    EXPECT_EQ(configured_chat_request.at("sampler_order"), expected_order);
    EXPECT_EQ(configured_completion_request.at("genkey"), "request-42");
    EXPECT_EQ(configured_chat_request.at("genkey"), "request-42");
}

TEST(llm_backend_parameters, attaches_kobold_images_to_chat_user_message)
{
    hermit::KcParameters parameters;
    parameters.chat_completions.images = { "iVBORw0KGgo=" };
    const nlohmann::json messages = nlohmann::json::array({
        {{"role", "system"}, {"content", "rules"}},
        {{"role", "user"}, {"content", "look"}}
    });

    const nlohmann::json request = parameters.GetRequestForChatCompletions(messages) ;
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
    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "look"}} });

    const nlohmann::json request = parameters.GetRequestForChatCompletions(messages) ;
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
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.host = "textgen-host";
    cfg.backend_connection.port = "5000";
    cfg.llm.token_count_target = "/v1/internal/token-count";
    cfg.backend_connection.api_key = "api-key";
    cfg.http_headers = R"({"X-Proxy-Token":"token-count"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;

    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/internal/token-count");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer api-key");
        EXPECT_EQ(request.headers.count("X-Proxy-Token"), 1U);
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-count");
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
        EXPECT_EQ(request["X-Proxy-Token"], "token-count");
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
    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} });

    hermit::TgParameters tg;
    tg.common.max_tokens = 32;
    tg.common.explicitly_set_fields = { "max_tokens" };
    const nlohmann::json tg_request = tg.GetRequestForChatCompletions(messages) ;
    EXPECT_EQ(tg_request.at("messages"), messages);
    EXPECT_EQ(tg_request.at("max_tokens"), 32);
    EXPECT_EQ(tg.ParseResponseForChatCompletions(R"({"choices":[{"message":{"content":"reply"}}]})"), "reply");

    hermit::KcParameters kc;
    kc.common.max_length = 48;
    kc.common.max_length_explicit = true;
    const nlohmann::json kc_request = kc.GetRequestForChatCompletions(messages) ;
    EXPECT_EQ(kc_request.at("messages"), messages);
    EXPECT_EQ(kc_request.at("max_tokens"), 48);
    EXPECT_EQ(kc.ParseResponseForChatCompletions(R"({"choices":[{"message":{"content":"reply"}}]})"), "reply");
}

TEST(llm_backend_parameters, mock_contract_supports_all_backend_operations)
{
    testing::StrictMock<MockLlmBackendParameters> backend;
    const nlohmann::json messages = nlohmann::json::array() ;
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
    cfg.http_headers = R"({"X-Proxy-Token":"generate"})";
    const nlohmann::json messages = nlohmann::json::array() ;
    const hermit::Tcp::RequestExecutor tcp_executor{ [](std::string_view, std::string_view, const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(request["X-Proxy-Token"], "generate");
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

TEST(llm_backend_parameters, routes_vllm_sagemaker_and_elastic_ep_operations)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "configured-but-not-used-by-these-routes";
    cfg.llm.api_method = "GET";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;

    cfg.llm.model_action = "ping";
    const hermit::public_api::HttpExecutor ping_get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/ping");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, ping_get_executor).empty());
    cfg.llm.api_method = "POST";
    const hermit::public_api::HttpExecutor ping_post_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/ping");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, ping_post_executor).empty());

    cfg.llm.model_action = "invocations";
    cfg.llm.api_options = R"({"prompt":"hello","max_tokens":12})";
    cfg.http_headers = R"({"X-Amzn-SageMaker-Custom-Attributes":"session-id=session-1"})";
    const hermit::public_api::HttpExecutor invocations_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/invocations");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Amzn-SageMaker-Custom-Attributes"), "session-id=session-1");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json({ { "prompt", "hello" }, { "max_tokens", 12 } }));
        return hermit::public_api::HttpResponseData{ 200, R"({"generated_text":"hello world"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, invocations_executor), R"({"generated_text":"hello world"})");
    cfg.llm.model_action = "run";
    cfg.llm.api_options = R"({"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1})";
    cfg.http_headers = R"({"X-Request-ID":"stage-0"})";
    cfg.backend_connection.api_key = "run-key";
    const hermit::public_api::HttpExecutor run_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/run");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Request-ID"), "stage-0");
        EXPECT_EQ(request.options.authorization.value_or(""), "Bearer run-key");
        EXPECT_EQ(request.body, R"({"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1})");
        return hermit::public_api::HttpResponseData{ 200, R"({"stage_input":{"hidden_states":[0.1,0.2]}})" };
    } };
    const std::string run_response{ hermit::llm::ExecuteVllmServerAction(cfg, run_executor) };
    EXPECT_EQ(run_response, R"({"stage_input":{"hidden_states":[0.1,0.2]}})");
    const hermit::public_api::HttpExecutor malformed_run_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not-json" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, malformed_run_response_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor unused_run_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid /v1/run payloads must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    cfg.llm.api_options = R"({"stage_input":[]})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"stage_input":{},"replica_id":-1})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"stage_input":{},"replica_id":1.5})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), hermit::CommandLineException);
    cfg.llm.api_options.clear();
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), nlohmann::json::exception);
    cfg.backend_connection.api_key.clear();
    cfg.http_headers.clear();
    cfg.llm.model_action = "invocations";
    cfg.llm.api_options = "[]";
    const hermit::public_api::HttpExecutor unused_invocations_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Non-object invocation bodies must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_invocations_executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"prompt":"hello"})";
    cfg.http_headers = R"({"Content-Type":"text/plain"})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_invocations_executor), hermit::CommandLineException);
    cfg.http_headers.clear();

    cfg.llm.model_action = "scale-elastic-ep";
    cfg.vllm.elastic_ep_options = R"({"new_data_parallel_size":4,"drain_timeout":90})";
    const hermit::public_api::HttpExecutor scale_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/scale_elastic_ep");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("new_data_parallel_size"), 4);
        EXPECT_EQ(body.at("drain_timeout"), 90);
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Scaled to 4 data parallel engines"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, scale_executor), R"({"message":"Scaled to 4 data parallel engines"})");
    cfg.vllm.elastic_ep_options = R"({"new_data_parallel_size":4,"drain_timeout":0})";
    const hermit::public_api::HttpExecutor unused_scale_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid elastic EP options must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"ok"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_scale_executor), hermit::CommandLineException);

    cfg.llm.model_action = "is-scaling-elastic-ep";
    const hermit::public_api::HttpExecutor scaling_status_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/is_scaling_elastic_ep");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"is_scaling_elastic_ep":true,"phase":"PREPARING","epoch":3,"error":null,"requested_data_parallel_size":4})" };
    } };
    EXPECT_NE(hermit::llm::ExecuteVllmServerAction(cfg, scaling_status_executor).find("PREPARING"), std::string::npos);
    const hermit::public_api::HttpExecutor invalid_scaling_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"is_scaling_elastic_ep":"true"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_scaling_status_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, explains_how_to_enable_vllm_elastic_ep_on_rust_frontend)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model_action = "scale-elastic-ep";
    cfg.vllm.elastic_ep_options = R"({"new_data_parallel_size":4})";
    const hermit::public_api::HttpExecutor rust_frontend{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 501,
            R"({"error":{"message":"POST /scale_elastic_ep is not supported by the Rust frontend yet. Set VLLM_USE_RUST_FRONTEND=0 to use the Python frontend.","type":"NotImplementedError","code":501}})",
            "application/json" };
    } };
    try
    {
        (void)hermit::llm::ExecuteVllmServerAction(cfg, rust_frontend);
        FAIL() << "Rust frontend's unsupported route should produce an actionable error";
    }
    catch (const hermit::CommandLineException& error)
    {
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_NE(description->find("VLLM_USE_RUST_FRONTEND=0"), std::string::npos);
        EXPECT_NE(description->find("Python frontend"), std::string::npos);
    }
}

TEST(llm_backend_parameters, routes_vllm_weight_checker_actions)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.model_action = "weight-checker";
    const std::string digest(64, 'a');
    const hermit::public_api::HttpExecutor checksum_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/weight_checker");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(nlohmann::json::parse(request.body), (nlohmann::json{ { "action", "checksum" } }));
        return hermit::public_api::HttpResponseData{ 200, nlohmann::json{ { "checksums", { { "tensor", digest } } } }.dump() };
    } };
    cfg.vllm.weight_checker_options = R"({"action":"checksum"})";
    EXPECT_NE(hermit::llm::ExecuteVllmServerAction(cfg, checksum_executor).find(digest), std::string::npos);

    const hermit::public_api::HttpExecutor reset_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/weight_checker");
        EXPECT_EQ(nlohmann::json::parse(request.body), (nlohmann::json{ { "action", "reset" } }));
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"reset"})" };
    } };
    cfg.vllm.weight_checker_options = R"({"action":"reset"})";
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, reset_executor), R"({"status":"reset"})");

    const hermit::public_api::HttpExecutor compare_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("baseline").at("tensor"), digest);
        return hermit::public_api::HttpResponseData{ 200, R"({"match":true,"mismatches":[]})" };
    } };
    cfg.vllm.weight_checker_options = nlohmann::json{ { "action", "compare" },
        { "baseline", { { "tensor", digest } } } }.dump();
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, compare_executor), R"({"match":true,"mismatches":[]})");

    cfg.vllm.weight_checker_options = R"({"action":"compare","baseline":{"tensor":"not-a-sha256"}})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, compare_executor), hermit::CommandLineException);
    cfg.vllm.weight_checker_options = R"({"action":"reset"})";
    const hermit::public_api::HttpExecutor invalid_reset_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"awake"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_reset_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_vllm_kv_event_sources)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model_action = "kv-event-sources";
    const nlohmann::json sources{ { "0", { { "endpoint", "tcp://*:5557" }, { "topic", "events" } } },
        { "1", { { "endpoint", "tcp://*:5558" }, { "topic", "events" } } } };
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/kv_event_sources");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, sources.dump() };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::ExecuteVllmServerAction(cfg, executor)), sources);

    const hermit::public_api::HttpExecutor empty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, empty_executor), "{}");

    for (const std::string response_body : { "[]", R"({"0":"tcp://*:5557"})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, applies_and_gets_vllm_fault_tolerance_status)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"server"})";
    cfg.llm.model_action = "fault-tolerance-apply";
    cfg.llm.api_options = R"({"instruction":"scale_down","params":{"removed_dp_ranks":[2],"abort":true},"request_id":"recovery-1"})";
    const hermit::public_api::HttpExecutor apply_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/fault_tolerance/apply");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "server");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(
            R"({"instruction":"scale_down","params":{"removed_dp_ranks":[2],"abort":true},"request_id":"recovery-1"})"));
        return hermit::public_api::HttpResponseData{ 202,
            R"({"message":"Request accepted; poll status.","request_id":"recovery-1"})" };
    } };
    EXPECT_NO_THROW(hermit::llm::ExecuteVllmServerAction(cfg, apply_executor));

    cfg.llm.api_options = R"({"instruction":"retry","request_id":"recovery-1"})";
    const hermit::public_api::HttpExecutor mismatched_id_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 202, R"({"message":"accepted","request_id":"other"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, mismatched_id_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor invalid_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"accepted","request_id":"recovery-1"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_status_executor), hermit::CommandLineException);
    for (const std::string request_body : { "[]", R"({"instruction":"resume","request_id":"r1"})",
        R"({"instruction":"retry","request_id":"","params":{}})", R"({"instruction":"retry","request_id":"r1","params":{"abort":"true"}})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, apply_executor), hermit::CommandLineException);
    }

    cfg.llm.model_action = "fault-tolerance-status";
    const std::string status_body{ R"({"schema_version":1,"total_engines":2,"engines":[{"id":0,"status":"healthy"},{"id":1,"status":"unhealthy","ft_state":"failed","last_ft_request_id":"recovery-1","ft_error":"worker unavailable"}]})" };
    const hermit::public_api::HttpExecutor status_executor{ [&status_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/fault_tolerance/status");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, status_body };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, status_executor), status_body);
    const hermit::public_api::HttpExecutor invalid_status_body_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"schema_version":1,"total_engines":1,"engines":[{"id":0,"status":true}]})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_status_body_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_openai_compatible_completion_and_chat_sse_contracts)
{
    for (const std::string backend : { "lm-studio", "llama-cpp", "koboldcpp" })
    {
        for (const bool is_chat : { false, true })
        {
            hermit::Config cfg;
            cfg.llm.backend_name = backend;
            cfg.llm.api_method = "POST";
            cfg.llm.api_content_type = "application/json";
            cfg.llm.api_path = is_chat ? "/v1/chat/completions" : "/v1/completions";
            cfg.llm.api_options = is_chat
                ? R"({"model":"m","messages":[{"role":"user","content":"hi"}],"stream":true})"
                : R"({"model":"m","prompt":"hi","stream":true})";
            const std::vector<std::string> chunks{ is_chat
                ? "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n"
                    "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n"
                    "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
                : "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n"
                    "data: {\"choices\":[{\"index\":0,\"text\":\"\",\"finish_reason\":\"stop\"}]}\n\n",
                "data: [DONE]\n\n" };
            std::string received;
            const hermit::public_api::HttpStreamExecutor executor{ [&cfg, &chunks](
                const hermit::public_api::HttpRequestData& request, const hermit::public_api::HttpStreamHandler& stream_handler)
            {
                EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
                EXPECT_EQ(request.target, cfg.llm.api_path);
                EXPECT_EQ(nlohmann::json::parse(request.body).at("stream"), true);
                for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
                return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
            } };
            const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
            {
                received.append(chunk);
                return true;
            } };
            const auto response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
            EXPECT_EQ(response.content_type, "text/event-stream");
            std::string expected;
            for (const std::string& chunk : chunks) expected += chunk;
            EXPECT_EQ(received, expected) << backend << " " << cfg.llm.api_path;
        }
    }
}

TEST(llm_backend_parameters, preserves_koboldcpp_stream_generation_error_finish_reason)
{
    for (const bool is_chat : { false, true })
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "koboldcpp";
        cfg.llm.api_method = "POST";
        cfg.llm.api_content_type = "application/json";
        cfg.llm.api_path = is_chat ? "/v1/chat/completions" : "/v1/completions";
        cfg.llm.api_options = is_chat
            ? R"({"messages":[{"role":"user","content":"hi"}],"stream":true})"
            : R"({"prompt":"hi","stream":true})";
        const std::string finish_reason_error_chunk{ is_chat
            ? "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"error\"}]}\n\n"
            : "data: {\"choices\":[{\"index\":0,\"text\":\"\",\"finish_reason\":\"error\"}]}\n\n" };
        const std::string error_object_chunk{ "data: {\"error\":{\"message\":\"generation failed\"}}\n\n" };
        const std::string done_chunk{ "data: [DONE]\n\n" };
        for (const std::pair<std::string, bool> stream_error : {
            std::pair{ finish_reason_error_chunk, true },
            std::pair{ error_object_chunk, true },
            std::pair{ finish_reason_error_chunk, false } })
        {
            std::string received;
            const hermit::public_api::HttpStreamExecutor executor{ [&stream_error, &done_chunk](
                const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& stream_handler)
            {
                EXPECT_TRUE(stream_handler(stream_error.first));
                if (stream_error.second) EXPECT_TRUE(stream_handler(done_chunk));
                return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
            } };
            const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
            {
                received.append(chunk);
                return true;
            } };

            EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler), hermit::CommandLineException);
            EXPECT_EQ(received, stream_error.first + (stream_error.second ? done_chunk : std::string{}));
        }
    }
}

TEST(llm_backend_parameters, gets_koboldcpp_image_options_and_validates_object_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"secret"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/options");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(request.headers.size(), 1U);
        EXPECT_TRUE(request.headers.contains("X-Proxy-Token"));
        if (request.headers.contains("X-Proxy-Token")) EXPECT_EQ(request.headers.at("X-Proxy-Token"), "secret");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"sd_model_checkpoint":"model.safetensors","samples_format":"png","extension_field":{"enabled":true}})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::GetKcImageOptions(cfg, executor));
    EXPECT_EQ(response.at("sd_model_checkpoint"), "model.safetensors");
    EXPECT_EQ(response.at("samples_format"), "png");
    EXPECT_EQ(response.at("extension_field").at("enabled"), true);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "[]", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetKcImageOptions(cfg, invalid_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::GetKcImageOptions(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, lists_koboldcpp_empty_latent_upscale_modes)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"secret"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/latent-upscale-modes");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "secret");
        return hermit::public_api::HttpResponseData{ 200, "[]", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListKcImageLatentUpscaleModes(cfg, executor), "[]");

    const hermit::public_api::HttpExecutor nonempty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"([{"name":"latent"}])", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ListKcImageLatentUpscaleModes(cfg, nonempty_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::ListKcImageLatentUpscaleModes(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, lists_koboldcpp_image_upscalers_with_schema_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"upscaler-token"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/upscalers");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "upscaler-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"name":"ESRGAN","model_name":"4xESRGAN","model_path":"models/4xESRGAN.pth","model_url":null,"scale":4,"vendor_extension":true},{"name":"Lanczos","model_name":null,"model_path":null,"model_url":null,"scale":null}])",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::ListKcImageUpscalers(cfg, executor));
    ASSERT_EQ(response.size(), 2U);
    EXPECT_EQ(response[0].at("model_name"), "4xESRGAN");
    EXPECT_EQ(response[0].at("scale"), 4);
    EXPECT_TRUE(response[0].at("vendor_extension").get<bool>());
    EXPECT_TRUE(response[1].at("model_url").is_null());

    for (const std::string malformed_response : {
        "{}", "[{}]", R"([{"name":""}])", R"([{"name":1}])",
        R"([{"name":"ESRGAN","model_name":1}])", R"([{"name":"ESRGAN","model_path":false}])",
        R"([{"name":"ESRGAN","model_url":[]}])", R"([{"name":"ESRGAN","scale":"4"}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcImageUpscalers(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }

    const hermit::public_api::HttpExecutor failure_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "unavailable", "text/plain" };
    } };
    EXPECT_THROW(hermit::llm::ListKcImageUpscalers(cfg, failure_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::llm::ListKcImageUpscalers(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, lists_koboldcpp_image_models_with_schema_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"image-model-token"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/sd-models");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "image-model-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"title":"image model","model_name":"model","hash":null,"sha256":"abc","filename":"model.safetensors","config":null,"vendor_extension":true}])",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::ListKcImageModels(cfg, executor));
    ASSERT_EQ(response.size(), 1U);
    EXPECT_EQ(response[0].at("title"), "image model");
    EXPECT_TRUE(response[0].at("hash").is_null());
    EXPECT_TRUE(response[0].at("vendor_extension").get<bool>());

    for (const std::string malformed_response : {
        "{}", "[{}]", R"([{"title":"model","model_name":"model"}])",
        R"([{"title":1,"model_name":"model","filename":"model.safetensors"}])",
        R"([{"title":"model","model_name":null,"filename":"model.safetensors"}])",
        R"([{"title":"model","model_name":"model","filename":"model.safetensors","hash":1}])",
        R"([{"title":"model","model_name":"model","filename":"model.safetensors","sha256":false}])",
        R"([{"title":"model","model_name":"model","filename":"model.safetensors","config":[]}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcImageModels(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
}

TEST(llm_backend_parameters, lists_koboldcpp_image_loras_with_schema_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"image-lora-token"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/loras");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "image-lora-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"name":"style","alias":"style alias","path":"loras/style.safetensors","metadata":{"ss_output_name":"style"},"vendor_extension":true}])",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::ListKcImageLoras(cfg, executor));
    ASSERT_EQ(response.size(), 1U);
    EXPECT_EQ(response[0].at("name"), "style");
    EXPECT_TRUE(response[0].at("vendor_extension").get<bool>());

    for (const std::string malformed_response : {
        "{}", "[{}]", R"([{"name":"","alias":"alias","path":"style.safetensors"}])",
        R"([{"name":"style","alias":1,"path":"style.safetensors"}])",
        R"([{"name":"style","alias":"alias","path":null}])",
        R"([{"name":"style","alias":"alias","path":"style.safetensors","metadata":[]}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcImageLoras(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
}

TEST(llm_backend_parameters, lists_koboldcpp_image_samplers_with_schema_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"sampler-token"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/samplers");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "sampler-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"name":"Euler a","aliases":["k_euler_a"],"options":{},"vendor_extension":true}])", "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::ListKcImageSamplers(cfg, executor));
    ASSERT_EQ(response.size(), 1U);
    EXPECT_EQ(response[0].at("name"), "Euler a");
    EXPECT_TRUE(response[0].at("vendor_extension").get<bool>());

    for (const std::string malformed_response : {
        "{}", "[{}]", R"([{"name":""}])", R"([{"name":"Euler","aliases":"invalid"}])",
        R"([{"name":"Euler","options":[]}])", R"([{"name":"Euler","options":{}}])",
        R"([{"name":"Euler","aliases":[]}])",
        R"([{"name":"Euler","aliases":[],"options":{"beta":1}}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcImageSamplers(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
}

TEST(llm_backend_parameters, lists_koboldcpp_image_schedulers_with_schema_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"scheduler-token"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/schedulers");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "scheduler-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"name":"Euler","label":"Euler scheduler","aliases":["k_euler"],"default_rho":0.5,"need_inner_model":false,"vendor_extension":true},{"name":"DDIM","label":"DDIM","aliases":null,"default_rho":null,"need_inner_model":null}])",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::ListKcImageSchedulers(cfg, executor));
    ASSERT_EQ(response.size(), 2U);
    EXPECT_EQ(response[0].at("name"), "Euler");
    EXPECT_EQ(response[0].at("label"), "Euler scheduler");
    EXPECT_EQ(response[0].at("aliases"), nlohmann::json::array({ "k_euler" }));
    EXPECT_DOUBLE_EQ(response[0].at("default_rho").get<double>(), 0.5);
    EXPECT_FALSE(response[0].at("need_inner_model").get<bool>());
    EXPECT_TRUE(response[0].at("vendor_extension").get<bool>());
    EXPECT_TRUE(response[1].at("aliases").is_null());
    EXPECT_TRUE(response[1].at("default_rho").is_null());
    EXPECT_TRUE(response[1].at("need_inner_model").is_null());

    for (const std::string malformed_response : {
        "{}", "[{}]", R"([{"name":""}])", R"([{"name":"Euler"}])",
        R"([{"name":"Euler","label":false}])", R"([{"name":"Euler","label":"Euler","aliases":"bad"}])",
        R"([{"name":"Euler","label":"Euler","default_rho":"bad"}])",
        R"([{"name":"Euler","label":"Euler","need_inner_model":1}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcImageSchedulers(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
}
