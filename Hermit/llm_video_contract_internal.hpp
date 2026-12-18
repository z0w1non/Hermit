#ifndef HERMIT_LLM_VIDEO_CONTRACT_INTERNAL_HPP
#define HERMIT_LLM_VIDEO_CONTRACT_INTERNAL_HPP

#include "nlohmann/json.hpp"
#include <string>
#include <string_view>

namespace hermit
{
    struct Config;
    namespace llm::internal
    {
        nlohmann::json BuildVideoSegmentationOptions(const Config& cfg);
        void ValidateVideoSegmentationResponse(const nlohmann::json& result, bool mask_video_requested);
        nlohmann::json BuildVideoDepthOptions(const Config& cfg);
        void ValidateVideoDepthResponse(const nlohmann::json& result, bool depth_requested,
            const nlohmann::json& request_fields);
        std::string DecodeVideoMedia(const nlohmann::json& value, std::string_view operation,
            std::string_view label, bool npz_archive);
    }
}

#endif
