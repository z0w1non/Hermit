#ifndef HERMIT_CU_UPLOAD_API_HPP
#define HERMIT_CU_UPLOAD_API_HPP

#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "cu_api.hpp"
#include "filesystem.hpp"
#include "tcp.hpp"

namespace hermit
{
    namespace cu
    {
        std::string MakeImageBody(std::string_view, std::string_view, std::string_view, bool);
        std::string MakeImageBody(std::string_view, std::string_view, std::string_view, const nlohmann::json&);
        std::string UploadImage(const Config&, std::string_view, bool overwrite = true);
        std::string UploadImage(const Config&, std::string_view, bool, const Tcp::RequestExecutor&);
        std::string UploadImage(const Config&, std::string_view, bool, const public_api::HttpExecutor&);
        void UploadImages(const Config&, Context&);
        bool ApiReturnsBinary(const CuParameters&);
    }
}

#endif
