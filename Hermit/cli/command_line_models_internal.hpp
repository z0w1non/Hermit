#ifndef HERMIT_COMMAND_LINE_MODELS_INTERNAL_HPP
#define HERMIT_COMMAND_LINE_MODELS_INTERNAL_HPP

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
        ParseResult ConfigureModelsCommand(std::string_view action, Config& cfg,
            const boost::program_options::variables_map& vm);
        ParseResult ConfigureKcAdminStateCommand(std::string_view action, Config& cfg,
            const boost::program_options::variables_map& vm);
        ParseResult ConfigureKcServerFeatureCommand(std::string_view command, std::string_view action, Config& cfg,
            const boost::program_options::variables_map& vm);
    }
}

#endif
