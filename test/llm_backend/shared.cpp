#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <ios>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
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

TEST(llm_backend_parameters, speech_binary_response_keeps_buffer_ownership)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"input":"hello","voice":"alloy"})";
    std::string audio(1024U * 1024U, 'a');
    audio.replace(0, 12, "RIFFxxxxWAVE");
    const std::uintptr_t original_buffer{ reinterpret_cast<std::uintptr_t>(audio.data()) };
    const hermit::public_api::HttpExecutor executor{ [&audio](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, std::move(audio), "audio/wav", true };
    } };
    const auto response{ hermit::llm::CreateLlamaCppSpeech(cfg, executor, {}) };
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(response.body.data()), original_buffer);
    EXPECT_EQ(response.body.size(), 1024U * 1024U);
}

TEST(llm_backend_parameters, speech_stream_preserves_retry_after_on_failure)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"input":"hello","voice":"alloy","stream_format":"audio"})";
    const hermit::public_api::HttpStreamExecutor executor{ [](const auto&, const auto&)
    {
        return hermit::public_api::HttpStreamResponseData{ 503, "text/plain", false, 0, { { "Retry-After", "23" } } };
    } };
    try
    {
        hermit::llm::CreateLlamaCppSpeech(cfg, {}, executor);
        FAIL() << "Expected status failure";
    }
    catch (const hermit::HttpStatusException& error)
    {
        const auto* seconds = boost::get_error_info<hermit::internal::RetryAfterSeconds>(error);
        ASSERT_NE(seconds, nullptr);
        EXPECT_EQ(*seconds, 23U);
    }
}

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
    const auto flash_position{ response_body.find("\"flash_attention\":true") };
    ASSERT_NE(flash_position, std::string::npos);
    response_body.replace(flash_position, std::string{ "\"flash_attention\":true" }.size(), "\"flash_attention\":\"auto\"");
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), response_body);
    response_body.replace(flash_position, std::string{ "\"flash_attention\":\"auto\"" }.size(), "\"flash_attention\":\"invalid\"");
    EXPECT_THROW(hermit::llm::ListModels(cfg, executor), hermit::CommandLineException);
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

    for (const std::string malformed : { R"({"results":[{}]})", R"({"results":[null]})",
        R"({"results":[{"flagged":false,"categories":null,"category_scores":{}}]})",
        R"({"results":[],"results":[{"flagged":false,"categories":{},"category_scores":{}}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [&malformed](const auto&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed };
        } };
        EXPECT_THROW(hermit::llm::CreateTgModerations(cfg, invalid_response), hermit::CommandLineException) << malformed;
    }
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
    const hermit::public_api::HttpExecutor flat_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"hello":0.75,"world":0.25})" };
    } };
    EXPECT_EQ(hermit::llm::GetTgLogits(cfg, flat_executor), R"({"hello":0.75,"world":0.25})");
    cfg.llm.api_options = R"({"prompt":""})";
    const hermit::public_api::HttpExecutor empty_prompt_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("prompt"), "");
        return hermit::public_api::HttpResponseData{ 200, R"({"logits":{}})" };
    } };
    EXPECT_NE(hermit::llm::GetTgLogits(cfg, empty_prompt_executor).find("logits"), std::string::npos);

    for (const std::string options : { "[]", "{}", R"({"prompt":3})",
        R"({"prompt":"x","use_samplers":1})", R"({"prompt":"x","top_logits":1.5})",
        R"({"prompt":"x","temperature":"0.5"})", R"({"prompt":"x","top_k":"20"})",
        R"({"prompt":"x","sampler_priority":["top_k",1]})" })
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
    for (const std::string options : { "[]", "{}", R"({"messages":[]})", R"({"messages":["user"]})",
        R"({"messages":[{}]})", R"({"messages":[{"role":"function","content":"x"}]})",
        R"({"messages":[{"role":"user","content":null}]})",
        R"({"messages":[{"role":"user","content":[{"type":"audio"}]}]})",
        R"({"messages":[{"role":"user","content":[{"type":"image_url","image_url":{}}]}]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateTgChatPrompt(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"messages":[{"role":"user","content":"hello"}]})";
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
        { "GET", "/api/version", R"({})" },
        { "GET", "/api/models_info", R"({})" },
        { "GET", "/api/user_dict", R"({})" },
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
        { "POST", "/api/multi_synthesis", R"({"lines":[{"model":"voice","modelFile":"model","text":"hello","moraToneList":[],"speaker":"speaker"}]})" },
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
        EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, valid_executor), hermit::CommandLineException) << path;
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
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, invalid_wav_executor), hermit::CommandLineException);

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
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, invalid_create_executor), hermit::CommandLineException);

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
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, mismatched_uuid_executor), hermit::CommandLineException);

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
        EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, invalid_executor), hermit::CommandLineException);
    }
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
            R"({"created":1730000000,"data":[{"b64_json":"iVBORw0KGgo="},{"b64_json":"iVBORw0KGgo="}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateTgImageGeneration(cfg, executor));

    for (const std::string& options : { "{}", R"({"prompt":""})", R"({"prompt":1})",
        R"({"prompt":"x","steps":0})", R"({"prompt":"x","cfg_scale":-1})",
        R"({"prompt":"x","batch_size":0})", R"({"prompt":"x","n":1.5})",
        R"({"prompt":"x","batch_count":null})", R"({"prompt":"x","image_seed":"1"})",
        R"({"prompt":"x","response_format":false})", R"({"prompt":"x","user":1})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateTgImageGeneration(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"prompt":"blue square"})";
    for (const std::string& response_body : { R"({"data":[]})", R"({"created":0,"data":[]})",
        R"({"created":0,"data":[{}]})", R"({"created":0,"data":[{"b64_json":1}]})",
        R"({"created":0,"data":[{"b64_json":"aW1hZ2U="}]})",
        R"({"created":0,"data":[{"url":"https://example.invalid/image.png"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateTgImageGeneration(cfg, invalid_executor), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"prompt":"blue square","n":2,"batch_count":2})";
    const hermit::public_api::HttpExecutor wrong_count{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":0,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateTgImageGeneration(cfg, wrong_count), hermit::CommandLineException);
    cfg.llm.api_options = R"({"prompt":"blue square","response_format":"url"})";
    const hermit::public_api::HttpExecutor data_uri{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":0,"data":[{"url":"data:image/png;base64,iVBORw0KGgo="}]})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateTgImageGeneration(cfg, data_uri));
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
        R"({"object":"list","data":[{"id":"model-a"}]})", R"({"data":[]})",
        R"({"object":"wrong","object":"list","data":[]})",
        R"({"object":"list","data":[{"id":"wrong","id":"model-a","object":"model","created":0,"owned_by":"user"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListOpenaiModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, rejects_duplicate_model_detail_keys)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.model = "fixture";
    const hermit::public_api::HttpExecutor executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"other","id":"fixture","object":"model","created":0,"owned_by":"user"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetOpenaiModel(cfg, executor), hermit::CommandLineException);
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
    cfg.llm.api_websocket_messages = { R"({"type":"session.update","ty\u0070e":"response.create"})" };
    EXPECT_THROW(hermit::llm::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
    cfg.llm.api_websocket_messages = { R"({"type":"valid"})" };
    cfg.http_headers = R"({"Upgrade":"websocket"})";
    EXPECT_THROW(hermit::llm::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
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
        R"(data: {"usage":null,"choices":[{"index":0,"delta":{"role":null,"content":null,"refusal":null,"tool_calls":null,"function_call":null},"finish_reason":null}]})" "\n\n",
        R"(data: {"usage":null,"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"id":null,"type":null,"function":{"name":null,"arguments":null}}]},"finish_reason":null}]})" "\n\n",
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
    std::string expected;
    for (const auto& chunk : chunks) expected += chunk;
    EXPECT_EQ(received, expected);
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

TEST(llm_backend_parameters, rejects_openai_chat_data_after_final_usage)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/chat/completions";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":true,"stream_options":{"include_usage":true}})";
    const hermit::public_api::HttpStreamExecutor executor{ [](const auto&, const auto& handler)
    {
        handler(R"(data: {"choices":[],"usage":{"prompt_tokens":1,"completion_tokens":1,"total_tokens":2}})" "\n\n");
        handler(R"(data: {"choices":[{"index":0,"delta":{"content":"late"}}]})" "\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler), hermit::CommandLineException);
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

TEST(llm_backend_parameters, rejects_duplicate_stream_fields_in_raw_json_before_transport)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_body_file = "request.json";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return R"({"prompt":"hello","stream":false,"str\u0065am":true})";
    } };
    bool executor_called{};
    const hermit::public_api::HttpStreamExecutor executor{ [&executor_called](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        executor_called = true;
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler, reader), hermit::CommandLineException);
    EXPECT_FALSE(executor_called);
}

TEST(llm_backend_parameters, validates_stream_request_media_type_without_substring_matches)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_method = "POST";
    cfg.llm.api_options = R"({"prompt":"hello","stream":true})";
    bool called{};
    const hermit::public_api::HttpStreamExecutor executor{ [&called](const auto&, const auto& handler)
    {
        called = true;
        EXPECT_TRUE(handler("data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":\"stop\"}]}\n\n"));
        EXPECT_TRUE(handler("data: [DONE]\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    cfg.llm.api_content_type = "Application/JSON; charset=utf-8";
    EXPECT_NO_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler));
    EXPECT_TRUE(called);
    called = false;
    cfg.llm.api_content_type = "text/plain; note=application/json";
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler), hermit::CommandLineException);
    EXPECT_FALSE(called);
}

TEST(llm_backend_parameters, rejects_duplicate_stream_response_fields)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"prompt":"hello","stream":true})";
    const hermit::public_api::HttpStreamExecutor executor{ [](const auto&, const auto& handler)
    {
        EXPECT_TRUE(handler("data: {\"choices\":[{\"index\":0,\"text\":\"first\",\"te"));
        handler("xt\":\"second\"}]}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler), hermit::CommandLineException);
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
    for (const std::string path : { "", "relative", "//remote/path", "/../admin", "/api/%2e%2e/admin", "/api#fragment", "/api\\admin",
        "/api/%00admin", "/api/%0d%0aadmin", "/api/%7fadmin", "/api/%", "/api/%2g", "/api?x=%zz" })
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
            nlohmann::json{ { "object", "list" }, { "data", nlohmann::json::array({ { { "object", "embedding" },
                { "embedding", std::vector<double>(128, 0.1) }, { "index", 0 } } }) }, { "model", "embed-model" },
                { "usage", { { "prompt_tokens", 3 }, { "total_tokens", 3 } } } }.dump(),
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_executor));

    const hermit::public_api::HttpExecutor wrong_dimension{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"embed-model","usage":{"prompt_tokens":3,"total_tokens":3}})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, wrong_dimension), hermit::CommandLineException);

    cfg.llm.prompt = "conflicting typed text";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_executor), hermit::CommandLineException);
    cfg.llm.prompt.clear();
    cfg.llm.embedding_inputs = { "conflicting batch text" };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_executor), hermit::CommandLineException);
    cfg.llm.embedding_inputs.clear();
    cfg.llm.embedding_token_ids = "[11,12]";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_executor), hermit::CommandLineException);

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
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"list","data":[{"object":"embedding","index":0,"embedding":[0.1]}],"model":"embed","usage":{"prompt_tokens":0,"total_tokens":0}})", "application/json" };
    } };

    EXPECT_NO_THROW(hermit::llm::CreateEmbeddings(cfg, executor));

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

    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.model = "test-model";
    for (const std::string& invalid : { "!!!!", "AA=A", "====", "AAA", "" })
    {
        SCOPED_TRACE(invalid);
        const nlohmann::json response{ { "object", "list" },
            { "data", nlohmann::json::array({ { { "object", "embedding" }, { "embedding", invalid }, { "index", 0 } } }) },
            { "model", "test-model" }, { "usage", { { "prompt_tokens", 0 }, { "total_tokens", 0 } } } };
        const hermit::public_api::HttpExecutor invalid_executor{ [&response](const auto&)
        {
            return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, invalid_executor), hermit::CommandLineException);
    }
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
            return hermit::public_api::HttpResponseData{ 200, expected_input.front().is_number_integer()
                ? R"({"object":"list","data":[{"object":"embedding","index":0,"embedding":[0.1]}],"model":"embed","usage":{"prompt_tokens":0,"total_tokens":0}})"
                : R"({"object":"list","data":[{"object":"embedding","index":0,"embedding":[0.1]},{"object":"embedding","index":1,"embedding":[0.2]}],"model":"embed","usage":{"prompt_tokens":0,"total_tokens":0}})", "application/json" };
        } };

        EXPECT_NO_THROW(hermit::llm::CreateEmbeddings(cfg, executor));
    }
}

TEST(llm_backend_parameters, rejects_duplicate_embedding_response_keys)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.prompt = "text";
    const hermit::public_api::HttpExecutor executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"embedding":[1],"embed\u0064ing":[2]}]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_textgen_embedding_response_records)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "text-generation-webui";
    cfg.backend_connection.port = "5000";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.embedding_inputs = { "first", "second" };
    const std::string valid{ R"({"object":"list","data":[{"object":"embedding","index":1,"embedding":[0.2,0.3]},{"object":"embedding","index":0,"embedding":[0.1,0.4]}],"model":"embed","usage":{"prompt_tokens":0,"total_tokens":0}})" };
    const auto invoke = [&cfg](const nlohmann::json& response)
    {
        const hermit::public_api::HttpExecutor executor{ [&response](const auto&)
        {
            return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
        } };
        return hermit::llm::CreateEmbeddings(cfg, executor);
    };
    const auto original = nlohmann::json::parse(valid);
    EXPECT_NO_THROW(invoke(original));
    for (const auto& change : std::vector<std::function<void(nlohmann::json&)>>{
        [](auto& j) { j["data"].erase(0); },
        [](auto& j) { j["data"][0]["index"] = 0; },
        [](auto& j) { j["data"][0]["embedding"] = { 0.1 }; },
        [](auto& j) { j["data"][0]["object"] = "other"; },
        [](auto& j) { j.erase("model"); },
        [](auto& j) { j["usage"]["total_tokens"] = -1; } })
    {
        auto invalid = original;
        change(invalid);
        EXPECT_ANY_THROW(invoke(invalid));
    }
    cfg.llm.embedding_options = R"({"encoding_format":"base64"})";
    auto encoded = original;
    encoded["data"][0]["embedding"] = "AACAPw==";
    encoded["data"][1]["embedding"] = "AAAAAA==";
    EXPECT_NO_THROW(invoke(encoded));
    encoded["data"][1]["embedding"] = "invalid";
    EXPECT_ANY_THROW(invoke(encoded));
    const hermit::public_api::HttpExecutor never_send{ [](const auto&)
    {
        ADD_FAILURE() << "Invalid TextGen embedding options reached transport";
        return hermit::public_api::HttpResponseData{};
    } };
    for (const char* options : { R"({"encoding_format":null})", R"({"encoding_format":1})", R"({"user":false})" })
    {
        cfg.llm.embedding_options = options;
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, never_send), hermit::CommandLineException);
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

TEST(llm_backend_parameters, creates_batch_embeddings_with_backend_options)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.model = "embeddinggemma";
    cfg.llm.embedding_target = "/api/embed";
    cfg.llm.embedding_inputs = { "first", "second" };
    cfg.llm.embedding_options = R"({"truncate":false,"dimensions":1,"keep_alive":"5m"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json({ "first", "second" }));
        EXPECT_EQ(body.at("model"), "embeddinggemma");
        EXPECT_FALSE(body.at("truncate"));
        EXPECT_EQ(body.at("dimensions"), 1);
        EXPECT_EQ(body.at("keep_alive"), "5m");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"embeddinggemma","embeddings":[[0.1],[0.2]],"total_duration":2,"load_duration":1,"prompt_eval_count":2})",
            "application/json" };
    } };

    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor),
        R"({"model":"embeddinggemma","embeddings":[[0.1],[0.2]],"total_duration":2,"load_duration":1,"prompt_eval_count":2})");

    for (const std::string invalid_response : {
        R"(null)", R"({"model":"embeddinggemma"})",
        R"({"model":"embeddinggemma","embeddings":[[0.1]]})",
        R"({"model":"embeddinggemma","embeddings":[[0.1],[0.2,0.3]]})",
        R"({"model":"embeddinggemma","embeddings":[[0.1,0.2],[0.3,0.4]]})" })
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

TEST(llm_backend_parameters, classifies_textgen_moderation_input_and_response_separately)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor invalid{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
    } };
    cfg.llm.api_options = R"({"input":"hello"})";
    try
    {
        hermit::llm::CreateTgModerations(cfg, invalid);
        FAIL() << "Invalid response was accepted";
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
    cfg.llm.api_options = R"({"input":false})";
    try
    {
        hermit::llm::CreateTgModerations(cfg, invalid);
        FAIL() << "Invalid input was accepted";
    }
    catch (const boost::exception& error)
    {
        EXPECT_EQ(boost::get_error_info<hermit::error_info::Origin>(error), nullptr);
    }
}

TEST(llm_backend_parameters, includes_repetition_penalty_in_textgen_native_payload)
{
    hermit::TgParameters parameters;
    parameters.common.repetition_penalty = 0.8;
    parameters.common.explicitly_set_fields = { "repetition_penalty" };

    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_DOUBLE_EQ(request.at("repetition_penalty").get<double>(), 0.8);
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

TEST(llm_backend_parameters, classifies_invalid_token_count_responses_as_backend_failures)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.llm.token_count_target = "/v1/internal/token-count";
    for (const char* body : { "not-json", "{}", R"({"length":"5"})", R"({"length":-1})" })
    {
        const hermit::public_api::HttpExecutor executor{ [body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
        } };
        try
        {
            hermit::llm::SendTokenCountRequest(cfg, "hello", executor);
            FAIL() << "Invalid token count was accepted";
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

