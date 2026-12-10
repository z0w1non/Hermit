#ifndef HERMIT_PARSER_TYPES_HPP
#define HERMIT_PARSER_TYPES_HPP

#include <string>
#include <vector>
#include <boost/optional.hpp>
#include <boost/variant.hpp>
#include <boost/variant/recursive_variant.hpp>
#include <boost/fusion/include/adapt_struct.hpp>
#include "context.hpp"

namespace hermit
{
    namespace parser
    {
        enum class AssignmentOperator
        {
            kAssign,             // =
            kPlusAssign,        // +=
            kMinusAssign,       // -=
            kMultipliesAssign,  // *=
            kDividesAssign,     // /=
            kModulusAssign,     // %=
            kShiftLeftAssign,  // <<=
            kShiftRightAssign, // >>=
            kAndAssign,         // &=
            kXorAssign,         // ^=
            kOrAssign           // |=
        };

        enum class EqualityOperator
        {
            kEqual,    // ==
            kNotEqual // !=
        };

        enum class RelationalOperator
        {
            kLess,         // <
            kGreater,      // >
            kLessEqual,   // <=
            kGreaterEqual // >=
        };

        enum class ShiftOperator
        {
            kShiftLeft, // <<
            kShiftRight // >>
        };

        enum class AdditiveOperator
        {
            kPlus, // +
            kMinus // -
        };

        enum class MultiplicativeOperator
        {
            kMultiplies, // *
            kDivides,    // /
            kModulus     // %
        };

        enum class PrefixOperator
        {
            kPrefixIncrement, // ++a
            kPrefixDecrement, // --a
            kPrefixPlus,      // +a
            kPrefixMinus,     // -a
            kLogicalNot,      // !
            kBitwiseNot       // ~
        };

        enum class SuffixOperator
        {
            kSuffixIncrement, // ++
            kSuffixDecrement  // --
        };

        struct Variable
        {
            std::string name;
        };
        using Primary = boost::variant<Value, Variable>;

        template<typename Operand, typename Operator>
        struct OperatorOperandPair
        {
            using OperandType = Operand;
            using OperatorType = Operator;
            OperatorType operator_;
            OperandType operand;
        };

        template<typename LowerExpression, typename Operator>
        struct BasicBinaryExpression
        {
            using LowerExpressionType = LowerExpression;
            using OperatorType = Operator;
            LowerExpressionType first;
            std::vector<OperatorOperandPair<LowerExpressionType, OperatorType>> rest;
        };

        struct MacroExpressionNode;
        using MacroExpression = boost::variant<Primary, boost::recursive_wrapper<MacroExpressionNode>>;
        struct Expression;
        using ParenthesesExpression = boost::variant<MacroExpression, boost::recursive_wrapper<Expression>>;

        struct SuffixExpression
        {
            ParenthesesExpression operand;
            std::vector<SuffixOperator> operators;
        };

        struct PrefixExpressionNode;
        using PrefixExpression = boost::make_recursive_variant<SuffixExpression, PrefixExpressionNode, boost::recursive_variant_>::type;
        struct PrefixExpressionNode
        {
            PrefixOperator operator_;
            boost::recursive_wrapper<PrefixExpression> operand;
        };

        using MultiplicativeExpression = BasicBinaryExpression<PrefixExpression, MultiplicativeOperator>;
        using AdditiveExpression = BasicBinaryExpression<MultiplicativeExpression, AdditiveOperator>;
        using ShiftExpression = BasicBinaryExpression<AdditiveExpression, ShiftOperator>;
        using RelationalExpression = BasicBinaryExpression<ShiftExpression, RelationalOperator>;
        using EqualityExpression = BasicBinaryExpression<RelationalExpression, EqualityOperator>;
        using AndExpression = std::vector<EqualityExpression>;
        using XorExpression = std::vector<AndExpression>;
        using OrExpression = std::vector<XorExpression>;
        using LogicalAndExpression = std::vector<OrExpression>;
        using LogicalOrExpression = std::vector<LogicalAndExpression>;

        struct ConditionalExpressionNode;
        using ConditionalExpression = boost::variant<LogicalOrExpression, boost::recursive_wrapper<ConditionalExpressionNode>>;
        struct ConditionalExpressionNode
        {
            LogicalOrExpression condition;
            boost::recursive_wrapper<Expression> then_expr;
            ConditionalExpression else_expr;
        };

        struct AssignmentExpressionNode;
        using AssignmentExpression = boost::variant<ConditionalExpression, boost::recursive_wrapper<AssignmentExpressionNode>>;
        struct AssignmentExpressionNode
        {
            ConditionalExpression lhs;
            AssignmentOperator operator_{ AssignmentOperator::kAssign };
            AssignmentExpression rhs;
        };

        struct MacroExpressionNode
        {
            std::string name;
            std::vector<AssignmentExpression> arguments;
        };

        struct Expression
            : std::vector<AssignmentExpression>
        {
            using vector::vector;
        };

        using PlaceholderResult = boost::variant<Expression>;

        struct Placeholder
        {
            PlaceholderResult content;
        };


        using Node = boost::variant<std::string, Placeholder>;
        using AbstractSyntaxTree = std::vector<Node>;

    }
}

BOOST_FUSION_ADAPT_STRUCT(hermit::parser::SuffixExpression, operand, operators)
BOOST_FUSION_ADAPT_STRUCT(hermit::parser::PrefixExpressionNode, operator_, operand)
BOOST_FUSION_ADAPT_TPL_STRUCT((Operand)(Operator), (hermit::parser::OperatorOperandPair)(Operand)(Operator), operator_, operand)
BOOST_FUSION_ADAPT_TPL_STRUCT((LowerExpression)(Operator), (hermit::parser::BasicBinaryExpression)(LowerExpression)(Operator), first, rest)
BOOST_FUSION_ADAPT_STRUCT(hermit::parser::ConditionalExpressionNode, condition, then_expr, else_expr)
BOOST_FUSION_ADAPT_STRUCT(hermit::parser::MacroExpressionNode, name, arguments)
BOOST_FUSION_ADAPT_STRUCT(hermit::parser::Variable, name)
BOOST_FUSION_ADAPT_STRUCT(hermit::parser::AssignmentExpressionNode, lhs, operator_, rhs)
BOOST_FUSION_ADAPT_STRUCT(hermit::parser::Placeholder, content)

#endif
