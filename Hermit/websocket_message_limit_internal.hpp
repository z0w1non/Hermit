#ifndef HERMIT_WEBSOCKET_MESSAGE_LIMIT_INTERNAL_HPP
#define HERMIT_WEBSOCKET_MESSAGE_LIMIT_INTERNAL_HPP

#include <cstddef>
#include <stdexcept>

namespace hermit::public_api::internal
{
    inline void CheckWebsocketMessageSize(std::size_t accumulated, std::size_t incoming, std::size_t limit)
    {
        if (accumulated > limit || incoming > limit - accumulated)
            throw std::runtime_error{ "WebSocket message exceeds the configured size limit" };
    }
}

#endif
