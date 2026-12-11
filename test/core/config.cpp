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

#include "app_types.hpp"
#include "builtin.hpp"
#include "cli/command_line_models_internal.hpp"
#include "command_line.hpp"
#include "config.hpp"
#include "context.hpp"
#include "core.hpp"
#include "filesystem.hpp"
#include "errors.hpp"
#include "llm.hpp"
#include "llm_types.hpp"
#include "lru.hpp"
#include "lru_impl.hpp"
#include "log.hpp"
#include "media_config.hpp"
#include "parser.hpp"
#include "png.hpp"
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "test_support.hpp"



TEST(command_line, SplitCommandLineArgs)
{
    const auto args{ hermit::command_line::SplitCommandLineArgs("server.exe --model \"model name.gguf\" --flag") };
    ASSERT_EQ(args.size(), 4U);
    EXPECT_EQ(args[0], "server.exe");
    EXPECT_EQ(args[1], "--model");
    EXPECT_EQ(args[2], "model name.gguf");
    EXPECT_EQ(args[3], "--flag");
}

TEST(command_line, parses_user_defined_variables_without_truncating_values)
{
    hermit::Context ctx;
    const std::vector<std::string> definitions{ "name=first", "name=last=value", "=ignored", "missing_separator" };
    hermit::command_line::ParseUserDefinedVariables(definitions, ctx);

    ASSERT_NE(ctx.get("name"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*ctx.get("name")), "last=value");
    EXPECT_EQ(ctx.get("ignored"), nullptr);
    EXPECT_EQ(ctx.get("missing_separator"), nullptr);
}

TEST(command_line, reads_config_stream_and_notifies_kebab_case_llm_options)
{
    hermit::Config cfg;
    const boost::program_options::options_description options{ hermit::command_line::MakeOptionsDescription(cfg) };
    boost::program_options::variables_map variables;
    std::istringstream config_stream{ "backend=koboldcpp\ngeneration-mode=completions\nbackend-host=config.example\nmax-completion-iterations=7\n" };

    hermit::command_line::ParseConfigStream(options, config_stream, variables);
    boost::program_options::notify(variables);

    EXPECT_EQ(variables.at("backend").as<std::string>(), "koboldcpp");
    EXPECT_EQ(cfg.llm.mode, hermit::LlmMode::kCompletions);
    EXPECT_EQ(cfg.backend_connection.host, "config.example");
    EXPECT_EQ(cfg.llm.max_completion_iterations, 7);
    EXPECT_EQ(variables.at("backend").as<std::string>(), "koboldcpp");
}

TEST(command_line, reads_generation_mode_from_text_backend_scoped_ini)
{
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        {
            hermit::Config cfg;
            const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
            boost::program_options::variables_map values;
            std::istringstream config;

            hermit::command_line::ParseConfigStream(options, config, values);
            boost::program_options::notify(values);

            EXPECT_EQ(cfg.llm.mode, hermit::LlmMode::kCompletions) << backend;
        }
        for (const auto& [mode, expected] : std::vector<std::pair<std::string, hermit::LlmMode>>{
            { "completions", hermit::LlmMode::kCompletions }, { "chat-completions", hermit::LlmMode::kChatCompletions } })
        {
            hermit::Config cfg;
            const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
            boost::program_options::variables_map values;
            std::istringstream config{ "generation-mode=" + mode + "\n" };

            hermit::command_line::ParseConfigStream(options, config, values);
            boost::program_options::notify(values);

            EXPECT_EQ(cfg.llm.mode, expected) << backend << ": " << mode;
        }
    }
}

TEST(command_line, reads_shared_dry_strength_controls_from_backend_scoped_ini)
{
    for (const std::string& backend : { "text-generation-webui", "koboldcpp" })
    {
        hermit::Config defaults;
        const auto default_options{ hermit::command_line::MakeOptionsDescription(defaults, "generate", "", backend) };
        boost::program_options::variables_map default_values;
        std::istringstream default_config;

        hermit::command_line::ParseConfigStream(default_options, default_config, default_values);
        boost::program_options::notify(default_values);

        if (backend == "text-generation-webui")
        {
            EXPECT_DOUBLE_EQ(defaults.tg.common.dry_multiplier, 0.0);
            EXPECT_DOUBLE_EQ(defaults.tg.common.dry_base, 1.75);
        }
        else
        {
            EXPECT_DOUBLE_EQ(defaults.kc.common.dry_multiplier, 0.0);
            EXPECT_DOUBLE_EQ(defaults.kc.common.dry_base, 1.75);
        }

        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "dry-multiplier=0.8\ndry-base=1.9\n" };

        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);

        if (backend == "text-generation-webui")
        {
            EXPECT_DOUBLE_EQ(cfg.tg.common.dry_multiplier, 0.8);
            EXPECT_DOUBLE_EQ(cfg.tg.common.dry_base, 1.9);
        }
        else
        {
            EXPECT_DOUBLE_EQ(cfg.kc.common.dry_multiplier, 0.8);
            EXPECT_DOUBLE_EQ(cfg.kc.common.dry_base, 1.9);
        }
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(unsupported_cfg, "generate", "", "ollama") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "dry-multiplier=0.8\ndry-base=1.9\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config, unsupported_values),
        boost::program_options::unknown_option);
}

TEST(command_line, reads_tail_free_sampling_from_backend_scoped_ini)
{
    for (const std::string& backend : { "text-generation-webui", "koboldcpp" })
    {
        hermit::Config defaults;
        const auto default_options{ hermit::command_line::MakeOptionsDescription(defaults, "generate", "", backend) };
        boost::program_options::variables_map default_values;
        std::istringstream default_config;
        hermit::command_line::ParseConfigStream(default_options, default_config, default_values);
        boost::program_options::notify(default_values);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? defaults.tg.common.tfs : defaults.kc.common.tfs, 1.0);

        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "tail-free-sampling=0.65\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? cfg.tg.common.tfs : cfg.kc.common.tfs, 0.65);
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(unsupported_cfg, "generate", "", "ollama") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "tail-free-sampling=0.65\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config, unsupported_values),
        boost::program_options::unknown_option);
}

TEST(command_line, reads_repetition_penalty_range_from_backend_scoped_ini)
{
    for (const std::string& backend : { "text-generation-webui", "koboldcpp" })
    {
        hermit::Config defaults;
        const auto default_options{ hermit::command_line::MakeOptionsDescription(defaults, "generate", "", backend) };
        boost::program_options::variables_map default_values;
        std::istringstream default_config;
        hermit::command_line::ParseConfigStream(default_options, default_config, default_values);
        boost::program_options::notify(default_values);

        if (backend == "text-generation-webui")
        {
            EXPECT_EQ(defaults.tg.common.repetition_penalty_range, 0);
        }
        else
        {
            EXPECT_EQ(defaults.kc.common.rep_pen_range, 0);
        }

        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "repetition-penalty-range=256\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);

        if (backend == "text-generation-webui")
        {
            EXPECT_EQ(cfg.tg.common.repetition_penalty_range, 256);
        }
        else
        {
            EXPECT_EQ(cfg.kc.common.rep_pen_range, 256);
        }

        hermit::Config zero_cfg;
        const auto zero_options{ hermit::command_line::MakeOptionsDescription(zero_cfg, "generate", "", backend) };
        boost::program_options::variables_map zero_values;
        std::istringstream zero_config{ "repetition-penalty-range=0\n" };
        hermit::command_line::ParseConfigStream(zero_options, zero_config, zero_values);
        boost::program_options::notify(zero_values);
        EXPECT_EQ(backend == "text-generation-webui" ? zero_cfg.tg.common.repetition_penalty_range : zero_cfg.kc.common.rep_pen_range, 0);

        hermit::Config invalid_cfg;
        const auto invalid_options{ hermit::command_line::MakeOptionsDescription(invalid_cfg, "generate", "", backend) };
        boost::program_options::variables_map invalid_values;
        std::istringstream invalid_config{ "repetition-penalty-range=-1\n" };
        hermit::command_line::ParseConfigStream(invalid_options, invalid_config, invalid_values);
        EXPECT_THROW(boost::program_options::notify(invalid_values), boost::program_options::validation_error) << backend;
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(unsupported_cfg, "generate", "", "ollama") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "repetition-penalty-range=256\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config, unsupported_values),
        boost::program_options::unknown_option);
}

TEST(command_line, reads_dry_sequence_breakers_from_backend_scoped_ini)
{
    const std::vector<std::string> expected{ "STOP", "END" };
    for (const std::string& backend : { "text-generation-webui", "koboldcpp" })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "dry-sequence-breakers=STOP\ndry-sequence-breakers=END\n" };

        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);

        if (backend == "text-generation-webui")
        {
            EXPECT_EQ(nlohmann::json::parse(cfg.tg.common.dry_sequence_breakers).get<std::vector<std::string>>(), expected);
        }
        else
        {
            EXPECT_EQ(cfg.kc.common.dry_sequence_breakers, expected);
        }
    }
}

TEST(command_line, reads_shared_guidance_scale_from_backend_scoped_ini)
{
    for (const auto& [backend, expected] : std::vector<std::pair<std::string, double>>{
        { "text-generation-webui", 1.5 }, { "stable-diffusion-webui", 8.0 } })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "guidance-scale=" + std::to_string(expected) + "\n" };

        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);

        if (backend == "text-generation-webui")
        {
            EXPECT_DOUBLE_EQ(cfg.tg.common.guidance_scale, expected);
        }
        else
        {
            EXPECT_DOUBLE_EQ(cfg.stable_diffusion.common.cfg_scale, expected);
        }
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(
        unsupported_cfg, "generate", "", "koboldcpp") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "guidance-scale=1.5\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options,
        unsupported_config, unsupported_values), boost::program_options::unknown_option);
}

TEST(command_line, reads_reasoning_markers_from_text_backend_scoped_ini)
{
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        hermit::Config default_cfg;
        const auto default_options{ hermit::command_line::MakeOptionsDescription(default_cfg, "generate", "", backend) };
        boost::program_options::variables_map default_values;
        std::istringstream empty_config;
        hermit::command_line::ParseConfigStream(default_options, empty_config, default_values);
        boost::program_options::notify(default_values);
        EXPECT_TRUE(default_cfg.llm.reasoning_prefix.empty()) << backend;
        EXPECT_TRUE(default_cfg.llm.reasoning_suffix.empty()) << backend;

        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "reasoning-prefix=<think>\nreasoning-suffix=</think>\n" };

        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);

        EXPECT_EQ(cfg.llm.reasoning_prefix, "<think>") << backend;
        EXPECT_EQ(cfg.llm.reasoning_suffix, "</think>") << backend;
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(
        unsupported_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "reasoning-prefix=<think>\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options,
        unsupported_config, unsupported_values), boost::program_options::unknown_option);

    hermit::Config unsupported_action_cfg;
    const auto unsupported_action_options{ hermit::command_line::MakeOptionsDescription(
        unsupported_action_cfg, "models", "list", "text-generation-webui") };
    boost::program_options::variables_map unsupported_action_values;
    std::istringstream unsupported_action_config{ "reasoning-suffix=</think>\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_action_options,
        unsupported_action_config, unsupported_action_values), boost::program_options::unknown_option);
}

TEST(command_line, reads_code_block_extraction_from_text_backend_scoped_ini)
{
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        hermit::Config default_cfg;
        const auto default_options{ hermit::command_line::MakeOptionsDescription(default_cfg, "generate", "", backend) };
        boost::program_options::variables_map default_values;
        std::istringstream empty_config;
        hermit::command_line::ParseConfigStream(default_options, empty_config, default_values);
        boost::program_options::notify(default_values);
        EXPECT_FALSE(default_cfg.llm.code_block_extract) << backend;

        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "code-block-extract=true\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_TRUE(cfg.llm.code_block_extract) << backend;
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(
        unsupported_cfg, "generate", "", "comfyui") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "code-block-extract=true\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options,
        unsupported_config, unsupported_values), boost::program_options::unknown_option);

    hermit::Config unsupported_action_cfg;
    const auto unsupported_action_options{ hermit::command_line::MakeOptionsDescription(
        unsupported_action_cfg, "models", "list", "text-generation-webui") };
    boost::program_options::variables_map unsupported_action_values;
    std::istringstream unsupported_action_config{ "code-block-extract=true\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_action_options,
        unsupported_action_config, unsupported_action_values), boost::program_options::unknown_option);
}

TEST(command_line, scoped_ini_schema_matches_command_backend_options)
{
    for (const auto& [command, action] : std::vector<std::pair<std::string, std::string>>{
        { "models", "list" }, { "loras", "list" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(
            cfg, command, action, "text-generation-webui") };
        boost::program_options::variables_map values;
        std::istringstream config{ "text-generation-webui-admin-key=admin-ini-token\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.tg.admin_api_key, "admin-ini-token") << command << ' ' << action;
    }
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(
            cfg, "models", "info", "text-generation-webui") };
        boost::program_options::variables_map values;
        std::istringstream config{ "text-generation-webui-admin-key=admin-ini-token\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
    }
    for (const auto& [action, option, value] : std::vector<std::tuple<std::string, std::string, std::string>>{
        { "encode", "tokenize-target", "/custom-tokenize" }, { "encode", "tokenize-json", R"({"add_special_tokens":false})" },
        { "decode", "detokenize-target", "/custom-detokenize" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(
            cfg, "tokenize", action, "text-generation-webui") };
        boost::program_options::variables_map values;
        std::istringstream config{ option + "=" + value + "\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option)
            << action << ' ' << option;
    }

    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "embeddings", "create", "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "model=embed-model\nembedding-token-ids=[[11,12],[21,22,23]]\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.llm.model, "embed-model");
        EXPECT_EQ(cfg.llm.embedding_token_ids, "[[11,12],[21,22,23]]");
    }
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "embeddings", "create", "ollama") };
        boost::program_options::variables_map values;
        std::istringstream config{ "model=embed-model\nembedding-token-ids=[11,12]\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
    }

    for (const auto& [action, expected_max_results] : std::vector<std::pair<std::string, bool>>{
        { "search", true }, { "fetch", false } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "web", action, "ollama") };
        boost::program_options::variables_map values;
        std::istringstream config{ expected_max_results
            ? "ollama-web-target=local\nollama-web-max-results=7\n"
            : "ollama-web-target=local\nollama-web-url=https://example.com\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.ollama.web_target, "local") << action;
        if (expected_max_results) EXPECT_EQ(cfg.ollama.web_max_results, 7);
        else EXPECT_EQ(cfg.ollama.web_url, "https://example.com");
    }
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "web", "search", "ollama") };
        boost::program_options::variables_map values;
        std::istringstream config{ "ollama-web-url=https://example.com\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
    }
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "web", "fetch", "ollama") };
        boost::program_options::variables_map values;
        std::istringstream config{ "ollama-web-max-results=7\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
    }

    for (const auto& [command, action] : std::vector<std::pair<std::string, std::string>>{
        { "responses", "count-tokens" }, { "chat-completions", "count-tokens" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, "llama-cpp") };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"token-count"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"token-count"})") << command;
    }

    for (const std::string& backend : { "vllm", "llama-cpp" })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "messages", "count-tokens", backend) };
        std::istringstream ini{ "http-headers={\"X-Proxy-Token\":\"messages-count\"}\n" };
        boost::program_options::variables_map variables;
        boost::program_options::store(boost::program_options::parse_config_file(ini, options, true), variables);
        boost::program_options::notify(variables);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"messages-count"})") << backend;
    }

    for (const std::string& action : { "list", "upload", "delete" })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "voices", action, "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"vllm-voice"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"vllm-voice"})") << action;
    }

    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "grammar", "convert", "koboldcpp") };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"grammar"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"grammar"})");
    }

    for (const auto& [command, action] : std::vector<std::pair<std::string, std::string>>{
        { "generate", "" }, { "editor", "version" }, { "editor", "g2p" }, { "editor", "normalize" },
        { "editor", "synthesis" }, { "editor", "multi-synthesis" }, { "editor", "dictionary-list" },
        { "editor", "dictionary-add" }, { "editor", "dictionary-update" }, { "editor", "dictionary-delete" },
        { "models", "editor-list" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(
            cfg, command, action, "style-bert-vits2") };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"style-bert-vits2"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"style-bert-vits2"})") << command << ' ' << action;
    }

    hermit::Config image_generation_cfg{};
    const auto image_generation_options{ hermit::command_line::MakeOptionsDescription(
        image_generation_cfg, "generate", "", "stable-diffusion-webui") };
    boost::program_options::variables_map image_generation_values;
    std::istringstream image_generation_config{ R"(http-headers={"X-Proxy-Token":"image-generation"})" "\n" };
    hermit::command_line::ParseConfigStream(image_generation_options, image_generation_config, image_generation_values);
    boost::program_options::notify(image_generation_values);
    EXPECT_EQ(image_generation_cfg.http_headers, R"({"X-Proxy-Token":"image-generation"})");

    hermit::Config vertex_predict_cfg{};
    const auto vertex_predict_options{ hermit::command_line::MakeOptionsDescription(
        vertex_predict_cfg, "vertex-ai", "predict", "llama-cpp") };
    boost::program_options::variables_map vertex_predict_values;
    std::istringstream vertex_predict_config{ R"(http-headers={"X-Proxy-Token":"vertex-ai"})" "\n" };
    hermit::command_line::ParseConfigStream(vertex_predict_options, vertex_predict_config, vertex_predict_values);
    boost::program_options::notify(vertex_predict_values);
    EXPECT_EQ(vertex_predict_cfg.http_headers, R"({"X-Proxy-Token":"vertex-ai"})");

    hermit::Config render_model_cfg{};
    const auto render_model_options{ hermit::command_line::MakeOptionsDescription(
        render_model_cfg, "render", "create", "vllm") };
    boost::program_options::variables_map render_model_values;
    std::istringstream render_model_config{ "model=render-ini-model\n" };
    hermit::command_line::ParseConfigStream(render_model_options, render_model_config, render_model_values);
    boost::program_options::notify(render_model_values);
    EXPECT_EQ(render_model_cfg.llm.model, "render-ini-model");

    for (const auto& [command, backend] : std::vector<std::pair<std::string, std::string>>{
        { "batch-chat", "vllm" }, { "rerank", "vllm" }, { "rerank", "llama-cpp" },
        { "pooling", "vllm" }, { "classify", "vllm" }, { "score", "vllm" },
        { "generative-score", "vllm" }, { "token-generation", "vllm" }, { "render", "vllm" },
        { "derender", "vllm" }, { "cohere-embed", "vllm" },
        { "decisions", "lm-studio" }, { "decisions", "vllm" },
        { "systemone", "lm-studio" }, { "systemone", "ollama" }, { "systemone", "vllm" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, "create", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"task-api"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"task-api"})") << command << ' ' << backend;
    }

    for (const auto& [action, backend] : std::vector<std::pair<std::string, std::string>>{
        { "list", "text-generation-webui" }, { "list", "koboldcpp" }, { "list", "lm-studio" },
        { "list", "llama-cpp" }, { "list", "vllm" }, { "list", "ollama" },
        { "openai-list", "text-generation-webui" }, { "openai-list", "koboldcpp" },
        { "openai-list", "lm-studio" }, { "openai-list", "ollama" }, { "recommendations", "ollama" },
        { "openai-show", "text-generation-webui" }, { "openai-show", "ollama" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "models", action, backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"model-list"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"model-list"})") << action << ' ' << backend;
    }

    hermit::Config ollama_cloud_status_cfg{};
    const auto ollama_cloud_status_options{ hermit::command_line::MakeOptionsDescription(
        ollama_cloud_status_cfg, "cloud", "status", "ollama") };
    boost::program_options::variables_map ollama_cloud_status_values;
    std::istringstream ollama_cloud_status_config{ R"(http-headers={"X-Proxy-Token":"cloud-status"})" "\n" };
    hermit::command_line::ParseConfigStream(ollama_cloud_status_options, ollama_cloud_status_config, ollama_cloud_status_values);
    boost::program_options::notify(ollama_cloud_status_values);
    EXPECT_EQ(ollama_cloud_status_cfg.http_headers, R"({"X-Proxy-Token":"cloud-status"})");

    for (const auto& [command, header_value] : std::vector<std::pair<std::string, std::string>>{
        { "usage", "usage" }, { "balance", "balance" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, "show", "ollama") };
        boost::program_options::variables_map values;
        const std::string config_text{ "http-headers={\"X-Proxy-Token\":\"" + header_value + "\"}\n" };
        std::istringstream config{ config_text };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, "{\"X-Proxy-Token\":\"" + header_value + "\"}") << command;
    }

    for (const auto& [command, action, backend] : std::vector<std::tuple<std::string, std::string, std::string>>{
        { "models", "show", "koboldcpp" }, { "models", "show", "lm-studio" }, { "models", "show", "ollama" },
        { "models", "running", "koboldcpp" }, { "models", "running", "ollama" },
        { "models", "ollama-version", "koboldcpp" }, { "models", "ollama-version", "ollama" }, { "models", "version", "ollama" },
        { "models", "reload-config", "koboldcpp" }, { "models", "admin-list", "koboldcpp" },
        { "admin-state", "check", "koboldcpp" }, { "admin-state", "save", "koboldcpp" },
        { "admin-state", "load", "koboldcpp" }, { "admin-state", "clear", "koboldcpp" },
        { "models", "create", "ollama" }, { "models", "copy", "ollama" }, { "models", "delete", "ollama" },
        { "models", "pull", "ollama" }, { "models", "push", "ollama" },
        { "models", "load", "lm-studio" }, { "models", "unload", "lm-studio" },
        { "models", "download", "lm-studio" }, { "models", "download-status", "lm-studio" },
        { "models", "load", "llama-cpp" }, { "models", "unload", "llama-cpp" },
        { "models", "download", "llama-cpp" }, { "models", "delete", "llama-cpp" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"model-api"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"model-api"})") << command << ' ' << action << ' ' << backend;
    }

    for (const auto& [command, action] : std::vector<std::pair<std::string, std::string>>{
        { "server", "slots" }, { "server", "metrics" }, { "server", "properties" }, { "slot-cache", "save" },
        { "slot-cache", "restore" }, { "slot-cache", "erase" }, { "apply-template", "create" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, "llama-cpp") };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"llama-api"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"llama-api"})") << command << ' ' << action;
    }

    hermit::Config ollama_account_cfg{};
    const auto ollama_account_options{ hermit::command_line::MakeOptionsDescription(
        ollama_account_cfg, "account", "disconnect", "ollama") };
    boost::program_options::variables_map ollama_account_values;
    std::istringstream ollama_account_config{ "ollama-account-encoded-key=encoded-key\n" };
    hermit::command_line::ParseConfigStream(ollama_account_options, ollama_account_config, ollama_account_values);
    boost::program_options::notify(ollama_account_values);
    EXPECT_EQ(ollama_account_cfg.ollama.account_encoded_key, "encoded-key");

    hermit::Config wrong_ollama_account_cfg{};
    const auto wrong_ollama_account_options{ hermit::command_line::MakeOptionsDescription(
        wrong_ollama_account_cfg, "account", "signout", "ollama") };
    boost::program_options::variables_map wrong_ollama_account_values;
    std::istringstream wrong_ollama_account_config{ "ollama-account-encoded-key=encoded-key\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ollama_account_options,
        wrong_ollama_account_config, wrong_ollama_account_values), boost::program_options::unknown_option);

    hermit::Config comfy_experimental_folder_cfg{};
    const auto comfy_experimental_folder_options{ hermit::command_line::MakeOptionsDescription(
        comfy_experimental_folder_cfg, "comfyui", "models-experimental-folder") };
    boost::program_options::variables_map comfy_experimental_folder_values;
    std::istringstream comfy_experimental_folder_config{ "comfyui-model-folder=checkpoints\n" };
    hermit::command_line::ParseConfigStream(comfy_experimental_folder_options, comfy_experimental_folder_config,
        comfy_experimental_folder_values);
    boost::program_options::notify(comfy_experimental_folder_values);
    EXPECT_EQ(comfy_experimental_folder_cfg.cu.api_model_folder, "checkpoints");

    hermit::Config wrong_comfy_experimental_folder_cfg{};
    const auto wrong_comfy_experimental_folder_options{ hermit::command_line::MakeOptionsDescription(
        wrong_comfy_experimental_folder_cfg, "comfyui", "models-experimental") };
    boost::program_options::variables_map wrong_comfy_experimental_folder_values;
    std::istringstream wrong_comfy_experimental_folder_config{ "comfyui-model-folder=checkpoints\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_comfy_experimental_folder_options,
        wrong_comfy_experimental_folder_config, wrong_comfy_experimental_folder_values), boost::program_options::unknown_option);

    hermit::Config comfy_model_preview_cfg{};
    const auto comfy_model_preview_options{ hermit::command_line::MakeOptionsDescription(comfy_model_preview_cfg, "comfyui", "model-preview") };
    boost::program_options::variables_map comfy_model_preview_values;
    std::istringstream comfy_model_preview_config{
        "comfyui-model-folder=checkpoints\ncomfyui-model-path-index=0\ncomfyui-model-file=nested/model.safetensors\n" };
    hermit::command_line::ParseConfigStream(comfy_model_preview_options, comfy_model_preview_config, comfy_model_preview_values);
    boost::program_options::notify(comfy_model_preview_values);
    EXPECT_EQ(comfy_model_preview_cfg.cu.api_model_folder, "checkpoints");
    EXPECT_EQ(comfy_model_preview_cfg.cu.api_model_path_index, "0");
    EXPECT_EQ(comfy_model_preview_cfg.cu.api_model_file, "nested/model.safetensors");

    hermit::Config wrong_comfy_model_preview_cfg{};
    const auto wrong_comfy_model_preview_options{ hermit::command_line::MakeOptionsDescription(
        wrong_comfy_model_preview_cfg, "comfyui", "models-experimental-folder") };
    boost::program_options::variables_map wrong_comfy_model_preview_values;
    std::istringstream wrong_comfy_model_preview_config{ "comfyui-model-file=model.safetensors\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_comfy_model_preview_options,
        wrong_comfy_model_preview_config, wrong_comfy_model_preview_values), boost::program_options::unknown_option);

    hermit::Config comfy_subgraph_cfg{};
    const auto comfy_subgraph_options{ hermit::command_line::MakeOptionsDescription(comfy_subgraph_cfg, "comfyui", "subgraph") };
    boost::program_options::variables_map comfy_subgraph_values;
    std::istringstream comfy_subgraph_config{ "comfyui-subgraph-id=subgraph-1\n" };
    hermit::command_line::ParseConfigStream(comfy_subgraph_options, comfy_subgraph_config, comfy_subgraph_values);
    boost::program_options::notify(comfy_subgraph_values);
    EXPECT_EQ(comfy_subgraph_cfg.cu.api_subgraph_id, "subgraph-1");

    hermit::Config wrong_comfy_subgraph_cfg{};
    const auto wrong_comfy_subgraph_options{ hermit::command_line::MakeOptionsDescription(wrong_comfy_subgraph_cfg, "comfyui", "subgraphs") };
    boost::program_options::variables_map wrong_comfy_subgraph_values;
    std::istringstream wrong_comfy_subgraph_config{ "comfyui-subgraph-id=subgraph-1\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_comfy_subgraph_options, wrong_comfy_subgraph_config,
        wrong_comfy_subgraph_values), boost::program_options::unknown_option);

    hermit::Config comfy_interrupt_cfg{};
    const auto comfy_interrupt_options{ hermit::command_line::MakeOptionsDescription(comfy_interrupt_cfg, "comfyui", "interrupt") };
    boost::program_options::variables_map comfy_interrupt_values;
    std::istringstream comfy_interrupt_config{ R"(comfyui-api-options={"prompt_id":"prompt-42"})" "\n" };
    hermit::command_line::ParseConfigStream(comfy_interrupt_options, comfy_interrupt_config, comfy_interrupt_values);
    boost::program_options::notify(comfy_interrupt_values);
    EXPECT_EQ(comfy_interrupt_cfg.cu.api_options, R"({"prompt_id":"prompt-42"})");

    hermit::Config wrong_comfy_interrupt_cfg{};
    const auto wrong_comfy_interrupt_options{ hermit::command_line::MakeOptionsDescription(wrong_comfy_interrupt_cfg, "comfyui", "queue") };
    boost::program_options::variables_map wrong_comfy_interrupt_values;
    std::istringstream wrong_comfy_interrupt_config{ R"(comfyui-api-options={"prompt_id":"prompt-42"})" "\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_comfy_interrupt_options, wrong_comfy_interrupt_config,
        wrong_comfy_interrupt_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_image_cfg{};
    const auto koboldcpp_image_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_image_cfg, "images", "generate", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_image_values;
    std::istringstream koboldcpp_image_config{ "api-key=unused-password\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(koboldcpp_image_options, koboldcpp_image_config,
        koboldcpp_image_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_music_transcribe_cfg{};
    const auto koboldcpp_music_transcribe_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_music_transcribe_cfg, "music", "transcribe", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_music_transcribe_values;
    std::istringstream koboldcpp_music_transcribe_config{ "input-audio=music.wav\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_music_transcribe_options, koboldcpp_music_transcribe_config,
        koboldcpp_music_transcribe_values);
    boost::program_options::notify(koboldcpp_music_transcribe_values);
    EXPECT_EQ(koboldcpp_music_transcribe_cfg.llm.audio_file, "music.wav");

    hermit::Config llama_cpp_transcribe_cfg{};
    const auto llama_cpp_transcribe_options{ hermit::command_line::MakeOptionsDescription(
        llama_cpp_transcribe_cfg, "speech", "transcribe", "llama-cpp") };
    boost::program_options::variables_map llama_cpp_transcribe_values;
    std::istringstream llama_cpp_transcribe_config{ "input-audio=transcription.wav\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(llama_cpp_transcribe_options, llama_cpp_transcribe_config,
        llama_cpp_transcribe_values), boost::program_options::unknown_option);

    hermit::Config vllm_speech_translate_cfg{};
    const auto vllm_speech_translate_options{ hermit::command_line::MakeOptionsDescription(
        vllm_speech_translate_cfg, "speech", "translate", "vllm") };
    boost::program_options::variables_map vllm_speech_translate_values;
    std::istringstream vllm_speech_translate_config{ R"(http-headers={"X-Proxy-Token":"speech"})" "\n" };
    hermit::command_line::ParseConfigStream(vllm_speech_translate_options, vllm_speech_translate_config,
        vllm_speech_translate_values);
    boost::program_options::notify(vllm_speech_translate_values);
    EXPECT_EQ(vllm_speech_translate_cfg.http_headers, R"({"X-Proxy-Token":"speech"})");

    for (const std::string& backend : std::vector<std::string>{ "text-generation-webui", "koboldcpp", "llama-cpp", "vllm" })
    {
        for (const std::string& action : std::vector<std::string>{ "encode", "decode" })
        {
            hermit::Config tokenize_cfg{};
            const auto tokenize_options{ hermit::command_line::MakeOptionsDescription(
                tokenize_cfg, "tokenize", action, backend) };
            boost::program_options::variables_map tokenize_values;
            std::istringstream tokenize_config{ R"(http-headers={"X-Proxy-Token":"tokenize"})" "\n" };
            hermit::command_line::ParseConfigStream(tokenize_options, tokenize_config, tokenize_values);
            boost::program_options::notify(tokenize_values);
            EXPECT_EQ(tokenize_cfg.http_headers, R"({"X-Proxy-Token":"tokenize"})") << backend << " " << action;
        }
    }

    for (const auto& backend : std::vector<std::string>{ "text-generation-webui", "vllm", "ollama" })
    {
        hermit::Config fixed_route_cfg{};
        const auto fixed_route_options{ hermit::command_line::MakeOptionsDescription(
            fixed_route_cfg, "speech", "transcribe", backend) };
        boost::program_options::variables_map fixed_route_values;
        std::istringstream fixed_route_config{ "http-path=/v1/audio/transcriptions\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(fixed_route_options, fixed_route_config,
            fixed_route_values), boost::program_options::unknown_option) << backend;
    }

    hermit::Config llama_cpp_realtime_cfg{};
    const auto llama_cpp_realtime_options{ hermit::command_line::MakeOptionsDescription(
        llama_cpp_realtime_cfg, "speech", "realtime-transcribe", "llama-cpp") };
    boost::program_options::variables_map llama_cpp_realtime_values;
    std::istringstream llama_cpp_realtime_config{ "model=router-model\n" };
    hermit::command_line::ParseConfigStream(llama_cpp_realtime_options, llama_cpp_realtime_config, llama_cpp_realtime_values);
    boost::program_options::notify(llama_cpp_realtime_values);
    EXPECT_EQ(llama_cpp_realtime_cfg.llm.model, "router-model");

    for (const auto& [command, action, backend] : std::vector<std::tuple<std::string, std::string, std::string>>{
        { "speech", "create", "vllm" }, { "speech", "batch", "vllm" }, { "audio", "generate", "vllm" },
        { "health", "check", "vllm" }, { "health", "ready", "vllm" }, { "health", "check", "ollama" },
        { "speech", "create", "koboldcpp" }, { "speech", "speakers", "koboldcpp" },
        { "native-chat", "create", "lm-studio" }, { "native-chat", "create", "ollama" },
        { "models", "info", "koboldcpp" }, { "models", "model", "koboldcpp" },
        { "models", "max-length", "koboldcpp" }, { "models", "max-context-length", "koboldcpp" },
        { "models", "soft-prompt", "koboldcpp" }, { "models", "soft-prompts-list", "koboldcpp" },
        { "models", "version", "koboldcpp" }, { "models", "true-max-context-length", "koboldcpp" },
        { "models", "performance", "koboldcpp" }, { "models", "preloadstory", "koboldcpp" },
        { "speech", "create", "llama-cpp" }, { "speech", "create", "ollama" },
        { "responses", "compact", "ollama" },
        { "embeddings", "create", "text-generation-webui" }, { "embeddings", "create", "koboldcpp" },
        { "embeddings", "create", "lm-studio" }, { "embeddings", "create", "llama-cpp" },
        { "embeddings", "create", "vllm" }, { "embeddings", "create", "ollama" } })
    {
        hermit::Config speech_cfg{};
        const auto speech_options{ hermit::command_line::MakeOptionsDescription(speech_cfg, command, action, backend) };
        boost::program_options::variables_map speech_values;
        std::istringstream speech_config{ R"(http-headers={"X-Proxy-Token":"speech"})" "\n" };
        hermit::command_line::ParseConfigStream(speech_options, speech_config, speech_values);
        boost::program_options::notify(speech_values);
        EXPECT_EQ(speech_cfg.http_headers, R"({"X-Proxy-Token":"speech"})") << command << ' ' << action << ' ' << backend;
    }

    hermit::Config wrong_koboldcpp_music_cfg{};
    const auto wrong_koboldcpp_music_options{ hermit::command_line::MakeOptionsDescription(
        wrong_koboldcpp_music_cfg, "music", "prepare", "koboldcpp") };
    boost::program_options::variables_map wrong_koboldcpp_music_values;
    std::istringstream wrong_koboldcpp_music_config{ "input-audio=music.wav\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_koboldcpp_music_options, wrong_koboldcpp_music_config,
        wrong_koboldcpp_music_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_image_models_cfg{};
    const auto koboldcpp_image_models_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_image_models_cfg, "images", "models", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_image_models_values;
    std::istringstream koboldcpp_image_models_config{ R"(http-headers={"X-Proxy-Token":"image-models"})" "\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_image_models_options, koboldcpp_image_models_config,
        koboldcpp_image_models_values);
    boost::program_options::notify(koboldcpp_image_models_values);
    EXPECT_EQ(koboldcpp_image_models_cfg.http_headers, R"({"X-Proxy-Token":"image-models"})");

    for (const auto& [action, path] : std::vector<std::pair<std::string, std::string>>{
        { "interrogate", "/sdapi/v1/interrogate" }, { "progress", "/sdapi/v1/progress" },
        { "cached-result", "/sdapi/v1/get_last.json" }, { "upscale-batch", "/sdapi/v1/extra-batch-images" },
        { "models", "/sdapi/v1/sd-models" }, { "options", "/sdapi/v1/options" },
        { "latent-upscale-modes", "/sdapi/v1/latent-upscale-modes" }, { "samplers", "/sdapi/v1/samplers" },
        { "schedulers", "/sdapi/v1/schedulers" }, { "upscalers", "/sdapi/v1/upscalers" }
    })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "images", action, "koboldcpp") };
        boost::program_options::variables_map values;
        std::istringstream config_stream{ "http-path=" + path + "\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config_stream, values),
            boost::program_options::unknown_option) << action;
    }

    hermit::Config koboldcpp_image_loras_cfg{};
    const auto koboldcpp_image_loras_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_image_loras_cfg, "loras", "list", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_image_loras_values;
    std::istringstream koboldcpp_image_loras_config{ R"(http-headers={"X-Proxy-Token":"image-loras"})" "\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_image_loras_options, koboldcpp_image_loras_config,
        koboldcpp_image_loras_values);
    boost::program_options::notify(koboldcpp_image_loras_values);
    EXPECT_EQ(koboldcpp_image_loras_cfg.http_headers, R"({"X-Proxy-Token":"image-loras"})");

    for (const auto& [action, backend] : std::vector<std::pair<std::string, std::string>>{
        { "list", "vllm" }, { "load", "vllm" }, { "unload", "vllm" },
        { "sagemaker-load", "vllm" }, { "sagemaker-unload", "vllm" },
        { "list", "llama-cpp" }, { "set", "llama-cpp" }
    })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "loras", action, backend) };
        boost::program_options::variables_map values;
        std::istringstream config_stream{ R"(http-headers={"X-Proxy-Token":"lora"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config_stream, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"lora"})") << action << ' ' << backend;
    }

    hermit::Config koboldcpp_mcp_cfg{};
    const auto koboldcpp_mcp_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_mcp_cfg, "backend-api", "mcp", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_mcp_values;
    std::istringstream koboldcpp_mcp_config{ "request-content-type=text/plain\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(koboldcpp_mcp_options, koboldcpp_mcp_config,
        koboldcpp_mcp_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_public_models_cfg{};
    const auto koboldcpp_public_models_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_public_models_cfg, "models", "openai-list", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_public_models_values;
    std::istringstream koboldcpp_public_models_config{ "api-key=unused-password\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(koboldcpp_public_models_options, koboldcpp_public_models_config,
        koboldcpp_public_models_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_public_speakers_cfg{};
    const auto koboldcpp_public_speakers_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_public_speakers_cfg, "speech", "speakers", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_public_speakers_values;
    std::istringstream koboldcpp_public_speakers_config{ "api-key=unused-password\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(koboldcpp_public_speakers_options,
        koboldcpp_public_speakers_config, koboldcpp_public_speakers_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_model_list_cfg{};
    const auto koboldcpp_model_list_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_model_list_cfg, "models", "list", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_model_list_values;
    std::istringstream koboldcpp_model_list_config{ "backend=koboldcpp\napi-key=server-password\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_model_list_options, koboldcpp_model_list_config,
        koboldcpp_model_list_values);
    boost::program_options::notify(koboldcpp_model_list_values);
    EXPECT_EQ(hermit::command_line::internal::ConfigureModelsCommand("list", koboldcpp_model_list_cfg,
        koboldcpp_model_list_values), hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config koboldcpp_custom_model_list_cfg{};
    const auto koboldcpp_custom_model_list_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_custom_model_list_cfg, "models", "list", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_custom_model_list_values;
    std::istringstream koboldcpp_custom_model_list_config{
        "backend=koboldcpp\napi-key=server-password\nmodels-target=/api/v1/model\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_custom_model_list_options, koboldcpp_custom_model_list_config,
        koboldcpp_custom_model_list_values);
    boost::program_options::notify(koboldcpp_custom_model_list_values);
    EXPECT_EQ(hermit::command_line::internal::ConfigureModelsCommand("list", koboldcpp_custom_model_list_cfg,
        koboldcpp_custom_model_list_values), hermit::command_line::ParseResult::kSuccess);

    CommandLineArgs wrong_comfy_model_cli{ "Hermit.exe", "comfyui", "models-experimental",
        "--comfyui-model-folder", "checkpoints" };
    hermit::Config wrong_comfy_model_cli_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(wrong_comfy_model_cli.argc(), wrong_comfy_model_cli.argv(), wrong_comfy_model_cli_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config ollama_health_cfg{};
    const auto ollama_health_options{ hermit::command_line::MakeOptionsDescription(ollama_health_cfg, "health", "check", "ollama") };
    boost::program_options::variables_map ollama_health_values;
    std::istringstream ollama_health_config{ "http-method=HEAD\nhttp-headers={\"X-Proxy-Token\":\"health\"}\n" };
    hermit::command_line::ParseConfigStream(ollama_health_options, ollama_health_config, ollama_health_values);
    boost::program_options::notify(ollama_health_values);
    EXPECT_EQ(ollama_health_cfg.llm.api_method, "HEAD");
    EXPECT_EQ(ollama_health_cfg.http_headers, R"({"X-Proxy-Token":"health"})");

    for (const std::string& backend : { "text-generation-webui", "llama-cpp" })
    {
        hermit::Config health_cfg{};
        const auto health_options{ hermit::command_line::MakeOptionsDescription(health_cfg, "health", "check", backend) };
        boost::program_options::variables_map health_values;
        std::istringstream health_config{ R"(http-headers={"X-Proxy-Token":"health"})" "\n" };
        hermit::command_line::ParseConfigStream(health_options, health_config, health_values);
        boost::program_options::notify(health_values);
        EXPECT_EQ(health_cfg.http_headers, R"({"X-Proxy-Token":"health"})") << backend;
    }

    hermit::Config ollama_health_api_key_cfg{};
    const auto ollama_health_api_key_options{ hermit::command_line::MakeOptionsDescription(
        ollama_health_api_key_cfg, "health", "check", "ollama") };
    boost::program_options::variables_map ollama_health_api_key_values;
    std::istringstream ollama_health_api_key_config{ "api-key=unused-token\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(ollama_health_api_key_options, ollama_health_api_key_config,
        ollama_health_api_key_values), boost::program_options::unknown_option);

    for (const std::string& action : { "check", "ready" })
    {
        hermit::Config vllm_health_api_key_cfg{};
        const auto vllm_health_api_key_options{ hermit::command_line::MakeOptionsDescription(
            vllm_health_api_key_cfg, "health", action, "vllm") };
        boost::program_options::variables_map vllm_health_api_key_values;
        std::istringstream vllm_health_api_key_config{ "api-key=unused-token\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(vllm_health_api_key_options,
            vllm_health_api_key_config, vllm_health_api_key_values), boost::program_options::unknown_option) << action;
    }

    for (const std::string& action : { "encode", "decode" })
    {
        hermit::Config vllm_tokenize_api_key_cfg{};
        const auto vllm_tokenize_api_key_options{ hermit::command_line::MakeOptionsDescription(
            vllm_tokenize_api_key_cfg, "tokenize", action, "vllm") };
        boost::program_options::variables_map vllm_tokenize_api_key_values;
        std::istringstream vllm_tokenize_api_key_config{ "api-key=unused-token\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(vllm_tokenize_api_key_options,
            vllm_tokenize_api_key_config, vllm_tokenize_api_key_values), boost::program_options::unknown_option) << action;
    }

    hermit::Config wrong_ollama_health_cfg{};
    const auto wrong_ollama_health_options{ hermit::command_line::MakeOptionsDescription(wrong_ollama_health_cfg, "health", "check", "llama-cpp") };
    boost::program_options::variables_map wrong_ollama_health_values;
    std::istringstream wrong_ollama_health_config{ "http-method=HEAD\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ollama_health_options, wrong_ollama_health_config, wrong_ollama_health_values),
        boost::program_options::unknown_option);

    hermit::Config textgen_cfg{};
    const auto textgen_options{ hermit::command_line::MakeOptionsDescription(textgen_cfg, "generate", {}, "text-generation-webui") };
    boost::program_options::variables_map textgen_values;
    std::istringstream textgen_config{ "text-generation-webui-dynamic-temperature-low=0.6\n" };
    hermit::command_line::ParseConfigStream(textgen_options, textgen_config, textgen_values);
    boost::program_options::notify(textgen_values);
    EXPECT_DOUBLE_EQ(textgen_cfg.tg.common.dynatemp_low, 0.6);

    hermit::Config wrong_textgen_cfg{};
    const auto wrong_textgen_options{ hermit::command_line::MakeOptionsDescription(wrong_textgen_cfg, "generate", {}, "text-generation-webui") };
    boost::program_options::variables_map wrong_textgen_values;
    std::istringstream wrong_textgen_config{ "koboldcpp-dynamic-temperature-range=0.5\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_textgen_options, wrong_textgen_config, wrong_textgen_values),
        boost::program_options::unknown_option);

    hermit::Config koboldcpp_cfg{};
    const auto koboldcpp_options{ hermit::command_line::MakeOptionsDescription(koboldcpp_cfg, "generate", {}, "koboldcpp") };
    boost::program_options::variables_map koboldcpp_values;
    std::istringstream koboldcpp_config{ "koboldcpp-dynamic-temperature-range=0.5\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_options, koboldcpp_config, koboldcpp_values);
    boost::program_options::notify(koboldcpp_values);
    EXPECT_DOUBLE_EQ(koboldcpp_cfg.kc.common.dynatemp_range, 0.5);

    hermit::Config wrong_koboldcpp_cfg{};
    const auto wrong_koboldcpp_options{ hermit::command_line::MakeOptionsDescription(wrong_koboldcpp_cfg, "generate", {}, "koboldcpp") };
    boost::program_options::variables_map wrong_koboldcpp_values;
    std::istringstream wrong_koboldcpp_config{ "text-generation-webui-dynamic-temperature-low=0.6\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_koboldcpp_options, wrong_koboldcpp_config, wrong_koboldcpp_values),
        boost::program_options::unknown_option);

    hermit::Config ollama_cfg{};
    const auto ollama_options{ hermit::command_line::MakeOptionsDescription(ollama_cfg, "generate", {}, "ollama") };
    boost::program_options::variables_map ollama_values;
    std::istringstream ollama_config{ "generation-mode=chat-completions\ninput-audio=audio.wav\nrequest-json={\"response_format\":{\"type\":\"json_object\"}}\n" };
    hermit::command_line::ParseConfigStream(ollama_options, ollama_config, ollama_values);
    boost::program_options::notify(ollama_values);
    EXPECT_EQ(ollama_cfg.llm.mode, hermit::LlmMode::kChatCompletions);
    EXPECT_EQ(ollama_cfg.llm.audio_file, "audio.wav");
    EXPECT_EQ(ollama_cfg.llm.api_options, R"({"response_format":{"type":"json_object"}})");

    hermit::Config wrong_ollama_cfg{};
    const auto wrong_ollama_options{ hermit::command_line::MakeOptionsDescription(wrong_ollama_cfg, "generate", {}, "ollama") };
    boost::program_options::variables_map wrong_ollama_values;
    std::istringstream wrong_ollama_config{ "input-video=clip.mp4\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ollama_options, wrong_ollama_config, wrong_ollama_values),
        boost::program_options::unknown_option);

    hermit::Config vllm_image_edit_cfg{};
    const auto vllm_image_edit_options{ hermit::command_line::MakeOptionsDescription(
        vllm_image_edit_cfg, "images", "edit", "vllm") };
    boost::program_options::variables_map vllm_image_edit_values;
    std::istringstream vllm_image_edit_config{ R"(http-headers={"X-Proxy-Token":"proxy-token"})" };
    hermit::command_line::ParseConfigStream(vllm_image_edit_options, vllm_image_edit_config, vllm_image_edit_values);
    boost::program_options::notify(vllm_image_edit_values);
    EXPECT_EQ(vllm_image_edit_cfg.http_headers, R"({"X-Proxy-Token":"proxy-token"})");

    for (const std::string& action : { "generate", "segment" })
    {
        hermit::Config vllm_image_cfg{};
        const auto vllm_image_options{ hermit::command_line::MakeOptionsDescription(
            vllm_image_cfg, "images", action, "vllm") };
        boost::program_options::variables_map vllm_image_values;
        std::istringstream vllm_image_config{ R"(http-headers={"X-Proxy-Token":"proxy-token"})" };
        hermit::command_line::ParseConfigStream(vllm_image_options, vllm_image_config, vllm_image_values);
        boost::program_options::notify(vllm_image_values);
        EXPECT_EQ(vllm_image_cfg.http_headers, R"({"X-Proxy-Token":"proxy-token"})") << action;
    }

    hermit::Config wrong_vllm_image_models_cfg{};
    const auto wrong_vllm_image_models_options{ hermit::command_line::MakeOptionsDescription(
        wrong_vllm_image_models_cfg, "images", "models", "vllm") };
    boost::program_options::variables_map wrong_vllm_image_models_values;
    std::istringstream wrong_vllm_image_models_config{ R"(http-headers={"X-Proxy-Token":"proxy-token"})" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_vllm_image_models_options,
        wrong_vllm_image_models_config, wrong_vllm_image_models_values), boost::program_options::unknown_option);

    for (const std::string& action : { "version", "invocations", "run", "fault-tolerance-apply", "omni-sleep", "omni-wake-up" })
    {
        hermit::Config server_cfg{};
        const auto server_options{ hermit::command_line::MakeOptionsDescription(server_cfg, "server", action, "vllm") };
        boost::program_options::variables_map server_values;
        std::istringstream server_config{ R"(http-headers={"X-Proxy-Token":"server"})" "\n" };
        hermit::command_line::ParseConfigStream(server_options, server_config, server_values);
        boost::program_options::notify(server_values);
        EXPECT_EQ(server_cfg.http_headers, R"({"X-Proxy-Token":"server"})") << action;
    }

    for (const std::string& action : { "request", "stream", "mcp" })
    {
        hermit::Config backend_api_cfg{};
        const auto backend_api_options{ hermit::command_line::MakeOptionsDescription(backend_api_cfg, "backend-api", action,
            "koboldcpp") };
        boost::program_options::variables_map backend_api_values;
        std::istringstream backend_api_config{ R"(request-json={"input":"hello"})" "\n" };
        hermit::command_line::ParseConfigStream(backend_api_options, backend_api_config, backend_api_values);
        boost::program_options::notify(backend_api_values);
        EXPECT_EQ(backend_api_cfg.llm.api_options, R"({"input":"hello"})") << action;
    }

    hermit::Config tg_image_cfg{};
    const auto tg_image_options{ hermit::command_line::MakeOptionsDescription(
        tg_image_cfg, "images", "generate", "text-generation-webui") };
    boost::program_options::variables_map tg_image_values;
    std::istringstream tg_image_config{ "http-path=/custom/images\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(tg_image_options, tg_image_config, tg_image_values),
        boost::program_options::unknown_option);

    std::istringstream tg_image_output_config{ "output-file=image.png\n" };
    boost::program_options::variables_map tg_image_output_values;
    EXPECT_THROW(hermit::command_line::ParseConfigStream(
        tg_image_options, tg_image_output_config, tg_image_output_values), boost::program_options::unknown_option);
}

TEST(command_line, reads_sb_reference_audio_path_only_from_generation_ini_scope)
{
    hermit::Config cfg{};
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", {}, "style-bert-vits2") };
    boost::program_options::variables_map values;
    std::istringstream config{ "style-bert-vits2-reference-audio-path=remote/voices/reference.wav\n" };
    hermit::command_line::ParseConfigStream(options, config, values);
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.sb.reference_audio_path, "remote/voices/reference.wav");

    hermit::Config editor_cfg{};
    const auto editor_options{ hermit::command_line::MakeOptionsDescription(editor_cfg, "editor", "version", "style-bert-vits2") };
    boost::program_options::variables_map editor_values;
    std::istringstream editor_config{ "style-bert-vits2-reference-audio-path=remote/voices/reference.wav\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(editor_options, editor_config, editor_values), boost::program_options::unknown_option);
}

TEST(command_line, reads_sb_text_only_from_generation_ini_scope)
{
    hermit::Config cfg{};
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", {}, "style-bert-vits2") };
    boost::program_options::variables_map values;
    std::istringstream config{ "style-bert-vits2-text=inline voice\n" };
    hermit::command_line::ParseConfigStream(options, config, values);
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.sb.text, "inline voice");

    hermit::Config editor_cfg{};
    const auto editor_options{ hermit::command_line::MakeOptionsDescription(
        editor_cfg, "editor", "version", "style-bert-vits2") };
    boost::program_options::variables_map editor_values;
    std::istringstream editor_config{ "style-bert-vits2-text=inline voice\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(editor_options, editor_config, editor_values),
        boost::program_options::unknown_option);
}

TEST(command_line, reads_sb_encoding_only_from_generation_ini_scope)
{
    hermit::Config defaults{};
    const auto default_options{ hermit::command_line::MakeOptionsDescription(defaults, "generate", {}, "style-bert-vits2") };
    boost::program_options::variables_map default_values;
    std::istringstream default_config;
    hermit::command_line::ParseConfigStream(default_options, default_config, default_values);
    boost::program_options::notify(default_values);
    EXPECT_TRUE(defaults.sb.encoding.empty());

    hermit::Config cfg{};
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", {}, "style-bert-vits2") };
    boost::program_options::variables_map values;
    std::istringstream config{ "style-bert-vits2-encoding=shift_jis\n" };
    hermit::command_line::ParseConfigStream(options, config, values);
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.sb.encoding, "shift_jis");

    hermit::Config editor_cfg{};
    const auto editor_options{ hermit::command_line::MakeOptionsDescription(
        editor_cfg, "editor", "version", "style-bert-vits2") };
    boost::program_options::variables_map editor_values;
    std::istringstream editor_config{ "style-bert-vits2-encoding=shift_jis\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(editor_options, editor_config, editor_values),
        boost::program_options::unknown_option);
}

TEST(command_line, reads_sb_model_and_speaker_selectors_only_from_generation_ini_scope)
{
    hermit::Config cfg{};
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", {}, "style-bert-vits2") };
    boost::program_options::variables_map values;
    std::istringstream config{ "style-bert-vits2-model-name=demo-model\nstyle-bert-vits2-model-id=7\n"
        "style-bert-vits2-speaker-name=demo-speaker\nstyle-bert-vits2-speaker-id=9\n" };
    hermit::command_line::ParseConfigStream(options, config, values);
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.sb.model_name, "demo-model");
    EXPECT_EQ(cfg.sb.model_id, 7);
    EXPECT_EQ(cfg.sb.speaker_name, "demo-speaker");
    EXPECT_EQ(cfg.sb.speaker_id, 9);

    hermit::Config editor_cfg{};
    const auto editor_options{ hermit::command_line::MakeOptionsDescription(editor_cfg, "editor", "version", "style-bert-vits2") };
    boost::program_options::variables_map editor_values;
    std::istringstream editor_config{ "style-bert-vits2-model-name=demo-model\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(editor_options, editor_config, editor_values),
        boost::program_options::unknown_option);
}

TEST(command_line, reads_sb_sampler_parameters_only_from_generation_ini_scope)
{
    hermit::Config cfg{};
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", {}, "style-bert-vits2") };
    boost::program_options::variables_map values;
    std::istringstream config{ "style-bert-vits2-stochastic-duration-predictor-ratio=0.35\n"
        "style-bert-vits2-noise=0.45\n"
        "style-bert-vits2-stochastic-duration-predictor-noise-scale=0.55\n" };
    hermit::command_line::ParseConfigStream(options, config, values);
    boost::program_options::notify(values);
    EXPECT_DOUBLE_EQ(cfg.sb.sdp_ratio, 0.35);
    EXPECT_DOUBLE_EQ(cfg.sb.noise, 0.45);
    EXPECT_DOUBLE_EQ(cfg.sb.noisew, 0.55);

    hermit::Config editor_cfg{};
    const auto editor_options{ hermit::command_line::MakeOptionsDescription(
        editor_cfg, "editor", "version", "style-bert-vits2") };
    for (const std::string key : { "style-bert-vits2-stochastic-duration-predictor-ratio",
             "style-bert-vits2-noise", "style-bert-vits2-stochastic-duration-predictor-noise-scale" })
    {
        boost::program_options::variables_map editor_values;
        std::istringstream editor_config{ key + "=0.5\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(editor_options, editor_config, editor_values),
            boost::program_options::unknown_option) << key;
    }
}

TEST(command_line, reads_sb_auto_split_only_from_generation_ini_scope)
{
    hermit::Config cfg{};
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", {}, "style-bert-vits2") };
    boost::program_options::variables_map values;
    std::istringstream config{ "style-bert-vits2-auto-split=true\n" };
    hermit::command_line::ParseConfigStream(options, config, values);
    boost::program_options::notify(values);
    EXPECT_TRUE(cfg.sb.auto_split);

    hermit::Config editor_cfg{};
    const auto editor_options{ hermit::command_line::MakeOptionsDescription(editor_cfg, "editor", "version", "style-bert-vits2") };
    boost::program_options::variables_map editor_values;
    std::istringstream editor_config{ "style-bert-vits2-auto-split=true\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(editor_options, editor_config, editor_values),
        boost::program_options::unknown_option);
}

TEST(command_line, validates_sb_split_interval_from_generation_ini)
{
    for (const std::string value : { "0", "0.25", "600" })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", {}, "style-bert-vits2") };
        boost::program_options::variables_map values;
        std::istringstream config{ "style-bert-vits2-split-interval=" + value + "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_DOUBLE_EQ(cfg.sb.split_interval, std::stod(value));
    }

    for (const std::string value : { "-0.25", "nan", "inf", "-inf" })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", {}, "style-bert-vits2") };
        boost::program_options::variables_map values;
        std::istringstream config{ "style-bert-vits2-split-interval=" + value + "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        EXPECT_THROW(boost::program_options::notify(values), boost::program_options::validation_error) << value;
    }

    hermit::Config editor_cfg{};
    const auto editor_options{ hermit::command_line::MakeOptionsDescription(editor_cfg, "editor", "version", "style-bert-vits2") };
    boost::program_options::variables_map editor_values;
    std::istringstream editor_config{ "style-bert-vits2-split-interval=0.25\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(editor_options, editor_config, editor_values),
        boost::program_options::unknown_option);
}

TEST(command_line, validates_sb_language_from_generation_ini)
{
    for (const std::string value : { "JP", "EN", "ZH" })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", {}, "style-bert-vits2") };
        boost::program_options::variables_map values;
        std::istringstream config{ "style-bert-vits2-language=" + value + "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.sb.language, value);
    }

    for (const std::string value : { "jp", "KR", "mix" })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", {}, "style-bert-vits2") };
        boost::program_options::variables_map values;
        std::istringstream config{ "style-bert-vits2-language=" + value + "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        EXPECT_THROW(boost::program_options::notify(values), boost::program_options::validation_error) << value;
    }
}

TEST(command_line, reads_sb_output_file_from_generation_and_editor_synthesis_ini_scopes)
{
    for (const auto& [command, action] : std::vector<std::pair<std::string, std::string>>{
        { "generate", "" }, { "editor", "synthesis" }, { "editor", "multi-synthesis" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, "style-bert-vits2") };
        boost::program_options::variables_map values;
        std::istringstream config{ "style-bert-vits2-output-file=custom/speech.wav\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.sb.output_file, "custom/speech.wav") << command << ' ' << action;
    }

    hermit::Config editor_cfg{};
    const auto editor_options{ hermit::command_line::MakeOptionsDescription(editor_cfg, "editor", "version", "style-bert-vits2") };
    boost::program_options::variables_map editor_values;
    std::istringstream editor_config{ "style-bert-vits2-output-file=custom/speech.wav\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(editor_options, editor_config, editor_values), boost::program_options::unknown_option);
}

TEST(command_line, rejects_nonpositive_stable_diffusion_batch_size_from_ini)
{
    for (const std::string value : { "0", "-1" })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(
            cfg, "generate", {}, "stable-diffusion-webui") };
        boost::program_options::variables_map values;
        std::istringstream config{ "stable-diffusion-webui-batch-size=" + value + "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        EXPECT_THROW(boost::program_options::notify(values), boost::program_options::validation_error);
    }
}

TEST(command_line, rejects_negative_stable_diffusion_high_resolution_second_pass_steps_from_ini)
{
    hermit::Config cfg{};
    const auto options{ hermit::command_line::MakeOptionsDescription(
        cfg, "generate", {}, "stable-diffusion-webui") };
    boost::program_options::variables_map values;
    std::istringstream config{ "stable-diffusion-webui-high-resolution-second-pass-steps=-1\n" };
    hermit::command_line::ParseConfigStream(options, config, values);
    EXPECT_THROW(boost::program_options::notify(values), boost::program_options::validation_error);
}

TEST(command_line, rejects_dotted_option_names)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--llm.api-options", "{}" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    const boost::program_options::options_description options{ hermit::command_line::MakeOptionsDescription(cfg) };
    std::istringstream config_stream{ "llm.api-options = {}\n" };
    boost::program_options::variables_map variables;
    EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config_stream, variables), boost::program_options::unknown_option);
}

TEST(command_line, after_parse_applies_user_defined_variables)
{
    hermit::Config cfg;
    cfg.user_defined_variables = { "name=value=with=equals", "=ignored" };

    hermit::command_line::AfterParse(cfg);

    ASSERT_NE(cfg.ctx.get("name"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*cfg.ctx.get("name")), "value=with=equals");
    EXPECT_EQ(cfg.ctx.get("ignored"), nullptr);
}

TEST(command_line, command_line_values_take_precedence_over_config_stream)
{
    hermit::Config cfg;
    const boost::program_options::options_description options{ hermit::command_line::MakeOptionsDescription(cfg) };
    boost::program_options::variables_map variables;
    CommandLineArgs arguments{ "Hermit.exe", "generate", "--backend=text-generation-webui", "--backend-host=cli.example" };
    hermit::command_line::ParseCommandLine(options, arguments.argc(), arguments.argv(), variables);
    std::istringstream config_stream{ "backend=koboldcpp\nbackend-host=config.example\n" };

    hermit::command_line::ParseConfigStream(options, config_stream, variables);
    boost::program_options::notify(variables);

    EXPECT_EQ(variables.at("backend").as<std::string>(), "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.host, "cli.example");
}

TEST(command_line, rejects_invalid_llm_mode_from_config_stream)
{
    hermit::Config cfg;
    const boost::program_options::options_description options{ hermit::command_line::MakeOptionsDescription(cfg) };
    boost::program_options::variables_map variables;
    std::istringstream config_stream{ "generation-mode=unknown\n" };
    hermit::command_line::ParseConfigStream(options, config_stream, variables);

    EXPECT_THROW(boost::program_options::notify(variables), hermit::CommandLineException);
}

TEST(command_line, maps_koboldcpp_json_to_grammar_ini_only_to_grammar_convert)
{
    hermit::Config cfg;
    const boost::program_options::options_description options{
        hermit::command_line::MakeOptionsDescription(cfg, "grammar", "convert", "koboldcpp") };
    boost::program_options::variables_map variables;
    std::istringstream config_stream{
        R"(koboldcpp-json-to-grammar={"schema":{"type":"object"}})" "\n" };
    hermit::command_line::ParseConfigStream(options, config_stream, variables);
    boost::program_options::notify(variables);
    EXPECT_EQ(cfg.kc.json_to_grammar_options, R"({"schema":{"type":"object"}})");

    for (const auto& [command, action, backend] : std::vector<std::tuple<std::string, std::string, std::string>>{
        { "grammar", "convert", "llama-cpp" }, { "generate", "", "koboldcpp" } })
    {
        hermit::Config unsupported_cfg;
        const boost::program_options::options_description unsupported_options{
            hermit::command_line::MakeOptionsDescription(unsupported_cfg, command, action, backend) };
        boost::program_options::variables_map unsupported_variables;
        std::istringstream unsupported_config{
            R"(koboldcpp-json-to-grammar={"schema":{"type":"object"}})" "\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config,
            unsupported_variables), boost::program_options::unknown_option);
    }
}

TEST(command_line, maps_koboldcpp_config_filename_ini_only_to_models_reload_config)
{
    hermit::Config cfg;
    const boost::program_options::options_description options{
        hermit::command_line::MakeOptionsDescription(cfg, "models", "reload-config", "koboldcpp") };
    boost::program_options::variables_map variables;
    std::istringstream config_stream{ "koboldcpp-config-filename=models/chat.kcpps\n" };
    hermit::command_line::ParseConfigStream(options, config_stream, variables);
    boost::program_options::notify(variables);
    EXPECT_EQ(cfg.kc.config_filename, "models/chat.kcpps");

    for (const auto& [action, backend] : std::vector<std::pair<std::string, std::string>>{
        { "show", "koboldcpp" }, { "reload-config", "llama-cpp" } })
    {
        hermit::Config unsupported_cfg;
        const boost::program_options::options_description unsupported_options{
            hermit::command_line::MakeOptionsDescription(unsupported_cfg, "models", action, backend) };
        boost::program_options::variables_map unsupported_variables;
        std::istringstream unsupported_config{ "koboldcpp-config-filename=models/chat.kcpps\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config,
            unsupported_variables), boost::program_options::unknown_option);
    }
}

