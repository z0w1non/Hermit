#include <string_view>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options/variables_map.hpp>
#include <nlohmann/json.hpp>

#include "cli/command_line_api_options_internal.hpp"
#include "config.hpp"
#include "json_object_keys_internal.hpp"

namespace hermit
{
    namespace command_line::internal
    {
        ParseResult ApplyModelOption(Config& cfg, const boost::program_options::variables_map& vm,
            const std::string_view command_name)
        {
            const auto option{ vm.find("model") };
            if (option == vm.end() || option->second.defaulted()) return ParseResult::kSuccess;

            nlohmann::ordered_json body;
            try { body = hermit::internal::ParseOrderedJsonWithUniqueKeys(cfg.llm.api_options); }
            catch (const nlohmann::json::exception&)
            {
                boost::nowide::cerr << command_name << " create の --request-json は JSON object で指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (!body.is_object())
            {
                boost::nowide::cerr << command_name << " create の --request-json は JSON object で指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            body["model"] = cfg.llm.model;
            cfg.llm.api_options = body.dump();
            return ParseResult::kSuccess;
        }
    }
}
