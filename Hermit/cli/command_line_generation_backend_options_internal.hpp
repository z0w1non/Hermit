#ifndef HERMIT_CLI_COMMAND_LINE_GENERATION_BACKEND_OPTIONS_INTERNAL_HPP
#define HERMIT_CLI_COMMAND_LINE_GENERATION_BACKEND_OPTIONS_INTERNAL_HPP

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
            void AddGenerationBackendOptions(Config&, std::string_view command, std::string_view action,
                std::string_view backend, bool all_options, boost::program_options::options_description&);
        }
    }
}

#endif
