#ifndef HERMIT_PARSER_EVALUATION_INTERNAL_HPP
#define HERMIT_PARSER_EVALUATION_INTERNAL_HPP

#include <string>

#include "parser.hpp"

namespace hermit::parser {

std::string EvaluateAst(const AbstractSyntaxTree& abstract_syntax_tree, const Config& cfg, Context& ctx);
bool EvaluateCondition(const ValueReference& value);

}

#endif // HERMIT_PARSER_EVALUATION_INTERNAL_HPP

