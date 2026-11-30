#include "builtin.hpp"
#include "parser.hpp"

namespace hermit
{
    std::string ExpandMacro(std::string_view input, const Config& cfg, const Context& ctx)
    {
        constexpr unsigned int max_depth{ 32 };
        Context pushed{ ctx.MakePushed() };
        return parser::EvaluateRecursive(std::string{ input }, cfg, max_depth, pushed);
    }
}
