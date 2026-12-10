#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>

#include "errors.hpp"
#include "llm_image_multipart_internal.hpp"

namespace hermit::llm::internal
{
    static std::string ImageFilename(const std::filesystem::path& path)
    {
        std::string extension{ path.extension().string() };
        for (char& character : extension)
        {
            const unsigned char value{ static_cast<unsigned char>(character) };
            if (!(std::isalnum(value) || character == '.')) character = '_';
        }
        if (extension.size() > 16U) extension = ".bin";
        return "image" + extension;
    }

    static std::string ImageContentType(const std::filesystem::path& path)
    {
        std::string extension{ path.extension().string() };
        for (char& character : extension)
            character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
        if (extension == ".png") return "image/png";
        if (extension == ".jpg" || extension == ".jpeg") return "image/jpeg";
        if (extension == ".webp") return "image/webp";
        if (extension == ".gif") return "image/gif";
        if (extension == ".bmp") return "image/bmp";
        if (extension == ".avif") return "image/avif";
        return "application/octet-stream";
    }

    static bool IsSafeMultipartFieldName(std::string_view name)
    {
        return !name.empty() && std::all_of(name.begin(), name.end(), [](unsigned char character)
        {
            return std::isalnum(character) || character == '_' || character == '-' || character == '.'
                || character == '[' || character == ']';
        });
    }

    void AppendKcImageField(std::string& body, std::string_view boundary,
        std::string_view name, std::string_view value)
    {
        if (!IsSafeMultipartFieldName(name))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp image edit field names must contain only letters, digits, underscore, dot, or brackets" });
        body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"")
            .append(name).append("\"\r\n\r\n").append(value).append("\r\n");
    }

    void AppendKcImageFile(std::string& body, std::string_view boundary, std::string_view field_name,
        const std::filesystem::path& path, std::string_view file_data)
    {
        body.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"")
            .append(field_name).append("\"; filename=\"").append(ImageFilename(path))
            .append("\"\r\nContent-Type: ").append(ImageContentType(path)).append("\r\n\r\n")
            .append(file_data).append("\r\n");
    }
}
