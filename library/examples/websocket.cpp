#include <filesystem>
#include <iostream>
#include <string_view>

#include <hermit/library.hpp>
#include "example_errors.hpp"

int main(int argc, char** argv)
{
    if (argc != 4)
    {
        std::cerr << "Usage: hermit_websocket_example <dll> <host> <port>\n";
        return 2;
    }
    try
    {
        hermit::Library library{ std::filesystem::path{ argv[1] } };
        hermit::LibraryRequest request;
        request.backend = "vllm";
        request.operation = "websocket";
        request.host = argv[2];
        request.port = argv[3];
        request.path = "/v1/realtime";
        request.receive_count = 1;
        const auto result{ library.Execute(request,
            [](std::string_view event) { std::cout.write(event.data(), event.size()); return bool(std::cout); }) };
        if (result.status != HERMIT_OK) ReportFailure(result);
        return result.status == HERMIT_OK ? 0 : 1;
    }
    catch (const std::exception&) { std::cerr << "Unable to run Hermit example.\n"; return 1; }
}
