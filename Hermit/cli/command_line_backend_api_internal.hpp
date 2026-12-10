#ifndef HERMIT_COMMAND_LINE_BACKEND_API_INTERNAL_HPP
#define HERMIT_COMMAND_LINE_BACKEND_API_INTERNAL_HPP

#include <string>

#include "command_line.hpp"

namespace hermit
{
    struct Config;

    namespace command_line::internal
    {
        ParseResult ConfigureBackendApiCommand(const std::string& action, Config& cfg,
            const std::string& backend_name, bool backend_option_present,
            bool backend_host_defaulted, bool backend_port_defaulted);
    }
}

#endif