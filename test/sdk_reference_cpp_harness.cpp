#include <string>
#include <string_view>

#include "example_cpp_0.cpp"
#include "example_cpp_1.cpp"

int main(int argc, char** argv)
{
    if (argc != 4) return 2;
    try
    {
        hermit::Library library{ argv[1] };
        const std::string_view mode{ argv[3] };
        const auto result = mode == "models" ? list_models(library, argv[2]) : stream_text(library, argv[2]);
        if (result.status != HERMIT_OK)
        {
            std::cerr << "Hermit status " << result.status << ", HTTP " << result.http_status << '\n';
            return 1;
        }
        if (mode == "models") std::cout << result.data;
        return 0;
    }
    catch (const std::exception&) { return 2; }
}
