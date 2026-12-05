#ifndef HERMIT_COMMAND_LINE_STABLE_DIFFUSION_API_INTERNAL_HPP
#define HERMIT_COMMAND_LINE_STABLE_DIFFUSION_API_INTERNAL_HPP

#include <string_view>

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
        ParseResult ConfigureStableDiffusionApiCommand(std::string_view action, Config& cfg,
            const boost::program_options::variables_map& vm);
    }
}

#endif
