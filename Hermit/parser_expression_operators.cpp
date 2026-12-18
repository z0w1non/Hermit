#include <limits>
#include <vector>

#include "parser_visitor_impl.hpp"
#include "parser_evaluation_internal.hpp"

namespace hermit::parser
{
    ValueReference Assign::operator()(ValueReference& lhs, const ValueReference& rhs) const
    {
        return boost::apply_visitor(visitor::AssignOperator{ ctx_ }, lhs, rhs);
    }

    bool EvaluateCondition(const ValueReference& value)
    {
        return StaticCast<bool>{}(value);
    }

    ValueReference ApplyAssignmentOperator(AssignmentOperator operator_, ValueReference& lhs, const ValueReference& rhs, Context& ctx)
    {
        switch (operator_)
        {
        case AssignmentOperator::kAssign:
            Assign{ ctx }(lhs, rhs);
            break;
        case AssignmentOperator::kPlusAssign:
            PlusAssign{}(lhs, rhs);
            break;
        case AssignmentOperator::kMinusAssign:
            MinusAssign{}(lhs, rhs);
            break;
        case AssignmentOperator::kMultipliesAssign:
            MultipliesAssign{}(lhs, rhs);
            break;
        case AssignmentOperator::kDividesAssign:
            DividesAssign{}(lhs, rhs);
            break;
        case AssignmentOperator::kModulusAssign:
            ModulusAssign{}(lhs, rhs);
            break;
        case AssignmentOperator::kShiftLeftAssign:
            ShiftLeftAssign{}(lhs, rhs);
            break;
        case AssignmentOperator::kShiftRightAssign:
            ShiftRightAssign{}(lhs, rhs);
            break;
        case AssignmentOperator::kAndAssign:
            AndAssign{}(lhs, rhs);
            break;
        case AssignmentOperator::kXorAssign:
            XorAssign{}(lhs, rhs);
            break;
        case AssignmentOperator::kOrAssign:
            OrAssign{}(lhs, rhs);
            break;
        default:
            hermit::ThrowException(LogicError{});
        }

        return lhs;
    }

    ValueReference EvaluateAssignmentExpressionNode(const AssignmentExpressionNode& expr, const Config& cfg, Context& ctx)
    {
        ValueReference lhs{ EvaluateConditionalExpression(expr.lhs, cfg, ctx) };
        const ValueReference rhs{ EvaluateAssignmentExpression(expr.rhs, cfg, ctx) };
        return ApplyAssignmentOperator(expr.operator_, lhs, rhs, ctx);
    }

    ValueReference EvaluateConditionalExpression(const ConditionalExpression& expr, const Config& cfg, Context& ctx)
    {
        return boost::apply_visitor(ConditionalExpressionVisitor{ cfg, ctx }, expr);
    }

    ValueReference EvaluateLogicalOrExpression(const LogicalOrExpression& expr, const Config& cfg, Context& ctx)
    {
        if (expr.empty())
        {
            hermit::ThrowException(LogicError{});
        }
        ValueReference lhs{ EvaluateLogicalAndExpression(expr.front(), cfg, ctx) };
        if (expr.size() == 1)
        {
            return lhs;
        }
        if (StaticCast<bool>{}(lhs))
        {
            return true;
        }
        for (std::vector<LogicalAndExpression>::const_iterator iter{ expr.begin() + 1 }; iter != expr.end(); ++iter)
        {
            const auto& rhs = *iter;
            lhs = EvaluateLogicalAndExpression(rhs, cfg, ctx);
            if (StaticCast<bool>{}(lhs))
            {
                return true;
            }
        }
        return false;
    }

    ValueReference EvaluateLogicalAndExpression(const LogicalAndExpression& expr, const Config& cfg, Context& ctx)
    {
        if (expr.empty())
        {
            hermit::ThrowException(LogicError{});
        }
        ValueReference lhs{ EvaluateOrExpression(expr.front(), cfg, ctx) };
        if (expr.size() == 1)
        {
            return lhs;
        }
        if (!StaticCast<bool>{}(lhs))
        {
            return false;
        }
        for (std::vector<OrExpression>::const_iterator iter{ expr.begin() + 1 }; iter != expr.end(); ++iter)
        {
            const OrExpression& rhs = *iter;
            lhs = EvaluateOrExpression(rhs, cfg, ctx);
            if (!StaticCast<bool>{}(lhs))
            {
                return false;
            }
        }
        return true;
    }

    ValueReference EvaluateOrExpression(const OrExpression& expr, const Config& cfg, Context& ctx)
    {
        return AccumulateExpression(expr.begin(), expr.end(), EvaluateXorExpression, Or{}, cfg, ctx);
    }

    ValueReference EvaluateXorExpression(const XorExpression& expr, const Config& cfg, Context& ctx)
    {
        return AccumulateExpression(expr.begin(), expr.end(), EvaluateAndExpression, Xor{}, cfg, ctx);
    }

    ValueReference EvaluateAndExpression(const AndExpression& expr, const Config& cfg, Context& ctx)
    {
        return AccumulateExpression(expr.begin(), expr.end(), EvaluateEqualityExpression, And{}, cfg, ctx);
    }

    ValueReference EvaluateEqualityExpression(const EqualityExpression& expr, const Config& cfg, Context& ctx)
    {
        ValueReference lhs{ EvaluateRelationalExpression(expr.first, cfg, ctx) };
        for (const auto& [operator_, operand] : expr.rest)
        {
            const ValueReference rhs{ EvaluateRelationalExpression(operand, cfg, ctx) };
            switch (operator_)
            {
            case EqualityOperator::kEqual:
                lhs = Equal{}(lhs, rhs);
                break;
            case EqualityOperator::kNotEqual:
                lhs = NotEqual{}(lhs, rhs);
                break;
            default:
                hermit::ThrowException(LogicError{});
            }
        }
        return lhs;
    }

    ValueReference EvaluateRelationalExpression(const RelationalExpression& expr, const Config& cfg, Context& ctx)
    {
        ValueReference lhs{ EvaluateShiftExpression(expr.first, cfg, ctx) };
        for (const auto& [operator_, operand] : expr.rest)
        {
            const ValueReference rhs{ EvaluateShiftExpression(operand, cfg, ctx) };
            switch (operator_)
            {
            case RelationalOperator::kLess:
                lhs = Less{}(lhs, rhs);
                break;
            case RelationalOperator::kGreater:
                lhs = Greater{}(lhs, rhs);
                break;
            case RelationalOperator::kLessEqual:
                lhs = LessEqual{}(lhs, rhs);
                break;
            case RelationalOperator::kGreaterEqual:
                lhs = GreaterEqual{}(lhs, rhs);
                break;
            default:
                hermit::ThrowException(LogicError{});
            }
        }
        return lhs;
    }

    ValueReference EvaluateShiftExpression(const ShiftExpression& expr, const Config& cfg, Context& ctx)
    {
        ValueReference lhs{ EvaluateAdditiveExpression(expr.first, cfg, ctx) };
        for (const auto& [operator_, operand] : expr.rest)
        {
            const ValueReference rhs{ EvaluateAdditiveExpression(operand, cfg, ctx) };
            switch (operator_)
            {
            case ShiftOperator::kShiftLeft:
                lhs = ShiftLeft{}(lhs, rhs);
                break;
            case ShiftOperator::kShiftRight:
                lhs = ShiftRight{}(lhs, rhs);
                break;
            default:
                hermit::ThrowException(LogicError{});
            }
        }
        return lhs;
    }

    ValueReference EvaluateAdditiveExpression(const AdditiveExpression& expr, const Config& cfg, Context& ctx)
    {
        ValueReference lhs{ EvaluateMultiplicativeExpression(expr.first, cfg, ctx) };
        for (const auto& [operator_, operand] : expr.rest)
        {
            const ValueReference rhs{ EvaluateMultiplicativeExpression(operand, cfg, ctx) };
            switch (operator_)
            {
            case AdditiveOperator::kPlus:
                // Only mutate an owned temporary. References can point into the context.
                if (auto* text = boost::get<std::string>(&lhs))
                {
                    if (const auto* value = boost::get<std::string>(&rhs))
                    {
                        text->append(*value);
                        break;
                    }
                    if (const auto* value = boost::get<std::reference_wrapper<std::string>>(&rhs))
                    {
                        text->append(value->get());
                        break;
                    }
                    if (const auto* value = boost::get<char>(&rhs))
                    {
                        text->push_back(*value);
                        break;
                    }
                    if (const auto* value = boost::get<std::reference_wrapper<char>>(&rhs))
                    {
                        text->push_back(value->get());
                        break;
                    }
                }
                lhs = Plus{}(lhs, rhs);
                break;
            case AdditiveOperator::kMinus:
                lhs = Minus{}(lhs, rhs);
                break;
            default:
                hermit::ThrowException(LogicError{});
            }
        }
        return lhs;
    }

    ValueReference EvaluateMultiplicativeExpression(const MultiplicativeExpression& expr, const Config& cfg, Context& ctx)
    {
        ValueReference lhs{ EvaluatePrefixExpression(expr.first, cfg, ctx) };
        for (const auto& [operator_, operand] : expr.rest)
        {
            const ValueReference rhs{ EvaluatePrefixExpression(operand, cfg, ctx) };
            switch (operator_)
            {
            case MultiplicativeOperator::kMultiplies:
                lhs = Multiplies{}(lhs, rhs);
                break;
            case MultiplicativeOperator::kDivides:
                lhs = Divides{}(lhs, rhs);
                break;
            case MultiplicativeOperator::kModulus:
                lhs = Modulus{}(lhs, rhs);
                break;
            default:
                hermit::ThrowException(LogicError{});
            }
        }
        return lhs;
    }

    ValueReference EvaluatePrefixExpression(const PrefixExpression& expr, const Config& cfg, Context& ctx)
    {
        return boost::apply_visitor(PrefixExpressionVisitor{ cfg, ctx }, expr);
    }

    ValueReference EvaluatePrefixExpressionNode(const PrefixExpressionNode& expr, const Config& cfg, Context& ctx)
    {
        switch (expr.operator_)
        {
        case PrefixOperator::kPrefixIncrement:
        case PrefixOperator::kPrefixDecrement:
        {
            const PrefixExpression& target{ expr.operand.get() };
            const SuffixExpression* suffix{ boost::get<SuffixExpression>(&target) };
            const MacroExpression* macro{ suffix && suffix->operators.empty() ? boost::get<MacroExpression>(&suffix->operand) : nullptr };
            const Primary* primary{ macro ? boost::get<Primary>(macro) : nullptr };
            const Variable* variable{ primary ? boost::get<Variable>(primary) : nullptr };
            Value* value{ variable ? ctx.get(variable->name) : nullptr };
            int* integer{ value ? boost::get<int>(value) : nullptr };
            if (integer == nullptr
                || (expr.operator_ == PrefixOperator::kPrefixIncrement && *integer == (std::numeric_limits<int>::max)())
                || (expr.operator_ == PrefixOperator::kPrefixDecrement && *integer == (std::numeric_limits<int>::min)()))
            {
                hermit::ThrowException(MacroException{});
            }
            *integer += expr.operator_ == PrefixOperator::kPrefixIncrement ? 1 : -1;
            return *integer;
        }
        case PrefixOperator::kPrefixPlus:
        {
            ValueReference operand{ EvaluatePrefixExpression(expr.operand.get(), cfg, ctx) };
            return PrefixPlus{}(operand);
        }
        case PrefixOperator::kPrefixMinus:
        {
            ValueReference operand{ EvaluatePrefixExpression(expr.operand.get(), cfg, ctx) };
            return PrefixMinus{}(operand);
        }
        case PrefixOperator::kLogicalNot:
        {
            ValueReference operand{ EvaluatePrefixExpression(expr.operand.get(), cfg, ctx) };
            return LogicalNot{}(operand);
        }
        case PrefixOperator::kBitwiseNot:
        {
            ValueReference operand{ EvaluatePrefixExpression(expr.operand.get(), cfg, ctx) };
            return BitwiseNot{}(operand);
        }
        default:
            hermit::ThrowException(LogicError{});
        }
    }

    ValueReference EvaluateSuffixExpression(const SuffixExpression& expr, const Config& cfg, Context& ctx)
    {
        if (!expr.operators.empty())
        {
            if (expr.operators.size() != 1U)
            {
                hermit::ThrowException(MacroException{});
            }
            const MacroExpression* macro{ boost::get<MacroExpression>(&expr.operand) };
            const Primary* primary{ macro ? boost::get<Primary>(macro) : nullptr };
            const Variable* variable{ primary ? boost::get<Variable>(primary) : nullptr };
            Value* value{ variable ? ctx.get(variable->name) : nullptr };
            int* integer{ value ? boost::get<int>(value) : nullptr };
            const SuffixOperator operator_{ expr.operators.front() };
            if (integer == nullptr
                || (operator_ == SuffixOperator::kSuffixIncrement && *integer == (std::numeric_limits<int>::max)())
                || (operator_ == SuffixOperator::kSuffixDecrement && *integer == (std::numeric_limits<int>::min)()))
            {
                hermit::ThrowException(MacroException{});
            }
            const int previous_value{ *integer };
            *integer += operator_ == SuffixOperator::kSuffixIncrement ? 1 : -1;
            return previous_value;
        }
        ValueReference operand{ EvaluateParenthesesExpression(expr.operand, cfg, ctx) };
        return operand;
    }


} // namespace hermit::parser
