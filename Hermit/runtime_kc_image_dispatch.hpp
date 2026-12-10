#ifndef HERMIT_RUNTIME_KC_IMAGE_DISPATCH_HPP
#define HERMIT_RUNTIME_KC_IMAGE_DISPATCH_HPP

#include "public_types.hpp"

namespace hermit
{
    struct Config;
    namespace runtime_internal
    {
        bool DispatchKcImageCommand(const Config& cfg, const public_api::HttpExecutor& executor);
    }
}

#endif // HERMIT_RUNTIME_KC_IMAGE_DISPATCH_HPP
