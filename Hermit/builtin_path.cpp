#include "builtin.hpp"
#include "templates.hpp"

#include <filesystem>
#include <functional>
#include <string>

namespace hermit::builtin
{
    namespace
    {
        template<typename Function>
        concept PathToPathOperation
            = std::invocable<Function, const std::filesystem::path>
            && std::same_as<std::invoke_result_t<Function, const std::filesystem::path>, std::filesystem::path>;

        template<PathToPathOperation Function>
        std::string ApplyPathOperation(MacroArgument args, Function function)
        {
            builtin::ValidateArgumentsSize(args.arguments, 1, 1);
            return std::invoke(function, std::filesystem::path{ get_or_throw<std::string>(args.arguments[0]) }).string();
        }
    }

    Value Root(MacroArgument args)
    {
        return ApplyPathOperation(args, &std::filesystem::path::root_path);
    }

    Value Parent(MacroArgument args)
    {
        return ApplyPathOperation(args, &std::filesystem::path::parent_path);
    }

    Value Stem(MacroArgument args)
    {
        return ApplyPathOperation(args, &std::filesystem::path::stem);
    }

    Value Extension(MacroArgument args)
    {
        return ApplyPathOperation(args, &std::filesystem::path::extension);
    }
}
