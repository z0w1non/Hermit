#include <filesystem>
#include <iostream>
#include <string_view>

#include <hermit/library.hpp>

int main(int argc, char** argv)
{
    if (argc < 2 || argc > 3) return 2;
    try
    {
        hermit::Library library{ std::filesystem::path{ argv[1] } };
        const auto result{ library.Execute(
            R"({"backend":"ollama","operation":"generate","body":{"model":"llama3.2","prompt":"Hello","stream":true}})",
            [&](std::string_view bytes)
            {
                std::cout.write(bytes.data(), bytes.size());
                return bool(std::cout) && argc != 3;
            }) };
        if (argc == 3 && result.status == HERMIT_CANCELLED) return 0;
        if (result.status != HERMIT_OK) std::cerr << result.data << '\n';
        return result.status == HERMIT_OK ? 0 : 1;
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
