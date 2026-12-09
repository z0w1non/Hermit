#ifndef HERMIT_SD_API_REQUEST_INTERNAL_HPP
#define HERMIT_SD_API_REQUEST_INTERNAL_HPP

#include <map>
#include <string>
#include <string_view>

#include "filesystem.hpp"
#include "public_types.hpp"

namespace hermit
{
    struct Config;

    namespace sd::internal
    {
        std::map<std::string, std::string> ParseApiHeaders(std::string_view configured_headers);
        public_api::HttpRequestData BuildApiRequestData(const Config&, const filesystem::FileReader&);
        std::string NormalizeGradioPathPrefix(std::string_view configured_path_prefix);
    }
}

#endif
