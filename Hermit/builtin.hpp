#ifndef HERMIT_BUILTIN_HPP
#define HERMIT_BUILTIN_HPP

#include <functional>
#include <cstdint>
#include <utility>
#include <optional>
#include <string>
#include <vector>

#include "context.hpp"
#include "public_types.hpp"

namespace hermit
{
    struct Config;
    std::string ExpandMacro(std::string_view input, const Config& cfg, const Context& ctx);
    namespace builtin
    {
        struct MacroArgument { const std::vector<Value>& arguments; const Config& cfg; Context& ctx; };
        using Macro = std::function<Value(MacroArgument)>;
        using EnvironmentGetter = std::function<std::optional<std::string>(std::string_view)>;
        using EnvironmentSetter = std::function<bool(std::string_view, std::string_view)>;
        using RandomSource = std::function<std::int64_t(std::int64_t, std::int64_t)>;
        using ProcessRunner = std::function<std::pair<int, std::string>(std::string_view, const std::vector<std::string>&)>;
        using TextFileReader = std::function<std::string(std::string_view, const Config&)>;
        std::optional<Macro> GetMacro(std::string_view name);
        void ValidateArgumentsSize(const std::vector<Value>& arguments, std::optional<std::size_t> min = std::nullopt, std::optional<std::size_t> max = std::nullopt);
        Value Int(MacroArgument); Value Double(MacroArgument); Value Char(MacroArgument); Value String(MacroArgument);
        Value File(MacroArgument); Value Head(MacroArgument); Value Tail(MacroArgument); Value HeadTail(MacroArgument);
        Value File(MacroArgument, const TextFileReader&);
        Value JsonLiteral(MacroArgument); Value GetEnv(MacroArgument); Value SetEnv(MacroArgument); Value Generated(MacroArgument);
        Value Generated(MacroArgument, const public_api::HttpExecutor& executor);
        Value GetEnv(MacroArgument, const EnvironmentGetter&);
        Value SetEnv(MacroArgument, const EnvironmentSetter&);
        Value Random(MacroArgument); Value Choice(MacroArgument); Value Exec(MacroArgument); Value CodeBlock(MacroArgument);
        Value Random(MacroArgument, const RandomSource&);
        Value Choice(MacroArgument, const RandomSource&);
        Value Exec(MacroArgument, const ProcessRunner&);
        Value Summary(MacroArgument); Value Summary(MacroArgument, const public_api::HttpExecutor& executor);
        Value Root(MacroArgument); Value Parent(MacroArgument); Value Stem(MacroArgument); Value Extension(MacroArgument);
        std::string Date(); std::string Time(); std::string DateTime(); std::string Stdin(const Config& cfg);
    }
}

#endif
