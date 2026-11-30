#ifndef HERMIT_PARSER_PRIMARY_MACRO_RULES_HPP
#define HERMIT_PARSER_PRIMARY_MACRO_RULES_HPP

#include "parser_lexical_rules.hpp"

namespace hermit::parser
{
    template<typename Iterator>
    struct PrimaryMacroRules
    {
        template<typename ... Args>
        using SkippedRule = boost::spirit::qi::rule<Iterator, boost::spirit::qi::space_type, Args ...>;
        SkippedRule<MacroExpression()> macro_expression;
        SkippedRule<MacroExpressionNode()> macro_expression_node;
        SkippedRule<Primary()> primary;
        SkippedRule<Variable()> variable;
        SkippedRule<std::vector<AssignmentExpression>()> arguments;
    };
}

#endif
