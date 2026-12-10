#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <boost/nowide/fstream.hpp>
#include <boost/nowide/iostream.hpp>

#include "config.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_video_types.hpp"
#include "public_websocket_adapter.hpp"
#include "runtime_vllm_omni_video_dispatch.hpp"

namespace hermit::runtime_internal
{
    bool DispatchVllmOmniVideoCommand(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (cfg.command_mode == CommandMode::kSegmentVllmOmniVideo)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const std::string response{ llm::SegmentVllmOmniVideo(cfg, executor, reader) };
            boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kEstimateVllmOmniVideoDepth)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            llm::VllmOmniVideoDepthResult result{ llm::EstimateVllmOmniVideoDepth(cfg, executor, reader) };
            const std::string video_path{ filesystem::ComplementExtension(cfg.llm.output_file, ".mp4") };
            filesystem::WriteFile(cfg, result.video_data, video_path, std::ios::binary);
            result.metadata["video_file"] = video_path;
            if (!result.depth_data.empty())
            {
                const std::string depth_path{ filesystem::ComplementExtension(cfg.llm.output_file, ".npz") };
                filesystem::WriteFile(cfg, result.depth_data, depth_path, std::ios::binary);
                result.metadata["depth_file"] = depth_path;
            }
            boost::nowide::cout << result.metadata.dump() << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kEstimateVllmOmniVideoBodies)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            llm::VllmOmniVideoBodiesResult result{ llm::EstimateVllmOmniVideoBodies(cfg, executor, reader) };
            if (!result.vertices_data.empty())
            {
                const std::string output_path{ filesystem::ComplementExtension(cfg.llm.output_file, ".npz") };
                filesystem::WriteFile(cfg, result.vertices_data, output_path, std::ios::binary);
                result.metadata["vertices_file"] = output_path;
            }
            boost::nowide::cout << result.metadata.dump() << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kCreateVllmOmniVideo
            || cfg.command_mode == CommandMode::kCreateSyncVllmOmniVideo
            || cfg.command_mode == CommandMode::kStreamVllmOmniVideo
            || cfg.command_mode == CommandMode::kStreamVllmOmniVideoOutput)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            if (cfg.command_mode == CommandMode::kStreamVllmOmniVideo)
            {
                const public_api::WebsocketSessionExecutor websocket_executor{ public_api::MakeWebsocketSessionExecutor() };
                const public_api::HttpStreamHandler writer{ [](std::string_view event)
                {
                    boost::nowide::cout << event << '\n' << std::flush;
                    return static_cast<bool>(boost::nowide::cout);
                } };
                llm::StreamVllmOmniVideo(cfg, websocket_executor, reader, writer);
            }
            else if (cfg.command_mode == CommandMode::kStreamVllmOmniVideoOutput)
            {
                const public_api::WebsocketSessionExecutor websocket_executor{ public_api::MakeWebsocketSessionExecutor() };
                const filesystem::FileWriter file_writer{ [](const std::filesystem::path& path, const char* data,
                    std::size_t size, std::ios_base::openmode mode)
                {
                    filesystem::CreateParentDirectories(path);
                    boost::nowide::ofstream file{ path, mode };
                    if (!file) throw std::runtime_error{ "could not open the video output file" };
                    file.write(data, static_cast<std::streamsize>(size));
                    if (!file) throw std::runtime_error{ "could not write the video output file" };
                } };
                const public_api::HttpStreamHandler event_writer{ [](std::string_view event)
                {
                    boost::nowide::cout << event << '\n' << std::flush;
                    return static_cast<bool>(boost::nowide::cout);
                } };
                llm::StreamVllmOmniVideoOutput(cfg, websocket_executor, reader, file_writer, event_writer);
            }
            else if (cfg.command_mode == CommandMode::kCreateVllmOmniVideo)
            {
                const std::string response{ llm::CreateVllmOmniVideo(cfg, executor, reader) };
                if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
            }
            else
            {
                const public_api::HttpResponseData response{ llm::CreateSyncVllmOmniVideo(cfg, executor, reader) };
                filesystem::WriteFile(cfg, response.body,
                    filesystem::ComplementExtension(cfg.llm.output_file, ".mp4"), std::ios::binary);
            }
            return true;
        }
        if (cfg.command_mode == CommandMode::kListVllmOmniVideos || cfg.command_mode == CommandMode::kGetVllmOmniVideo
            || cfg.command_mode == CommandMode::kDeleteVllmOmniVideo)
        {
            const std::string response{ cfg.command_mode == CommandMode::kListVllmOmniVideos
                ? llm::ListVllmOmniVideos(cfg, executor)
                : cfg.command_mode == CommandMode::kGetVllmOmniVideo
                    ? llm::GetVllmOmniVideo(cfg, executor) : llm::DeleteVllmOmniVideo(cfg, executor) };
            if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
            return true;
        }
        if (cfg.command_mode == CommandMode::kDownloadVllmOmniVideo)
        {
            const public_api::HttpResponseData response{ llm::DownloadVllmOmniVideo(cfg, executor) };
            const std::string_view extension{ cfg.vllm_omni_video.content_variant == "lidar" ? ".npz" : ".mp4" };
            filesystem::WriteFile(cfg, response.body,
                filesystem::ComplementExtension(cfg.llm.output_file, extension), std::ios::binary);
            return true;
        }
        return false;
    }
}
