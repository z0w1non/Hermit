#ifndef HERMIT_PARSER_GRAMMAR_IMPL_HPP
#define HERMIT_PARSER_GRAMMAR_IMPL_HPP

#include <utility>

#include "parser_internal.hpp"

// Boost.Spirit requires the nested alias name `type` for transform_attribute customizations.
namespace boost::spirit::traits
{
    template<>
    struct transform_attribute<hermit::parser::Placeholder, hermit::parser::PlaceholderResult, boost::spirit::qi::domain>
    {
        using type = hermit::parser::PlaceholderResult;
        static type pre(hermit::parser::Placeholder&) { return {}; }
        static void post(hermit::parser::Placeholder& value, type content) { value.content = std::move(content); }
        static void fail(hermit::parser::Placeholder&) {}
    };

}

namespace hermit
{
    namespace parser
    {

        template<typename Iterator>
        DocumentGrammar<Iterator>::DocumentGrammar()
            : DocumentGrammar::base_type(assignment_document_.abstract_syntax_tree)
        {
            namespace qi = boost::spirit::qi;

            using qi::bool_;
            using qi::char_;
            using qi::int_;
            using qi::double_;
            using qi::lit;
            using qi::lexeme;
            using qi::space;
            using qi::skip;

            assignment_document_.abstract_syntax_tree = *assignment_document_.node;
            assignment_document_.node = assignment_document_.placeholder | assignment_document_.plain_text;
            assignment_document_.plain_text = +(!lit("{{") >> char_);
            assignment_document_.placeholder = assignment_document_.expression_placeholder;
            assignment_document_.expression_placeholder = lit("{{") >> skip(space)[assignment_document_.expression >> lit("}}")];
            assignment_document_.expression = assignment_document_.assignment_expression % lit(',');
            assignment_document_.assignment_expression = assignment_document_.conditional_expression;
            assignment_document_.conditional_expression = assignment_document_.conditional_expression_node | arithmetic_comparison_.logical_or_expression;
            assignment_document_.conditional_expression_node = arithmetic_comparison_.logical_or_expression >> lit('?') >> assignment_document_.expression >> lit(':') >> assignment_document_.conditional_expression;
            arithmetic_comparison_.logical_or_expression = arithmetic_comparison_.logical_and_expression % lit("||");
            arithmetic_comparison_.logical_and_expression = arithmetic_comparison_.or_expression % lit("&&");
            arithmetic_comparison_.or_expression = arithmetic_comparison_.xor_expression % lit('|');
            arithmetic_comparison_.xor_expression = arithmetic_comparison_.and_expression % lit('^');
            arithmetic_comparison_.and_expression = arithmetic_comparison_.equality_expression % lit('&');
            arithmetic_comparison_.equality_expression = arithmetic_comparison_.relational_expression >> *(equality_operator_ >> arithmetic_comparison_.relational_expression);
            arithmetic_comparison_.relational_expression = arithmetic_comparison_.shift_expression >> *(relational_operator_ >> arithmetic_comparison_.shift_expression);
            arithmetic_comparison_.shift_expression = arithmetic_comparison_.additive_expression >> *(shift_operator_ >> arithmetic_comparison_.additive_expression);
            arithmetic_comparison_.additive_expression = arithmetic_comparison_.multiplicative_expression >> *(additive_operator_ >> arithmetic_comparison_.multiplicative_expression);
            arithmetic_comparison_.multiplicative_expression = unary_postfix_.prefix_expression >> *(multiplicative_operator_ >> unary_postfix_.prefix_expression);
            unary_postfix_.prefix_expression = unary_postfix_.prefix_expression_node | unary_postfix_.suffix_expression;
            unary_postfix_.prefix_expression_node = !(lit("++") | lit("--")) >> prefix_operator_ >> unary_postfix_.prefix_expression;
            unary_postfix_.suffix_expression = unary_postfix_.parentheses_expression >> *((!(lit("++") | lit("--"))) >> suffix_operator_);
            unary_postfix_.parentheses_expression = (lit('(') >> assignment_document_.expression >> lit(')')) | primary_macro_.macro_expression;
            primary_macro_.macro_expression = primary_macro_.macro_expression_node | primary_macro_.primary;
            primary_macro_.macro_expression_node = lexical_.name >> primary_macro_.arguments;
            primary_macro_.arguments = lit('(') >> -(assignment_document_.assignment_expression % ',') >> lit(')');
            primary_macro_.primary = primary_macro_.variable | lexical_.value;
            primary_macro_.variable = lexical_.name;
            lexical_.value = bool_ | lexical_.character | int_ | double_ | lexical_.string;
            lexical_.name = lexeme[
                !((lit("true") | lit("false")) >> !char_("a-zA-Z0-9_"))
                >> char_("a-zA-Z_") >> *(char_("a-zA-Z0-9_"))];
            lexical_.character = lexeme['\'' >> (('\\' >> escaped_char) | (char_ - '\'' - '\\')) >> '\''];
            lexical_.string = lexeme['"' >> *(('\\' >> escaped_char) | (char_ - '"' - '\\')) >> '"'];

        }

    } // namespace parser
}

#endif // HERMIT_PARSER_GRAMMAR_IMPL_HPP

