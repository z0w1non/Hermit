#include <filesystem>
#include <ios>
#include <string>
#include <string_view>
#include <vector>

#include <boost/nowide/iostream.hpp>

#include "config.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "runtime_llm_image_dispatch.hpp"

namespace hermit::runtime_internal
{
    bool DispatchLlmImageCommand(const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream_executor)
    {
        if (cfg.command_mode == CommandMode::kCreateKcImageGeneration)
        {
            const public_api::HttpResponseData response{ llm::CreateKcImageGeneration(cfg, executor) };
            filesystem::WriteFile(cfg, response.body,
                filesystem::ComplementExtension(cfg.llm.output_file, ".png"), std::ios::binary);
            return true;
        }
        if (cfg.command_mode == CommandMode::kCreateVllmOmniImageGeneration)
        {
            const std::vector<public_api::HttpResponseData> images{ llm::CreateVllmOmniImageGeneration(cfg, executor) };
            std::filesystem::path output_base{ cfg.llm.output_file };
            if (images.size() > 1U) output_base.replace_extension();
            for (std::size_t index{}; index < images.size(); ++index)
            {
                std::string_view extension{ ".png" };
                if (images[index].content_type == "application/zip") extension = ".zip";
                else if (images[index].content_type == "image/jpeg") extension = ".jpg";
                else if (images[index].content_type == "image/webp") extension = ".webp";
                std::string output_path;
                if (images.size() > 1U)
                {
                    output_path = output_base.string() + "-" + std::to_string(index + 1U) + std::string{ extension };
                }
                else if (images[index].content_type == "application/zip")
                {
                    std::filesystem::path archive_path{ cfg.llm.output_file };
                    archive_path.replace_extension(extension);
                    output_path = archive_path.string();
                }
                else
                {
                    output_path = filesystem::ComplementExtension(cfg.llm.output_file, extension);
                }
                filesystem::WriteFile(cfg, images[index].body, output_path, std::ios::binary);
            }
            return true;
        }
        if (cfg.command_mode == CommandMode::kSegmentVllmOmniImage)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const std::string response{ llm::SegmentVllmOmniImage(cfg, executor, reader) };
            if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kEditKcImage)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const public_api::HttpResponseData response{ llm::EditKcImage(cfg, executor, reader) };
            filesystem::WriteFile(cfg, response.body,
                filesystem::ComplementExtension(cfg.llm.output_file, ".png"), std::ios::binary);
            return true;
        }
        if (cfg.command_mode == CommandMode::kEditVllmOmniImage)
        {
            const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
            {
                boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                boost::nowide::cout.flush();
                return true;
            } };
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const std::vector<public_api::HttpResponseData> images{
                llm::EditVllmOmniImage(cfg, executor, stream_executor, reader, writer) };
            std::filesystem::path output_base{ cfg.llm.output_file };
            if (images.size() > 1U) output_base.replace_extension();
            for (std::size_t index{}; index < images.size(); ++index)
            {
                const std::string_view extension{ images[index].content_type == "image/jpeg" ? ".jpg"
                    : images[index].content_type == "image/webp" ? ".webp" : ".png" };
                const std::string output_path{ images.size() > 1U
                    ? output_base.string() + "-" + std::to_string(index + 1U) + std::string{ extension }
                    : filesystem::ComplementExtension(cfg.llm.output_file, extension) };
                filesystem::WriteFile(cfg, images[index].body, output_path, std::ios::binary);
            }
            return true;
        }
        return false;
    }
}
