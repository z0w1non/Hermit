#ifndef HERMIT_SD_GRADIO_API_INTERNAL_HPP
#define HERMIT_SD_GRADIO_API_INTERNAL_HPP

#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "filesystem.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    struct Config;
    namespace sd::internal
    {
        std::string MakeGradioSessionHash(std::string_view configured_session_hash);
        std::string EncodeGradioFilePath(std::string_view path);
        bool IsValidGradioUploadedPath(const nlohmann::json& value);
        public_api::HttpRequestData BuildGradioApiRequest(const Config&, std::string_view method,
            std::string target, std::string body, std::string content_type);
        void CallModernGradioApi(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::WebsocketMessageHandler&,
            const filesystem::FileReader&, const public_api::BinaryStorage&,
            nlohmann::json inputs, std::string path_prefix);
    }
}

#endif
