#include <hermit/abi.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

/* Compile this consumer against the selected historical header. */
int main(int argc, char** argv)
{
    hermit_get_api_v1* getter = NULL;
    if (argc != 2) return 2;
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
    }
#ifdef _WIN32
    FreeLibrary(module);
#else
    dlclose(module);
#endif
    return result;
}
