#ifndef HERMIT_CLI_COMMAND_LINE_TEXT_GENERATION_INTERNAL_HPP
#define HERMIT_CLI_COMMAND_LINE_TEXT_GENERATION_INTERNAL_HPP

#include <string_view>

#include "command_line.hpp"

namespace boost::program_options
{
    class variables_map;
}

namespace hermit
{
    struct Config;
    namespace command_line::text_generation
    {
        bool IsOpenAiCompatibleTextBackend(std::string_view backend_name);
        bool IsIsoCalendarDate(std::string_view value);
        ParseResult ApplyNativeGenerationOptions(
            Config& cfg, const boost::program_options::variables_map& vm, std::string_view backend_name);
        ParseResult ConfigureOpenAiCompatibleTextCreate(
            std::string_view command, std::string_view backend_name, Config& cfg,
            const boost::program_options::variables_map& vm);
        ParseResult ApplyResponsesGenerationOptions(
            std::string_view backend_name, Config& cfg,
            const boost::program_options::variables_map& vm);
        ParseResult ApplyAnthropicMessagesOptions(
            Config& cfg, const boost::program_options::variables_map& vm);
    }
}

#endif
