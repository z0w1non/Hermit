#include <algorithm>
#include <chrono>
#include <filesystem>
#include <ios>
#include <string>
#include <vector>

#include <boost/url.hpp>

#include "errors.hpp"
#include "filesystem.hpp"
#include "config.hpp"
#include "cu_output_api.hpp"
#include "cu_websocket_api.hpp"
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

        static void WriteGeneratedFilesImpl(const Config& cfg, const std::vector<GeneratedFileInfo>& target_files,
            const public_api::HttpExecutor& executor, const public_api::BinaryStorage& storage)
        {
            for (const GeneratedFileInfo& file_info : target_files)
            {
                std::filesystem::path relative_file_path{ cfg.cu.output_directory };
                if (cfg.cu.preserve_subdirectories)
                {
                    if (file_info.subfolder.find("{{") != std::string::npos
                        || file_info.subfolder.find("}}") != std::string::npos)
                    {
                        hermit::ThrowException(ComfyUiGenerationException{} << error_info::Description{ "ComfyUI output subfolder cannot contain macro delimiters" });
                    }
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
                target.set_path("/view");
                UrlParamsSetter{ target }
                    ("filename", file_info.filename)
                    ("subfolder", file_info.subfolder)
                    ("type", file_info.type);

                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.cu.host, cfg.cu.port,
                    target.encoded_target(), {}) };
                request.method = public_api::HttpMethod::kGet;
                AddComfyApiHeaders(cfg, request);
                const public_api::HttpResponseData view_response{ executor(request) };
                public_api::EnsureSuccess(view_response);

                storage(relative_file_path.string(), view_response.body);
            }
        }

        void WriteGeneratedFiles(const Config& cfg, const std::vector<GeneratedFileInfo>& target_files,
            const Tcp::RequestExecutor& executor, const public_api::BinaryStorage& storage)
        {
            const public_api::HttpExecutor raw_http_executor{ public_api::MakeHttpExecutor(executor) };
            const public_api::HttpExecutor http_executor{ [&cfg, &raw_http_executor](const public_api::HttpRequestData& original)
            {
                public_api::HttpRequestData request{ original };
                AddComfyApiHeaders(cfg, request);
                return raw_http_executor(request);
            } };
            WriteGeneratedFilesImpl(cfg, target_files, http_executor, storage);
        }

        void WriteGeneratedFiles(const Config& cfg, const std::vector<GeneratedFileInfo>& target_files, const public_api::HttpExecutor& executor)
        {
            WriteGeneratedFilesImpl(cfg, target_files, executor, [&cfg](std::string_view path, std::string_view data)
            {
                filesystem::WriteFile(cfg, data, path, std::ios::binary);
            });
        }

        void WriteGeneratedFiles(const Config& cfg, const std::vector<GeneratedFileInfo>& target_files,
            const public_api::HttpExecutor& executor, const public_api::BinaryStorage& storage)
        {
            WriteGeneratedFilesImpl(cfg, target_files, executor, storage);
        }
    } // namespace cu
} // namespace hermit
