#ifndef HERMIT_LLM_VIDEO_TYPES_HPP
#define HERMIT_LLM_VIDEO_TYPES_HPP

#include <string>

#include "nlohmann/json.hpp"

namespace hermit::llm
{
    struct VllmOmniVideoDepthResult
    {
        std::string video_data;
        std::string depth_data;
        nlohmann::json metadata;
    };

    struct VllmOmniVideoBodiesResult
    {
        std::string vertices_data;
        nlohmann::json metadata;
    };
}

#endif
