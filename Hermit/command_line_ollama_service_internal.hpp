#ifndef HERMIT_COMMAND_LINE_OLLAMA_SERVICE_INTERNAL_HPP
#define HERMIT_COMMAND_LINE_OLLAMA_SERVICE_INTERNAL_HPP

#include <string_view>

#include <boost/program_options/options_description.hpp>

#include "command_line.hpp"

namespace hermit
{
    struct Config;

    namespace command_line::internal
    {
        ParseResult ConfigureOllamaServiceCommand(std::string_view command, std::string_view action,
            Config& cfg, const boost::program_options::variables_map& vm);
    }
}

#endif
