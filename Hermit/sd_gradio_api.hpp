#ifndef HERMIT_SD_GRADIO_API_HPP
#define HERMIT_SD_GRADIO_API_HPP

#include "filesystem.hpp"
#include "public_types.hpp"

namespace hermit
{
    struct Config;

    namespace sd
    {
        void CallGradioApi(const Config&, const public_api::HttpExecutor&,
            const public_api::WebsocketSessionExecutor&, const public_api::HttpStreamExecutor&,
            const public_api::WebsocketMessageHandler&, const filesystem::FileReader&,
            const public_api::BinaryStorage&);
    }
}

#endif
