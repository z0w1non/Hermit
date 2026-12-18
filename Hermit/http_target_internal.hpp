#ifndef HERMIT_HTTP_TARGET_INTERNAL_HPP
#define HERMIT_HTTP_TARGET_INTERNAL_HPP

#include <string_view>

namespace hermit::internal
{
    bool IsSafeLocalHttpTarget(std::string_view target);
}

#endif
