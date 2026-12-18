#include <limits>

#include <gtest/gtest.h>
#include <boost/spirit/include/qi.hpp>

#include "config.hpp"
#include "context.hpp"
#include "parser.hpp"
#include "parser_internal.hpp"
#include "public.hpp"
#include "value.hpp"

namespace parser_attribute_test
{
    struct WrappedInteger
    {
        int value{};
    };

    struct Placeholder
    {
        WrappedInteger value;
    };
}

// Boost.Spirit requires the nested alias name `type` for transform_attribute test customizations.
namespace boost::spirit::traits
{
    template<>
    struct transform_attribute<parser_attribute_test::WrappedInteger, int, boost::spirit::qi::domain>
    {
        using type = int;

        static int pre(parser_attribute_test::WrappedInteger& value)
        {
            return value.value;
        }

        static void post(parser_attribute_test::WrappedInteger& value, int attribute)
        {
            value.value = attribute;
        }

        static void fail(parser_attribute_test::WrappedInteger&)
        {
        }
    };
}

TEST(parser_grammar, qi_attribute_transform_adapts_rule_output_to_ast_wrapper)
{
    namespace qi = boost::spirit::qi;
    const std::string input{ "42" };
    auto first{ input.begin() };
    parser_attribute_test::WrappedInteger result;
    const bool parsed{ qi::parse(first, input.end(), qi::attr_cast<parser_attribute_test::WrappedInteger>(qi::int_), result) };
    EXPECT_TRUE(parsed);
    EXPECT_EQ(first, input.end());
    EXPECT_EQ(result.value, 42);
}

// Boost.Spirit requires the nested alias name `type` for transform_attribute test customizations.
namespace boost::spirit::traits
{
    template<>
    struct transform_attribute<parser_attribute_test::Placeholder, int, boost::spirit::qi::domain>
    {
        using type = int;

        static int pre(parser_attribute_test::Placeholder&)
        {
            return {};
        }

        static void post(parser_attribute_test::Placeholder& value, int attribute)
        {
            value.value.value = attribute;
        }

        static void fail(parser_attribute_test::Placeholder&)
        {
        }
    };
}

TEST(parser_grammar, placeholder_attribute_cast_supports_document_alternative_backtracking)
{
    namespace qi = boost::spirit::qi;
    using Iterator = std::string::const_iterator;
    qi::rule<Iterator, parser_attribute_test::Placeholder()> placeholder;
    qi::rule<Iterator, std::string()> plain_text;
    qi::rule<Iterator, boost::variant<parser_attribute_test::Placeholder, std::string>()> node;
    placeholder = qi::lit("{{") >> qi::attr_cast<parser_attribute_test::Placeholder>(qi::int_) >> qi::lit("}}");
    plain_text = +qi::char_;
    node = placeholder | plain_text;

    const std::string valid{ "{{42}}" };
    auto valid_first{ valid.begin() };
    boost::variant<parser_attribute_test::Placeholder, std::string> valid_result;
    ASSERT_TRUE(qi::parse(valid_first, valid.end(), node, valid_result));
    EXPECT_EQ(valid_first, valid.end());
    const auto* parsed_placeholder{ boost::get<parser_attribute_test::Placeholder>(&valid_result) };
    ASSERT_NE(parsed_placeholder, nullptr);
    EXPECT_EQ(parsed_placeholder->value.value, 42);

    const std::string invalid{ "{{x}}" };
    auto invalid_first{ invalid.begin() };
    boost::variant<parser_attribute_test::Placeholder, std::string> invalid_result;
    ASSERT_TRUE(qi::parse(invalid_first, invalid.end(), node, invalid_result));
    EXPECT_EQ(invalid_first, invalid.end());
    const auto* parsed_text{ boost::get<std::string>(&invalid_result) };
    ASSERT_NE(parsed_text, nullptr);
    EXPECT_EQ(*parsed_text, invalid);
}

TEST(parser_grammar, ast_attribute_cast_wraps_the_complete_placeholder_parser)
{
    namespace qi = boost::spirit::qi;
    const std::string input{ "{{}}" };
    auto first{ input.begin() };
    const hermit::parser::Expression expression{};
    hermit::parser::Placeholder result;
    const bool parsed{ qi::parse(first, input.end(), qi::attr_cast<hermit::parser::Placeholder>(qi::lit("{{") >> qi::attr(expression) >> qi::lit("}}")), result) };
    EXPECT_TRUE(parsed);
    EXPECT_EQ(first, input.end());
    const auto* parsed_expression{ boost::get<hermit::parser::Expression>(&result.content) };
    ASSERT_NE(parsed_expression, nullptr);
    EXPECT_TRUE(parsed_expression->empty());
}

TEST(parser, concatenates_owned_temporaries_without_mutating_context)
{
    hermit::Config cfg;
    hermit::Context ctx;
    ctx.set("part", std::string{ "ab" });
    std::string expression{ "{{ part + \"!\"" };
    std::string expected{ "ab!" };
    for (std::size_t index{}; index < 256; ++index)
    {
        expression += " + part";
        expected += "ab";
    }
    expression += " }}";
    EXPECT_EQ(hermit::parser::Evaluate(expression, cfg, ctx), expected);
    EXPECT_EQ(hermit::ValueToString(*ctx.get("part")), "ab");
    EXPECT_EQ(hermit::parser::Evaluate("{{ \"a\" + \"b\" + part }}", cfg, ctx), "abab");
}

TEST(parser, evaluates_literal_and_variable_macros)
{
    hermit::Config cfg;
    hermit::Context ctx;
    ctx.set("name", std::string{ "Hermit" });
    EXPECT_EQ(hermit::parser::EvaluateRecursive("value={{ 1 + 2 }}", cfg, 4, ctx), "value=3");
    EXPECT_EQ(hermit::parser::EvaluateRecursive("hello {{ name }}", cfg, 4, ctx), "hello Hermit");
}

TEST(parser, non_template_evaluation_boundary)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const auto handle{ hermit::parser::MakeGrammarHandle() };
    EXPECT_EQ(hermit::parser::Parse("plain", cfg, handle, ctx).size(), 1U);
    EXPECT_EQ(hermit::parser::Evaluate("{{ 2 + 5 }}", cfg, ctx), "7");
    EXPECT_EQ(hermit::parser::Parse("plain", cfg, ctx).size(), 1U);
}

TEST(parser_grammar, parses_variable_macro_as_an_unterminated_placeholder)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const auto ast{ hermit::parser::Parse("{{ name }}", cfg, ctx) };
    ASSERT_EQ(ast.size(), 1U);
    const auto* placeholder{ boost::get<hermit::parser::Placeholder>(&ast.front()) };
    ASSERT_NE(placeholder, nullptr);
    const auto* expression{ boost::get<hermit::parser::Expression>(&placeholder->content) };
    ASSERT_NE(expression, nullptr);
    ASSERT_EQ(expression->size(), 1U);
}

TEST(parser_grammar, parses_function_macro_with_nested_expression_arguments)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const auto ast{ hermit::parser::Parse("{{ string(1 + int(2)) }}", cfg, ctx) };
    ASSERT_EQ(ast.size(), 1U);
    const auto* placeholder{ boost::get<hermit::parser::Placeholder>(&ast.front()) };
    ASSERT_NE(placeholder, nullptr);
    const auto* expression{ boost::get<hermit::parser::Expression>(&placeholder->content) };
    ASSERT_NE(expression, nullptr);
    ASSERT_EQ(expression->size(), 1U);
}

TEST(parser_grammar, parses_comma_separated_macro_arguments)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const auto ast{ hermit::parser::Parse("{{ choice(1, 2) }}", cfg, ctx) };
    ASSERT_EQ(ast.size(), 1U);
    const auto* placeholder{ boost::get<hermit::parser::Placeholder>(&ast.front()) };
    ASSERT_NE(placeholder, nullptr);
    const auto* expression{ boost::get<hermit::parser::Expression>(&placeholder->content) };
    ASSERT_NE(expression, nullptr);
    EXPECT_EQ(expression->size(), 1U);
}

TEST(parser_grammar, rejects_unbalanced_macro_delimiters)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_THROW(hermit::parser::Parse("{{ string(1)", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{ string(1 }", cfg, ctx), std::exception);
}


TEST(parser, rejects_control_structure_macro_syntax)
{
    hermit::Config cfg;
    hermit::Context ctx;
    ctx.set("value", 0);

    EXPECT_EQ(hermit::parser::Evaluate("{{1 + 2}}", cfg, ctx), "3");
    EXPECT_EQ(hermit::parser::Evaluate("{{string(42)}}", cfg, ctx), "42");

    EXPECT_THROW(hermit::parser::Parse("{{if(1) 2}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{if(1) 2 else 3}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{while(0) 1}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{for(;;) 1}}", cfg, ctx), std::exception);
    ASSERT_NE(ctx.get("value"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*ctx.get("value")), "0");

}

TEST(parser_grammar, control_words_are_not_reserved_but_boolean_literals_are)
{
    hermit::Config cfg;
    hermit::Context ctx;
    ctx.set("if", 10);
    ctx.set("else", 20);
    ctx.set("while", 30);
    ctx.set("true", 40);
    ctx.set("false", 50);
    ctx.set("iffy", 1);
    ctx.set("elsewhere", 2);
    ctx.set("while_count", 3);
    EXPECT_EQ(hermit::parser::Evaluate("{{if}} {{else}} {{while}}", cfg, ctx), "10 20 30");
    EXPECT_EQ(hermit::parser::Evaluate("{{true}} {{false}}", cfg, ctx), "1 0");
    EXPECT_EQ(hermit::parser::Evaluate("{{iffy}} {{elsewhere}} {{while_count}}", cfg, ctx), "1 2 3");
}

TEST(parser, stops_when_recursive_expansion_is_unchanged)
{
    hermit::Config cfg;
    hermit::Context ctx;
    ctx.set("loop", std::string{ "{{ loop }}" });
    EXPECT_EQ(hermit::parser::EvaluateRecursive("{{ loop }}", cfg, 1, ctx), "{{ loop }}");
}

TEST(parser, evaluates_builtin_macros_inside_templates)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_EQ(hermit::parser::Evaluate("{{ int(\"42\") + 1 }}", cfg, ctx), "43");
    EXPECT_EQ(hermit::parser::Evaluate("{{ json_escape(\"a\\\"b\") }}", cfg, ctx), "a\\\"b");
}

TEST(public_api, expands_builtin_macros_without_mutating_input_context)
{
    hermit::Config cfg;
    hermit::Context ctx;
    ctx.set("name", std::string{ "Hermit" });
    EXPECT_EQ(hermit::ExpandMacro("{{ string(42) }} {{ name }}", cfg, ctx), "42 Hermit");
    EXPECT_EQ(hermit::ValueToString(*ctx.get("name")), "Hermit");
}

TEST(parser, evaluates_nested_builtin_macro_arguments)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_EQ(hermit::parser::Evaluate("{{ string(int(42)) }}", cfg, ctx), "42");
}

TEST(parser, evaluates_expression_arguments_before_builtin_conversion)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_EQ(hermit::parser::Evaluate("{{ string(1 + 2 * 3) }}", cfg, ctx), "7");
}

TEST(parser, resolves_context_variables_as_builtin_arguments)
{
    hermit::Config cfg;
    hermit::Context ctx;
    ctx.set("count", 42);
    EXPECT_EQ(hermit::parser::Evaluate("{{ string(count) }}", cfg, ctx), "42");
}

TEST(parser, converts_boolean_expression_result_through_string_macro)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_EQ(hermit::parser::Evaluate("{{ string(1 < 2) }}", cfg, ctx), "1");
}

TEST(parser, evaluates_both_conditional_expression_branches)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_EQ(hermit::parser::Evaluate("{{ 1 < 2 ? 10 : 20 }}", cfg, ctx), "10");
    EXPECT_EQ(hermit::parser::Evaluate("{{ 2 < 1 ? 10 : 20 }}", cfg, ctx), "20");
}

TEST(parser, evaluates_nested_conditional_expressions)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_EQ(hermit::parser::Evaluate("{{ 1 < 2 ? 3 < 4 ? 10 : 20 : 30 }}", cfg, ctx), "10");
    EXPECT_EQ(hermit::parser::Evaluate("{{ 2 < 1 ? 10 : 3 < 4 ? 20 : 30 }}", cfg, ctx), "20");
}

TEST(parser, evaluates_logical_conditions_in_conditional_expressions)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_EQ(hermit::parser::Evaluate("{{ (1 < 2 && 2 < 3) ? 1 : 0 }}", cfg, ctx), "1");
    EXPECT_EQ(hermit::parser::Evaluate("{{ (1 < 2 && 3 < 2) || 4 < 5 ? 1 : 0 }}", cfg, ctx), "1");
}

TEST(parser, parses_overlapping_operator_tokens_with_expected_precedence)
{
    hermit::Config cfg;
    hermit::Context ctx;

    EXPECT_EQ(hermit::parser::Evaluate("{{ 1 | 2 || 0 }}", cfg, ctx), "1");
    EXPECT_EQ(hermit::parser::Evaluate("{{ 1 || 2 | 0 }}", cfg, ctx), "1");
    EXPECT_EQ(hermit::parser::Evaluate("{{ 1 & 3 && 4 }}", cfg, ctx), "1");
    EXPECT_EQ(hermit::parser::Evaluate("{{ 1 && 3 & 1 }}", cfg, ctx), "1");
    EXPECT_EQ(hermit::parser::Evaluate("{{ 1 << 2 }}", cfg, ctx), "4");
    EXPECT_EQ(hermit::parser::Evaluate("{{ 1 <= 2 }}", cfg, ctx), "1");
    EXPECT_EQ(hermit::parser::Evaluate("{{ 1 >= 2 }}", cfg, ctx), "0");
    EXPECT_EQ(hermit::parser::Evaluate("{{ 1, 2 }}", cfg, ctx), "2");
    EXPECT_EQ(hermit::parser::Evaluate("{{ (1, 2) }}", cfg, ctx), "2");
}


TEST(parser_grammar, rejects_conditional_expression_without_else_branch)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_THROW(hermit::parser::Parse("{{ 1 ? 2 }}", cfg, ctx), std::exception);
}

