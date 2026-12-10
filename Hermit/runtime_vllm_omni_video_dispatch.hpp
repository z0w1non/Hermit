#ifndef HERMIT_RUNTIME_VLLM_OMNI_VIDEO_DISPATCH_HPP
#define HERMIT_RUNTIME_VLLM_OMNI_VIDEO_DISPATCH_HPP

#include "public_types.hpp"

namespace hermit
{
    struct Config;
    namespace runtime_internal
    {
        bool DispatchVllmOmniVideoCommand(const Config& cfg, const public_api::HttpExecutor& executor);
    }
}

#endif // HERMIT_RUNTIME_VLLM_OMNI_VIDEO_DISPATCH_HPP
