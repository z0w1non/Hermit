#include <chrono>
#include <iostream>
#include <string>

#include <hermit/library.hpp>

int main(int argc, char** argv)
{
    if (argc != 3) return 2;
    try
    {
        hermit::Library library{ argv[1] };
        hermit::LibraryRequest request;
        request.backend = "ollama";
        request.operation = "models";
        request.host = "127.0.0.1";
        request.port = argv[2];
        for (int iteration = 0; iteration < 4; ++iteration)
        {
            const auto start{ std::chrono::steady_clock::now() };
            const auto result{ library.Execute(request) };
            const auto elapsed{ std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() };
            if (result.status != HERMIT_OK || result.http_status != 200) return 1;
            std::cout << elapsed << '\n';
        }
    }
    catch (const std::exception&) { return 1; }
    return 0;
}
