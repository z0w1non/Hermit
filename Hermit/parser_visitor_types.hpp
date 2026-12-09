#ifndef HERMIT_PARSER_VISITOR_TYPES_HPP
#define HERMIT_PARSER_VISITOR_TYPES_HPP

#include "parser.hpp"
#include "templates_core.hpp"

namespace hermit::parser
{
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
} // namespace hermit::parser

#endif // HERMIT_PARSER_VISITOR_TYPES_HPP
