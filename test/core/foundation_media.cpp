#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <gtest/gtest.h>

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "log.hpp"
#include "media_config.hpp"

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
