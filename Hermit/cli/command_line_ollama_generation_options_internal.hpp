#ifndef HERMIT_CLI_COMMAND_LINE_OLLAMA_GENERATION_OPTIONS_INTERNAL_HPP
#define HERMIT_CLI_COMMAND_LINE_OLLAMA_GENERATION_OPTIONS_INTERNAL_HPP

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
            void AddOllamaGenerationOptions(Config&, boost::program_options::options_description&);
        }
    }
}

#endif