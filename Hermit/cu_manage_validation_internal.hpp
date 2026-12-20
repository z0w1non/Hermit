#ifndef HERMIT_CU_MANAGE_VALIDATION_INTERNAL_HPP
#define HERMIT_CU_MANAGE_VALIDATION_INTERNAL_HPP

#include <string>
#include <string_view>

namespace hermit
{
    namespace cu
    {
        namespace detail
        {
            [[nodiscard]] bool IsSafeUserdataPath(std::string_view, bool allow_empty = false);
            bool IsSafeComfyUserId(std::string_view);
            bool IsCanonicalComfyUuid(std::string_view);
            bool IsSafeComfyExportName(std::string_view);
            std::string NormalizeAssetHash(std::string);
            bool IsSafeApiPath(std::string_view);
        }
    }
}

#endif
