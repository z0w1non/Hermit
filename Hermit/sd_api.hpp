#ifndef HERMIT_SD_API_HPP
#define HERMIT_SD_API_HPP

#include <string>
#include <string_view>

#include "filesystem.hpp"
#include "public_types.hpp"
#include "nlohmann/json.hpp"

namespace hermit
{
    struct Config;
    struct StableDiffusionParameters;

    namespace sd
    {
        std::string MakePngParameters(const StableDiffusionParameters&, std::string_view, std::string_view);
        nlohmann::json MakeTxt2ImgRequest(const Config&, std::string_view, std::string_view);
        nlohmann::json MakeImg2ImgRequest(const Config&, std::string_view, std::string_view);
        nlohmann::json MakeAdetailerRequest(const Config&);
        nlohmann::json MakeAbgRemoverRequest();
        nlohmann::json MakeRequest(const Config&, std::string_view, std::string_view);
        nlohmann::json MakeRequest(const Config&, std::string_view, std::string_view, const filesystem::FileReader&);
        std::string SendRequest(const Config&, std::string_view, std::string_view, const public_api::HttpExecutor&);
        std::string SendRequest(const Config&, std::string_view, std::string_view, const public_api::HttpExecutor&, const filesystem::FileReader&);
        std::string ManageApi(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData MakeApiRequest(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData MakeApiRequest(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        public_api::HttpStreamResponseData StreamApiRequest(const Config&, const public_api::HttpStreamExecutor&,
            const public_api::HttpStreamHandler&);
        void PerformApiWebsocket(const Config&, const public_api::WebsocketExecutor&, const filesystem::FileReader&,
            const public_api::WebsocketMessageHandler&);
    }
}

#endif
