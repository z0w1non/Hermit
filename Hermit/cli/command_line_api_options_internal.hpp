#ifndef HERMIT_COMMAND_LINE_API_OPTIONS_INTERNAL_HPP
#define HERMIT_COMMAND_LINE_API_OPTIONS_INTERNAL_HPP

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
        ParseResult ApplyModelOption(Config& cfg, const boost::program_options::variables_map& vm,
            std::string_view command_name);
        ParseResult ConfigureImageCommand(Config& cfg, const boost::program_options::variables_map& vm,
            std::string_view action);
        ParseResult ConfigureVideoCommand(Config& cfg, const boost::program_options::variables_map& vm,
            std::string_view action);
    }
}

#endif
