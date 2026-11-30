#ifndef HERMIT_PUBLIC_HPP
#define HERMIT_PUBLIC_HPP

#include <string>
#include <string_view>

namespace hermit
{
    struct Config;
    struct Context;

    // Lightweight, dependency-free entry point for macro expansion.
    std::string ExpandMacro(std::string_view input, const Config& cfg, const Context& ctx);
}

#endif
