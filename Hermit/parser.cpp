#include <memory>
#include <sstream>
#include <string>
#include <string_view>

#include "parser.hpp"
#include "parser_internal.hpp"
#include "parser_grammar_impl.hpp"
#include "parser_evaluation_internal.hpp"
#include "builtin.hpp"
#include "errors.hpp"
#include "log.hpp"

namespace hermit
{
    namespace parser
    {
        AssignmentSymbols::AssignmentSymbols()
        {
            add
            ("=", AssignmentOperator::kAssign)
                ("+=", AssignmentOperator::kPlusAssign)
                ("-=", AssignmentOperator::kMinusAssign)
                ("*=", AssignmentOperator::kMultipliesAssign)
                ("/=", AssignmentOperator::kDividesAssign)
                ("%=", AssignmentOperator::kModulusAssign)
                ("<<=", AssignmentOperator::kShiftLeftAssign)
                (">>=", AssignmentOperator::kShiftRightAssign)
                ("&=", AssignmentOperator::kAndAssign)
                ("^=", AssignmentOperator::kXorAssign)
                ("|=", AssignmentOperator::kOrAssign)
                ;
        }

        EqualitySymbols::EqualitySymbols()
        {
            add
            ("==", EqualityOperator::kEqual)
                ("!=", EqualityOperator::kNotEqual)
                ;
        }

        RelationalSymbols::RelationalSymbols()
        {
            add
            ("<", RelationalOperator::kLess)
                (">", RelationalOperator::kGreater)
                ("<=", RelationalOperator::kLessEqual)
                (">=", RelationalOperator::kGreaterEqual)
                ;
        }

        ShiftSymbols::ShiftSymbols()
        {
            add
            ("<<", ShiftOperator::kShiftLeft)
                (">>", ShiftOperator::kShiftRight)
                ;
        }

        AdditiveSymbols::AdditiveSymbols()
        {
            add
            ("+", AdditiveOperator::kPlus)
                ("-", AdditiveOperator::kMinus)
                ;
        }

        MultiplicativeSymbols::MultiplicativeSymbols()
        {
            add
            ("*", MultiplicativeOperator::kMultiplies)
                ("/", MultiplicativeOperator::kDivides)
                ("%", MultiplicativeOperator::kModulus)
                ;
        }

        PrefixSymbols::PrefixSymbols()
        {
            add
            ("++", PrefixOperator::kPrefixIncrement)
                ("--", PrefixOperator::kPrefixDecrement)
                ("+", PrefixOperator::kPrefixPlus)
                ("-", PrefixOperator::kPrefixMinus)
                ("!", PrefixOperator::kLogicalNot)
                ("~", PrefixOperator::kBitwiseNot)
                ;
        }

        SuffixSymbols::SuffixSymbols()
        {
            add
            ("++", SuffixOperator::kSuffixIncrement)
                ("--", SuffixOperator::kSuffixDecrement)
                ;
        }

        EscapedChars::EscapedChars()
        {
            add
            ("\"", '\"')
                ("\'", '\'')
                ("\\", '\\')
                ("a", '\a')
                ("b", '\b')
                ("f", '\f')
                ("n", '\n')
                ("r", '\r')
                ("t", '\t')
                ;
        }

        namespace
        {
            std::unique_ptr<Grammar> MakeGrammar()
            {
                return std::make_unique<Grammar>();
            }

            AbstractSyntaxTree ParseWithGrammar(std::string_view document, const Grammar& grammar_instance, Context& ctx)
            {
                AbstractSyntaxTree abstract_syntax_tree;
                Grammar::iterator_type iter{ document.begin() };
                const Grammar::iterator_type end{ document.end() };
                const bool parsed{ boost::spirit::qi::parse(iter, end, grammar_instance, abstract_syntax_tree) };
                if (!parsed || iter != end)
                {
                    std::ostringstream description;
                    description << "Parse failed at: " << std::string{ iter, end };
                    HERMIT_LOG(debug) << "Macro evaluation failed";
                    hermit::ThrowException(MacroException{} << error_info::Description{ description.str() });
                }
                return abstract_syntax_tree;
            }

        }

        GrammarHandle MakeGrammarHandle()
        {
            return GrammarHandle{ std::shared_ptr<void>{ MakeGrammar().release(), [](void* ptr) { delete static_cast<Grammar*>(ptr); } } };
        }

        AbstractSyntaxTree Parse(std::string_view document, const Config& cfg, Context& ctx)
        {
            const GrammarHandle handle{ MakeGrammarHandle() };
            return Parse(document, cfg, handle, ctx);
        }

        AbstractSyntaxTree Parse(std::string_view document, const Config& cfg, const GrammarHandle& handle, Context& ctx)
        {
            const Grammar* grammar_ptr{ static_cast<const Grammar*>(handle.storage_.get()) };
            if (grammar_ptr == nullptr)
            {
                hermit::ThrowException(MacroException{} << error_info::Description{ "Invalid grammar handle" });
            }
            return ParseWithGrammar(document, *grammar_ptr, ctx);
        }

        std::string EvaluateRecursive(std::string input, const Config& cfg, unsigned int max_depth, Context& ctx)
        {
            const GrammarHandle grammar{ MakeGrammarHandle() };

            unsigned int depth{};
            for (; depth < max_depth; ++depth)
            {
                if (input.find("{{") == std::string_view::npos)
                {
                    return input;
                }

                std::string evaluated{ Evaluate(input, cfg, grammar, ctx) };

                if (evaluated == input)
                {
                    break;
                }

                input = std::move(evaluated);
            }

            if (depth >= max_depth)
            {
                hermit::ThrowException(MacroException{} << error_info::Description{ "Maximum recursion depth reached" });
            }

            return input;
        }

        std::string Evaluate(std::string_view input, const Config& cfg, Context& ctx)
        {
            const GrammarHandle handle{ MakeGrammarHandle() };
            return Evaluate(input, cfg, handle, ctx);
        }

        std::string Evaluate(std::string_view input, const Config& cfg, const GrammarHandle& handle, Context& ctx)
        {
            const Grammar* grammar_ptr{ static_cast<const Grammar*>(handle.storage_.get()) };
            if (grammar_ptr == nullptr)
            {
                hermit::ThrowException(MacroException{} << error_info::Description{ "Invalid grammar handle" });
            }
            const AbstractSyntaxTree abstract_syntax_tree{ ParseWithGrammar(input, *grammar_ptr, ctx) };
            return EvaluateAst(abstract_syntax_tree, cfg, ctx);
        }

    } // namespace parser

} // namespace Hermit

