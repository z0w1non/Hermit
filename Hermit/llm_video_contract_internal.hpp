#ifndef HERMIT_LLM_VIDEO_CONTRACT_INTERNAL_HPP
#define HERMIT_LLM_VIDEO_CONTRACT_INTERNAL_HPP

#include "nlohmann/json.hpp"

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
    }
}

#endif