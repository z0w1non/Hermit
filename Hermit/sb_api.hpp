#ifndef HERMIT_SB_API_HPP
#define HERMIT_SB_API_HPP

#include "nlohmann/json.hpp"

#include "sb_runtime_api.hpp"

namespace hermit
{
    struct SbParameters;

    namespace sb
    {
        std::string MakeRequestUrl(std::string_view, const SbParameters&, std::string_view);
        std::string MakeTextRequestUrl(std::string_view, std::string_view);
        std::string SendPostRequest(const Config&, std::string_view);
        std::string SendPostRequest(const Config&, std::string_view, const public_api::HttpExecutor&);
        nlohmann::json GetModelsInfo(const Config&);
        nlohmann::json GetModelsInfo(const Config&, const public_api::HttpExecutor&);
        nlohmann::json RefreshModels(const Config&);
        nlohmann::json RefreshModels(const Config&, const public_api::HttpExecutor&);
        nlohmann::json GetStatus(const Config&);
        nlohmann::json GetStatus(const Config&, const public_api::HttpExecutor&);
        nlohmann::json GetPhonemes(const Config&, std::string_view);
        nlohmann::json GetPhonemes(const Config&, std::string_view, const public_api::HttpExecutor&);
    }
}

#endif