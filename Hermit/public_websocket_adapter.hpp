#ifndef HERMIT_PUBLIC_WEBSOCKET_ADAPTER_HPP
#define HERMIT_PUBLIC_WEBSOCKET_ADAPTER_HPP

#include "public_types.hpp"

namespace hermit::public_api
{
    WebsocketHandshakeExecutor MakeWebsocketHandshakeExecutor();
    WebsocketExecutor MakeWebsocketExecutor();
    WebsocketSessionExecutor MakeWebsocketSessionExecutor();
}

#endif
