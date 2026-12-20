#include "scoped_temp_directory.hpp"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

#include <gtest/gtest.h>

#include "filesystem.hpp"
#include "config.hpp"
#include "errors.hpp"
#include "file_read_limit_internal.hpp"

TEST(filesystem, reads_binary_with_an_inclusive_limit)
{
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto file{ temporary_directory.path() / "input.bin" };
    const std::string bytes{ "a\0b", 3 };
    hermit::filesystem::WriteFileContents(file, bytes.data(), bytes.size(), std::ios::binary);
    const auto exact{ hermit::filesystem::internal::ReadBinaryFileLimited(file, bytes.size()) };
    ASSERT_TRUE(exact.has_value());
    EXPECT_EQ(*exact, bytes);
    EXPECT_FALSE(hermit::filesystem::internal::ReadBinaryFileLimited(file, bytes.size() - 1U).has_value());
    EXPECT_THROW(static_cast<void>(hermit::filesystem::internal::ReadBinaryFileLimited(temporary_directory.path() / "missing", 0)),
        hermit::FileOpenException);
    hermit::filesystem::WriteFileContents(file, "", 0, std::ios::binary);
    const auto empty{ hermit::filesystem::internal::ReadBinaryFileLimited(file, 0) };
    ASSERT_TRUE(empty.has_value());
    EXPECT_TRUE(empty->empty());
}

TEST(filesystem, owns_distinct_temporary_directories)
{
    const hermit::test::ScopedTempDirectory first{};
    const auto first_path{ first.path() };
    std::filesystem::path second_path;
    {
        const hermit::test::ScopedTempDirectory second{};
        second_path = second.path();
        EXPECT_NE(first_path, second_path);
        EXPECT_TRUE(std::filesystem::is_directory(first_path));
        EXPECT_TRUE(std::filesystem::is_directory(second_path));
    }
    EXPECT_FALSE(std::filesystem::exists(second_path));
    EXPECT_TRUE(std::filesystem::is_directory(first_path));
}

TEST(filesystem, pure_path_helpers)
{
    EXPECT_EQ(hermit::filesystem::ComplementExtension("result", ".txt"), "result.txt");
    EXPECT_EQ(hermit::filesystem::ComplementExtension("result.json", ".txt"), "result.json");
    EXPECT_EQ(hermit::filesystem::ComplementCodeblockExtension("cpp"), "cpp.cpp");
    EXPECT_EQ(hermit::filesystem::Base64ImageToUrl("abc", "png"), "data:image/png;base64,abc");
    EXPECT_EQ(hermit::filesystem::ExtensionToMimeType(".jpg"), "jpg");
}

TEST(filesystem, resolves_relative_and_absolute_paths)
{
    EXPECT_EQ(hermit::filesystem::StringToPathByBasePath("file.txt", "X:/base"), std::filesystem::path{"X:/base/file.txt"});
    EXPECT_EQ(hermit::filesystem::StringToPathByBasePath("X:/absolute.txt", "X:/base"), std::filesystem::path{"X:/absolute.txt"});
}

TEST(filesystem, resolves_config_path_macros_and_preserves_absolute_paths)
{
    hermit::Config cfg;
    cfg.base_path = "workspace/{{base_directory}}";
    cfg.ctx.set("base_directory", std::string{ "data" });
    cfg.ctx.set("input_directory", std::string{ "prompts" });

    EXPECT_EQ(hermit::filesystem::StringToPathByConfig("{{input_directory}}/request", cfg),
        std::filesystem::path{ "workspace/data/prompts/request" });

    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto absolute_path{ temporary_directory.path() / "input.txt" };
    EXPECT_EQ(hermit::filesystem::StringToPathByConfig(absolute_path.string(), cfg), absolute_path);
}

TEST(filesystem, rejects_unknown_image_extension)
{
    EXPECT_THROW(hermit::filesystem::ExtensionToMimeType(".unknown"), std::exception);
}

TEST(filesystem, reads_and_writes_text_and_binary_files_with_parent_creation)
{
    hermit::Config cfg;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& base_path = temporary_directory.path();
    cfg.base_path = base_path.string();

    hermit::filesystem::WriteFile(cfg, "text content", "nested/text");
    EXPECT_EQ(hermit::filesystem::ReadTextFileToString("nested/text", cfg), "text content");

    const std::string binary_content{ "a\0b", 3 };
    hermit::filesystem::WriteFile(cfg, binary_content, "nested/data.bin", std::ios::binary);
    EXPECT_EQ(hermit::filesystem::ReadBinaryFileToString("nested/data.bin", cfg), binary_content);
}

TEST(filesystem, injects_reader_after_path_resolution_and_extension_completion)
{
    hermit::Config cfg;
    cfg.base_path = "base";
    std::filesystem::path captured_path;
    std::ios_base::openmode captured_mode{};
    const hermit::filesystem::FileReader reader{ [&captured_path, &captured_mode](const std::filesystem::path& path,
        std::ios_base::openmode mode)
    {
        captured_path = path;
        captured_mode = mode;
        return std::string{ "mock contents" };
    } };

    EXPECT_EQ(hermit::filesystem::ReadTextFileToString("nested/prompt", cfg, reader), "mock contents");
    EXPECT_EQ(captured_path, std::filesystem::path{ "base/nested/prompt.txt" });
    EXPECT_EQ(captured_mode, std::ios::in);
    EXPECT_EQ(hermit::filesystem::ReadBinaryFileToString("image.png", cfg, reader), "mock contents");
    EXPECT_EQ(captured_path, std::filesystem::path{ "base/image.png" });
    EXPECT_EQ(captured_mode, std::ios::binary);
}

TEST(filesystem, propagates_injected_reader_failure)
{
    hermit::Config cfg;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode) -> std::string
    {
        throw std::runtime_error{ "injected reader failure" };
    } };

    EXPECT_THROW(hermit::filesystem::ReadTextFileToString("prompt", cfg, reader), std::runtime_error);
}

TEST(filesystem, forwards_binary_storage_to_writer_without_copying)
{
    hermit::Config cfg;
    const std::string bytes(1024 * 1024, '\0');
    std::size_t calls{};
    const hermit::filesystem::FileWriter writer{ [&](const std::filesystem::path& path, const char* data,
        std::size_t size, std::ios_base::openmode mode)
    {
        ++calls;
        EXPECT_EQ(path, std::filesystem::path{ "base/output.bin" });
        EXPECT_EQ(data, bytes.data());
        EXPECT_EQ(size, bytes.size());
        EXPECT_NE(mode & std::ios::binary, std::ios_base::openmode{});
        throw std::runtime_error{ "writer failure" };
    } };
    cfg.base_path = "base";
    EXPECT_THROW(hermit::filesystem::WriteFile(cfg, bytes, "output.bin", std::ios::binary, writer), std::runtime_error);
    EXPECT_EQ(calls, 1U);
}

TEST(filesystem, rejects_missing_files_and_prefers_prompt_text_over_file)
{
    hermit::Config cfg;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& base_path = temporary_directory.path();
    cfg.base_path = base_path.string();
    hermit::filesystem::WriteFile(cfg, "file prompt", "prompt.txt");

    EXPECT_EQ(hermit::filesystem::PromptFromStringOrFilePath("inline prompt", "missing.txt", cfg), "inline prompt");
    EXPECT_EQ(hermit::filesystem::PromptFromStringOrFilePath("", "prompt", cfg), "file prompt");
    EXPECT_THROW(hermit::filesystem::ReadTextFileToString("missing", cfg), std::exception);
}

TEST(filesystem, propagates_parent_directory_creation_failure)
{
    hermit::Config cfg;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto base_path{ temporary_directory.path() / "not-directory" };
    {
        std::ofstream file{ base_path };
        ASSERT_TRUE(file.is_open());
        file << "not a directory";
    }
    cfg.base_path = base_path.string();

    EXPECT_THROW(hermit::filesystem::WriteFile(cfg, "content", "child/file.txt"), std::filesystem::filesystem_error);
}

TEST(filesystem, injects_writer_after_path_resolution_and_extension_completion)
{
    hermit::Config cfg;
    cfg.base_path = "base";
    std::filesystem::path captured_path;
    std::string captured_data;
    std::ios_base::openmode captured_mode{};
    const hermit::filesystem::FileWriter writer{ [&captured_path, &captured_data, &captured_mode](
        const std::filesystem::path& path, const char* data, std::size_t size, std::ios_base::openmode mode)
    {
        captured_path = path;
        captured_data.assign(data, size);
        captured_mode = mode;
    } };

    hermit::filesystem::WriteFile(cfg, "payload", "nested/result", std::ios::out, writer);

    EXPECT_EQ(captured_path, std::filesystem::path{ "base/nested/result.txt" });
    EXPECT_EQ(captured_data, "payload");
    EXPECT_EQ(captured_mode, std::ios::out);
}

TEST(filesystem, expands_binary_output_path_macro_before_writer)
{
    hermit::Config cfg;
    cfg.base_path = "base";
    cfg.ctx.set("output_name", std::string{ "speech" });
    std::filesystem::path captured_path;
    const hermit::filesystem::FileWriter writer{ [&captured_path](const std::filesystem::path& path,
        const char*, std::size_t, std::ios_base::openmode)
    {
        captured_path = path;
    } };

    hermit::filesystem::WriteFile(cfg, "wav", "{{output_name}}.wav", std::ios::binary, writer);

    EXPECT_EQ(captured_path, std::filesystem::path{ "base/speech.wav" });
}

TEST(filesystem, propagates_injected_writer_failure)
{
    hermit::Config cfg;
    const hermit::filesystem::FileWriter writer{ [](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode)
    {
        throw std::runtime_error{ "injected writer failure" };
    } };

    EXPECT_THROW(hermit::filesystem::WriteFile(cfg, "payload", "result", std::ios::binary, writer), std::runtime_error);
}

TEST(filesystem, file_contents_rejects_directory_and_preserves_binary_bytes)
{
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& root = temporary_directory.path();
    const std::string bytes{ "a\0b", 3 };
    const auto file = root / "output.bin";
    EXPECT_THROW(hermit::filesystem::WriteFileContents(root, bytes.data(), bytes.size(), std::ios::binary),
        hermit::FileOpenException);
    hermit::filesystem::WriteFileContents(file, bytes.data(), bytes.size(), std::ios::binary);
    EXPECT_EQ(hermit::filesystem::ReadFileToString(file, std::ios::binary), bytes);
}

TEST(filesystem, reads_image_bytes_and_encodes_base64)
{
    hermit::Config cfg;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& base_path = temporary_directory.path();
    cfg.base_path = base_path.string();
    const std::string image_content{ "png\0data", 8 };
    hermit::filesystem::WriteFile(cfg, image_content, "image.png", std::ios::binary);

    EXPECT_EQ(hermit::filesystem::ImagePathToBase64EncodedString("image.png", cfg), "cG5nAGRhdGE=");
}
