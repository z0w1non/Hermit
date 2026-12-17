#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "errors.hpp"
#include "public_http_adapter.hpp"
#include "backend_operation_contract.hpp"
#include "backend_failure_internal.hpp"
#include "llm_api.hpp"
#include "token_usage_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "llm_http_api_internal.hpp"
#include "sd_runtime_api.hpp"
#include "sb_runtime_api.hpp"

namespace
{
    nlohmann::json LoadBackendContracts()
    {
        const auto path{ std::filesystem::path{ __FILE__ }.parent_path() / "fixtures" / "backend-contracts.json" };
        std::ifstream input{ path };
        return nlohmann::json::parse(input);
    }
}

TEST(backend_contract, token_usage_preserves_missing_zero_and_detail_counts)
{
    using namespace hermit::llm::internal;
    const auto openai = ParseOpenAiTokenUsage(nlohmann::json::parse(
        R"({"prompt_tokens":10,"completion_tokens":4,"total_tokens":14,"prompt_tokens_details":{"cached_tokens":0},"completion_tokens_details":{"reasoning_tokens":2}})"));
    EXPECT_EQ(openai.input, 10);
    EXPECT_EQ(openai.output, 4);
    EXPECT_EQ(openai.total, 14);
    EXPECT_EQ(openai.cached_input, 0);
    EXPECT_EQ(openai.reasoning, 2);
    const auto ollama = ParseOllamaTokenUsage(nlohmann::json::parse(R"({"prompt_eval_count":0,"eval_count":3})"));
    EXPECT_EQ(ollama.input, 0);
    EXPECT_EQ(ollama.output, 3);
    EXPECT_FALSE(ollama.total);
    EXPECT_FALSE(ollama.reasoning);
    const auto responses = ParseOpenAiResponsesTokenUsage(nlohmann::json::parse(
        R"({"input_tokens":8,"output_tokens":2,"total_tokens":10,"input_tokens_details":{"cached_tokens":4},"output_tokens_details":{"reasoning_tokens":0}})"));
    EXPECT_EQ(responses.cached_input, 4);
    EXPECT_EQ(responses.reasoning, 0);
    EXPECT_EQ(responses.total, 10);
    EXPECT_THROW(ParseOpenAiTokenUsage(nlohmann::json::parse(
        R"({"prompt_tokens":2,"completion_tokens":3,"total_tokens":4})")), std::invalid_argument);
    EXPECT_THROW(ParseOllamaTokenUsage(nlohmann::json::parse(R"({"eval_count":-1})")), std::invalid_argument);
}

TEST(backend_contract, pending_stream_buffer_is_bounded)
{
    std::string buffer;
    hermit::llm::internal::AppendStreamEvent(buffer, "partial");
    EXPECT_EQ(buffer, "partial");
    const std::string oversized(hermit::llm::internal::kMaxPendingEventBytes, 'x');
    EXPECT_THROW(hermit::llm::internal::AppendStreamEvent(buffer, oversized), std::length_error);
    EXPECT_EQ(buffer, "partial");
}

TEST(backend_contract, failure_classification_never_retries_sent_requests)
{
    using namespace hermit::internal;
    EXPECT_EQ(ClassifyFailure(401, false, false, true).kind, FailureKind::kAuthentication);
    EXPECT_EQ(ClassifyFailure(429, false, true, true).retry, RetryAdvice::kNever);
    EXPECT_EQ(ClassifyFailure(503, false, false, true).retry, RetryAdvice::kOnlyIfIdempotentAndUnsent);
    EXPECT_EQ(ClassifyFailure(0, true, false, false).kind, FailureKind::kTransport);
    EXPECT_EQ(ClassifyFailure(0, true, false, false).retry, RetryAdvice::kNever);
    try
    {
        hermit::public_api::EnsureSuccess({ 429 });
        FAIL() << "Expected HTTP status failure";
    }
    catch (const hermit::HttpStatusException& error)
    {
        const auto* failure = boost::get_error_info<FailureInfo>(error);
        ASSERT_NE(failure, nullptr);
        EXPECT_EQ(failure->kind, FailureKind::kRateLimit);
        EXPECT_EQ(failure->retry, RetryAdvice::kNever);
    }
}

TEST(backend_contract, embedding_request_builder_is_repeatable_and_preserves_config)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.embedding_target = "/api/embed";
    cfg.llm.model = "fixture";
    cfg.llm.embedding_inputs = { "first", "second" };
    cfg.llm.embedding_options = R"({"truncate":false})";
    const auto first = hermit::llm::internal::BuildEmbeddingRequest(cfg);
    const auto second = hermit::llm::internal::BuildEmbeddingRequest(cfg);
    EXPECT_EQ(first.body, second.body);
    EXPECT_EQ(first.target, "/api/embed");
    EXPECT_EQ(nlohmann::json::parse(first.body), nlohmann::json::parse(
        R"({"model":"fixture","input":["first","second"],"truncate":false})"));
    EXPECT_EQ(cfg.llm.embedding_options, R"({"truncate":false})");
}

TEST(backend_contract, embedding_capabilities_match_request_inputs)
{
    using namespace hermit::llm::internal;
    for (const auto& contract : kEmbeddingContracts)
    {
        SCOPED_TRACE(std::string{ contract.backend } + std::string{ contract.target });
        ASSERT_NE(FindEmbeddingContract(contract.backend, contract.target), nullptr);
        if (contract.batch == Capability::kConditional) EXPECT_FALSE(contract.condition.empty());
        hermit::Config cfg;
        cfg.llm.backend_name = contract.backend;
        cfg.llm.embedding_target = contract.target;
        cfg.llm.model = "fixture";
        cfg.llm.prompt = "text";
        const auto request = BuildEmbeddingRequest(cfg);
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(request.target, contract.target);
        EXPECT_EQ(body.at(std::string{ contract.input_field }), "text");
    }
    EXPECT_EQ(FindEmbeddingContract("unknown", "/embedding"), nullptr);
}

TEST(backend_contract, embedding_contract_rejects_missing_required_model_and_preserves_single_input_limits)
{
    using namespace hermit::llm::internal;
    for (const auto& contract : kEmbeddingContracts)
    {
        SCOPED_TRACE(std::string{ contract.backend } + std::string{ contract.target });
        hermit::Config cfg;
        cfg.llm.backend_name = contract.backend;
        cfg.llm.embedding_target = contract.target;
        cfg.llm.prompt = "text";
        if (contract.model_required) EXPECT_ANY_THROW(BuildEmbeddingRequest(cfg));
        cfg.llm.model = "fixture";
        cfg.llm.prompt.clear();
        cfg.llm.embedding_inputs = { "one", "two" };
        if (contract.batch == Capability::kUnsupported) EXPECT_ANY_THROW(BuildEmbeddingRequest(cfg));
        else
        {
            const auto request = BuildEmbeddingRequest(cfg);
            const auto body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at(std::string{ contract.input_field }).size(), 2);
        }
    }
}

TEST(backend_contract, text_completion_request_and_response_fixtures)
{
    const auto contracts = LoadBackendContracts();
    for (const std::string& name : { "text-generation-webui", "ollama" })
    {
        const auto& contract{ contracts.at(name) };
        SCOPED_TRACE(name);
        EXPECT_FALSE(contract.at("source").get<std::string>().empty());
        hermit::Config cfg;
        cfg.llm.backend_name = name;
        cfg.llm.completions_target = contract.at("target").get<std::string>();
        cfg.tg.common.model = "fixture-model";
        cfg.kc.model = "fixture-model";
        cfg.kc.ollama_compatible = name == "ollama";
        cfg.tg.openai_compatible = name == "text-generation-webui";
        const auto expected_request = contract.at("request");
        const hermit::public_api::HttpExecutor executor{ [&contract, &expected_request](const auto& request)
        {
            EXPECT_EQ(request.target, contract.at("target"));
            EXPECT_EQ(nlohmann::json::parse(request.body), expected_request);
            return hermit::public_api::HttpResponseData{ 200, contract.at("response").dump(), "application/json" };
        } };
        const auto body = name == "ollama" ? cfg.kc.GetRequestForCompletions("hello", 8)
            : cfg.tg.GetRequestForCompletions("hello", 8);
        EXPECT_EQ(body, expected_request);
        if (name == "text-generation-webui")
            EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.tg, 8, executor), "world");
        else
        {
            const hermit::public_api::HttpStreamExecutor stream{ [&contract](const auto& request, const auto& handler)
            {
                EXPECT_EQ(request.target, contract.at("target"));
                EXPECT_EQ(nlohmann::json::parse(request.body), contract.at("request"));
                const auto record{ contract.at("response").dump() + "\n" };
                for (const char character : record) EXPECT_TRUE(handler(std::string_view{ &character, 1 }));
                return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
            } };
            EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.kc, 8, stream), "world");
        }
    }
}

TEST(backend_contract, image_request_and_binary_response_fixture)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("stable-diffusion-webui") };
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.txt2img.target = contract.at("target").get<std::string>();
    const hermit::public_api::HttpExecutor executor{ [&contract](const auto& request)
    {
        EXPECT_EQ(request.target, contract.at("target"));
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), contract.at("request").at("prompt"));
        EXPECT_EQ(body.at("negative_prompt"), contract.at("request").at("negative_prompt"));
        return hermit::public_api::HttpResponseData{ 200, contract.at("response").dump(), "application/json" };
    } };
    EXPECT_EQ(hermit::sd::SendRequest(cfg, "blue square", "blur", executor), "image");
}

TEST(backend_contract, voice_request_and_wav_response_fixture)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("style-bert-vits2") };
    hermit::Config cfg;
    cfg.sb.target = contract.at("target").get<std::string>();
    const std::string wav{ "RIFF\0\0\0\0WAVE", 12 };
    const hermit::public_api::HttpExecutor executor{ [&contract, &wav](const auto& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target.substr(0, request.target.find('?')), contract.at("target"));
        EXPECT_NE(request.target.find("text=hello"), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, wav, contract.at("response_content_type").get<std::string>(), true };
    } };
    EXPECT_EQ(hermit::sb::SendRequest(cfg, "hello", executor), wav);
}

TEST(backend_contract, image_failure_and_changed_field_are_detectable)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("stable-diffusion-webui") };
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.txt2img.target = contract.at("target").get<std::string>();
    const hermit::public_api::HttpExecutor rejected{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 429, "", "application/json" };
    } };
    EXPECT_THROW(hermit::sd::SendRequest(cfg, "blue square", "blur", rejected), std::exception);
    const hermit::public_api::HttpExecutor changed{ [&contract](const auto& request)
    {
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), contract.at("request").at("prompt"));
        return hermit::public_api::HttpResponseData{ 200, R"({"images":[]})", "application/json" };
    } };
    EXPECT_THROW(hermit::sd::SendRequest(cfg, "blue square", "blur", changed), std::exception);
}

TEST(backend_contract, semantic_comparison_detects_mutated_request_fields)
{
    const auto contracts = LoadBackendContracts();
    const auto expected = contracts.at("text-generation-webui").at("request");
    auto reordered = nlohmann::json::parse(R"({"stream":false,"prompt":"hello","model":"fixture-model"})");
    EXPECT_EQ(reordered, expected);
    reordered.erase("prompt");
    EXPECT_NE(reordered, expected);
    reordered = expected;
    reordered["stream"] = true;
    EXPECT_NE(reordered, expected);
}

TEST(backend_contract, rejects_incomplete_ollama_stream)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("ollama") };
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.completions_target = contract.at("target").get<std::string>();
    cfg.kc.ollama_compatible = true;
    const hermit::public_api::HttpStreamExecutor stream{ [&contract](const auto&, const auto& handler)
    {
        auto record = contract.at("response");
        record["done"] = false;
        EXPECT_TRUE(handler(record.dump() + "\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
    } };
    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.kc, 8, stream), std::exception);
}

TEST(backend_contract, stream_transport_failure_propagates_after_partial_data)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.completions_target = "/api/generate";
    cfg.kc.ollama_compatible = true;
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto& request, const auto& handler) -> hermit::public_api::HttpStreamResponseData
    {
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_TRUE(handler(R"({"model":"fixture","created_at":"now","response":"partial","done":false})" "\n"));
        throw std::runtime_error{ "simulated transport timeout" };
    } };
    cfg.timeout_request = 7;
    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.kc, 8, stream), std::runtime_error);
}

TEST(backend_contract, responses_stream_cancellation_does_not_require_a_terminal_event)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "openai";
    cfg.llm.api_options = R"({"model":"fixture","input":"hello","stream":true})";
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto& handler)
    {
        EXPECT_FALSE(handler("data: {\"type\":\"response.created\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream", true };
    } };
    const auto response = hermit::llm::CreateOpenAiResponseStream(cfg, stream, [](std::string_view) { return false; });
    EXPECT_TRUE(response.stopped_by_handler);
}
