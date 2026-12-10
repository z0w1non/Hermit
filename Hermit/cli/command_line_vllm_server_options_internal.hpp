#ifndef HERMIT_CLI_COMMAND_LINE_VLLM_SERVER_OPTIONS_INTERNAL_HPP
#define HERMIT_CLI_COMMAND_LINE_VLLM_SERVER_OPTIONS_INTERNAL_HPP

#include <string_view>

namespace boost
{
    namespace program_options
    {
        class options_description;
    }
}

namespace hermit
{
    struct Config;

    namespace command_line
    {
        namespace detail
        {
            void AddVllmServerOptions(Config&, std::string_view, std::string_view, bool,
                boost::program_options::options_description&);
        }
    }
}

#endif