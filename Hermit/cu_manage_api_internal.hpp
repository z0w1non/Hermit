#ifndef HERMIT_CU_MANAGE_API_INTERNAL_HPP
#define HERMIT_CU_MANAGE_API_INTERNAL_HPP

#include <string>

namespace hermit
{
    struct Config;

    namespace public_api
    {
        struct HttpResponseData;
    }

    namespace cu
    {
        namespace detail
        {
            std::string ValidateManageApiResponse(const Config&, const public_api::HttpResponseData&);
        }
    }
}

#endif