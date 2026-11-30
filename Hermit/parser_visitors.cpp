#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "parser_visitor_impl.hpp"
#include "parser_evaluation_internal.hpp"
#include "builtin.hpp"
#include "Config.hpp"
#include "log.hpp"

namespace hermit::parser
{
    namespace
    {
        constexpr std::size_t maximum_statement_loop_iterations{ 10'000 };

        struct StatementEvaluationVisitor : boost::static_visitor<void>
        {
            StatementEvaluationVisitor(const Config& cfg, Context& ctx, std::size_t& remaining_loop_iterations)
                : cfg{ cfg }
                , ctx{ ctx }
                , remaining_loop_iterations{ remaining_loop_iterations }
            {
            }

            const Config& cfg;
            Context& ctx;
            std::size_t& remaining_loop_iterations;

            void operator()(const ExpressionStatement& statement) const
            {
                EvaluateExpression(statement.expression, cfg, ctx);
            }

            void operator()(const AssignmentStatement& statement) const
            {
                EvaluateAssignmentExpression(statement.expression, cfg, ctx);
            }

            void operator()(const SimpleAssignmentStatement& statement) const
            {
                ValueReference lhs{ UndefinedVariable{ statement.name } };
                if (Value* value{ ctx.get(statement.name) })
                {
                    lhs = ValueAsReferenceToValueReference(*value);
                }
                const ValueReference rhs{ EvaluateAssignmentExpression(statement.expression, cfg, ctx) };
                ApplyAssignmentOperator(statement.operator_, lhs, rhs, ctx);
            }

            void operator()(const CompoundStatement& statement) const
            {
                for (const Statement& child : statement.statements)
                {
                    boost::apply_visitor(*this, child);
                }
            }

            void operator()(const IfStatement& statement) const
            {
                const ValueReference condition{ EvaluateExpression(statement.condition, cfg, ctx) };
                if (StaticCast<bool>{}(condition))
                {
                    boost::apply_visitor(*this, statement.statement);
                }
                else if (statement.else_statement)
                {
                    boost::apply_visitor(*this, *statement.else_statement);
                }
            }

            void operator()(const WhileStatement& statement) const
            {
                while (StaticCast<bool>{}(EvaluateExpression(statement.condition, cfg, ctx)))
                {
                    if (remaining_loop_iterations == 0U)
                    {
                        hermit::ThrowException(MacroException{} << error_info::Description{ "Statement loop iteration budget exceeded" });
                    }
                    --remaining_loop_iterations;
                    boost::apply_visitor(*this, statement.statement);
                }
            }
        };
    }

    ValueReference Assign::operator()(ValueReference& lhs, const ValueReference& rhs) const
    {
        return boost::apply_visitor(visitor::AssignOperator{ ctx_ }, lhs, rhs);
    }

    std::string NodeVisitor::operator()(const std::string& str) const
    {
        return str;
    }

    std::string NodeVisitor::operator()(const Placeholder& value) const
    {
        try
        {
#if defined(HERMIT_ENABLE_EXPERIMENTAL_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_EXPRESSION_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_ASSIGNMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_ASSIGNMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_IF_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_WHILE_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_INCREMENT_DECREMENT)
            const auto* statements{ boost::get<std::vector<Statement>>(&value.content) };
            if (statements != nullptr)
            {
                std::size_t remaining_loop_iterations{ maximum_statement_loop_iterations };
                for (const Statement& statement : *statements)
                {
                    boost::apply_visitor(StatementEvaluationVisitor{ cfg, ctx, remaining_loop_iterations }, statement);
                }
                return std::string{};
            }
#endif
            const auto* expression{ boost::get<Expression>(&value.content) };
            const std::string evaluated{ expression
                ? ValueReferenceToString(EvaluateExpression(*expression, cfg, ctx))
                : std::string{} };
            HERMIT_LOG(trace) << "Placeholder evaluated (" << evaluated << ")";
            return evaluated;
        }
        catch (const MacroException&)
        {
            HERMIT_LOG(warning) << "Placeholder evaluation failed";
            return std::string{};
        }
    }




    ValueReference AssignmentExpressionVisitor::operator()(const AssignmentExpressionNode& expr) const { return EvaluateAssignmentExpressionNode(expr, cfg, ctx); }
    ValueReference AssignmentExpressionVisitor::operator()(const ConditionalExpression& expr) const { return EvaluateConditionalExpression(expr, cfg, ctx); }
    ValueReference AssignmentExpressionVisitor::operator()(const AssignmentExpression& expr) const { return EvaluateAssignmentExpression(expr, cfg, ctx); }

    ValueReference ConditionalExpressionVisitor::operator()(const ConditionalExpressionNode& value) const
    {
        const ValueReference evaluated_condition{ EvaluateLogicalOrExpression(value.condition, cfg, ctx) };
        if (StaticCast<bool>{}(evaluated_condition))
        {
            return EvaluateExpression(value.then_expr.get(), cfg, ctx);
        }
        return EvaluateConditionalExpression(value.else_expr, cfg, ctx);
    }

    ValueReference ConditionalExpressionVisitor::operator()(const LogicalOrExpression& value) const { return EvaluateLogicalOrExpression(value, cfg, ctx); }
    ValueReference PrefixExpressionVisitor::operator()(const PrefixExpressionNode& expr) const { return EvaluatePrefixExpressionNode(expr, cfg, ctx); }
    ValueReference PrefixExpressionVisitor::operator()(const SuffixExpression& expr) const { return EvaluateSuffixExpression(expr, cfg, ctx); }
    ValueReference PrefixExpressionVisitor::operator()(const PrefixExpression& expr) const { return EvaluatePrefixExpression(expr, cfg, ctx); }
    ValueReference ParenthesesExpressionVisitor::operator()(const MacroExpression& expr) const { return EvaluateMacroExpression(expr, cfg, ctx); }
    ValueReference ParenthesesExpressionVisitor::operator()(const Expression& expr) const { return EvaluateExpression(expr, cfg, ctx); }
    ValueReference PrimaryVisitor::operator()(const Variable& variable) const { return EvaluateVariable(variable, cfg, ctx); }
    ValueReference PrimaryVisitor::operator()(const Value& value) const { return value; }
    ValueReference MacroExpressionVisitor::operator()(const MacroExpressionNode& expr) const { return EvaluateMacroExpressionNode(expr, cfg, ctx); }
    ValueReference MacroExpressionVisitor::operator()(const Primary& primary) const { return EvaluatePrimary(primary, cfg, ctx); }
        std::string EvaluateAst(const AbstractSyntaxTree& abstract_syntax_tree, const Config& cfg, Context& ctx)
        {
            std::string result;
            for (const Node& node : abstract_syntax_tree)
            {
                result += boost::apply_visitor(NodeVisitor{ cfg, ctx }, node);
            }
            return result;
        }


        ValueReference EvaluateExpression(const Expression& expr, const Config& cfg, Context& ctx)
        {
            if (expr.empty())
            {
                hermit::ThrowException(MacroException{});
            }
            ValueReference last{};
            for (const AssignmentExpression& assignment_expression : expr)
            {
                last = EvaluateAssignmentExpression(assignment_expression, cfg, ctx);
            }
            return last;
        }

        ValueReference EvaluateAssignmentExpression(const AssignmentExpression& expr, const Config& cfg, Context& ctx)
        {
            return boost::apply_visitor(AssignmentExpressionVisitor{ cfg, ctx }, expr);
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

        ValueReference EvaluateParenthesesExpression(const ParenthesesExpression& expr, const Config& cfg, Context& ctx)
        {
            return boost::apply_visitor(ParenthesesExpressionVisitor{ cfg, ctx }, expr);
        }

        ValueReference EvaluateMacroExpression(const MacroExpression& expr, const Config& cfg, Context& ctx)
        {
            return boost::apply_visitor(MacroExpressionVisitor{ cfg, ctx }, expr);
        }

        ValueReference EvaluateMacroExpressionNode(const MacroExpressionNode& expr, const Config& cfg, Context& ctx)
        {
            std::vector<Value> evaluated_args;
            for (const AssignmentExpression& arg : expr.arguments)
            {
                const ValueReference evaluated_arg{ EvaluateAssignmentExpression(arg, cfg, ctx) };
                evaluated_args.push_back(ValueReferenceToValue(evaluated_arg));
            }

            if (const std::optional<builtin::Macro> macro{ builtin::GetMacro(expr.name) }; macro)
            {
                try
                {
                    Value evaluated{ (*macro)({ evaluated_args, cfg, ctx }) };
                    HERMIT_LOG(trace) << "Macro evaluated (" << expr.name << " => " << ValueToString(evaluated) << ")";
                    return ValueAsValueToValueReference(evaluated);
                }
                catch (const boost::exception&)
                {
                    HERMIT_LOG(warning) << "Evaluation failed (" << expr.name << ")";
                    ThrowNestedException(MacroException{});
                }
            }

            HERMIT_LOG(warning) << "Macro not found (" << expr.name << ")";
            hermit::ThrowException(MacroException{});
        }

        ValueReference EvaluatePrimary(const Primary& primary, const Config& cfg, Context& ctx)
        {
            return boost::apply_visitor(PrimaryVisitor{ cfg, ctx }, primary);
        }

        ValueReference EvaluateVariable(const Variable& variable, const Config& cfg, Context& ctx)
        {
            if (Value* variable_value_ptr{ ctx.get(variable.name) }; variable_value_ptr)
            {
                HERMIT_LOG(trace) << "Variable found (" << variable.name << "=" << ValueToString(*variable_value_ptr) << ")";
                return ValueAsReferenceToValueReference(*variable_value_ptr);
            }
            HERMIT_LOG(trace) << "Variable not found (" << variable.name << ")";
            return UndefinedVariable{ variable.name };
        }

        ValueReference ValueAsReferenceToValueReference(Value& value)
        {
            return boost::apply_visitor(ValueAsReferenceToValueReferenceVisitor{}, value);
        }

        ValueReference ValueAsValueToValueReference(const Value& value)
        {
            return boost::apply_visitor(ValueAsValueToValueReferenceVisitor{}, value);
        }

        Value ValueReferenceToValue(const ValueReference& value_reference)
        {
            return boost::apply_visitor(ValueReferenceToValueVisitor(), value_reference);
        }

}
