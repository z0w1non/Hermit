#include "builtin.hpp"
#include "templates.hpp"

#include <boost/nowide/cstdlib.hpp>

namespace hermit::builtin
{
    Value GetEnv(MacroArgument args)
    {
        return GetEnv(args,
            [](std::string_view key) -> std::optional<std::string>
            {
                if (const char* env{ boost::nowide::getenv(std::string{ key }.c_str()) }; env)
                {
                    return std::string{ env };
                }
                return std::nullopt;
            });
    }

    Value GetEnv(MacroArgument args, const EnvironmentGetter& getter)
    {
        builtin::ValidateArgumentsSize(args.arguments, 1, 1);
        const std::string& key{ get_or_throw<std::string>(args.arguments[0]) };
        const std::optional<std::string> value{ getter(key) };
        return value.value_or(std::string{});
    }

    Value SetEnv(MacroArgument args)
    {
        return SetEnv(args,
            [](std::string_view key, std::string_view value)
            {
                return boost::nowide::setenv(std::string{ key }.c_str(), std::string{ value }.c_str(), true) == 0;
            });
    }

    Value SetEnv(MacroArgument args, const EnvironmentSetter& setter)
    {
        builtin::ValidateArgumentsSize(args.arguments, 2);
        const std::string& key{ get_or_throw<std::string>(args.arguments[0]) };
        const std::string& value{ get_or_throw<std::string>(args.arguments[1]) };
        setter(key, value);
        return std::string{};
    }
}
