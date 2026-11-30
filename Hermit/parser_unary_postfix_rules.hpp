#ifndef HERMIT_PARSER_UNARY_POSTFIX_RULES_HPP
#define HERMIT_PARSER_UNARY_POSTFIX_RULES_HPP

#include "parser_primary_macro_rules.hpp"

namespace hermit::parser
{
    template<typename Iterator>
    struct UnaryPostfixRules
    {
        template<typename ... Args>
        using SkippedRule = boost::spirit::qi::rule<Iterator, boost::spirit::qi::space_type, Args ...>;
        SkippedRule<PrefixExpression()> prefix_expression;
        SkippedRule<PrefixExpressionNode()> prefix_expression_node;
        SkippedRule<SuffixExpression()> suffix_expression;
        SkippedRule<ParenthesesExpression()> parentheses_expression;
    };
}

#endif
