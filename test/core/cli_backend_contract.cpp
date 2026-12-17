#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

#include "command_line.hpp"
#include "config.hpp"
#include "core/cli_test_support.hpp"
#include "llm_api.hpp"
#include "tg_kc_config.hpp"

TEST(ParseCommandLine, preserves_generation_option_presence_across_cli_ini_and_wire)
{
    const auto root{ std::filesystem::current_path() / "runtime-option-presence-contract-test" };
    std::filesystem::create_directories(root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ root };
    {
        std::ofstream ini{ root / "settings.ini" };
        ASSERT_TRUE(ini.is_open());
        ini << "temperature=0.25\ntop-p=0.5\n";
    }

    for (const std::string& backend : { "ollama", "vllm" })
    {
        CommandLineArgs defaults{ "Hermit.exe", "generate", "--backend", backend, "--config", "" };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(defaults.argc(), defaults.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const auto default_body = backend == "ollama" ? default_cfg.kc.GetRequestForCompletions("hello", 8)
            : default_cfg.tg.GetRequestForCompletions("hello", 8);
        const auto& default_fields = backend == "ollama" ? default_body.at("options") : default_body;
        EXPECT_FALSE(default_fields.contains("temperature")) << backend;
        EXPECT_FALSE(default_fields.contains("top_p")) << backend;

        CommandLineArgs explicit_args{ "Hermit.exe", "generate", "--backend", backend, "--config", "settings.ini",
            "--path-base", root.string(), "--temperature", "1.0" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(explicit_args.argc(), explicit_args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const auto body = backend == "ollama" ? cfg.kc.GetRequestForCompletions("hello", 8)
            : cfg.tg.GetRequestForCompletions("hello", 8);
        const auto& fields = backend == "ollama" ? body.at("options") : body;
        ASSERT_TRUE(fields.contains("temperature")) << backend;
        ASSERT_TRUE(fields.contains("top_p")) << backend;
        EXPECT_DOUBLE_EQ(fields.at("temperature").get<double>(), 1.0) << backend;
        EXPECT_DOUBLE_EQ(fields.at("top_p").get<double>(), 0.5) << backend;
        const auto origin = [&cfg](const std::string& name)
        {
            for (const auto& [option, source] : cfg.explicit_option_origins)
                if (option == name) return source;
            return std::string{};
        };
        EXPECT_EQ(origin("temperature"), "cli");
        EXPECT_EQ(origin("top-p"), "ini");
    }
}

TEST(ParseCommandLine, backend_switch_rejects_backend_specific_generation_options)
{
    CommandLineArgs supported{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--config", "",
        "--koboldcpp-dynamic-temperature-range", "0.5" };
    hermit::Config supported_cfg;
    ASSERT_EQ(hermit::command_line::Parse(supported.argc(), supported.argv(), supported_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(supported_cfg.kc.common.dynatemp_range, 0.5);

    CommandLineArgs unsupported{ "Hermit.exe", "generate", "--backend", "ollama", "--config", "",
        "--koboldcpp-dynamic-temperature-range", "0.5" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(backend_contract, migration_exposes_fields_without_equivalent_wire_representation)
{
    hermit::KcParameters native;
    native.common.dynatemp_range = 0.5;
    native.common.temperature = 0.25;
    native.common.explicitly_set_fields = { "dynatemp_range", "temperature" };
    const auto source = native.GetRequestForCompletions("hello", 8);
    ASSERT_TRUE(source.contains("dynatemp_range"));
    ASSERT_TRUE(source.contains("temperature"));

    native.ollama_compatible = true;
    const auto destination = native.GetRequestForCompletions("hello", 8).at("options");
    EXPECT_EQ(destination.at("temperature"), source.at("temperature"));
    EXPECT_FALSE(destination.contains("dynatemp_range"));
}

TEST(backend_contract, request_metadata_preserves_explicit_connection_settings)
{
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--model", "fixture-model",
        "--prompt", "hello", "--config", "", "--backend-port", "12345", "--api-key", "fixture-key",
        "--network-connect-timeout", "2", "--network-request-timeout", "7", "--http-headers", R"({"X-Fixture":"test"})" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    bool called{};
    const hermit::public_api::HttpExecutor executor{ [&called](const auto& request)
    {
        called = true;
        EXPECT_EQ(request.port, "12345");
        EXPECT_EQ(request.options.authorization, "Bearer fixture-key");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(request.headers.at("X-Fixture"), "test");
        return hermit::public_api::HttpResponseData{ 200, R"({"model":"fixture-model","embeddings":[[0.5]]})", "application/json" };
    } };
    hermit::llm::CreateEmbeddings(cfg, executor);
    EXPECT_TRUE(called);
}
