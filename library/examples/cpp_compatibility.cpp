#include <hermit/library.hpp>

// Compile this consumer against the selected historical C++ header.
int main(int argc, char** argv)
{
    if (argc != 2) return 2;
    hermit::Library library{ argv[1] };
    if (library.Execute(std::string_view{ "{}" }).status != HERMIT_INVALID_REQUEST) return 1;
    hermit::LibraryRequest request;
    request.backend = "unknown";
    request.operation = "models";
    return library.Execute(request).status == HERMIT_INVALID_REQUEST ? 0 : 1;
}
