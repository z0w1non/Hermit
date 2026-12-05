#include <string>

#include <nlohmann/json.hpp>

#include "public_websocket_adapter.hpp"
#include "string_utils.hpp"

namespace hermit::public_api
{
    std::string FormatWebsocketMessageForOutput(const WebsocketMessage& message)
    {
        if (!message.binary) return message.data;

        using Json = nlohmann::json;
        Json event = Json::object({
            { "type", "binary" },
            { "data", string_utils::Base64Encode(message.data) }
        });
        return event.dump();
    }
}