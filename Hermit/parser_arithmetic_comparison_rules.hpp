#ifndef HERMIT_PARSER_ARITHMETIC_COMPARISON_RULES_HPP
#define HERMIT_PARSER_ARITHMETIC_COMPARISON_RULES_HPP

#include "parser_unary_postfix_rules.hpp"

namespace hermit::parser
{
    template<typename Iterator>
    struct ArithmeticComparisonRules
    {
        template<typename ... Args>
        using SkippedRule = boost::spirit::qi::rule<Iterator, boost::spirit::qi::space_type, Args ...>;
        SkippedRule<MultiplicativeExpression()> multiplicative_expression;
        SkippedRule<AdditiveExpression()> additive_expression;
        SkippedRule<ShiftExpression()> shift_expression;
        SkippedRule<RelationalExpression()> relational_expression;
        SkippedRule<EqualityExpression()> equality_expression;
        SkippedRule<AndExpression()> and_expression;
        SkippedRule<XorExpression()> xor_expression;
        SkippedRule<OrExpression()> or_expression;
        SkippedRule<LogicalAndExpression()> logical_and_expression;
        SkippedRule<LogicalOrExpression()> logical_or_expression;
    };
}

#endif
