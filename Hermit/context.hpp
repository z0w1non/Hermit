#ifndef HERMIT_CONTEXT_HPP
#define HERMIT_CONTEXT_HPP

#include <functional>
#include <optional>
#include <string>

#include <boost/variant.hpp>

#include "errors.hpp"
#include "value.hpp"

namespace hermit
{
    using Value = boost::variant<int, bool, char, double, std::string>;
    struct UndefinedVariable { std::string name; };
    template<typename ... Args>
    using BasicValueReference = boost::variant<Args ..., std::reference_wrapper<Args> ..., UndefinedVariable>;
    using ValueReference = BasicValueReference<int, bool, char, double, std::string>;
    template<typename T> decltype(auto) Unwrap(T&& arg);
    template<typename T> struct UnwrapReference;
    template<typename T> using UnwrapReferenceT = typename UnwrapReference<T>::Type;
    std::string ValueToString(const Value& value);
    std::string ValueReferenceToString(const ValueReference& value_reference);
    template<typename Result, typename Exception = MacroException>
    const Result& get_or_throw(const Value& value);
    template<typename Result> std::optional<Result> GetOptional(const Value& value);
    struct Context
    {
        using VariableMap = StringUnorderedMap<Value>;
        Context();
        Context& operator=(const Context&) = delete;
        Context(Context&&) = delete;
        Context& operator=(Context&&) = delete;
        Context MakePushed() const;
        void set(std::string_view key, const Value& value);
        void erase(std::string_view key);
        const Value* get(std::string_view key) const;
        Value* get(std::string_view key);
    private:
        Context(const Context& ctx);
        VariableMap variable_map;
        const Context* base{};
    };
    struct TokenCountString { std::string str; int tokens{}; };
}

#endif
