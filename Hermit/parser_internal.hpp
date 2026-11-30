#ifndef HERMIT_PARSER_INTERNAL_HPP
#define HERMIT_PARSER_INTERNAL_HPP
#include "parser_types.hpp"
#include "parser_grammar_symbols.hpp"
#include "parser_lexical_rules.hpp"
#include "parser_primary_macro_rules.hpp"
#include "parser_unary_postfix_rules.hpp"
#include "parser_arithmetic_comparison_rules.hpp"
#include "parser_assignment_document_rules.hpp"
namespace hermit::parser {
template<typename Iterator> struct DocumentGrammar : boost::spirit::qi::grammar<Iterator, AbstractSyntaxTree()> {
    DocumentGrammar();
    bool ParseExpressionStatement(std::string_view input, ExpressionStatement& result) const {
#if defined(HERMIT_ENABLE_EXPERIMENTAL_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_STAGE8_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_EXPRESSION_STATEMENTS)
        Iterator first{ input.begin() };
        const Iterator last{ input.end() };
        return boost::spirit::qi::phrase_parse(first, last, assignment_document_.expression_statement, boost::spirit::qi::space, result) && first == last;
#else
        static_cast<void>(input);
        static_cast<void>(result);
        return false;
#endif
    }
    bool ParseStatement(std::string_view input, Statement& result) const {
#if defined(HERMIT_ENABLE_EXPERIMENTAL_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_STAGE8_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_ASSIGNMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_ASSIGNMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_IF_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_WHILE_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_INCREMENT_DECREMENT)
        Iterator first{ input.begin() };
        const Iterator last{ input.end() };
        return boost::spirit::qi::phrase_parse(first, last, assignment_document_.statement, boost::spirit::qi::space, result) && first == last;
#else
        static_cast<void>(input);
        static_cast<void>(result);
        return false;
#endif
    }
    bool ParseStatementPlaceholder(std::string_view input, PlaceholderResult& result) const {
#if defined(HERMIT_ENABLE_EXPERIMENTAL_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_STAGE8_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_ASSIGNMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_ASSIGNMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_IF_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_WHILE_STATEMENTS) || defined(HERMIT_ENABLE_EXPERIMENTAL_INCREMENT_DECREMENT)
        Iterator first{ input.begin() };
        const Iterator last{ input.end() };
        return boost::spirit::qi::phrase_parse(first, last, assignment_document_.statement_placeholder, boost::spirit::qi::space, result) && first == last;
#else
        static_cast<void>(input);
        static_cast<void>(result);
        return false;
#endif
    }
private:
    AssignmentSymbols assignment_operator_; EqualitySymbols equality_operator_; RelationalSymbols relational_operator_; ShiftSymbols shift_operator_; AdditiveSymbols additive_operator_; MultiplicativeSymbols multiplicative_operator_; PrefixSymbols prefix_operator_; SuffixSymbols suffix_operator_; EscapedChars escaped_char;
    LexicalRules<Iterator> lexical_; PrimaryMacroRules<Iterator> primary_macro_; UnaryPostfixRules<Iterator> unary_postfix_; ArithmeticComparisonRules<Iterator> arithmetic_comparison_; AssignmentDocumentRules<Iterator> assignment_document_;
};
using Grammar = DocumentGrammar<std::string_view::const_iterator>;
}

#endif
