#include <optional>
#include <string>

#include "parser_visitor_types.hpp"
#include "parser_evaluation_internal.hpp"
#include "builtin.hpp"
#include "log.hpp"

namespace hermit::parser
{
    std::string NodeVisitor::operator()(const std::string& str) const
    {
        return str;
    }

    std::string NodeVisitor::operator()(const Placeholder& value) const
    {
        try
        {
            const auto* expression{ boost::get<Expression>(&value.content) };
            const std::string evaluated{ ValueReferenceToString(EvaluateExpression(*expression, cfg, ctx)) };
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
        if (EvaluateCondition(evaluated_condition))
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
