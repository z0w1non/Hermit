#ifndef HERMIT_CU_MANAGE_ASSET_API_INTERNAL_HPP
#define HERMIT_CU_MANAGE_ASSET_API_INTERNAL_HPP

#include <string>

#include "filesystem.hpp"
#include "nlohmann/json.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    struct Config;

    namespace cu
    {
        namespace detail
        {
            bool ConfigureManageAssetApiAction(const Config&, nlohmann::json&, public_api::HttpMethod&,
                std::string&, std::string&, std::string&, const filesystem::FileReader&);
        }
    }
}

#endif