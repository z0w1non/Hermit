#ifndef HERMIT_STREAM_LIMIT_INTERNAL_HPP
#define HERMIT_STREAM_LIMIT_INTERNAL_HPP

#include <stdexcept>

namespace hermit::internal
{
    struct StreamLimitException : std::length_error
    {
        StreamLimitException() : std::length_error{ "Stream event exceeds the 16 MiB limit" } {}
    };
}

#endif
