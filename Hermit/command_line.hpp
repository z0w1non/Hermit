#ifndef HERMIT_COMMAND_LINE_HPP
#define HERMIT_COMMAND_LINE_HPP

#include <istream>
#include <string>
#include <string_view>
#include <vector>

namespace boost::program_options
{
    class options_description;
    class variables_map;
}

namespace hermit
{
    struct Config;
    struct Context;
    namespace command_line
    {
        void ParseUserDefinedVariables(const std::vector<std::string>& predefined_macros, Context& ctx);
        std::vector<std::string> SplitCommandLineArgs(std::string_view args);
        enum class ParseResult
        {
            kSuccess,
            kHelp,
            kProgramOptionsError
        };
        boost::program_options::options_description MakeOptionsDescription(
            Config& cfg,
            std::string_view command = {},
            std::string_view action = {},
            std::string_view backend = {});
        void ParseCommandLine(const boost::program_options::options_description&, int, char**, boost::program_options::variables_map&);
        void ParseConfigStream(const boost::program_options::options_description&, std::istream&, boost::program_options::variables_map&);
        ParseResult Parse(int argc, char** argv, Config& cfg);
        void AfterParse(Config& cfg);
    }
}

#endif
