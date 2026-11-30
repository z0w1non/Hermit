#include <algorithm>
#include <chrono>
#include <filesystem>
#include <ios>
#include <string>
#include <vector>

#include <boost/url.hpp>

#include "errors.hpp"
#include "filesystem.hpp"
#include "generation.hpp"
#include "http.hpp"
#include "public_http_adapter.hpp"
#include "runtime.hpp"
#include "tcp.hpp"

namespace hermit
{
    namespace cu
    {
        void WriteGeneratedFiles(const Config& cfg, const std::vector<GeneratedFileInfo>& target_files)
        {
            Tcp transport;
            WriteGeneratedFiles(cfg, target_files,
                [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                });
        }

        void WriteGeneratedFiles(const Config& cfg, const std::vector<GeneratedFileInfo>& target_files, const Tcp::RequestExecutor& executor)
        {
            WriteGeneratedFiles(cfg, target_files, executor,
                [&cfg](std::string_view path, std::string_view data)
                {
                    filesystem::WriteFile(cfg, data, path, std::ios::binary);
                });
        }

        void WriteGeneratedFiles(const Config& cfg, const std::vector<GeneratedFileInfo>& target_files,
            const Tcp::RequestExecutor& executor, const public_api::BinaryStorage& storage)
        {
            for (const GeneratedFileInfo& file_info : target_files)
            {
                std::filesystem::path relative_file_path{ cfg.cu.output_directory };
                if (cfg.cu.preserve_subdirectories)
                {
                    const std::filesystem::path subfolder{ file_info.subfolder };
                    const std::filesystem::path normalized_subfolder{ subfolder.lexically_normal() };
                    if (subfolder.is_absolute() || subfolder.has_root_name() || subfolder.has_root_directory()
                        || std::any_of(normalized_subfolder.begin(), normalized_subfolder.end(),
                            [](const std::filesystem::path& component) { return component == ".."; }))
                    {
                        hermit::ThrowException(ComfyUiGenerationException{} << error_info::Description{ "ComfyUI output subfolder escapes the configured output directory" });
                    }
                    relative_file_path /= normalized_subfolder;
                }
                const std::string filename{ SanitizeAsFilename(std::filesystem::path{ file_info.filename }.filename().string()) };
                if (filename.empty())
                {
                    hermit::ThrowException(ComfyUiGenerationException{} << error_info::Description{ "ComfyUI output filename is empty after sanitization" });
                }
                relative_file_path /= filename;

                boost::urls::url target;
                target.set_path("/");
                UrlParamsSetter{ target }
                    ("filename", file_info.filename)
                    ("subfolder", file_info.subfolder)
                    ("type", file_info.type);

                const Tcp::Request request{ Tcp::MakeGetJsonRequest(cfg.cu.host, target.encoded_target()) };
                const Tcp::Response view_response{ executor(cfg.cu.host, cfg.cu.port, request) };
                Tcp::EnsureSuccess(view_response);

                storage(relative_file_path.string(), view_response.body());
            }
        }

        void WriteGeneratedFiles(const Config& cfg, const std::vector<GeneratedFileInfo>& target_files, const public_api::HttpExecutor& executor)
        {
            WriteGeneratedFiles(cfg, target_files, public_api::MakeTcpExecutor(executor));
        }

        void WriteGeneratedFiles(const Config& cfg, const std::vector<GeneratedFileInfo>& target_files,
            const public_api::HttpExecutor& executor, const public_api::BinaryStorage& storage)
        {
            WriteGeneratedFiles(cfg, target_files, public_api::MakeTcpExecutor(executor), storage);
        }
    } // namespace cu
} // namespace hermit
