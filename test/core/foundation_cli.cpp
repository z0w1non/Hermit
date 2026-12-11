#include <filesystem>
#include <fstream>
#include <string>
#include <gtest/gtest.h>
#include <boost/nowide/iostream.hpp>

#include "cli/command_line_models_internal.hpp"
#include "command_line.hpp"
#include "config.hpp"
#include "runtime.hpp"
#include "test_support.hpp"

TEST(ExceptionSafeMain, extracts_png_parameters_from_cli_file)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-png-extract-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);

    std::string image{ "\x89PNG\r\n\x1A\n", 8 };
    image.append("\0\0\0\x0D", 4);
    image += "IHDR";
    image.append(13, '\0');
    image.append(4, '\0');
    image.append("\0\0\0\x1B", 4);
    image += "tEXt";
    image.append("parameters\0generated prompt", 27);
    image.append(4, '\0');
    {
        std::ofstream png_file{ output_root / "generated.png", std::ios::binary };
        ASSERT_TRUE(png_file.is_open());
        png_file.write(image.data(), static_cast<std::streamsize>(image.size()));
    }

    CommandLineArgs args{ "Hermit.exe", "png", "extract", "--png-file", "generated.png", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    EXPECT_EQ(cout.str(), "generated prompt");
}
