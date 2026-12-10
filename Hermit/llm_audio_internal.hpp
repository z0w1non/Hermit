#ifndef HERMIT_LLM_AUDIO_INTERNAL_HPP
#define HERMIT_LLM_AUDIO_INTERNAL_HPP

#include <filesystem>
#include <string>
#include <string_view>

#include "filesystem.hpp"

namespace hermit
{
    struct Config;
    namespace public_api
    {
        struct HttpRequestData;
    }
}

namespace hermit::llm::internal
{
    public_api::HttpRequestData BuildAudioRequestData(const Config& cfg, const filesystem::FileReader& reader,
        std::string_view target, std::string_view default_model = {}, bool include_model = true);
    std::string AudioMimeType(const std::filesystem::path& path);
    std::string AudioFilename(const std::filesystem::path& path);
    void AppendAudioField(std::string& body, std::string_view boundary,
        std::string_view name, std::string_view value);
}

#endif
