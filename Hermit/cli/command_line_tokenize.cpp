#include <string>
#include <string_view>
#include <vector>

#include <boost/tokenizer.hpp>

#include "command_line.hpp"

namespace hermit::command_line
{
    std::vector<std::string> SplitCommandLineArgs(std::string_view args)
    {
        using Separator = boost::escaped_list_separator<char>;
        using Tokenizer = boost::tokenizer<Separator, std::string_view::const_iterator, std::string>;

        const Separator separator{ '\0', ' ', '"' };
        const Tokenizer tokenizer{ args, separator };

        std::vector<std::string> result;
        for (const std::string& token : tokenizer)
        {
            if (!token.empty()) result.push_back(token);
        }
        return result;
    }
}