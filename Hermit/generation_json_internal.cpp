#include "generation_json_internal.hpp"

#include <stdexcept>

#include <nlohmann/json.hpp>

#include "errors.hpp"
#include "json_object_keys_internal.hpp"

namespace hermit::llm::internal
{
    nlohmann::json ParseStreamJson(const std::string& text)
    {
        try { return hermit::internal::ParseJsonWithUniqueKeys(text); }
        catch (const std::invalid_argument&)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Stream event requires unique JSON keys and at most 128 nesting levels" });
        }
    }

    nlohmann::json ParseGenerationJson(const std::string& text)
    {
        try { return hermit::internal::ParseJsonWithUniqueKeys(text); }
        catch (const std::invalid_argument&)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "--request-json requires unique JSON keys and at most 128 nesting levels" });
        }
    }

    nlohmann::json ParseResponseJson(const std::string& text)
    {
        try { return hermit::internal::ParseJsonWithUniqueKeys(text); }
        catch (const nlohmann::json::exception&)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Response requires valid JSON with unique keys and at most 128 nesting levels" });
        }
        catch (const std::invalid_argument&)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Response requires unique JSON keys and at most 128 nesting levels" });
        }
    }
}
