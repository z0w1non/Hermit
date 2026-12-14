#include <stdexcept>

#include "config.hpp"
#include "errors.hpp"
#include "llm_server_internal.hpp"
#include "public_http_api.hpp"

namespace hermit::llm::internal
{
    void ApplyServerApiHeaders(const Config& cfg, public_api::HttpRequestData& request)
    {
        try
        {
            public_api::AddHttpHeaders(cfg.http_headers, request);
        }
        catch (const std::invalid_argument&)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid HTTP request headers" });
        }
    }
}
