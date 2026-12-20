#include <stddef.h>
#include <stdint.h>
#include <hermit/abi.h>

_Static_assert(HERMIT_OK == 0 && HERMIT_INVALID_REQUEST == 1 && HERMIT_BACKEND_ERROR == 2
    && HERMIT_INTERNAL_ERROR == 3 && HERMIT_CANCELLED == 4, "v1 status values");
_Static_assert(offsetof(hermit_result_v1, data) == 0, "v1 result data");
_Static_assert(offsetof(hermit_api_v1, version) == 0, "v1 API version");

#if UINTPTR_MAX == UINT64_MAX
_Static_assert(sizeof(hermit_result_v1) == 24, "v1 result size");
_Static_assert(offsetof(hermit_result_v1, size) == 8, "v1 result size offset");
_Static_assert(offsetof(hermit_result_v1, status) == 16, "v1 result status offset");
_Static_assert(offsetof(hermit_result_v1, http_status) == 20, "v1 HTTP status offset");
_Static_assert(sizeof(hermit_api_v1) == 32, "v1 API size");
_Static_assert(offsetof(hermit_api_v1, size) == 8, "v1 API size offset");
_Static_assert(offsetof(hermit_api_v1, execute) == 16, "v1 execute offset");
_Static_assert(offsetof(hermit_api_v1, release) == 24, "v1 release offset");
#endif
