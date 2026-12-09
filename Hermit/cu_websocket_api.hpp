#ifndef HERMIT_CU_WEBSOCKET_API_HPP
#define HERMIT_CU_WEBSOCKET_API_HPP

#include <functional>
#include <string>
#include <string_view>

#include "filesystem.hpp"
#include "public_types.hpp"

namespace hermit
{
    struct Config;
    struct CuParameters;

    namespace cu
    {
        using WebsocketEventHandler = std::function<bool(std::string_view, bool)>;
        using WebsocketExecutor = std::function<void(std::string_view, std::string_view, std::string_view,
            const WebsocketEventHandler&)>;
        using WebsocketEventWriter = std::function<void(std::string_view)>;

        std::string MakeWebsocketTarget(const CuParameters&);
        void ReceiveEvents(const Config&, const WebsocketExecutor&, const WebsocketEventWriter&);
        void ReceiveEvents(const Config&, const public_api::WebsocketSessionExecutor&, const WebsocketEventWriter&);
        void ReceiveEvents(const Config&);
        void PerformApiWebsocket(const Config&, const public_api::WebsocketExecutor&, const filesystem::FileReader&,
            const public_api::WebsocketMessageHandler&);
        void AddComfyApiHeaders(const Config&, public_api::HttpRequestData&);
    }
}

#endif
