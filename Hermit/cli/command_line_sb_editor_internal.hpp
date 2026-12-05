#ifndef HERMIT_COMMAND_LINE_SB_EDITOR_INTERNAL_HPP
#define HERMIT_COMMAND_LINE_SB_EDITOR_INTERNAL_HPP

#include <string>

namespace boost::program_options
{
    class variables_map;
}

namespace hermit
{
    struct Config;

    namespace command_line::internal
    {
        bool ConfigureStyleBertVits2EditorVersion(Config& cfg, const boost::program_options::variables_map& vm);
        bool ConfigureStyleBertVits2EditorTextOperation(const std::string& action, Config& cfg,
            const boost::program_options::variables_map& vm);
        bool ConfigureStyleBertVits2EditorSynthesis(const std::string& action, Config& cfg,
            const boost::program_options::variables_map& vm);
        bool ConfigureStyleBertVits2EditorDictionary(const std::string& action, Config& cfg,
            const boost::program_options::variables_map& vm);
    }
}

#endif
