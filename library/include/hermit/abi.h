#ifndef HERMIT_ABI_H
#define HERMIT_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* All buffers are UTF-8 unless the operation returns binary data. */
typedef struct hermit_result_v1 {
    char* data;
    size_t size;
    int32_t status;
    int32_t http_status;
} hermit_result_v1;

enum hermit_status_v1 {
    HERMIT_OK = 0,
    HERMIT_INVALID_REQUEST = 1,
    HERMIT_BACKEND_ERROR = 2,
    HERMIT_INTERNAL_ERROR = 3,
    HERMIT_CANCELLED = 4
};

/* Return zero to stop streaming. The chunk is valid only during the callback. */
typedef int (*hermit_chunk_v1)(void* user, const char* data, size_t size);

typedef struct hermit_api_v1 {
    uint32_t version;
    size_t size;
    hermit_result_v1 (*execute)(const char* json, size_t size, hermit_chunk_v1 chunk, void* user);
    void (*release)(hermit_result_v1* result);
} hermit_api_v1;

typedef const hermit_api_v1* hermit_get_api_v1(void);

#ifdef __cplusplus
}
#endif
#endif
