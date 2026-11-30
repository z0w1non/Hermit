#ifndef HERMIT_TEMPLATES_CORE_HPP
#define HERMIT_TEMPLATES_CORE_HPP

#include <functional>
#include <type_traits>
#include <utility>

namespace hermit
{
    namespace detail
    {
        struct Unwrap
        {
            template<typename T> decltype(auto) operator()(T&& value) { return std::forward<T>(value); }
            template<typename T> T& operator()(std::reference_wrapper<T> ref) { return ref.get(); }
            template<typename T> const T& operator()(std::reference_wrapper<const T> ref) { return ref.get(); }
        };
    }

    template<typename T> struct UnwrapReference { using Type = T; };
    template<typename T> struct UnwrapReference<std::reference_wrapper<T>> { using Type = T; };
    template<typename T> using UnwrapReferenceT = typename UnwrapReference<T>::Type;
    template<typename T> decltype(auto) Unwrap(T&& arg) { return detail::Unwrap{}(std::forward<T>(arg)); }
    template<typename T> using DecayT = typename UnwrapReference<std::decay_t<T>>::Type;
}

#endif
