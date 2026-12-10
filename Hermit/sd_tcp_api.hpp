#ifndef HERMIT_SD_TCP_API_HPP
#define HERMIT_SD_TCP_API_HPP

#include <string>
#include <string_view>

#include "tcp.hpp"
#include "filesystem.hpp"

namespace hermit
{
    struct Config;

    namespace sd
    {
        std::string SendRequest(const Config&, std::string_view, std::string_view);
        std::string SendRequest(const Config&, std::string_view, std::string_view, const Tcp::RequestExecutor&);
        std::string SendRequest(const Config&, std::string_view, std::string_view, const Tcp::RequestExecutor&, const filesystem::FileReader&);
    }
}

#endif
