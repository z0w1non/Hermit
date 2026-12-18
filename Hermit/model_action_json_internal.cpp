#include "model_action_json_internal.hpp"

#include <stdexcept>

#include <nlohmann/json.hpp>

#include "errors.hpp"
#include "json_object_keys_internal.hpp"

namespace hermit::llm::internal
{
    nlohmann::json ParseModelActionJson(const std::string& text)
    {
        try { return hermit::internal::ParseJsonWithUniqueKeys(text); }
        catch (const std::invalid_argument&)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "--model-action-json requires unique JSON keys and at most 128 nesting levels" });
        }
    }
}
