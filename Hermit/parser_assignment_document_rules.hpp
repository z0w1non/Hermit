#ifndef HERMIT_PARSER_ASSIGNMENT_DOCUMENT_RULES_HPP
#define HERMIT_PARSER_ASSIGNMENT_DOCUMENT_RULES_HPP

#include "parser_arithmetic_comparison_rules.hpp"

namespace hermit::parser
{
    template<typename Iterator>
    struct AssignmentDocumentRules
    {
        template<typename ... Args>
        using SkippedRule = boost::spirit::qi::rule<Iterator, boost::spirit::qi::space_type, Args ...>;
        boost::spirit::qi::rule<Iterator, AbstractSyntaxTree()> abstract_syntax_tree;
        boost::spirit::qi::rule<Iterator, Node()> node;
        boost::spirit::qi::rule<Iterator, std::string()> plain_text;
        boost::spirit::qi::rule<Iterator, Placeholder()> placeholder;
        boost::spirit::qi::rule<Iterator, Expression()> expression_placeholder;
        SkippedRule<Expression()> expression;
        SkippedRule<AssignmentExpression()> assignment_expression;
        SkippedRule<AssignmentExpressionNode()> assignment_expression_node;
        SkippedRule<ConditionalExpression()> conditional_expression;
        SkippedRule<ConditionalExpressionNode()> conditional_expression_node;
    };
}

#endif
