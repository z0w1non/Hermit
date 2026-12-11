#include "builtin.hpp"
#include "config.hpp"
#include "parser.hpp"

namespace hermit
{
    std::string ExpandMacro(std::string_view input, const Config& cfg, const Context& ctx)
    {
        if (!cfg.macros_enabled) return std::string{ input };
        constexpr unsigned int kMaxDepth{ 32 };
        Context pushed{ ctx.MakePushed() };
        return parser::EvaluateRecursive(std::string{ input }, cfg, kMaxDepth, pushed);
    }
}
