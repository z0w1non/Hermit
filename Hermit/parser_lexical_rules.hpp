#ifndef HERMIT_PARSER_LEXICAL_RULES_HPP
#define HERMIT_PARSER_LEXICAL_RULES_HPP

#include "parser_types.hpp"
#include <boost/spirit/include/qi.hpp>

namespace hermit::parser
{
    template<typename Iterator>
    struct LexicalRules
    {
        boost::spirit::qi::rule<Iterator, std::string()> name;
        boost::spirit::qi::rule<Iterator, char()> character;
        boost::spirit::qi::rule<Iterator, std::string()> string;
        boost::spirit::qi::rule<Iterator, Value()> value;
    };
}

#endif
