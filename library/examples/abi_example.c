#include <hermit/abi.h>
#include <stdio.h>
#include <string.h>

/* Pass the getter imported from the loaded module. */
int list_models(hermit_get_api_v1* getter)
{
    const char request[] = "{\"backend\":\"ollama\",\"operation\":\"models\"}";
    const hermit_api_v1* api = getter ? getter() : NULL;
    if (!api || api->version != 1 || api->size < sizeof(*api)
        || !api->execute || !api->release) return 1;
    hermit_result_v1 result = api->execute(request, strlen(request), NULL, NULL);
    int status = result.status;
    if (result.data) fwrite(result.data, 1, result.size, stdout);
    api->release(&result);
    return status == HERMIT_OK ? 0 : 1;
}
