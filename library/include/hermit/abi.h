#ifndef HERMIT_ABI_H
#define HERMIT_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Result owned by the library. Release it through the originating API table. */
typedef struct hermit_result_v1 {
    char* data;           /**< Owned buffer, possibly null for an empty result. */
    size_t size;          /**< Buffer length in bytes. */
    int32_t status;       /**< One of hermit_status_v1. */
    int32_t http_status;  /**< HTTP status when available, otherwise zero. */
} hermit_result_v1;

/** Status returned in hermit_result_v1. */
enum hermit_status_v1 {
    HERMIT_OK = 0,
    HERMIT_INVALID_REQUEST = 1,
    HERMIT_BACKEND_ERROR = 2,
    HERMIT_INTERNAL_ERROR = 3,
    HERMIT_CANCELLED = 4
};

/** Synchronous stream callback. Return zero to cancel.
 * @param user Caller-supplied context.
 * @param data Bytes valid only during this callback.
 * @param size Number of bytes in data.
 */
typedef int (*hermit_chunk_v1)(void* user, const char* data, size_t size);

/** Versioned function table owned by the loaded library. */
typedef struct hermit_api_v1 {
    uint32_t version; /**< ABI version, currently 1. */
    size_t size;      /**< Size of this function table in bytes. */
    /** Execute UTF-8 JSON synchronously. The input must remain valid until return.
     * @param json Request bytes, without a required NUL terminator.
     * @param size Request length in bytes, at most 128 MiB.
     * @param chunk Optional streaming callback.
     * @param user Context passed to chunk.
     * @return Result to release using this table.
     */
    hermit_result_v1 (*execute)(const char* json, size_t size, hermit_chunk_v1 chunk, void* user);
    /** Free the result buffer and clear the result. A null pointer is accepted. */
    void (*release)(hermit_result_v1* result);
} hermit_api_v1;

/** Getter imported via the Boost.DLL alias. Keep the library loaded while using the table. */
typedef const hermit_api_v1* hermit_get_api_v1(void);

#ifdef __cplusplus
}
#endif
#endif
