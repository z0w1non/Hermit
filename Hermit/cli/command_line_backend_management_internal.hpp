#ifndef HERMIT_COMMAND_LINE_BACKEND_MANAGEMENT_INTERNAL_HPP
#define HERMIT_COMMAND_LINE_BACKEND_MANAGEMENT_INTERNAL_HPP

#include <optional>
#include <string>

#include "command_line.hpp"

namespace boost::program_options
{
    class variables_map;
}

namespace hermit
{
    struct Config;

    namespace command_line::internal
    {
        std::optional<ParseResult> ConfigureBackendManagementCommand(const std::string& command,
            const std::string& action, Config& cfg, const boost::program_options::variables_map& vm);
    }
}

#endif