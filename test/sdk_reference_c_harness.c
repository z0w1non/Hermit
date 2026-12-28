#include <hermit/abi.h>
#include <string.h>

/* Compile the distributed reference example unchanged into this harness. */
#include "example_c_0.c"

static int calls;
static int releases;
static int next_status;
static int valid_request;
static char payload[] = "fixture";

static hermit_result_v1 execute_fixture(const char* json, size_t size, hermit_chunk_v1 chunk, void* user)
{
    const char expected[] = "{\"backend\":\"ollama\",\"operation\":\"models\"}";
    ++calls;
    valid_request = size == sizeof(expected) - 1 && memcmp(json, expected, size) == 0 && !chunk && !user;
    {
        hermit_result_v1 result = { next_status == HERMIT_OK ? payload : NULL,
            next_status == HERMIT_OK ? sizeof(payload) - 1 : 0, next_status, 0 };
        return result;
    }
}

static void release_fixture(hermit_result_v1* result)
{
    ++releases;
    result->data = NULL;
}

static hermit_api_v1 api = { 1, sizeof(hermit_api_v1), execute_fixture, release_fixture };
static const hermit_api_v1* get_fixture(void) { return &api; }

int main(void)
{
    if (list_models(NULL) != 1 || calls || releases) return 1;
    api.version = 2;
    if (list_models(get_fixture) != 1 || calls || releases) return 2;
    api.version = 1;
    api.size = 0;
    if (list_models(get_fixture) != 1 || calls || releases) return 3;
    api.size = sizeof(api);
    api.execute = NULL;
    if (list_models(get_fixture) != 1 || calls || releases) return 4;
    api.execute = execute_fixture;
    api.release = NULL;
    if (list_models(get_fixture) != 1 || calls || releases) return 4;
    api.release = release_fixture;
    next_status = HERMIT_OK;
    if (list_models(get_fixture) != 0 || calls != 1 || releases != 1 || !valid_request) return 5;
    next_status = HERMIT_BACKEND_ERROR;
    api.execute = execute_fixture;
    if (list_models(get_fixture) != 1 || calls != 2 || releases != 2 || !valid_request) return 6;
    return 0;
}
