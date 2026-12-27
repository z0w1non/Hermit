#include <hermit/library.hpp>

// Compile this consumer against the selected historical C++ header.
int main(int argc, char** argv)
{
    if (argc != 2 && argc != 3) return 2;
    hermit::Library library{ argv[1] };
    if (library.Execute(std::string_view{ "{}" }).status != HERMIT_INVALID_REQUEST) return 1;
    hermit::LibraryRequest request;
    request.backend = "unknown";
    request.operation = "models";
    if (library.Execute(request).status != HERMIT_INVALID_REQUEST) return 1;
    if (argc == 2) return 0;
    request.backend = "ollama";
    request.operation = "request";
    request.host = "127.0.0.1";
    request.port = argv[2];
    request.method = "GET";
    request.path = "/test";
    const auto response = library.Execute(request);
    if (response.status != HERMIT_OK || response.http_status != 200 || response.data != "fixture") return 1;
    request.operation = "stream";
    request.path = "/stream";
    unsigned int calls{};
    const auto cancelled = library.Execute(request, [&](std::string_view bytes)
    {
        if (!bytes.empty()) ++calls;
        return false;
    });
    return cancelled.status == HERMIT_CANCELLED && calls == 1 ? 0 : 1;
}
