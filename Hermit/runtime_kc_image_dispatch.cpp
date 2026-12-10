#include <filesystem>
#include <ios>
#include <string>
#include <string_view>
#include <vector>

#include <boost/nowide/iostream.hpp>

#include "config.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "runtime_kc_image_dispatch.hpp"

namespace hermit::runtime_internal
{
    static std::string KcUpscaleOutputPath(std::string output_file, std::string_view extension,
        std::size_t image_index = 0U)
    {
        const std::size_t separator{ output_file.find_last_of("/\\") };
        const std::size_t dot{ output_file.find_last_of('.') };
        if (dot != std::string::npos && (separator == std::string::npos || dot > separator + 1U))
            output_file.erase(dot);
        if (image_index != 0U) output_file += "-" + std::to_string(image_index);
        output_file += extension;
        return output_file;
    }

    bool DispatchKcImageCommand(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (cfg.command_mode == CommandMode::kUpscaleKcImage)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const public_api::HttpResponseData response{ llm::UpscaleKcImage(cfg, executor, reader) };
            std::string extension{ ".png" };
            if (response.content_type == "image/jpeg") extension = ".jpg";
            else if (response.content_type == "image/webp") extension = ".webp";
            filesystem::WriteFile(cfg, response.body,
                KcUpscaleOutputPath(cfg.llm.output_file, extension), std::ios::binary);
            return true;
        }
        if (cfg.command_mode == CommandMode::kUpscaleKcImagesBatch)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const std::vector<public_api::HttpResponseData> images{ llm::UpscaleKcImagesBatch(cfg, executor, reader) };
            for (std::size_t index{}; index < images.size(); ++index)
            {
                std::string extension{ ".png" };
                if (images[index].content_type == "image/jpeg") extension = ".jpg";
                else if (images[index].content_type == "image/webp") extension = ".webp";
                filesystem::WriteFile(cfg, images[index].body,
                    KcUpscaleOutputPath(cfg.llm.output_file, extension, index + 1U), std::ios::binary);
            }
            return true;
        }
        if (cfg.command_mode == CommandMode::kInterrogateKcImage)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const std::string response{ llm::InterrogateKcImage(cfg, executor, reader) };
            if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kGetKcImageProgress)
        {
            const std::string response{ llm::GetKcImageProgress(cfg, executor) };
            boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kGetKcImageResult)
        {
            const std::string response{ llm::GetKcImageResult(cfg, executor) };
            boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kGetKcImageOptions)
        {
            const std::string response{ llm::GetKcImageOptions(cfg, executor) };
            boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kListKcImageLatentUpscaleModes)
        {
            const std::string response{ llm::ListKcImageLatentUpscaleModes(cfg, executor) };
            boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kListKcImageUpscalers)
        {
            const std::string response{ llm::ListKcImageUpscalers(cfg, executor) };
            boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kListKcImageModels)
        {
            const std::string response{ llm::ListKcImageModels(cfg, executor) };
            boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kListKcImageSamplers)
        {
            const std::string response{ llm::ListKcImageSamplers(cfg, executor) };
            boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kListKcImageSchedulers)
        {
            const std::string response{ llm::ListKcImageSchedulers(cfg, executor) };
            boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        return false;
    }
}
