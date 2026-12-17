#include <string>
#include <gtest/gtest.h>

#include "app_types.hpp"
#include "config.hpp"
#include "core.hpp"
#include "text_backend_catalog.hpp"
#include "tg_kc_config.hpp"

namespace
{
    struct TestTextBackend final : hermit::LlmBackendParameters
    {
        nlohmann::json GetRequestForCompletions(std::string_view prompt, int max_tokens) const override
        {
            return nlohmann::json::object({ { "prompt", prompt }, { "limit", max_tokens } });
        }
        std::string ParseResponseForCompletions(const std::string& response) const override
        {
            return nlohmann::json::parse(response).at("answer").get<std::string>();
        }
        nlohmann::json GetRequestForTokenCount(std::string_view prompt) const override
        {
            return nlohmann::json::object({ { "text", prompt } });
        }
        int ParseResponseForTokenCount(const std::string& response) const override
        {
            return nlohmann::json::parse(response).at("count").get<int>();
        }
        nlohmann::json GetRequestForChatCompletions(const nlohmann::json& messages) const override
        {
            return nlohmann::json::object({ { "messages", messages } });
        }
        std::string ParseResponseForChatCompletions(const std::string& response) const override
        {
            return ParseResponseForCompletions(response);
        }
        int GetMaxTokens() const override { return 12; }
        int GetTruncationLength() const override { return 100; }
    };
}

TEST(text_backend_contract, completion_requests_and_responses)
{
    hermit::TgParameters openai;
    openai.openai_compatible = true;
    hermit::KcParameters kobold;
    hermit::KcParameters ollama;
    ollama.ollama_compatible = true;
    struct Contract
    {
        const hermit::LlmBackendParameters& backend;
        const char* response;
    };
    const TestTextBackend test_backend;
    for (const Contract& contract : { Contract{ openai, R"({"choices":[{"text":"answer"}]})" },
        Contract{ kobold, R"({"results":[{"text":"answer"}]})" },
        Contract{ ollama, R"({"response":"answer"})" }, Contract{ test_backend, R"({"answer":"answer"})" } })
    {
        const nlohmann::json request = contract.backend.GetRequestForCompletions("prompt", 12);
        ASSERT_TRUE(request.is_object()) << request.dump();
        ASSERT_TRUE(request.contains("prompt")) << request.dump();
        EXPECT_EQ(request.at("prompt"), "prompt");
        EXPECT_EQ(contract.backend.ParseResponseForCompletions(contract.response), "answer");
    }
}

TEST(text_backend_catalog, names_modes_and_ports)
{
    constexpr std::array<std::string_view, 6> expected_ports{ "5000", "5001", "1234", "9931", "8000", "11434" };
    ASSERT_EQ(hermit::kTextBackends.size(), expected_ports.size());
    std::size_t index{};
    for (const auto& backend : hermit::kTextBackends)
    {
        EXPECT_EQ(hermit::FindTextBackend(backend.name), &backend);
        EXPECT_EQ(hermit::FindTextBackend(backend.mode), &backend);
        EXPECT_EQ(hermit::StringToCommandMode(backend.name), backend.mode);
        EXPECT_EQ(backend.default_port, expected_ports[index++]);
    }
    EXPECT_EQ(hermit::FindTextBackend("comfyui"), nullptr);
    EXPECT_EQ(hermit::FindTextBackend(hermit::CommandMode::kCu), nullptr);
}

TEST(text_backend_catalog, operation_routes_match_supported_backends)
{
    const auto* tg{ hermit::FindTextBackend("text-generation-webui") };
    const auto* kc{ hermit::FindTextBackend("koboldcpp") };
    const auto* llama{ hermit::FindTextBackend("llama-cpp") };
    const auto* vllm{ hermit::FindTextBackend("vllm") };
    const auto* ollama{ hermit::FindTextBackend("ollama") };
    ASSERT_NE(tg, nullptr);
    ASSERT_NE(kc, nullptr);
    ASSERT_NE(llama, nullptr);
    ASSERT_NE(vllm, nullptr);
    ASSERT_NE(ollama, nullptr);
    EXPECT_EQ(tg->tokenize_target, "/v1/internal/encode");
    EXPECT_EQ(kc->detokenize_target, "/api/extra/detokenize");
    EXPECT_EQ(llama->tokenize_target, "/tokenize");
    EXPECT_EQ(vllm->detokenize_target, "/detokenize");
    EXPECT_TRUE(ollama->tokenize_target.empty());
    EXPECT_EQ(ollama->embedding_target, "/api/embed");
    EXPECT_EQ(llama->embedding_target, "/v1/embeddings");
}

TEST(text_backend_catalog, accepts_a_test_catalog_without_registering_a_public_backend)
{
    constexpr std::array backends{ hermit::TextBackendInfo{ "test-backend", hermit::CommandMode::kTg, "12345", "/embed" } };
    static_assert(hermit::IsTextBackendCatalogValid(backends));
    constexpr std::array duplicate{ backends[0], backends[0] };
    static_assert(!hermit::IsTextBackendCatalogValid(duplicate));
    constexpr std::array incomplete{ hermit::TextBackendInfo{ "test", hermit::CommandMode::kTg, "12345", "/embed", "/encode" } };
    static_assert(!hermit::IsTextBackendCatalogValid(incomplete));
    const auto* backend{ hermit::FindTextBackend(backends, "test-backend") };
    ASSERT_NE(backend, nullptr);
    EXPECT_EQ(backend->default_port, "12345");
    EXPECT_EQ(hermit::FindTextBackend("test-backend"), nullptr);
}

TEST(command_mode, string_conversion)
{
    EXPECT_EQ(hermit::StringToCommandMode("text-generation-webui"), hermit::CommandMode::kTg);
    EXPECT_EQ(hermit::StringToCommandMode("koboldcpp"), hermit::CommandMode::kKc);
    EXPECT_EQ(hermit::StringToCommandMode("comfyui"), hermit::CommandMode::kCu);
    EXPECT_THROW(hermit::StringToCommandMode("png"), std::exception);
    EXPECT_THROW(hermit::StringToCommandMode("unknown"), std::exception);
}

TEST(core, converts_all_public_backend_modes)
{
    EXPECT_EQ(hermit::StringToLlmMode("completions"), hermit::LlmMode::kCompletions);
    EXPECT_EQ(hermit::StringToLlmMode("chat-completions"), hermit::LlmMode::kChatCompletions);
    EXPECT_EQ(hermit::StringToStableDiffusionMode("txt2img"), hermit::StableDiffusionMode::kTxt2img);
    EXPECT_EQ(hermit::StringToStableDiffusionMode("img2img"), hermit::StableDiffusionMode::kImg2img);
    EXPECT_THROW(hermit::StringToLlmMode("invalid"), std::exception);
    EXPECT_THROW(hermit::StringToStableDiffusionMode("invalid"), std::exception);
}

TEST(core, resolves_backend_request_targets)
{
    hermit::Config cfg;
    cfg.llm.completions_target = "/v1/completions";
    cfg.llm.chat_completions_target = "/v1/chat/completions";
    cfg.stable_diffusion.txt2img.target = "/sdapi/v1/txt2img";
    cfg.stable_diffusion.img2img.target = "/sdapi/v1/img2img";

    EXPECT_EQ(hermit::LlmModeToTarget(hermit::LlmMode::kCompletions, cfg), "/v1/completions");
    EXPECT_EQ(hermit::LlmModeToTarget(hermit::LlmMode::kChatCompletions, cfg), "/v1/chat/completions");
    EXPECT_EQ(hermit::StableDiffusionModeToTarget(hermit::StableDiffusionMode::kTxt2img, cfg), "/sdapi/v1/txt2img");
    EXPECT_EQ(hermit::StableDiffusionModeToTarget(hermit::StableDiffusionMode::kImg2img, cfg), "/sdapi/v1/img2img");
}
