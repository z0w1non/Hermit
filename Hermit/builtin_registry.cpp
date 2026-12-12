#include "builtin.hpp"
#include "errors.hpp"

namespace hermit
{
    std::optional<builtin::Macro> builtin::GetMacro(std::string_view name)
    {
        using Map = StringViewUnorderedMap<Macro>;
        static const Map macros
        {
            { "int", Int }, { "double", Double }, { "char", Char }, { "string", String },
            { "file", Macro{ static_cast<Value(*)(MacroArgument)>(File) } }, { "head", Head }, { "tail", Tail },
            { "head_and_tail", HeadTail },
            { "json_escape", JsonLiteral },
            { "get_env", Macro{ static_cast<Value(*)(MacroArgument)>(GetEnv) } },
            { "set_env", Macro{ static_cast<Value(*)(MacroArgument)>(SetEnv) } },
            { "generate", Macro{ static_cast<Value(*)(MacroArgument)>(Generated) } },
            { "random", Macro{ static_cast<Value(*)(MacroArgument)>(Random) } },
            { "choice", Macro{ static_cast<Value(*)(MacroArgument)>(Choice) } },
            { "summarize", Macro{ static_cast<Value(*)(MacroArgument)>(Summary) } },
            { "root_path", Root }, { "parent_path", Parent },
            { "file_stem", Stem }, { "file_extension", Extension }
        };
        if (const Map::const_iterator iter{ macros.find(name) }; iter != macros.end()) return iter->second;
        return std::nullopt;
    }

    void builtin::ValidateArgumentsSize(const std::vector<Value>& arguments, std::optional<std::size_t> min, std::optional<std::size_t> max)
    {
        if ((min && arguments.size() < *min) || (max && arguments.size() > *max))
        {
            hermit::ThrowException<MacroException>(MacroException{});
        }
    }
}
