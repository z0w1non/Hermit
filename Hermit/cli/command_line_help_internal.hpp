#ifndef HERMIT_CLI_COMMAND_LINE_HELP_INTERNAL_HPP
#define HERMIT_CLI_COMMAND_LINE_HELP_INTERNAL_HPP

namespace boost::program_options
{
    class options_description;
}

namespace hermit
{
    namespace command_line
    {
        namespace detail
        {
            void PrintCommandLineHelp(const boost::program_options::options_description&);
        }
    }
}

#endif
