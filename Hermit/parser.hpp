#ifndef HERMIT_PARSER_HPP
#define HERMIT_PARSER_HPP

#include <memory>

#include "parser_types.hpp"

namespace hermit
{
    struct Config;

    namespace parser
    {
        struct Assign
        {
            Context& ctx_;
            explicit Assign(Context& ctx) : ctx_{ ctx } {}
            ValueReference operator()(ValueReference& lhs, const ValueReference& rhs) const;
        };

        struct GrammarHandle
        {
            std::shared_ptr<void> storage_;
        };

        GrammarHandle MakeGrammarHandle();

        AbstractSyntaxTree Parse(std::string_view input, const Config& cfg, Context& ctx);
        AbstractSyntaxTree Parse(std::string_view input, const Config& cfg, const GrammarHandle& handle, Context& ctx);

        std::string EvaluateRecursive(std::string input, const Config& cfg, unsigned int max_depth, Context& ctx);
        std::string Evaluate(std::string_view input, const Config& cfg, Context& ctx);
        std::string Evaluate(std::string_view input, const Config& cfg, const GrammarHandle& handle, Context& ctx);

        ValueReference EvaluateExpression(const Expression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateAssignmentExpression(const AssignmentExpression& expr, const Config& cfg, Context& ctx);
        ValueReference ApplyAssignmentOperator(AssignmentOperator operator_, ValueReference& lhs, const ValueReference& rhs, Context& ctx);
        ValueReference EvaluateAssignmentExpressionNode(const AssignmentExpressionNode& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateConditionalExpression(const ConditionalExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateLogicalOrExpression(const LogicalOrExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateLogicalAndExpression(const LogicalAndExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateOrExpression(const OrExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateXorExpression(const XorExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateAndExpression(const AndExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateEqualityExpression(const EqualityExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateRelationalExpression(const RelationalExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateShiftExpression(const ShiftExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateAdditiveExpression(const AdditiveExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateMultiplicativeExpression(const MultiplicativeExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluatePrefixExpression(const PrefixExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluatePrefixExpressionNode(const PrefixExpressionNode& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateSuffixExpression(const SuffixExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateParenthesesExpression(const ParenthesesExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateMacroExpression(const MacroExpression& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluateMacroExpressionNode(const MacroExpressionNode& expr, const Config& cfg, Context& ctx);
        ValueReference EvaluatePrimary(const Primary& primary, const Config& cfg, Context& ctx);
        ValueReference EvaluateVariable(const Variable& symbol, const Config& cfg, Context& ctx);
        ValueReference ValueAsReferenceToValueReference(Value& value);
        ValueReference ValueAsValueToValueReference(const Value& value);

        Value ValueReferenceToValue(const ValueReference& value_reference);
    } // namespace parser
}

#endif
