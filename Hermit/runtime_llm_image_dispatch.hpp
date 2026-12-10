#ifndef HERMIT_RUNTIME_LLM_IMAGE_DISPATCH_HPP
#define HERMIT_RUNTIME_LLM_IMAGE_DISPATCH_HPP

#include "public_types.hpp"

namespace hermit
{
    struct Config;

    namespace runtime_internal
    {
        bool DispatchLlmImageCommand(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor);
    }
}

#endif