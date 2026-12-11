#include <string>
#include <gtest/gtest.h>

#include "app_types.hpp"
#include "config.hpp"
#include "core.hpp"

TEST(command_mode, string_conversion)
{
    EXPECT_EQ(hermit::StringToCommandMode("text-generation-webui"), hermit::CommandMode::kTg);
    EXPECT_EQ(hermit::StringToCommandMode("koboldcpp"), hermit::CommandMode::kKc);
    EXPECT_EQ(hermit::StringToCommandMode("comfyui"), hermit::CommandMode::kCu);
    EXPECT_EQ(hermit::StringToCommandMode("create-process"), hermit::CommandMode::kCreateProcess);
    EXPECT_EQ(hermit::StringToCommandMode("terminate-process"), hermit::CommandMode::kTerminateProcess);
    EXPECT_EQ(hermit::StringToCommandMode("extract-png-parameters"), hermit::CommandMode::kExtractPngParameters);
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
