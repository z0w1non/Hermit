#ifndef HERMIT_FILESYSTEM_HPP
#define HERMIT_FILESYSTEM_HPP

#include <filesystem>
#include <functional>
#include <ios>
#include <string>
#include <string_view>
#include <vector>

namespace hermit
{
    struct Config;
    namespace filesystem
    {
        using FileWriter = std::function<void(const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode)>;
        using FileReader = std::function<std::string(const std::filesystem::path&, std::ios_base::openmode)>;
        void CreateParentDirectories(const std::filesystem::path& path);
        std::string ReadFileToString(const std::filesystem::path& file, std::ios::openmode openmode = {});
        std::string ReadFileToString(const std::filesystem::path& file, std::ios::openmode openmode, const FileReader& reader);
        std::string ReadBinaryFileToString(std::string_view file, const Config& cfg);
        std::string ReadBinaryFileToString(std::string_view file, const Config& cfg, const FileReader& reader);
        std::string ReadTextFileToString(std::string_view path, const Config& cfg, std::string_view extension = ".txt");
        std::string ReadTextFileToString(std::string_view path, const Config& cfg, const FileReader& reader, std::string_view extension = ".txt");
        std::string ImagePathToBase64EncodedString(std::string_view image_path, const Config& cfg);
        std::vector<std::string> ImagePathsToBase64EncodedStrings(const std::vector<std::string>& paths, const Config& cfg);
        std::string ComplementExtension(std::string_view filepath, std::string_view extension);
        std::string ComplementCodeblockExtension(std::string_view language_identifier);
        std::filesystem::path StringToPathByBasePath(std::string_view path, std::string_view base);
        std::filesystem::path StringToPathByConfig(std::string_view path, const Config& cfg);
        std::string Base64ImageToUrl(std::string_view base64_image, std::string_view mime_type);
        std::string_view ExtensionToMimeType(std::string_view extension);
        void WriteFileContents(const std::filesystem::path& path, const char* data, std::size_t size, std::ios_base::openmode mode);
        void WriteFile(const Config& cfg, const char* data, std::size_t size, std::string_view filepath, std::ios_base::openmode mode = {});
        void WriteFile(const Config& cfg, const char* data, std::size_t size, std::string_view filepath, std::ios_base::openmode mode, const FileWriter& writer);
        void WriteFile(const Config& cfg, std::string_view data, std::string_view filepath, std::ios_base::openmode mode = {});
        void WriteFile(const Config& cfg, std::string_view data, std::string_view filepath, std::ios_base::openmode mode, const FileWriter& writer);
        std::string PromptFromStringOrFilePath(std::string_view string, std::string_view file_path, const Config& cfg);
    }
}

#endif
