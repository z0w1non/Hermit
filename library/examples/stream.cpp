#include <filesystem>
#include <iostream>
#include <string_view>

#include <hermit/library.hpp>
#include "example_errors.hpp"

int main(int argc, char** argv)
{
    if (argc != 4 && argc != 5)
    {
        std::cerr << "Usage: hermit_stream_example <dll> <host> <port> [--cancel]\n";
        return 2;
    }
    const bool cancel{ argc == 5 && std::string_view{ argv[4] } == "--cancel" };
    if (argc == 5 && !cancel) return 2;
    try
    {
        hermit::Library library{ std::filesystem::path{ argv[1] } };
        hermit::LibraryRequest request;
        request.backend = "ollama";
        request.operation = "generate";
        request.host = argv[2];
        request.port = argv[3];
        request.body_json = R"({"model":"llama3.2","prompt":"Hello","stream":true})";
        const auto result{ library.Execute(request,
            [&](std::string_view bytes)
            {
                std::cout.write(bytes.data(), bytes.size());
                return bool(std::cout) && !cancel;
            }) };
        if (cancel && result.status == HERMIT_CANCELLED) return 0;
        if (result.status != HERMIT_OK) ReportFailure(result);
        return result.status == HERMIT_OK ? 0 : 1;
    }
    catch (const std::exception&) { std::cerr << "Unable to run Hermit example.\n"; return 1; }
}
