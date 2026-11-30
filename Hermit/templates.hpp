#ifndef HERMIT_TEMPLATES_HPP
#define HERMIT_TEMPLATES_HPP

#include <concepts>
#include <limits>
#include <random>
#include <type_traits>
#include <utility>
#include <functional>
#include <optional>

#include <boost/lexical_cast.hpp>
#include <boost/variant/get.hpp>

#include "context.hpp"
#include "templates_core.hpp"
#include "errors.hpp"
#include "log.hpp"

namespace hermit
{
    template<std::integral Integer>
    Integer Random(Integer min = (std::numeric_limits<Integer>::min)(), Integer max = (std::numeric_limits<Integer>::max)())
    {
        thread_local std::mt19937 random_engine{ std::random_device{}() };
        return std::uniform_int_distribution<Integer>{ min, max }(random_engine);
    }

    struct ValueReferenceToStringVisitor
    {
        template<typename T>
        std::string operator()(const T& value_reference) const
        {
            if constexpr (std::is_same_v<UnwrapReferenceT<T>, std::string>)
            {
                return Unwrap(value_reference);
            }
            return boost::lexical_cast<std::string>(Unwrap(value_reference));
        }

        [[noreturn]] std::string operator()(const UndefinedVariable& undefined_variable) const
        {
            HERMIT_LOG(warning) << "Failed to convert undefined variable to string (" << undefined_variable.name << ")";
            hermit::ThrowException(MacroException{});
        }
    };

    template<typename Result, typename Exception>
    const Result& get_or_throw(const Value& value)
    {
        if (const Result* ptr{ boost::get<Result>(&value) }; ptr)
        {
            return *ptr;
        }
        hermit::ThrowException(Exception{});
    }

    template<typename Result>
    std::optional<Result> GetOptional(const Value& value)
    {
        if (const Result* ptr{ boost::get<Result>(&value) }; ptr)
        {
            return *ptr;
        }
        return std::nullopt;
    }
}

#endif
