#ifndef HERMIT_SD_RUNTIME_API_HPP
#define HERMIT_SD_RUNTIME_API_HPP

#include <string>
#include <string_view>

#include "filesystem.hpp"
#include "public_types.hpp"

namespace hermit
{
    struct Config;

    namespace sd
    {
        std::string SendRequest(const Config&, std::string_view, std::string_view,
            const public_api::HttpExecutor&);
        std::string SendRequest(const Config&, std::string_view, std::string_view,
            const public_api::HttpExecutor&, const filesystem::FileReader&);
        std::string ManageApi(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData MakeApiRequest(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData MakeApiRequest(const Config&, const public_api::HttpExecutor&,
            const filesystem::FileReader&);
        public_api::HttpStreamResponseData StreamApiRequest(const Config&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        public_api::HttpStreamResponseData StreamApiRequest(const Config&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&, const filesystem::FileReader&);
        void PerformApiWebsocket(const Config&, const public_api::WebsocketExecutor&,
            const filesystem::FileReader&, const public_api::WebsocketMessageHandler&);
    }
}

#endif
