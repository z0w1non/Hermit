#ifndef HERMIT_SB_RUNTIME_API_HPP
#define HERMIT_SB_RUNTIME_API_HPP

#include <string>
#include <string_view>

#include "public_types.hpp"
#include "tcp.hpp"

namespace hermit
{
    struct Config;

    namespace sb
    {
        std::string SendRequest(const Config&, std::string_view);
        std::string SendRequest(const Config&, std::string_view, const Tcp::RequestExecutor&);
        std::string SendRequest(const Config&, std::string_view, const public_api::HttpExecutor&);
        std::string GetAudio(const Config&, std::string_view);
        std::string GetAudio(const Config&, std::string_view, const Tcp::RequestExecutor&);
        std::string GetAudio(const Config&, std::string_view, const public_api::HttpExecutor&);
    }
}

#endif