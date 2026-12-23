#include <hermit/abi.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

/* The Boost.DLL alias contains a pointer to the getter. */
int execute_request(hermit_get_api_v1* getter, const char* request, int check)
{
    const hermit_api_v1* api = getter ? getter() : NULL;
    if (!api || api->version != 1 || api->size < sizeof(*api)
        || !api->execute || !api->release) return 1;
    hermit_result_v1 result = api->execute(request, strlen(request), NULL, NULL);
    int status = result.status;
    if (!check && status == HERMIT_OK && result.data) fwrite(result.data, 1, result.size, stdout);
    if (!check && status != HERMIT_OK) fprintf(stderr, "Hermit status %d, HTTP %d\n", status, result.http_status);
    api->release(&result);
    return status == (check ? HERMIT_INVALID_REQUEST : HERMIT_OK) ? 0 : 1;
}

static int run_example(hermit_get_api_v1* getter, int argc, char** argv)
{
    const char* request = "{\"backend\":\"ollama\",\"operation\":\"models\"}";
    const int check = argc == 3 && strcmp(argv[2], "--check") == 0;
    if (check) request = "{}";
    else if (argc == 3) request = argv[2];
    return execute_request(getter, request, check);
}

int main(int argc, char** argv)
{
    int status = 1;
    if (argc != 2 && argc != 3) return 2;
#ifdef _WIN32
    HMODULE module = LoadLibraryA(argv[1]);
    if (!module) return 1;
    FARPROC alias = GetProcAddress(module, "hermit_get_api_v1");
    if (alias)
    {
        hermit_get_api_v1* getter = *(hermit_get_api_v1**)(void*)alias;
        status = run_example(getter, argc, argv);
    }
    FreeLibrary(module);
#else
    void* module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!module) return 1;
    hermit_get_api_v1** alias = (hermit_get_api_v1**)dlsym(module, "hermit_get_api_v1");
    if (alias) status = run_example(*alias, argc, argv);
    dlclose(module);
#endif
    return status;
}
