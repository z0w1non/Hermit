#include <filesystem>
#include <iostream>
#include <stdexcept>

#include <hermit/library.hpp>

int main(int argc, char** argv)
{
    if (argc < 2 || argc > 3)
    {
        std::cerr << "Usage: hermit_consumer <library-path> [--check]\n";
        return 2;
    }
    try
    {
        hermit::Library library{ std::filesystem::path{ argv[1] } };
        if (argc == 3)
            return std::string_view{ argv[2] } == "--check"
                && library.Execute(std::string_view{ "{}" }).status == HERMIT_INVALID_REQUEST ? 0 : 1;
        hermit::LibraryRequest request;
        request.backend = "ollama";
        request.operation = "models";
        const auto result{ library.Execute(request) };
        if (result.status != HERMIT_OK)
        {
            std::cerr << result.data << '\n';
            return 1;
        }
        std::cout << result.data << '\n';
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
