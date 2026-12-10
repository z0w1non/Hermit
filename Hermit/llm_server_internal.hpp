#ifndef HERMIT_LLM_SERVER_INTERNAL_HPP
#define HERMIT_LLM_SERVER_INTERNAL_HPP

namespace hermit
{
    struct Config;
    namespace public_api
    {
        struct HttpRequestData;
    }
    namespace llm::internal
    {
        void ApplyServerApiHeaders(const Config& cfg, public_api::HttpRequestData& request);
    }
}

#endif
