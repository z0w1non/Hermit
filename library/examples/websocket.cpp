#include <filesystem>
#include <iostream>
#include <string_view>

#include <hermit/library.hpp>

int main(int argc, char** argv)
{
    if (argc != 2) return 2;
    try
    {
        hermit::Library library{ std::filesystem::path{ argv[1] } };
        const auto result{ library.Execute(
            R"({"backend":"vllm","operation":"websocket","path":"/v1/realtime","receive_count":1})",
            [](std::string_view event) { std::cout.write(event.data(), event.size()); return bool(std::cout); }) };
        if (result.status != HERMIT_OK) std::cerr << result.data << '\n';
        return result.status == HERMIT_OK ? 0 : 1;
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
