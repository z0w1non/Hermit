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
        catch (const nlohmann::json::exception&)
        {
            ThrowBackendResponse("Stream event requires valid JSON with unique keys and at most 128 nesting levels");
        }
        catch (const std::invalid_argument&)
        {
            ThrowBackendResponse("Stream event requires unique JSON keys and at most 128 nesting levels");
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
            ThrowBackendResponse("Response requires valid JSON with unique keys and at most 128 nesting levels");
        }
        catch (const std::invalid_argument&)
        {
            ThrowBackendResponse("Response requires unique JSON keys and at most 128 nesting levels");
        }
    }

    nlohmann::ordered_json ParseOrderedGenerationJson(const std::string& text)
    {
        try { return hermit::internal::ParseOrderedJsonWithUniqueKeys(text); }
        catch (const std::invalid_argument&)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "--request-json requires unique JSON keys and at most 128 nesting levels" });
        }
    }
}
