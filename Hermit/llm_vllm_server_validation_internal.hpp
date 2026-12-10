#ifndef HERMIT_LLM_VLLM_SERVER_VALIDATION_INTERNAL_HPP
#define HERMIT_LLM_VLLM_SERVER_VALIDATION_INTERNAL_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "nlohmann/json.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    struct Config;

    namespace llm
    {
        namespace detail
        {
            std::vector<std::int64_t> GetVllmOmniStageIds(const Config&);
            void ValidateVllmOmniAcks(const Config&, const std::string&, const std::vector<std::int64_t>&);
            void ValidateVllmServerActionResponse(const Config&, const public_api::HttpResponseData&,
                const nlohmann::json&, const nlohmann::json&, std::string_view);
        }
    }
}

#endif