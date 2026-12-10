#ifndef HERMIT_LLM_IMAGE_MULTIPART_INTERNAL_HPP
#define HERMIT_LLM_IMAGE_MULTIPART_INTERNAL_HPP

#include <filesystem>
#include <string>
#include <string_view>

namespace hermit::llm::internal
{
    void AppendKcImageField(std::string& body, std::string_view boundary,
        std::string_view name, std::string_view value);
    void AppendKcImageFile(std::string& body, std::string_view boundary, std::string_view field_name,
        const std::filesystem::path& path, std::string_view file_data);
}

#endif
