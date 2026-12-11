#ifndef HERMIT_CLI_COMMAND_LINE_GENERATION_INTERNAL_HPP
#define HERMIT_CLI_COMMAND_LINE_GENERATION_INTERNAL_HPP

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
        ParseResult ConfigureGenerationCommand(Config& cfg,
            const boost::program_options::variables_map& vm, bool has_generation_options);
    }
}

#endif