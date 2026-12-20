#include "filesystem.hpp"
#include "file_read_limit_internal.hpp"
#include "config.hpp"
#include "builtin.hpp"
#include "string_utils.hpp"
#include "errors.hpp"
#include "log.hpp"
#include "runtime.hpp"
#include <boost/nowide/fstream.hpp>
#include <boost/range/algorithm.hpp>
#include <iterator>
#include <array>

namespace hermit
{
    std::optional<std::string> filesystem::internal::ReadBinaryFileLimited(const std::filesystem::path& path,
        std::size_t limit)
    {
        if (!std::filesystem::exists(path) || !std::filesystem::is_regular_file(path))
            hermit::ThrowException(FileOpenException{} << error_info::Path{ path });
        boost::nowide::ifstream input{ path, std::ios::binary };
        if (!input.is_open()) hermit::ThrowException(FileOpenException{} << error_info::Path{ path });

        std::error_code error;
        const auto size{ std::filesystem::file_size(path, error) };
        if (!error && size > limit) return std::nullopt;
        std::string result;
        if (!error) result.reserve(static_cast<std::size_t>(size));
        std::array<char, 64U * 1024U> buffer;
        while (input)
        {
            input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto count{ static_cast<std::size_t>(input.gcount()) };
            if (count > limit - result.size()) return std::nullopt;
            result.append(buffer.data(), count);
        }
        if (input.bad()) throw std::ios_base::failure{ "Could not read file" };
        return result;
    }

    namespace filesystem
    {
        void CreateParentDirectories(const std::filesystem::path& path)
        {
            if (path.empty() || !path.has_parent_path())
            {
                return;
            }

            std::filesystem::create_directories(path.parent_path());
        }

        std::string ReadFileToString(const std::filesystem::path& file, std::ios::openmode openmode)
        {
            return ReadFileToString(file, openmode,
                [](const std::filesystem::path& path, std::ios_base::openmode mode)
                {
                    if (!std::filesystem::exists(path) || !std::filesystem::is_regular_file(path))
                    {
                        hermit::ThrowException(FileOpenException{} << error_info::Path{ path });
                    }
                    boost::nowide::ifstream ifs{ path, mode };
                    if (!ifs.is_open())
                    {
                        hermit::ThrowException(FileOpenException{} << error_info::Path{ path });
                    }
                    return std::string{ std::istreambuf_iterator<char>{ ifs }, std::istreambuf_iterator<char>{} };
                });
        }

        std::string ReadFileToString(const std::filesystem::path& file, std::ios::openmode openmode,
            const FileReader& reader)
        {
            return reader(file, openmode);
        }

        std::string ReadBinaryFileToString(std::string_view file, const Config& cfg)
        {
            return ReadFileToString(StringToPathByConfig(file, cfg), std::ios::binary);
        }

        std::string ReadBinaryFileToString(std::string_view file, const Config& cfg, const FileReader& reader)
        {
            return ReadFileToString(StringToPathByConfig(file, cfg), std::ios::binary, reader);
        }

        std::string ReadTextFileToString(std::string_view path, const Config& cfg, std::string_view extension)
        {
            return ReadFileToString(StringToPathByConfig(ComplementExtension(path, extension), cfg), std::ios::in);
        }

        std::string ReadTextFileToString(std::string_view path, const Config& cfg, const FileReader& reader,
            std::string_view extension)
        {
            return ReadFileToString(StringToPathByConfig(ComplementExtension(path, extension), cfg), std::ios::in, reader);
        }

        std::string ImagePathToBase64EncodedString(std::string_view image_path, const Config& cfg)
        {
            return string_utils::Base64Encode(ReadBinaryFileToString(image_path, cfg));
        }

        std::vector<std::string> ImagePathsToBase64EncodedStrings(const std::vector<std::string>& paths, const Config& cfg)
        {
            std::vector<std::string> encoded_images;
            encoded_images.reserve(paths.size());
            const auto unary_operator{ [&cfg](std::string_view image_path) { return ImagePathToBase64EncodedString(image_path, cfg); } };
            boost::transform(paths, std::back_inserter(encoded_images), unary_operator);
            return encoded_images;
        }

        std::string ComplementExtension(std::string_view filepath, std::string_view extension)
        {
            std::filesystem::path temp{ filepath };
            if (!temp.has_extension())
            {
                temp.replace_extension(extension);
            }
            return temp.string();
        }

        std::string ComplementCodeblockExtension(std::string_view language_identifier)
        {
            const std::string_view extension{ LanguageIdentifierToExtension(language_identifier) };
            if (!extension.empty() && extension.front() != '.')
            {
                return std::string{ extension };
            }

            std::string result;
            result.reserve(language_identifier.size() + extension.size());
            result += language_identifier;
            result += extension;
            return result;
        }

        std::filesystem::path StringToPathByBasePath(std::string_view path, std::string_view base)
        {
            const std::filesystem::path file_path{ path };
            if (file_path.is_relative())
            {
                const std::filesystem::path base_path{ base };
                return base_path / file_path;
            }
            return file_path;
        }

        std::filesystem::path StringToPathByConfig(std::string_view path, const Config& cfg)
        {
            const std::filesystem::path file_path{ ExpandMacro(path, cfg, cfg.ctx) };
            if (file_path.is_relative())
            {
                const std::filesystem::path base_path{ ExpandMacro(cfg.base_path, cfg, cfg.ctx) };
                return base_path / file_path;
            }
            return file_path;
        }

        std::string Base64ImageToUrl(std::string_view base64_image, std::string_view mime_type)
        {
            std::string url{ "data:image/" };
            url.reserve(19 + mime_type.size() + base64_image.size());
            url += mime_type;
            url += ";base64,";
            url += base64_image;
            return url;
        }

        std::string_view ExtensionToMimeType(std::string_view extension)
        {
            using Map = StringViewUnorderedMap<std::string_view>;
            static const Map map
            {
                { ".jpg", "jpg" },
                { ".jpeg", "jpg" },
                { ".png", "png" },
                { ".webp", "webp" },
                { ".gif", "gif" },
                { ".bmp", "bmp" },
                { ".svg", "svg+xml" },
                { ".avif", "avif" },
                { ".tif", "tiff" },
                { ".tiff", "tiff" },
                { ".ico", "x-icon" }
            };
            if (const Map::const_iterator iter{ map.find(extension) }; iter != map.end())
            {
                return iter->second;
            }
            hermit::ThrowException(LogicError{});
        }

        void WriteFileContents(const std::filesystem::path& path, const char* data, std::size_t size, std::ios_base::openmode mode)
        {
            CreateParentDirectories(path);
            boost::nowide::ofstream file{ path, mode };
            if (!file.is_open()) hermit::ThrowException(FileOpenException{} << error_info::Path{ path });
            if (size) file.write(data, static_cast<std::streamsize>(size));
            file.close();
            if (!file) hermit::ThrowException(IoException{} << error_info::Description{ "Unable to write the output file." });
        }

        void WriteFile(const Config& cfg, const char* data, std::size_t size, std::string_view filepath, std::ios_base::openmode mode)
        {
            WriteFile(cfg, data, size, filepath, mode,
                [](const std::filesystem::path& file_path, const char* contents, std::size_t content_size, std::ios_base::openmode openmode)
                {
                    WriteFileContents(file_path, contents, content_size, openmode);
                });
        }

        void WriteFile(const Config& cfg, const char* data, std::size_t size, std::string_view filepath,
            std::ios_base::openmode mode, const FileWriter& writer)
        {
            const bool is_binary{ (mode & std::ios::binary) != 0 };
            std::filesystem::path file_path{ filesystem::StringToPathByConfig(filepath, cfg) };
            if (!is_binary && !file_path.has_extension()) file_path.replace_extension(".txt");
            writer(file_path, data, size, mode);
            const std::string_view file_type{ is_binary ? "binary" : "text" };
            HERMIT_LOG(info) << "Writing " << file_type;
        }

        void WriteFile(const Config& cfg, std::string_view data, std::string_view filepath, std::ios_base::openmode mode)
        {
            return WriteFile(cfg, data.data(), data.size(), filepath, mode);
        }

        void WriteFile(const Config& cfg, std::string_view data, std::string_view filepath, std::ios_base::openmode mode,
            const FileWriter& writer)
        {
            return WriteFile(cfg, data.data(), data.size(), filepath, mode, writer);
        }

        std::string PromptFromStringOrFilePath(std::string_view string, std::string_view file_path, const Config& cfg)
        {
            return string.empty() ? filesystem::ReadTextFileToString(file_path, cfg) : std::string{ string };
        }
    } // namespace filesystem
} // namespace Hermit
