#ifndef HERMIT_CU_RUNTIME_API_HPP
#define HERMIT_CU_RUNTIME_API_HPP

#include <string>

#include "public_types.hpp"

namespace hermit
{
    struct Config;
    struct Context;
    struct CuParameters;

    namespace cu
    {
        std::string ManageApi(const Config&, const public_api::HttpExecutor&);
        void UploadImages(const Config&, Context&);
        bool ApiReturnsBinary(const CuParameters&);
    }
}

#endif