#ifndef HERMIT_PARSER_VISITOR_IMPL_HPP
#define HERMIT_PARSER_VISITOR_IMPL_HPP

#include <concepts>
#include <type_traits>
#include <utility>

#include "parser.hpp"
#include "errors.hpp"
#include "templates_core.hpp"

namespace hermit { namespace parser {
        namespace visitor
        {
            template<typename Result>
            struct BasicStaticCast
            {
                template<typename T>
                    requires requires(const T& value) { static_cast<Result>(value); }
                Result operator ()(const T& value) const
                {
                    return static_cast<Result>(value);
                }
            };

            template<typename Result>
            struct StaticCast
                : BasicStaticCast<Result>
            {
            };

            template<>
            struct StaticCast<bool>
                : BasicStaticCast<bool>
            {
                using BasicStaticCast<bool>::operator();

                bool operator()(const std::string& s) const
                {
                    return !s.empty();
                }

                [[noreturn]] bool operator()(const UndefinedVariable&) const
                {
                    hermit::ThrowException(MacroException{} << error_info::Description{ "Boolean cast of an undefined variable" });
                }
            };
        } // namespace visitor

#define HERMIT_DEFINE_TRAIT_V(TRAIT_NAME)                                    \
        template<typename ... Args>                                          \
        inline constexpr auto k##TRAIT_NAME##V{ TRAIT_NAME<Args ...>::value };

#define HERMIT_DEFINE_TRAIT_T(TRAIT_NAME)                           \
        template<typename ... Args>                                 \
        using TRAIT_NAME##T = typename TRAIT_NAME<Args ...>::type;

#define HERMIT_DEFINE_IS_TRAIT_FROM_CONCEPT_(TRAIT_NAME, CONCEPT_NAME)     \
        template<typename ... Args>                                        \
        struct TRAIT_NAME : std::bool_constant<CONCEPT_NAME<Args ...>> {}; \
        HERMIT_DEFINE_TRAIT_V(TRAIT_NAME)

#define HERMIT_DEFINE_IS_TRAIT_FROM_CONCEPT(CONCEPT_NAME)                     \
        HERMIT_DEFINE_IS_TRAIT_FROM_CONCEPT_(Is##CONCEPT_NAME, CONCEPT_NAME)

#define HERMIT_DEFINE_DECAYED_CONCEPT_FROM_CONCEPT(CONCEPT_NAME)                  \
        template<typename ... Args>                                               \
        concept Decayed##CONCEPT_NAME = CONCEPT_NAME<hermit::DecayT<Args> ...>;

#define HERMIT_DEFINE_UNWRAPPED_CONCEPT_FROM_CONCEPT(CONCEPT_NAME)                             \
        template<typename ... Args>                                                            \
        concept Unwrapped##CONCEPT_NAME = CONCEPT_NAME<hermit::UnwrapReferenceT<Args> ...>;

#define HERMIT_DEFINE_LAZY_IS_TRAIT_FROM_IS_TRAIT(IS_TRAIT_NAME)           \
        struct Lazy##IS_TRAIT_NAME                                        \
        {                                                                  \
            template<typename ... Args>                                    \
            static constexpr bool kValue{ IS_TRAIT_NAME<Args ...>::value }; \
        };

#define HERMIT_DEFINE_FROM_CONCEPT_1(CONCEPT_NAME) \
        template<typename A> struct Is##CONCEPT_NAME : std::bool_constant<CONCEPT_NAME<A>> {}; \
        HERMIT_DEFINE_TRAIT_V(Is##CONCEPT_NAME) \
        template<typename A> concept Decayed##CONCEPT_NAME = CONCEPT_NAME<hermit::DecayT<A>>; \
        template<typename A> concept Unwrapped##CONCEPT_NAME = CONCEPT_NAME<hermit::UnwrapReferenceT<A>>; \
        struct LazyIs##CONCEPT_NAME { template<typename A> static constexpr bool kValue{ Is##CONCEPT_NAME<A>::value }; };

#define HERMIT_DEFINE_FROM_CONCEPT_2(CONCEPT_NAME) \
        template<typename A, typename B> struct Is##CONCEPT_NAME : std::bool_constant<CONCEPT_NAME<A, B>> {}; \
        HERMIT_DEFINE_TRAIT_V(Is##CONCEPT_NAME) \
        template<typename A, typename B> concept Decayed##CONCEPT_NAME = CONCEPT_NAME<hermit::DecayT<A>, hermit::DecayT<B>>; \
        template<typename A, typename B> concept Unwrapped##CONCEPT_NAME = CONCEPT_NAME<hermit::UnwrapReferenceT<A>, hermit::UnwrapReferenceT<B>>; \
        struct LazyIs##CONCEPT_NAME { template<typename A, typename B> static constexpr bool kValue{ Is##CONCEPT_NAME<A, B>::value }; };
        template<typename A, typename B>
        concept SameBoolness = !(std::same_as<A, bool> ^ std::same_as<B, bool>);
        HERMIT_DEFINE_FROM_CONCEPT_2(SameBoolness);

        template<typename A, typename B>
        concept SafeArithmeticAssignableTo =
            std::is_arithmetic_v<A>
            && std::is_arithmetic_v<B>
            && std::convertible_to<A, B>
            && SameBoolness<A, B>
            && requires(A a) { B{ a }; };
        HERMIT_DEFINE_FROM_CONCEPT_2(SafeArithmeticAssignableTo);

        template<typename A, typename B>
        concept SafeNonBoolArithmeticAssignableTo =
            std::is_arithmetic_v<A>
            && std::is_arithmetic_v<B>
            && std::convertible_to<A, B>
            && !std::same_as<A, bool>
            && !std::same_as<B, bool>
            && requires(A a) { B{ a }; };
        HERMIT_DEFINE_FROM_CONCEPT_2(SafeNonBoolArithmeticAssignableTo);

        template<typename A, typename B>
        concept SafeBitwiseAssignableTo =
            std::is_integral_v<A>
            && std::is_integral_v<B>
            && std::convertible_to<A, B>
            && SameBoolness<A, B>
            && requires(A a) { B{ a }; };
        HERMIT_DEFINE_FROM_CONCEPT_2(SafeBitwiseAssignableTo);

        template<typename T>
        concept BitwiseOperable = !std::same_as<T, bool>&& requires(T a, T b, int shift)
        {
            { ~a } -> std::same_as<T>;
            { a& b } -> std::same_as<T>;
            { a | b } -> std::same_as<T>;
            { a^ b } -> std::same_as<T>;
            { a << shift } -> std::same_as<T>;
            { a >> shift } -> std::same_as<T>;
        };
        HERMIT_DEFINE_FROM_CONCEPT_1(BitwiseOperable);

        template<typename A, typename B>
        concept SafeEqualityComparableWith = requires(const A & a, const B & b)
        {
            { a == b } -> std::convertible_to<bool>;
        }&& SameBoolness<A, B>;
        HERMIT_DEFINE_FROM_CONCEPT_2(SafeEqualityComparableWith);

        template<typename T>
        concept SafeEqualityComparable = SafeEqualityComparableWith<T, T>;
        HERMIT_DEFINE_FROM_CONCEPT_1(SafeEqualityComparable);

        template<typename A, typename B>
        concept SafeTotallyOrderedWith
            = std::totally_ordered_with<A, B>
            && SameBoolness<A, B>;
        HERMIT_DEFINE_FROM_CONCEPT_2(SafeTotallyOrderedWith);

        template<typename A>
        concept SafeUnaryArithmetic = requires(const A & a)
        {
            { +a };
            { -a };
        } && !std::same_as<A, bool>;
        HERMIT_DEFINE_FROM_CONCEPT_1(SafeUnaryArithmetic);

        template<typename A>
        concept SafeLogicalNotOperable = requires(const A & a)
        {
            { !a };
        };
        HERMIT_DEFINE_FROM_CONCEPT_1(SafeLogicalNotOperable);


        template<typename A>
        concept SafeBitwiseNotOperable = requires(const A & a)
        {
            { ~a };
        } && !std::same_as<A, bool>;
        HERMIT_DEFINE_FROM_CONCEPT_1(SafeBitwiseNotOperable);

        namespace visitor
        {
            struct AssignOperator
            {
                Context& ctx;
                AssignOperator(Context& ctx)
                    :ctx{ ctx }
                {
                }

                template<typename LHS, typename RHS>
                ValueReference operator ()(LHS& lhs, const RHS& rhs) const
                {
                    using LhsType = hermit::DecayT<LHS>;
                    using RhsType = hermit::DecayT<RHS>;
                    if constexpr (std::is_same_v<LhsType, UndefinedVariable> && !std::is_same_v<RhsType, UndefinedVariable>)
                    {
                        const Value value{ Unwrap(rhs) };
                        ctx.set(lhs.name, value);
                        if (Value* ptr{ ctx.get(lhs.name) }; ptr)
                        {
                            return ValueAsReferenceToValueReference(*ptr);
                        }
                    }
                    else if constexpr (std::is_same_v<LhsType, RhsType> && !std::is_same_v<LhsType, bool>)
                    {
                        if constexpr (requires { Unwrap(lhs) = Unwrap(rhs); })
                        {
                            return Unwrap(lhs) = Unwrap(rhs);
                        }
                    }
                    else if constexpr (SafeArithmeticAssignableTo<RhsType, LhsType>)
                    {
                        if constexpr (requires { Unwrap(lhs) = static_cast<LhsType>(Unwrap(rhs)); })
                        {
                            return Unwrap(lhs) = static_cast<LhsType>(Unwrap(rhs));
                        }
                    }
                    hermit::ThrowException(MacroException{});
                }
            };
        }

#define HERMIT_SFINAE_FORWARD_RETURN(...)                                                \
        noexcept(noexcept(__VA_ARGS__)) -> decltype(__VA_ARGS__) { return __VA_ARGS__; }

#define HERMIT_DEFINE_BINARY_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE)                                     \
        namespace operators                                                                           \
        {                                                                                             \
            struct OPERATOR_CODE                                                                            \
            {                                                                                         \
                template<typename LHS, typename RHS>                                                  \
                auto operator()(LHS&& lhs, RHS&& rhs) const                                           \
                HERMIT_SFINAE_FORWARD_RETURN(std::forward<LHS>(lhs) OPERATOR_TOKEN std::forward<RHS>(rhs)) \
            };                                                                                        \
        }

#define HERMIT_DEFINE_PREFIX_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE)                      \
        namespace operators                                                            \
        {                                                                              \
            struct OPERATOR_CODE                                                             \
            {                                                                          \
                template<typename Operand>                                             \
                auto operator()(Operand&& operand) const                               \
                HERMIT_SFINAE_FORWARD_RETURN(OPERATOR_TOKEN std::forward<Operand>(operand)) \
            };                                                                         \
        }

#define HERMIT_DEFINE_SUFFIX_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE)                      \
        namespace operators                                                            \
        {                                                                              \
            struct OPERATOR_CODE                                                             \
            {                                                                          \
                template<typename Operand>                                             \
                auto operator()(Operand&& operand) const                               \
                HERMIT_SFINAE_FORWARD_RETURN(std::forward<Operand>(operand) OPERATOR_TOKEN) \
            };                                                                         \
        }

        template<typename Visitor>
        struct BasicVisit
        {
            template<typename ... Args>
            auto operator()(Args && ... args) const
                HERMIT_SFINAE_FORWARD_RETURN(boost::apply_visitor(Visitor{}, std::forward<Args>(args) ...))
        };

        namespace visitor
        {
            template<typename Operator, typename Trait, bool ZeroCheck>
            struct BasicAssignOperator
            {
                template<typename LHS, typename RHS>
                ValueReference operator ()(LHS& lhs, const RHS& rhs) const
                {
                    using LhsType = hermit::DecayT<LHS>;
                    using RhsType = hermit::DecayT<RHS>;
                    if constexpr (std::is_same_v<LhsType, RhsType> && !std::is_same_v<LhsType, bool>)
                    {
                        if constexpr (requires { Operator{}(Unwrap(lhs), Unwrap(rhs)); })
                        {
                            if constexpr (ZeroCheck)
                            {
                                if (Unwrap(rhs) == RhsType{})
                                {
                                    hermit::ThrowException(MacroException{});
                                }
                            }
                            return Operator{}(Unwrap(lhs), Unwrap(rhs));
                        }
                    }
                    else if constexpr (Trait::template kValue<RhsType, LhsType>)
                    {
                        if constexpr (requires { Operator{}(Unwrap(lhs), static_cast<LhsType>(Unwrap(rhs))); })
                        {
                            return Operator{}(Unwrap(lhs), static_cast<LhsType>(Unwrap(rhs)));
                        }
                    }
                    hermit::ThrowException(MacroException{});
                }
            };
        }

#define HERMIT_DEFINE_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE, TRAIT, ZERO_CHECK)                               \
        HERMIT_DEFINE_BINARY_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE);                                 \
        using OPERATOR_CODE = BasicVisit<visitor::BasicAssignOperator<operators::OPERATOR_CODE, TRAIT, ZERO_CHECK>>;

        HERMIT_DEFINE_FUNCTOR(+=, PlusAssign, LazyIsSafeNonBoolArithmeticAssignableTo, false);
        HERMIT_DEFINE_FUNCTOR(-=, MinusAssign, LazyIsSafeNonBoolArithmeticAssignableTo, false);
        HERMIT_DEFINE_FUNCTOR(*=, MultipliesAssign, LazyIsSafeNonBoolArithmeticAssignableTo, false);
        HERMIT_DEFINE_FUNCTOR(<<=, ShiftLeftAssign, LazyIsSafeNonBoolArithmeticAssignableTo, false);
        HERMIT_DEFINE_FUNCTOR(>>=, ShiftRightAssign, LazyIsSafeNonBoolArithmeticAssignableTo, false);
        HERMIT_DEFINE_FUNCTOR(&=, AndAssign, LazyIsSafeBitwiseAssignableTo, false);
        HERMIT_DEFINE_FUNCTOR(^=, XorAssign, LazyIsSafeBitwiseAssignableTo, false);
        HERMIT_DEFINE_FUNCTOR(|=, OrAssign, LazyIsSafeBitwiseAssignableTo, false);
        HERMIT_DEFINE_FUNCTOR(/=, DividesAssign, LazyIsSafeNonBoolArithmeticAssignableTo, true);
        HERMIT_DEFINE_FUNCTOR(%=, ModulusAssign, LazyIsSafeNonBoolArithmeticAssignableTo, true);
#undef HERMIT_DEFINE_FUNCTOR

        namespace visitor
        {
            template<typename Operator>
            struct BasicBitwiseOperator
            {
                template<typename LHS, typename RHS>
                    requires (UnwrappedBitwiseOperable<LHS>&& UnwrappedBitwiseOperable<RHS>)
                ValueReference operator ()(const LHS& lhs, const RHS& rhs) const
                {
                    return Operator{}(Unwrap(lhs), Unwrap(rhs));
                }

                template<typename LHS, typename RHS>
                    requires (!(UnwrappedBitwiseOperable<LHS>&& UnwrappedBitwiseOperable<RHS>))
                [[noreturn]] ValueReference operator ()(const LHS& lhs, const RHS& rhs) const
                {
                    hermit::ThrowException(MacroException{});
                }
            };

        }

#define HERMIT_DEFINE_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE)                                \
        HERMIT_DEFINE_BINARY_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE);               \
        using OPERATOR_CODE = BasicVisit<visitor::BasicBitwiseOperator<operators::OPERATOR_CODE>>;

        HERMIT_DEFINE_FUNCTOR(| , Or);
        HERMIT_DEFINE_FUNCTOR(^, Xor);
        HERMIT_DEFINE_FUNCTOR(&, And);
        HERMIT_DEFINE_FUNCTOR(<< , ShiftLeft);
        HERMIT_DEFINE_FUNCTOR(>> , ShiftRight);
#undef HERMIT_DEFINE_FUNCTOR

        namespace visitor
        {
            template<typename Operator>
            struct BasicEqualityOperator
            {
                template<typename LHS, typename RHS>
                    requires (UnwrappedSafeEqualityComparableWith<LHS, RHS>)
                ValueReference operator ()(const LHS& lhs, const RHS& rhs) const
                {
                    return Operator{}(Unwrap(lhs), Unwrap(rhs));
                }

                template<typename LHS, typename RHS>
                    requires (!(UnwrappedSafeEqualityComparableWith<LHS, RHS>))
                [[noreturn]] ValueReference operator ()(const LHS& lhs, const RHS& rhs) const
                {
                    hermit::ThrowException(MacroException{});
                }
            };
        }
#define HERMIT_DEFINE_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE)                                 \
        HERMIT_DEFINE_BINARY_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE);                \
        using OPERATOR_CODE = BasicVisit<visitor::BasicEqualityOperator<operators::OPERATOR_CODE>>;

        HERMIT_DEFINE_FUNCTOR(== , Equal);
        HERMIT_DEFINE_FUNCTOR(!= , NotEqual);
#undef HERMIT_DEFINE_FUNCTOR

        namespace visitor
        {
            template<typename Operator>
            struct BasicRelationalOperator
            {
                template<typename LHS, typename RHS>
                    requires (UnwrappedSafeTotallyOrderedWith<LHS, RHS>)
                ValueReference operator ()(const LHS& lhs, const RHS& rhs) const
                {
                    return Operator{}(Unwrap(lhs), Unwrap(rhs));
                }

                template<typename LHS, typename RHS>
                    requires (!(UnwrappedSafeTotallyOrderedWith<LHS, RHS>))
                ValueReference operator ()(const LHS& lhs, const RHS& rhs) const
                {
                    hermit::ThrowException(MacroException{});
                }
            };
        }

#define HERMIT_DEFINE_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE)                                   \
        HERMIT_DEFINE_BINARY_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE);                  \
        using OPERATOR_CODE = BasicVisit<visitor::BasicRelationalOperator<operators::OPERATOR_CODE>>;

        HERMIT_DEFINE_FUNCTOR(< , Less);
        HERMIT_DEFINE_FUNCTOR(> , Greater);
        HERMIT_DEFINE_FUNCTOR(<= , LessEqual);
        HERMIT_DEFINE_FUNCTOR(>= , GreaterEqual);
#undef HERMIT_DEFINE_FUNCTOR

        namespace visitor
        {
            template<typename Operator, bool ZeroCheck>
            struct BasicArithmeticOperator
            {
                template<typename LHS, typename RHS>
                static constexpr bool kOperable
                {
                    requires(const LHS & lhs, const RHS & rhs) { Operator{}(Unwrap(lhs), Unwrap(rhs)); }
                        && !std::same_as<hermit::DecayT<LHS>, bool>
                        && !std::same_as<hermit::DecayT<RHS>, bool>
                };

                template<typename LHS, typename RHS>
                    requires (kOperable<LHS, RHS>)
                ValueReference operator ()(const LHS& lhs, const RHS& rhs) const
                {
                    if constexpr (ZeroCheck)
                    {
                        using RhsType = hermit::DecayT<RHS>;
                        if constexpr (SafeEqualityComparable<RhsType>)
                        {
                            if (Unwrap(rhs) == RhsType{})
                            {
                                hermit::ThrowException(MacroException{});
                            }
                        }
                    }
                    return Operator{}(Unwrap(lhs), Unwrap(rhs));
                }

                template<typename LHS, typename RHS>
                    requires (!kOperable<LHS, RHS>)
                [[noreturn]] ValueReference operator ()(const LHS& lhs, const RHS& rhs) const
                {
                    hermit::ThrowException(MacroException{});
                }
            };
        }

#define HERMIT_DEFINE_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE, ZERO_CHECK)                                   \
        HERMIT_DEFINE_BINARY_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE);                              \
        using OPERATOR_CODE = BasicVisit<visitor::BasicArithmeticOperator<operators::OPERATOR_CODE, ZERO_CHECK>>;

        HERMIT_DEFINE_FUNCTOR(+, Plus, false);
        HERMIT_DEFINE_FUNCTOR(-, Minus, false);
        HERMIT_DEFINE_FUNCTOR(*, Multiplies, false);
        HERMIT_DEFINE_FUNCTOR(/ , Divides, true);
        HERMIT_DEFINE_FUNCTOR(%, Modulus, true);
#undef HERMIT_DEFINE_FUNCTOR

        namespace visitor
        {
            template<typename Operator>
            struct BasicPrefixOperator
            {
                template<typename Operand>
                    requires requires(Operand& operand) { Operator{}(Unwrap(operand)); }
                ValueReference operator ()(Operand& operand) const
                {
                    return Operator{}(Unwrap(operand));
                }

                template<typename Operand>
                    requires (!requires(Operand& operand) { Operator{}(Unwrap(operand)); })
                [[noreturn]] ValueReference operator ()(Operand& operand) const
                {
                    hermit::ThrowException(MacroException{});
                }
            };
        }

#define HERMIT_DEFINE_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE)                               \
        HERMIT_DEFINE_PREFIX_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE);              \
        using OPERATOR_CODE = BasicVisit<visitor::BasicPrefixOperator<operators::OPERATOR_CODE>>;

        HERMIT_DEFINE_FUNCTOR(++, PrefixIncrement);
        HERMIT_DEFINE_FUNCTOR(--, PrefixDecrement);
#undef HERMIT_DEFINE_FUNCTOR

        namespace visitor
        {
            template<typename Operator, typename Trait>
            struct BasicPrefixOperatorWithTrait
            {
                template<typename Operand>
                    requires (Trait::template kValue<hermit::DecayT<Operand>>)
                ValueReference operator ()(const Operand& operand) const
                {
                    return Operator{}(Unwrap(operand));
                }

                template<typename Operand>
                    requires (!(Trait::template kValue<hermit::DecayT<Operand>>))
                [[noreturn]] ValueReference operator ()(const Operand& operand) const
                {
                    hermit::ThrowException(MacroException{});
                }
            };
        }

#define HERMIT_DEFINE_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE, TRAIT)                                \
        HERMIT_DEFINE_PREFIX_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE);                      \
        using OPERATOR_CODE = BasicVisit<visitor::BasicPrefixOperatorWithTrait<operators::OPERATOR_CODE, TRAIT>>;

        HERMIT_DEFINE_FUNCTOR(+, PrefixPlus, LazyIsSafeUnaryArithmetic);
        HERMIT_DEFINE_FUNCTOR(-, PrefixMinus, LazyIsSafeUnaryArithmetic);
        HERMIT_DEFINE_FUNCTOR(!, LogicalNot, LazyIsSafeLogicalNotOperable);
        HERMIT_DEFINE_FUNCTOR(~, BitwiseNot, LazyIsSafeBitwiseNotOperable);
#undef HERMIT_DEFINE_FUNCTOR

        namespace visitor
        {
            template<typename Operator>
            struct BasicSuffixOperator
            {
                template<typename Operand>
                    requires requires(Operand& operand) { Operator{}(Unwrap(operand)); }
                ValueReference operator ()(Operand& operand) const
                {
                    return Operator{}(Unwrap(operand));
                }

                template<typename Operand>
                    requires (!requires(Operand& operand) { Operator{}(Unwrap(operand)); })
                [[noreturn]] ValueReference operator ()(Operand& operand) const
                {
                    hermit::ThrowException(MacroException{});
                }
            };
        }

#define HERMIT_DEFINE_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE)                               \
        HERMIT_DEFINE_SUFFIX_OPERATOR_FUNCTOR(OPERATOR_TOKEN, OPERATOR_CODE);              \
        using OPERATOR_CODE = BasicVisit<visitor::BasicSuffixOperator<operators::OPERATOR_CODE>>;

        HERMIT_DEFINE_FUNCTOR(++, SuffixIncrement);
        HERMIT_DEFINE_FUNCTOR(--, SuffixDecrement);
#undef HERMIT_DEFINE_FUNCTOR

#undef HERMIT_DEFINE_TRAIT_V
#undef HERMIT_DEFINE_TRAIT_T
#undef HERMIT_DEFINE_DECAYED_CONCEPT_FROM_CONCEPT
#undef HERMIT_DEFINE_UNWRAPPED_CONCEPT_FROM_CONCEPT
#undef HERMIT_DEFINE_IS_TRAIT_FROM_CONCEPT_
#undef HERMIT_DEFINE_IS_TRAIT_FROM_CONCEPT
#undef HERMIT_DEFINE_LAZY_IS_TRAIT_FROM_IS_TRAIT
#undef HERMIT_DEFINE_FROM_CONCEPT_1
#undef HERMIT_DEFINE_FROM_CONCEPT_2
#undef HERMIT_SFINAE_FORWARD_RETURN
#undef HERMIT_DEFINE_BINARY_OPERATOR_FUNCTOR
#undef HERMIT_DEFINE_PREFIX_OPERATOR_FUNCTOR
#undef HERMIT_DEFINE_SUFFIX_OPERATOR_FUNCTOR

        template<typename Result>
        struct StaticCast
        {
            template<typename A>
            Result operator ()(const A& a) const
            {
                return boost::apply_visitor(visitor::StaticCast<Result>{}, a);
            }
        };

        template<typename ForwardIterator, typename Evaluator, typename BinaryOperator, typename ... Args>
        decltype(auto) AccumulateExpression(ForwardIterator first, ForwardIterator last, Evaluator evaluator, BinaryOperator binary_operator, Args && ... args)
        {
            if (first == last)
            {
                hermit::ThrowException(LogicError{});
            }
            auto accumulated{ evaluator(*first, std::forward<Args>(args) ...) };
            ++first;
            if (first == last)
            {
                return accumulated;
            }
            for (; first != last; ++first)
            {
                accumulated = binary_operator(accumulated, evaluator(*first, std::forward<Args>(args) ...));
            }
            return accumulated;
        }

        struct EvaluationVisitor
        {
            EvaluationVisitor(const Config& cfg, Context& ctx)
                : cfg{ cfg }
                , ctx{ ctx }
            {
            }

            EvaluationVisitor(const EvaluationVisitor&) = default;
            EvaluationVisitor(EvaluationVisitor&&) = default;

            const Config& cfg;
            Context& ctx;
        };

        struct NodeVisitor
            : EvaluationVisitor
            , boost::static_visitor<std::string>
        {
            NodeVisitor(const Config& cfg, Context& ctx)
                : EvaluationVisitor{ cfg, ctx }
                , boost::static_visitor<std::string>{}
            {
            }

            std::string operator()(const std::string& str) const;
            std::string operator()(const Placeholder& value) const;
        };

        struct AssignmentExpressionVisitor
            : boost::static_visitor<ValueReference>
        {
            const Config& cfg; Context& ctx;
            AssignmentExpressionVisitor(const Config& cfg, Context& ctx) : cfg{ cfg }, ctx{ ctx } {}

            ValueReference operator()(const AssignmentExpressionNode& expr) const;
            ValueReference operator()(const ConditionalExpression& expr) const;
            ValueReference operator()(const AssignmentExpression& expr) const;
        };

        struct ConditionalExpressionVisitor
            : EvaluationVisitor
            , boost::static_visitor<ValueReference>
        {
            ConditionalExpressionVisitor(const Config& cfg, Context& ctx)
                : EvaluationVisitor{ cfg, ctx }
                , boost::static_visitor<ValueReference>{}
            {
            }

            ValueReference operator()(const ConditionalExpressionNode& value) const;
            ValueReference operator()(const LogicalOrExpression& value) const;
        };

        struct PrefixExpressionVisitor
            : EvaluationVisitor
            , boost::static_visitor<ValueReference>
        {
            PrefixExpressionVisitor(const Config& cfg, Context& ctx)
                : EvaluationVisitor{ cfg, ctx }
                , boost::static_visitor<ValueReference>{}
            {
            }

            ValueReference operator()(const PrefixExpressionNode& expr) const;
            ValueReference operator()(const SuffixExpression& expr) const;
            ValueReference operator()(const PrefixExpression& expr) const;
        };

        struct ParenthesesExpressionVisitor
            : EvaluationVisitor
            , boost::static_visitor<ValueReference>
        {
            ParenthesesExpressionVisitor(const Config& cfg, Context& ctx)
                : EvaluationVisitor{ cfg, ctx }
                , boost::static_visitor<ValueReference>{}
            {
            }

            ValueReference operator()(const MacroExpression& expr) const;
            ValueReference operator()(const Expression& expr) const;
        };

        struct PrimaryVisitor
            : EvaluationVisitor
            , boost::static_visitor<ValueReference>
        {
            PrimaryVisitor(const Config& cfg, Context& ctx)
                : EvaluationVisitor{ cfg, ctx }
                , boost::static_visitor<ValueReference>{}
            {
            }

            ValueReference operator()(const Variable& variable) const;
            ValueReference operator()(const Value& value) const;
        };

        struct MacroExpressionVisitor
            : EvaluationVisitor
            , boost::static_visitor<ValueReference>
        {
            MacroExpressionVisitor(const Config& cfg, Context& ctx)
                : EvaluationVisitor{ cfg, ctx }
                , boost::static_visitor<ValueReference>{}
            {
            }

            ValueReference operator()(const MacroExpressionNode& expr) const;
            ValueReference operator()(const Primary& primary) const;
        };

        struct ValueAsReferenceToValueReferenceVisitor
            : boost::static_visitor<ValueReference>
        {
            ValueAsReferenceToValueReferenceVisitor() {}

            template<typename T>
            ValueReference operator()(T& value) const
            {
                return std::ref(value);
            }
        };

        struct ValueAsValueToValueReferenceVisitor
            : boost::static_visitor<ValueReference>
        {
            ValueAsValueToValueReferenceVisitor() {}

            template<typename T>
            ValueReference operator()(const T& value) const
            {
                return value;
            }
        };

        struct ValueReferenceToValueVisitor
            : boost::static_visitor<Value>
        {
            template<typename T>
            Value operator()(const T& value_reference) const
            {
                return Unwrap(value_reference);
            }

            [[noreturn]] Value operator()(const UndefinedVariable& undefined_variable) const
            {
                hermit::ThrowException(MacroException{} << error_info::Description{ "Undefined variable" });
            }
        };
    } // namespace parser
}


#endif // HERMIT_PARSER_VISITOR_IMPL_HPP
