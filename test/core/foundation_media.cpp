#include "../scoped_temp_directory.hpp"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "log.hpp"
#include "media_config.hpp"
#include "llm_video_contract_internal.hpp"
#include "llm_openpi_messagepack_internal.hpp"
#include "backend_operation_contract.hpp"
#include "backend_failure_internal.hpp"
#include "string_utils.hpp"

static_assert(hermit::llm::internal::FindTokenContract("vllm") != nullptr);
static_assert(hermit::llm::internal::FindModelActionContract("ollama", "delete")->effect
    == hermit::llm::internal::OperationEffect::kDelete);
static_assert(hermit::internal::ClassifyFailure(503, false, true, true).retry
    == hermit::internal::RetryAdvice::kNever);

TEST(openpi_messagepack, validates_binary_and_nesting_boundaries)
{
    using namespace hermit::llm::internal;
    for (std::size_t size{}; size <= 256U; ++size)
    {
        SCOPED_TRACE(size);
        std::string bytes(size, '\0');
        for (std::size_t index{}; index < size; ++index) bytes[index] = static_cast<char>(index);
        const auto encoded{ hermit::string_utils::Base64Encode(bytes) };
        const auto decoded{ DecodeOpenPiBase64(encoded, size) };
        EXPECT_EQ(std::string(decoded.begin(), decoded.end()), bytes);
    }
    std::string nested(256U, static_cast<char>(0x91));
    nested.push_back(static_cast<char>(0xc0));
    EXPECT_NO_THROW(static_cast<void>(DecodeOpenPiMessage(nested)));
    nested.insert(nested.begin(), static_cast<char>(0x91));
    EXPECT_THROW(static_cast<void>(DecodeOpenPiMessage(nested)), std::invalid_argument);
    for (const std::string malformed : { std::string{ "\xc4", 1 }, std::string{ "\x81\x01\xc0", 3 },
        std::string{ "\xc1", 1 } })
        EXPECT_THROW(static_cast<void>(DecodeOpenPiMessage(malformed)), std::invalid_argument);
}

TEST(openpi_messagepack, normalizes_binary_keys_after_unchanged_values)
{
    using hermit::llm::internal::DecodeOpenPiMessage;
    const std::string message{ "\x83\xa1" "a\x01\xc4\x01" "b\x02\xc4\x01" "c\x03", 12 };
    const auto decoded = DecodeOpenPiMessage(message);
    EXPECT_EQ(decoded, (nlohmann::json::object({ { "a", 1 }, { "b", 2 }, { "c", 3 } })));
    EXPECT_THROW(DecodeOpenPiMessage(std::string_view{ message }.substr(0, message.size() - 1U)),
        std::invalid_argument);
}

TEST(openpi_messagepack, rejects_every_truncated_prefix_of_a_nested_message)
{
    using namespace hermit::llm::internal;
    const nlohmann::json value{ { "items", nlohmann::json::array({ 1, "text", { { "enabled", true } } }) } };
    const auto bytes{ EncodeOpenPiMessage(value) };
    const std::string message(bytes.begin(), bytes.end());
    ASSERT_EQ(DecodeOpenPiMessage(message), value);
    for (std::size_t length{}; length < message.size(); ++length)
    {
        SCOPED_TRACE(length);
        EXPECT_ANY_THROW(static_cast<void>(DecodeOpenPiMessage(std::string_view{ message }.substr(0, length))));
    }
}

TEST(video_multipart, validates_field_names_and_filenames)
{
    using namespace hermit::llm::internal;
    EXPECT_TRUE(IsSafeVideoFieldName("frames[0].value-name_1"));
    for (const std::string_view field : { "", "a b", "a\r\nb", "a\"b", "a/b" })
        EXPECT_FALSE(IsSafeVideoFieldName(field));
    EXPECT_EQ(VideoFilename("dir/a b.mp4"), "a_b.mp4");
    EXPECT_EQ(VideoFilename("."), "upload.bin");
    EXPECT_EQ(VideoFilename(".."), "upload.bin");
    EXPECT_EQ(VideoFilename({}), "upload.bin");
}

TEST(media_config, loads_image_data_and_maps_log_severity)
{
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& base_path = temporary_directory.path();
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
