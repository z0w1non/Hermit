#include <hermit/abi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

static int cancel_chunk(void* user, const char* data, size_t size)
{
    int* calls = (int*)user;
    if (data && size) ++*calls;
    return 0;
}

/* Compile this consumer against the selected historical header. */
int main(int argc, char** argv)
{
    hermit_get_api_v1* getter = NULL;
    if (argc != 2 && argc != 3) return 2;
    if (argc == 3 && (strspn(argv[2], "0123456789") != strlen(argv[2])
        || strlen(argv[2]) == 0 || strlen(argv[2]) > 5 || atol(argv[2]) < 1 || atol(argv[2]) > 65535)) return 2;
#ifdef _WIN32
    HMODULE module = LoadLibraryA(argv[1]);
    if (!module) return 1;
    FARPROC alias = GetProcAddress(module, "hermit_get_api_v1");
    if (alias) getter = *(hermit_get_api_v1**)(void*)alias;
#else
    void* module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!module) return 1;
    hermit_get_api_v1** alias = (hermit_get_api_v1**)dlsym(module, "hermit_get_api_v1");
    if (alias) getter = *alias;
#endif
    int result = 1;
    const hermit_api_v1* api = getter ? getter() : NULL;
    if (api && api->version == 1 && api->size >= sizeof(*api) && api->execute && api->release)
    {
        const char invalid[] = "{}";
        hermit_result_v1 response = api->execute(invalid, strlen(invalid), NULL, NULL);
        int status = response.status;
        api->release(&response);
        result = status == HERMIT_INVALID_REQUEST && !response.data && response.size == 0 ? 0 : 1;
        if (result == 0 && argc == 3)
        {
            char request[512];
            int count = snprintf(request, sizeof(request),
                "{\"backend\":\"ollama\",\"operation\":\"request\",\"host\":\"127.0.0.1\",\"port\":\"%s\",\"method\":\"GET\",\"path\":\"/test\"}", argv[2]);
            if (count < 0 || (size_t)count >= sizeof(request)) result = 1;
            else
            {
                response = api->execute(request, (size_t)count, NULL, NULL);
                result = response.status == HERMIT_OK && response.http_status == 200 && response.data
                    && response.size == 7 && memcmp(response.data, "fixture", 7) == 0 ? 0 : 1;
                api->release(&response);
                if (response.data || response.size || response.status || response.http_status) result = 1;
            }
            if (result == 0)
            {
                int calls = 0;
                count = snprintf(request, sizeof(request),
                    "{\"backend\":\"ollama\",\"operation\":\"stream\",\"host\":\"127.0.0.1\",\"port\":\"%s\",\"method\":\"GET\",\"path\":\"/stream\"}", argv[2]);
                if (count < 0 || (size_t)count >= sizeof(request)) result = 1;
                else
                {
                    response = api->execute(request, (size_t)count, cancel_chunk, &calls);
                    result = response.status == HERMIT_CANCELLED && calls == 1 ? 0 : 1;
                    api->release(&response);
                    if (response.data || response.size || response.status || response.http_status) result = 1;
                }
            }
        }
    }
#ifdef _WIN32
    FreeLibrary(module);
#else
    dlclose(module);
#endif
    return result;
}
