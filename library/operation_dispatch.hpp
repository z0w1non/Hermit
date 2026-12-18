#ifndef HERMIT_LIBRARY_OPERATION_DISPATCH_HPP
#define HERMIT_LIBRARY_OPERATION_DISPATCH_HPP

#include <optional>
#include <string>
#include <string_view>

#include "public_types.hpp"
#include "filesystem.hpp"

namespace hermit
{
    struct Config;
    namespace library_internal
    {
        std::optional<std::string> ExecuteTextOperation(std::string_view operation, const Config& cfg,
            const public_api::HttpExecutor& executor, const public_api::HttpStreamExecutor& stream,
            const public_api::HttpStreamHandler& handler);
        std::optional<public_api::HttpResponseData> ExecuteMediaOperation(std::string_view operation,
            const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream, const filesystem::FileReader& reader,
            const public_api::HttpStreamHandler& handler);
    }
}

#endif
