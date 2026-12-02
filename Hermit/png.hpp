#ifndef HERMIT_PNG_HPP
#define HERMIT_PNG_HPP

#include <string>
#include <string_view>

namespace hermit::png_text
{
    std::string ExtractParameters(std::string_view image, std::string_view target_key = "parameters");
}

#endif
