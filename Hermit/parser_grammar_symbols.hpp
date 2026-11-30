#ifndef HERMIT_PARSER_GRAMMAR_SYMBOLS_HPP
#define HERMIT_PARSER_GRAMMAR_SYMBOLS_HPP

#include "parser_types.hpp"
#include <boost/spirit/include/qi_symbols.hpp>

namespace hermit::parser
{
    struct AssignmentSymbols : boost::spirit::qi::symbols<char, AssignmentOperator> { AssignmentSymbols(); };
    struct EqualitySymbols : boost::spirit::qi::symbols<char, EqualityOperator> { EqualitySymbols(); };
    struct RelationalSymbols : boost::spirit::qi::symbols<char, RelationalOperator> { RelationalSymbols(); };
    struct ShiftSymbols : boost::spirit::qi::symbols<char, ShiftOperator> { ShiftSymbols(); };
    struct AdditiveSymbols : boost::spirit::qi::symbols<char, AdditiveOperator> { AdditiveSymbols(); };
    struct MultiplicativeSymbols : boost::spirit::qi::symbols<char, MultiplicativeOperator> { MultiplicativeSymbols(); };
    struct PrefixSymbols : boost::spirit::qi::symbols<char, PrefixOperator> { PrefixSymbols(); };
    struct SuffixSymbols : boost::spirit::qi::symbols<char, SuffixOperator> { SuffixSymbols(); };
    struct EscapedChars : boost::spirit::qi::symbols<char, char> { EscapedChars(); };
}

#endif
