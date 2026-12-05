#ifndef HERMIT_PLATFORM_HTTP_ADAPTER_HPP
#define HERMIT_PLATFORM_HTTP_ADAPTER_HPP

#include "public_types.hpp"

namespace hermit::public_api
{
    HttpExecutor MakePlatformHttpsExecutor();
    HttpStreamExecutor MakePlatformHttpsStreamExecutor();
}

#endif
