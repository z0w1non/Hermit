#ifndef HERMIT_COMMAND_LINE_COMFYUI_INTERNAL_HPP
#define HERMIT_COMMAND_LINE_COMFYUI_INTERNAL_HPP

#include <string>

#include "command_line.hpp"

namespace hermit
{
    struct Config;

    namespace command_line::internal
    {
        ParseResult ConfigureComfyuiCommand(const std::string& action, Config& cfg);
    }
}

#endif