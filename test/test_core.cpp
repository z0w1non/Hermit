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
#include "runtime.hpp"
#include "parser.hpp"
#include "png.hpp"
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "test_support.hpp"



TEST(lru_cache, GetTokens)
{
    using Cache = hermit::LruCache<1>;
    constexpr int factor{ 2 };
    const auto callback{ [](std::string_view str) -> int { return static_cast<int>(str.size()) * factor; } };

    Cache cache{ callback };
    const std::string str{ "test" };
    EXPECT_EQ(cache.GetTokens(str), callback(str));
    EXPECT_EQ(cache.GetTokens(str), callback(str));
}

TEST(lru_cache, lru)
{
    using Cache = hermit::LruCache<3>;
    int count{};
    const auto callback{ [&count](std::string_view str) -> int { return count++; } };

    Cache cache{ callback };
    EXPECT_EQ(cache.GetTokens("a"), 0);
    EXPECT_EQ(cache.GetTokens("a"), 0);
    EXPECT_EQ(cache.GetTokens("b"), 1);
    EXPECT_EQ(cache.GetTokens("b"), 1);
    EXPECT_EQ(cache.GetTokens("a"), 0);
    EXPECT_EQ(cache.GetTokens("b"), 1);
    EXPECT_EQ(cache.GetTokens("c"), 2);
    EXPECT_EQ(cache.GetTokens("c"), 2);
    EXPECT_EQ(cache.GetTokens("d"), 3);
    EXPECT_EQ(cache.GetTokens("a"), 4);
}

TEST(lru_cache, persists_entries_and_capacity_through_cbor_file)
{
    using Cache = hermit::LruCache<2>;
    const std::filesystem::path base_path{ std::filesystem::temp_directory_path() / "hermit_lru_persistence_test" };
    std::filesystem::remove_all(base_path);
    hermit::Config cfg;
    cfg.base_path = base_path.string();
    int callback_count{};
    const auto callback{ [&callback_count](std::string_view value) { ++callback_count; return static_cast<int>(value.size()); } };

    Cache cache{ callback };
    EXPECT_EQ(cache.GetTokens("one"), 3);
    EXPECT_EQ(cache.GetTokens("two"), 3);
    cache.ToFile(cfg);

    Cache restored{ callback };
    restored.FromFile(cfg);
    EXPECT_EQ(restored.GetTokens("one"), 3);
    EXPECT_EQ(restored.GetTokens("two"), 3);
    EXPECT_EQ(callback_count, 2);
    restored.GetTokens("three");
    restored.GetTokens("one");
    EXPECT_EQ(callback_count, 4);
    std::filesystem::remove_all(base_path);
}

TEST(lru_cache, persists_and_restores_through_injected_storage)
{
    using Cache = hermit::LruCache<2>;
    hermit::Config cfg;
    cfg.base_path = "memory-store";
    Cache cache{ [](std::string_view value) { return static_cast<int>(value.size()); } };
    EXPECT_EQ(cache.GetTokens("stored"), 6);
    std::filesystem::path stored_path;
    std::string stored_bytes;
    const hermit::filesystem::FileWriter writer{ [&stored_path, &stored_bytes](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode mode)
    {
        stored_path = path;
        EXPECT_EQ(mode, std::ios::binary);
        stored_bytes.assign(data, size);
    } };

    cache.ToFile(cfg, writer);

    EXPECT_EQ(stored_path, std::filesystem::path{ "memory-store/.token_cache.bin" });
    ASSERT_FALSE(stored_bytes.empty());
    Cache restored{ [](std::string_view) { return -1; } };
    const hermit::filesystem::FileReader reader{ [&stored_path, &stored_bytes](const std::filesystem::path& path,
        std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, stored_path);
        EXPECT_EQ(mode, std::ios::binary);
        return stored_bytes;
    } };
    restored.FromFile(cfg, reader);
    EXPECT_EQ(restored.GetTokens("stored"), 6);

    const hermit::filesystem::FileReader corrupt_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "corrupt cbor" };
    } };
    EXPECT_NO_THROW(restored.FromFile(cfg, corrupt_reader));
    EXPECT_EQ(restored.GetTokens("stored"), 6);
}

TEST(lru_cache, ignores_empty_or_corrupt_persistence_without_discarding_entries)
{
    using Cache = hermit::LruCache<2>;
    const std::filesystem::path base_path{ std::filesystem::temp_directory_path() / "hermit_lru_corrupt_test" };
    std::filesystem::remove_all(base_path);
    std::filesystem::create_directories(base_path);
    hermit::Config cfg;
    cfg.base_path = base_path.string();
    Cache cache{ [](std::string_view value) { return static_cast<int>(value.size()); } };
    cache.GetTokens("preserved");
    {
        std::ofstream empty_file{ base_path / ".token_cache.bin", std::ios::binary };
    }
    EXPECT_NO_THROW(cache.FromFile(cfg));
    EXPECT_EQ(cache.GetTokens("preserved"), 9);
    {
        std::ofstream file{ base_path / ".token_cache.bin", std::ios::binary };
        file << "invalid cbor";
    }

    EXPECT_NO_THROW(cache.FromFile(cfg));
    EXPECT_EQ(cache.GetTokens("preserved"), 9);
    std::filesystem::remove_all(base_path);
}

TEST(Context, inherited_values_and_override)
{
    hermit::Context base;
    base.set("name", std::string{"base"});
    hermit::Context child{ base.MakePushed() };

    ASSERT_NE(child.get("name"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*child.get("name")), "base");
    child.set("name", std::string{"child"});
    EXPECT_EQ(hermit::ValueToString(*child.get("name")), "child");
    EXPECT_NE(child.get("name"), base.get("name"));
    EXPECT_EQ(child.get("missing"), nullptr);
}

TEST(Context, typed_access_and_parent_value_lifetime)
{
    hermit::Context base;
    base.set("count", 42);
    hermit::Context child{ base.MakePushed() };

    const hermit::Value* inherited{ child.get("count") };
    ASSERT_NE(inherited, nullptr);
    EXPECT_EQ(&hermit::GetOrThrow<int>(*inherited), boost::get<int>(base.get("count")));
    EXPECT_EQ(hermit::GetOptional<int>(*inherited), std::optional<int>{ 42 });
    EXPECT_FALSE(hermit::GetOptional<std::string>(*inherited).has_value());
    EXPECT_THROW(hermit::GetOrThrow<std::string>(*inherited), hermit::MacroException);
    EXPECT_EQ(child.get("unknown"), nullptr);
}

TEST(process, injects_port_connection_retries_and_waits)
{
    unsigned int attempts{};
    std::vector<std::pair<unsigned int, unsigned int>> waits;
    EXPECT_TRUE(hermit::WaitForPort(4, 17,
        [&attempts]() { return ++attempts == 3; },
        [&waits](unsigned int retries, unsigned int delay_ms) { waits.emplace_back(retries, delay_ms); }));
    EXPECT_EQ(attempts, 3U);
    EXPECT_EQ(waits, (std::vector<std::pair<unsigned int, unsigned int>>{ { 0, 17 }, { 1, 17 } }));

    attempts = 0;
    waits.clear();
    EXPECT_FALSE(hermit::WaitForPort(2, 5,
        [&attempts]() { ++attempts; return false; },
        [&waits](unsigned int retries, unsigned int delay_ms) { waits.emplace_back(retries, delay_ms); }));
    EXPECT_EQ(attempts, 2U);
    EXPECT_EQ(waits, (std::vector<std::pair<unsigned int, unsigned int>>{ { 0, 5 }, { 1, 5 } }));

    bool resolver_invoked{};
    EXPECT_TRUE(hermit::WaitForPort("mock-host", "1234", 2, 8,
        [&resolver_invoked](std::string_view host, std::string_view port)
        {
            resolver_invoked = true;
            EXPECT_EQ(host, "mock-host");
            EXPECT_EQ(port, "1234");
            return [] { return true; };
        },
        [](unsigned int, unsigned int) {}));
    EXPECT_TRUE(resolver_invoked);
    EXPECT_THROW(hermit::WaitForPort("invalid-host", "1234", 2, 8,
        [](std::string_view, std::string_view) -> hermit::PortConnector { throw std::runtime_error{ "resolve failed" }; },
        [](unsigned int, unsigned int) {}), std::runtime_error);
}

TEST(process, injects_async_process_launcher_and_propagates_failure)
{
    const std::vector<std::string> arguments{ "--flag", "value" };
    bool invoked{};
    hermit::CreateProcessAsync("mock-tool", arguments,
        [&invoked](std::string_view executable, const std::vector<std::string>& actual_arguments)
        {
            invoked = true;
            EXPECT_EQ(executable, "mock-tool");
            EXPECT_EQ(actual_arguments, (std::vector<std::string>{ "--flag", "value" }));
        });
    EXPECT_TRUE(invoked);
    EXPECT_THROW(hermit::CreateProcessAsync("mock-tool", arguments,
        [](std::string_view, const std::vector<std::string>&) { throw std::runtime_error{ "launch failed" }; }), std::runtime_error);
}

TEST(process, create_process_injects_launcher_at_runtime_boundary)
{
    hermit::Config cfg;
    cfg.proc.server_executable_file = "mock-server";
    cfg.proc.server_arguments = "--flag value";
    cfg.proc.server_host = "127.0.0.1";
    cfg.proc.server_port = "0";
    cfg.proc.server_max_retries = 0;

    bool invoked{};
    EXPECT_NO_THROW(hermit::LaunchProcess(cfg,
        [&invoked](std::string_view executable_file, const std::vector<std::string>& arguments)
        {
            invoked = true;
            EXPECT_EQ(executable_file, "mock-server");
            EXPECT_EQ(arguments, (std::vector<std::string>{ "--flag", "value" }));
        }));

    EXPECT_TRUE(invoked);
    EXPECT_THROW(hermit::LaunchProcess(cfg,
        [](std::string_view, const std::vector<std::string>&) { throw std::runtime_error{ "runtime launch failed" }; }), std::runtime_error);

    cfg.base_path = (std::filesystem::current_path() / "process-executable-base").string();
    cfg.proc.server_executable_file = "tools/mock-server";
    const std::string expected_executable{
        std::filesystem::absolute(std::filesystem::path{ cfg.base_path } / "tools" / "mock-server").string() };
    hermit::LaunchProcess(cfg,
        [&expected_executable](std::string_view executable_file, const std::vector<std::string>&)
        {
            EXPECT_EQ(std::filesystem::path{ executable_file }.lexically_normal(),
                std::filesystem::path{ expected_executable }.lexically_normal());
        });
}

TEST(process, terminate_process_injects_runtime_terminator)
{
    hermit::Config cfg;
    cfg.proc.server_executable_file = "mock-server";
    bool invoked{};
    const std::size_t terminated_count{ hermit::TerminateProcess(cfg,
        [&invoked](const std::filesystem::path& executable_file_path)
        {
            invoked = true;
            EXPECT_EQ(executable_file_path, std::filesystem::path{ "mock-server" });
            return 2U;
        }) };

    EXPECT_TRUE(invoked);
    EXPECT_EQ(terminated_count, 2U);
    EXPECT_EQ(hermit::TerminateProcess(cfg,
        [](const std::filesystem::path&) { return 0U; }), 0U);

    cfg.base_path = (std::filesystem::current_path() / "process-executable-base").string();
    cfg.proc.server_executable_file = "tools/mock-server";
    const std::filesystem::path expected_executable{
        std::filesystem::absolute(std::filesystem::path{ cfg.base_path } / "tools" / "mock-server") };
    hermit::TerminateProcess(cfg,
        [&expected_executable](const std::filesystem::path& executable_file_path)
        {
            EXPECT_EQ(executable_file_path, expected_executable);
            return 1U;
        });
}

TEST(Context, erases_only_values_owned_by_current_scope)
{
    hermit::Context base;
    base.set("name", std::string{ "base" });
    hermit::Context child{ base.MakePushed() };
    child.set("temporary", std::string{ "value" });

    child.erase("temporary");
    child.erase("name");

    EXPECT_EQ(child.get("temporary"), nullptr);
    ASSERT_NE(child.get("name"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*child.get("name")), "base");
}

TEST(runtime, clears_stale_previous_and_next_phase_variables)
{
    hermit::Context ctx;
    ctx.set("prev_phase", std::string{ "stale previous" });
    ctx.set("next_phase", std::string{ "stale next" });
    const std::vector<std::string> phases{ "first", "last" };

    hermit::SetPhaseVariables(phases, 0, ctx);
    EXPECT_EQ(ctx.get("prev_phase"), nullptr);
    ASSERT_NE(ctx.get("next_phase"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*ctx.get("next_phase")), "last");

    hermit::SetPhaseVariables(phases, 1, ctx);
    ASSERT_NE(ctx.get("prev_phase"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*ctx.get("prev_phase")), "first");
    EXPECT_EQ(ctx.get("next_phase"), nullptr);

    const std::vector<std::string> single_phase{ "only" };
    hermit::SetPhaseVariables(single_phase, 0, ctx);
    EXPECT_EQ(ctx.get("prev_phase"), nullptr);
    EXPECT_EQ(ctx.get("next_phase"), nullptr);
}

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

TEST(string_utils, filename_and_language_helpers)
{
    EXPECT_EQ(hermit::SanitizeAsFilename("a:b/c*?"), "abc");
    EXPECT_EQ(hermit::SanitizeAsFilename("..\\..\\secret"), "....secret");
    EXPECT_TRUE(hermit::SanitizeAsFilename("..").empty());
    EXPECT_EQ(hermit::LanguageIdentifierToExtension("cpp"), ".cpp");
    EXPECT_EQ(hermit::LanguageIdentifierToExtension("unknown-language"), "");
}

TEST(media_config, loads_image_data_and_maps_log_severity)
{
    const std::filesystem::path base_path{ std::filesystem::temp_directory_path() / "hermit_media_config_test" };
    std::filesystem::remove_all(base_path);
    std::filesystem::create_directories(base_path);
    const std::string image_data{ "image-bytes" };
    {
        std::ofstream image_file{ base_path / "sample.png", std::ios::binary };
        image_file.write(image_data.data(), static_cast<std::streamsize>(image_data.size()));
    }
    hermit::Config cfg;
    cfg.base_path = base_path.string();

    const hermit::ImageInfo image{ hermit::ImageInfo::FromFile("sample.png", cfg) };
    EXPECT_EQ(image.base64_image, "aW1hZ2UtYnl0ZXM=");
    EXPECT_EQ(image.mime_type, "png");
    EXPECT_THROW(hermit::ImageInfo::FromFile("missing.png", cfg), std::exception);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("trace"), hermit::log::SeverityLevel::kTrace);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("debug"), hermit::log::SeverityLevel::kDebug);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("info"), hermit::log::SeverityLevel::kInfo);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("warning"), hermit::log::SeverityLevel::kWarning);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("error"), hermit::log::SeverityLevel::kError);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("fatal"), hermit::log::SeverityLevel::kFatal);
    EXPECT_THROW(hermit::log::StringToSeverityLevel("unknown"), hermit::LogicError);
    std::filesystem::remove_all(base_path);
}

TEST(media_config, loads_images_through_injected_reader)
{
    hermit::Config cfg;
    cfg.base_path = "memory-images";
    std::filesystem::path captured_path;
    std::ios_base::openmode captured_mode{};
    const hermit::filesystem::FileReader reader{ [&captured_path, &captured_mode](const std::filesystem::path& path,
        std::ios_base::openmode mode)
    {
        captured_path = path;
        captured_mode = mode;
        return std::string{ "png\0data", 8 };
    } };

    const hermit::ImageInfo image{ hermit::ImageInfo::FromFile("images/sample.png", cfg, reader) };

    EXPECT_EQ(captured_path, std::filesystem::path{ "memory-images/images/sample.png" });
    EXPECT_EQ(captured_mode, std::ios::binary);
    EXPECT_EQ(image.base64_image, "cG5nAGRhdGE=");
    EXPECT_EQ(image.mime_type, "png");
    EXPECT_THROW(hermit::ImageInfo::FromFile("images/sample.unknown", cfg, reader), std::exception);
    EXPECT_THROW(hermit::ImageInfo::FromFile("images/sample.png", cfg,
        [](const std::filesystem::path&, std::ios_base::openmode) -> std::string
        {
            throw std::runtime_error{ "injected image reader failure" };
        }), std::runtime_error);
}

TEST(log, writes_to_injected_stream_factory)
{
    const std::filesystem::path requested_path{ "memory-log/test.log" };
    std::filesystem::path captured_path;
    const std::shared_ptr<std::ostringstream> stream{ std::make_shared<std::ostringstream>() };
    const std::shared_ptr<std::ostream> created_stream{ hermit::log::CreateStream(requested_path,
        [&captured_path, stream](const std::filesystem::path& path)
    {
        captured_path = path;
        return stream;
    }) };
    *created_stream << "injected log output";

    EXPECT_EQ(captured_path, requested_path);
    EXPECT_EQ(created_stream, stream);
    EXPECT_EQ(stream->str(), "injected log output");
    EXPECT_THROW(hermit::log::CreateStream(requested_path,
        [](const std::filesystem::path&) -> std::shared_ptr<std::ostream>
        {
            throw std::runtime_error{ "injected stream factory failure" };
        }), std::runtime_error);
}

TEST(value, conversion)
{
    EXPECT_EQ(hermit::ValueToString(hermit::Value{ 42 }), "42");
    EXPECT_EQ(hermit::ValueToString(hermit::Value{ true }), "1");
    EXPECT_EQ(hermit::ValueToString(hermit::Value{ std::string{"hello"} }), "hello");
    EXPECT_EQ(hermit::GetOptional<int>(hermit::Value{ 7 }), std::optional<int>{ 7 });
    EXPECT_FALSE(hermit::GetOptional<int>(hermit::Value{ std::string{"x"} }).has_value());
}

TEST(string_utils, encoding_and_escaping)
{
    const std::string encoded{ hermit::string_utils::Base64Encode("hello") };
    EXPECT_EQ(encoded, "aGVsbG8=");
    EXPECT_EQ(hermit::string_utils::Base64Decode(encoded), "hello");
    EXPECT_TRUE(hermit::string_utils::IsBase64(encoded, 4));
    EXPECT_TRUE(hermit::string_utils::IsBase64("AQIDBA==", 4));
    EXPECT_TRUE(hermit::string_utils::IsBase64(encoded, encoded.size()));
    EXPECT_FALSE(hermit::string_utils::IsBase64(encoded, encoded.size() + 1));
    EXPECT_FALSE(hermit::string_utils::IsBase64("aGVsbG8!", 4));
    EXPECT_FALSE(hermit::string_utils::IsBase64("AA=A", 4));
    EXPECT_THROW(hermit::string_utils::Base64Decode("!!!!"), std::exception);
    EXPECT_EQ(hermit::string_utils::JsonEscapeString("a\"b\n"), "a\\\"b\\n");
    EXPECT_EQ(hermit::string_utils::UnescapeString("a\\n"), "a\n");
}

TEST(png, validates_signature_and_bounds_chunk_lengths)
{
    std::string image{ "\x89PNG\r\n\x1A\n", 8 };
    image.append("\0\0\0\x0D", 4);
    image += "IHDR";
    image.append(13, '\0');
    image.append(4, '\0');

    const std::string metadata{ "parameters\0prompt", 17 };
    image.append("\0\0\0\x11", 4);
    image += "tEXt";
    image += metadata;
    image.append(4, '\0');

    const std::string& with_metadata{ image };
    EXPECT_EQ(hermit::png_text::ExtractParameters(with_metadata, "parameters"), "prompt");
    EXPECT_THROW(hermit::png_text::ExtractParameters(with_metadata, "missing"), hermit::PngException);

    std::string invalid_signature{ image };
    invalid_signature[7] = '\0';
    EXPECT_THROW(hermit::png_text::ExtractParameters(invalid_signature, "parameters"), std::exception);

    std::string oversized_chunk{ "\x89PNG\r\n\x1A\n", 8 };
    oversized_chunk.append("\xFF\xFF\xFF\xFFtEXt", 8);
    oversized_chunk.append(4, '\0');
    EXPECT_THROW(hermit::png_text::ExtractParameters(oversized_chunk, "parameters"), std::exception);
}

TEST(ExceptionSafeMain, extracts_png_parameters_from_cli_file)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-png-extract-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);

    std::string image{ "\x89PNG\r\n\x1A\n", 8 };
    image.append("\0\0\0\x0D", 4);
    image += "IHDR";
    image.append(13, '\0');
    image.append(4, '\0');
    image.append("\0\0\0\x1B", 4);
    image += "tEXt";
    image.append("parameters\0generated prompt", 27);
    image.append(4, '\0');
    {
        std::ofstream png_file{ output_root / "generated.png", std::ios::binary };
        ASSERT_TRUE(png_file.is_open());
        png_file.write(image.data(), static_cast<std::streamsize>(image.size()));
    }

    CommandLineArgs args{ "Hermit.exe", "png", "extract", "--png-file", "generated.png", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    EXPECT_EQ(cout.str(), "generated prompt");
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

