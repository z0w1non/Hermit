#ifndef HERMIT_CLI_COMMAND_LINE_COMFYUI_OPTIONS_INTERNAL_HPP
#define HERMIT_CLI_COMMAND_LINE_COMFYUI_OPTIONS_INTERNAL_HPP

#include <string_view>

namespace boost::program_options
{
    class options_description;
}

namespace hermit
{
    struct Config;

    namespace command_line
    {
        namespace detail
        {
            void AddComfyUiOptions(Config&, std::string_view command, std::string_view action,
                std::string_view backend, bool all_options, const boost::program_options::options_description& http_headers,
                boost::program_options::options_description& target);
        }
    }
}

#endif
