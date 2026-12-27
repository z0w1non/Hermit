#ifndef HERMIT_CLI_REQUEST_JSON_INPUT_INTERNAL_HPP
#define HERMIT_CLI_REQUEST_JSON_INPUT_INTERNAL_HPP

#include <iosfwd>
#include <string>

namespace hermit
{
    struct Config;
    namespace command_line::detail
    {
        bool PrepareRequestJson(Config& cfg, std::istream& input);
        bool ValidateDedicatedJsonOptions(const Config& cfg);
        const char* RequestJsonSource(const Config& cfg);
        std::string InspectRequestJson(const Config& cfg);
        std::string InspectGenerationSources(const Config& cfg);
    }
}

#endif
