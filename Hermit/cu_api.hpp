#ifndef HERMIT_CU_API_HPP
#define HERMIT_CU_API_HPP

#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "filesystem.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace cu
    {
        std::string GenerateBoundary();
        std::string MakeImageContentType(std::string_view);
        void AddComfyApiHeaders(const Config&, public_api::HttpRequestData&);
        std::string UploadFile(const Config&, std::string_view, std::string_view, const nlohmann::json&,
            const public_api::HttpExecutor&, const filesystem::FileReader&);
        std::string ManageApi(const Config&, const public_api::HttpExecutor&);
        std::string ManageApi(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
    }
}

#endif
