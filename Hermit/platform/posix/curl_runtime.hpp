#ifndef HERMIT_PLATFORM_POSIX_CURL_RUNTIME_HPP
#define HERMIT_PLATFORM_POSIX_CURL_RUNTIME_HPP

#include <stdexcept>
#include <string>

#include <curl/curl.h>

namespace hermit::public_api::posix
{
    inline void EnsureCurlInitialized()
    {
        struct CurlGlobalInitializer
        {
            CurlGlobalInitializer()
            {
                const CURLcode result{ curl_global_init(CURL_GLOBAL_DEFAULT) };
                if (result != CURLE_OK)
                    throw std::runtime_error{ std::string{ "curl_global_init failed: " } + curl_easy_strerror(result) };
            }

            ~CurlGlobalInitializer()
            {
                curl_global_cleanup();
            }
        };
        static const CurlGlobalInitializer initializer{};
        (void)initializer;
    }
}

#endif
