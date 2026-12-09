#ifndef HERMIT_CU_ASSET_API_INTERNAL_HPP
#define HERMIT_CU_ASSET_API_INTERNAL_HPP

#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

#include "public_http_api.hpp"

namespace hermit
{
    namespace cu
    {
        namespace detail
        {
            std::string MakeAssetBody(std::string_view, std::string_view, std::string_view, const nlohmann::json&);
            void ValidateAssetListResponse(const public_api::HttpResponseData&);
            void ValidateAssetTagsResponse(const public_api::HttpResponseData&);
            void ValidateAssetTagHistogramResponse(const public_api::HttpResponseData&);
            void ValidateAssetTagMutationResponse(const public_api::HttpResponseData&, bool);
            void ValidateAssetResponse(const public_api::HttpResponseData&);
            void ValidateAssetSeedResponse(const public_api::HttpResponseData&);
            void ValidateAssetSeedStatusResponse(const public_api::HttpResponseData&);
            void ValidateAssetSeedCancelResponse(const public_api::HttpResponseData&);
            void ValidateAssetPruneResponse(const public_api::HttpResponseData&);
            void ValidateAssetExportCreateResponse(const public_api::HttpResponseData&);
            void ValidateAssetExportTaskResponse(const public_api::HttpResponseData&, std::string_view);
            void ValidateAssetExportUrlResponse(const public_api::HttpResponseData&, std::string_view);
            nlohmann::json NormalizeAssetMutationTags(const nlohmann::json&);
            void ValidateAssetCreatedResponse(const public_api::HttpResponseData&, bool validate_created_status = true);
        }
    }
}

#endif