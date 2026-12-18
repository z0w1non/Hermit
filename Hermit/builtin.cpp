#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <string>

#include <boost/lexical_cast.hpp>

#include "builtin.hpp"
#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "string_utils.hpp"
#include "templates.hpp"

namespace hermit
{
    namespace builtin
    {
        namespace detail
        {
            template<typename T>
            Value CastTo(const Value argument);
            template<typename T>
            Value CastTo(const std::vector<Value>& arguments);
            Value HeadTailImpl(MacroArgument args, bool reverse);
        }

        Value Int(MacroArgument args)
        {
            return detail::CastTo<int>(args.arguments);
        }

        Value Double(MacroArgument args)
        {
            return detail::CastTo<double>(args.arguments);
        }

        Value Char(MacroArgument args)
        {
            return detail::CastTo<char>(args.arguments);
        }

        Value String(MacroArgument args)
        {
            return detail::CastTo<std::string>(args.arguments);
        }

        Value File(MacroArgument args)
        {
            return File(args, [](std::string_view filename, const Config& cfg)
            {
                return filesystem::ReadTextFileToString(filename, cfg);
            });
        }

        Value File(MacroArgument args, const TextFileReader& reader)
        {
            ValidateArgumentsSize(args.arguments, 1, 1);
            const std::string_view filename{ GetOrThrow<std::string>(args.arguments[0]) };
            return reader(filename, args.cfg);
        }

        Value Head(MacroArgument args)
        {
            return detail::HeadTailImpl(args, false);
        }

        Value Tail(MacroArgument args)
        {
            return detail::HeadTailImpl(args, true);
        }

        Value HeadTail(MacroArgument args)
        {
            ValidateArgumentsSize(args.arguments, 3, 3);
            if (args.cfg.llm.backend == nullptr)
            {
                hermit::ThrowException(MacroException{} << error_info::Description{ "Token-count macros require an active text LLM backend" });
            }
            const std::string_view str{ GetOrThrow<std::string>(args.arguments[0]) };
            const int head_max_tokens{ GetOrThrow<int>(args.arguments[1]) };
            const int tail_max_tokens{ GetOrThrow<int>(args.arguments[2]) };
            if (head_max_tokens < 0 || tail_max_tokens < 0)
                hermit::ThrowException(MacroException{} << error_info::Description{ "Token budgets must be nonnegative" });

            const std::string_view ellipsis{ "..." };
            const int ellipsis_tokens{ args.cfg.lru_cache.GetTokens(ellipsis) };

            const int total_tokens{ args.cfg.lru_cache.GetTokens(str) };

            if (static_cast<std::int64_t>(head_max_tokens) + ellipsis_tokens + tail_max_tokens >= total_tokens)
            {
                return std::string{ str };
            }

            std::string result;
            const TokenCountString truncate_head{ string_utils::TruncateByTokens(str, head_max_tokens, args.cfg, false) };
            result += truncate_head.str;
            result += ellipsis;
            const TokenCountString truncate_tail{ string_utils::TruncateByTokens(str, tail_max_tokens, args.cfg, true) };
            result += truncate_tail.str;
            return result;
        }

        Value JsonLiteral(MacroArgument args)
        {
            ValidateArgumentsSize(args.arguments, 1, 1);
            return string_utils::JsonEscapeString(GetOrThrow<std::string>(args.arguments[0]));
        }

        Value Random(MacroArgument args)
        {
            return Random(args,
                [](std::int64_t min, std::int64_t max)
                {
                    return hermit::Random<std::int64_t>(min, max);
                });
        }

        Value Random(MacroArgument args, const RandomSource& source)
        {
            ValidateArgumentsSize(args.arguments, 0, 2);
            const std::optional<int> optional_min{ args.arguments.size() > 0 ? GetOptional<int>(args.arguments[0]) : std::nullopt };
            const std::optional<int> optional_max{ args.arguments.size() > 1 ? GetOptional<int>(args.arguments[1]) : std::nullopt };

            const std::int64_t min{ optional_min ? *optional_min : 0 };
            const std::int64_t max{ optional_max ? *optional_max : static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()) };
            if (min > max)
            {
                hermit::ThrowException(MacroException{} << error_info::Description{ "Random range minimum exceeds its maximum" });
            }

            const std::int64_t result{ source(min, max) };
            if (result < min || result > max)
            {
                hermit::ThrowException(MacroException{} << error_info::Description{ "Random source returned a value outside the requested range" });
            }
            return std::to_string(result);
        }

        Value Choice(MacroArgument args)
        {
            return Choice(args,
                [](std::int64_t min, std::int64_t max)
                {
                    return hermit::Random<std::int64_t>(min, max);
                });
        }

        Value Choice(MacroArgument args, const RandomSource& source)
        {
            ValidateArgumentsSize(args.arguments, 1);
            const std::int64_t max{ static_cast<std::int64_t>(args.arguments.size() - 1) };
            const std::int64_t index{ source(0, max) };
            if (index < 0 || index > max)
            {
                hermit::ThrowException(MacroException{} << error_info::Description{ "Random source returned a choice index outside the requested range" });
            }
            return args.arguments[static_cast<std::size_t>(index)];
        }

        namespace detail
        {
            template<typename T>
            Value CastTo(const Value argument)
            {
                try
                {
                    return boost::apply_visitor([&](const auto& value) { return boost::lexical_cast<T>(value); }, argument);
                }
                catch (const boost::exception&)
                {
                    ThrowNestedException(MacroException{});
                }
            }

            template<typename T>
            Value CastTo(const std::vector<Value>& arguments)
            {
                ValidateArgumentsSize(arguments, 1, 1);
                return CastTo<T>(arguments[0]);
            }

            Value HeadTailImpl(MacroArgument args, bool reverse)
            {
                ValidateArgumentsSize(args.arguments, 2, 2);
                if (args.cfg.llm.backend == nullptr)
                {
                    hermit::ThrowException(MacroException{} << error_info::Description{ "Token-count macros require an active text LLM backend" });
                }
                const std::string_view str{ GetOrThrow<std::string>(args.arguments[0]) };
                const int max_tokens{ GetOrThrow<int>(args.arguments[1]) };
                if (max_tokens < 0)
                    hermit::ThrowException(MacroException{} << error_info::Description{ "Token budgets must be nonnegative" });

                const TokenCountString truncated{ string_utils::TruncateByTokens(str, max_tokens, args.cfg, reverse) };
                return truncated.str;
            }
        } // namespace detail
    } // namespace builtin

    // unused
} // namespace Hermit

