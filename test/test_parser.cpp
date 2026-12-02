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

namespace parser_attribute_test
{
    struct Expression
    {
        int value{};
    };

    struct Placeholder
    {
        Expression value;
    };

    struct Statement
    {
        int value{};
    };

    using ExpressionOrStatement = boost::variant<Expression, Statement>;

    struct ContentPlaceholder
    {
        ExpressionOrStatement content;
    };

    using ActualStatement = std::vector<hermit::parser::Expression>;

    using ActualExpressionOrStatement = boost::variant<hermit::parser::Expression, ActualStatement>;

    struct ActualContentPlaceholder
    {
        ActualExpressionOrStatement content;
    };

}

BOOST_FUSION_ADAPT_STRUCT(parser_attribute_test::ContentPlaceholder, content)
BOOST_FUSION_ADAPT_STRUCT(parser_attribute_test::ActualContentPlaceholder, content)

// Boost.Spirit requires the nested alias name `type` for transform_attribute test customizations.
namespace boost::spirit::traits
{
    template<>
    struct transform_attribute<parser_attribute_test::ContentPlaceholder, parser_attribute_test::ExpressionOrStatement, boost::spirit::qi::domain>
    {
        using type = parser_attribute_test::ExpressionOrStatement;

        static type pre(parser_attribute_test::ContentPlaceholder& value)
        {
            return value.content;
        }

        static void post(parser_attribute_test::ContentPlaceholder& value, type attribute)
        {
            value.content = std::move(attribute);
        }

        static void fail(parser_attribute_test::ContentPlaceholder&)
        {
        }
    };

    template<>
    struct transform_attribute<parser_attribute_test::ActualContentPlaceholder, parser_attribute_test::ActualExpressionOrStatement, boost::spirit::qi::domain>
    {
        using type = parser_attribute_test::ActualExpressionOrStatement;

        static type pre(parser_attribute_test::ActualContentPlaceholder& value)
        {
            return value.content;
        }

        static void post(parser_attribute_test::ActualContentPlaceholder& value, type attribute)
        {
            value.content = std::move(attribute);
        }

        static void fail(parser_attribute_test::ActualContentPlaceholder&)
        {
        }
    };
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

TEST(parser_grammar, expression_statement_variant_propagates_through_placeholder_sequence)
{
    namespace qi = boost::spirit::qi;
    using Iterator = std::string::const_iterator;
    qi::rule<Iterator, parser_attribute_test::Expression()> expression;
    qi::rule<Iterator, parser_attribute_test::Statement()> statement;
    qi::rule<Iterator, parser_attribute_test::ExpressionOrStatement()> content;
    qi::rule<Iterator, parser_attribute_test::ContentPlaceholder()> placeholder;
    expression = qi::int_;
    statement = qi::int_;
    content = expression | statement;
    placeholder = qi::lit("{{") >> content >> qi::lit("}}");

    const std::string input{ "{{42}}" };
    auto first{ input.begin() };
    parser_attribute_test::ContentPlaceholder result;
    ASSERT_TRUE(qi::parse(first, input.end(), placeholder, result));
    EXPECT_EQ(first, input.end());
    const auto* parsed_expression{ boost::get<parser_attribute_test::Expression>(&result.content) };
    ASSERT_NE(parsed_expression, nullptr);
    EXPECT_EQ(parsed_expression->value, 42);
}

TEST(parser_grammar, expression_statement_variant_cast_wraps_complete_placeholder)
{
    namespace qi = boost::spirit::qi;
    using Iterator = std::string::const_iterator;
    qi::rule<Iterator, parser_attribute_test::Expression()> expression;
    qi::rule<Iterator, parser_attribute_test::Statement()> statement;
    qi::rule<Iterator, parser_attribute_test::ExpressionOrStatement()> content;
    expression = qi::int_;
    statement = qi::int_;
    content = expression | statement;

    const std::string input{ "{{42}}" };
    auto first{ input.begin() };
    parser_attribute_test::ContentPlaceholder result;
    const bool parsed{ qi::parse(first, input.end(), qi::attr_cast<parser_attribute_test::ContentPlaceholder>(qi::lit("{{") >> content >> qi::lit("}}")), result) };
    ASSERT_TRUE(parsed);
    EXPECT_EQ(first, input.end());
    const auto* parsed_expression{ boost::get<parser_attribute_test::Expression>(&result.content) };
    ASSERT_NE(parsed_expression, nullptr);
    EXPECT_EQ(parsed_expression->value, 42);
}

TEST(parser_grammar, production_expression_ast_variant_propagates_into_placeholder)
{
    namespace qi = boost::spirit::qi;
    using Iterator = std::string::const_iterator;
    qi::rule<Iterator, hermit::parser::Expression()> expression;
    qi::rule<Iterator, parser_attribute_test::ActualStatement()> statement;
    qi::rule<Iterator, parser_attribute_test::ActualExpressionOrStatement()> content;
    qi::rule<Iterator, parser_attribute_test::ActualContentPlaceholder()> placeholder;
    const hermit::parser::Expression expression_ast{};
    const parser_attribute_test::ActualStatement statement_ast{ expression_ast };
    expression = qi::lit('e') >> qi::attr(expression_ast);
    statement = qi::lit('s') >> qi::attr(statement_ast);
    content = expression | statement;
    placeholder = qi::lit("{{") >> content >> qi::lit("}}");

    const std::string input{ "{{e}}" };
    auto first{ input.begin() };
    parser_attribute_test::ActualContentPlaceholder result;
    ASSERT_TRUE(qi::parse(first, input.end(), placeholder, result));
    EXPECT_EQ(first, input.end());
    const auto* parsed_expression{ boost::get<hermit::parser::Expression>(&result.content) };
    ASSERT_NE(parsed_expression, nullptr);
    EXPECT_TRUE(parsed_expression->empty());

    const std::string statement_input{ "{{s}}" };
    auto statement_first{ statement_input.begin() };
    parser_attribute_test::ActualContentPlaceholder statement_result;
    ASSERT_TRUE(qi::parse(statement_first, statement_input.end(), placeholder, statement_result));
    EXPECT_EQ(statement_first, statement_input.end());
    const auto* parsed_statement{ boost::get<parser_attribute_test::ActualStatement>(&statement_result.content) };
    ASSERT_NE(parsed_statement, nullptr);
    ASSERT_EQ(parsed_statement->size(), 1U);
}

#if defined(HERMIT_ENABLE_EXPERIMENTAL_STAGE8_STATEMENTS)
TEST(parser_grammar, expression_statement_fusion_attribute_propagates_expression_and_semicolon)
{
    namespace qi = boost::spirit::qi;
    using Iterator = std::string::const_iterator;
    qi::rule<Iterator, Hermit::parser::Expression()> expression;
    qi::rule<Iterator, Hermit::parser::ExpressionStatement()> expression_statement;
    expression = qi::lit('e') >> qi::attr(Hermit::parser::Expression{});
    expression_statement = expression >> qi::lit(';');

    const std::string input{ "e;" };
    auto first{ input.begin() };
    Hermit::parser::ExpressionStatement result;
    ASSERT_TRUE(qi::parse(first, input.end(), expression_statement, result));
    EXPECT_EQ(first, input.end());
    EXPECT_TRUE(result.expression.empty());

    qi::rule<Iterator, Hermit::parser::Statement()> statement;
    statement = expression_statement;
    const std::string statement_input{ "e;" };
    auto statement_first{ statement_input.begin() };
    Hermit::parser::Statement statement_result;
    ASSERT_TRUE(qi::parse(statement_first, statement_input.end(), statement, statement_result));
    EXPECT_EQ(statement_first, statement_input.end());
    EXPECT_NE(boost::get<Hermit::parser::ExpressionStatement>(&statement_result), nullptr);

    Hermit::parser::Grammar production_grammar;
    Hermit::parser::ExpressionStatement production_expression_statement;
    EXPECT_TRUE(production_grammar.ParseExpressionStatement("1 + 2;", production_expression_statement));
    Hermit::parser::Statement production_statement;
    ASSERT_TRUE(production_grammar.ParseStatement("1 + 2;", production_statement));
    EXPECT_NE(boost::get<Hermit::parser::ExpressionStatement>(&production_statement), nullptr);
    Hermit::parser::PlaceholderResult production_placeholder;
    ASSERT_TRUE(production_grammar.ParseStatementPlaceholder("{{1 + 2;}}", production_placeholder));
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&production_placeholder) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 1U);
    EXPECT_NE(boost::get<Hermit::parser::ExpressionStatement>(&statements->front()), nullptr);

}

TEST(parser, experimental_all_statement_alternatives_parse_and_evaluate_together)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    Hermit::parser::Grammar grammar;
    Hermit::parser::Statement statement;
    Hermit::parser::PlaceholderResult prefix_placeholder;
    Hermit::parser::PlaceholderResult placeholder;

    EXPECT_TRUE(grammar.ParseStatement("value=1", statement));
    EXPECT_TRUE(grammar.ParseStatement("value+=2", statement));
    EXPECT_TRUE(grammar.ParseStatement("{value*=3}", statement));
    EXPECT_TRUE(grammar.ParseStatement("if(1)value++; else value=9", statement));
    EXPECT_TRUE(grammar.ParseStatement("while(0)value=2", statement));
    EXPECT_TRUE(grammar.ParseStatement("value--;", statement));
    EXPECT_TRUE(grammar.ParseStatementPlaceholder("{{value=1 value+=2}}", prefix_placeholder));
    EXPECT_TRUE(grammar.ParseStatementPlaceholder("{{value=1 value+=2 {value*=3}}}", prefix_placeholder));
    EXPECT_TRUE(grammar.ParseStatementPlaceholder("{{value=1 value+=2 {value*=3} if(1)value++; else value=9}}", prefix_placeholder));
    EXPECT_TRUE(grammar.ParseStatementPlaceholder("{{value=1 value+=2 {value*=3} if(1)value++; else value=9 while(0)value=2}}", prefix_placeholder));
    ASSERT_TRUE(grammar.ParseStatementPlaceholder("{{value=1 value+=2 {value*=3} if(1)value++; else value=9 while(0)value=2 value--;}}", placeholder));
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&placeholder) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 6U);
    EXPECT_NE(boost::get<Hermit::parser::SimpleAssignmentStatement>(&(*statements)[0]), nullptr);
    EXPECT_NE(boost::get<Hermit::parser::SimpleAssignmentStatement>(&(*statements)[1]), nullptr);
    EXPECT_NE(boost::get<Hermit::parser::CompoundStatement>(&(*statements)[2]), nullptr);
    EXPECT_NE(boost::get<Hermit::parser::IfStatement>(&(*statements)[3]), nullptr);
    EXPECT_NE(boost::get<Hermit::parser::WhileStatement>(&(*statements)[4]), nullptr);
    EXPECT_NE(boost::get<Hermit::parser::ExpressionStatement>(&(*statements)[5]), nullptr);

    EXPECT_EQ(Hermit::parser::Evaluate("{{value=1 value+=2 {value*=3} if(1)value++; else value=9 while(0)value=2 value--;}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("value"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("value")), "9");
}
#endif

#if defined(HERMIT_ENABLE_EXPERIMENTAL_EXPRESSION_STATEMENTS)
TEST(parser, experimental_expression_statement_is_parsed_and_discarded)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    const auto ast{ Hermit::parser::Parse("before{{ 1 + 2; }}after", cfg, ctx) };
    ASSERT_EQ(ast.size(), 3U);
    const auto* placeholder{ boost::get<Hermit::parser::Placeholder>(&ast[1]) };
    ASSERT_NE(placeholder, nullptr);
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&placeholder->content) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 1U);
    const auto* expression_statement{ boost::get<Hermit::parser::ExpressionStatement>(&statements->front()) };
    ASSERT_NE(expression_statement, nullptr);
    ASSERT_EQ(expression_statement->expression.size(), 1U);
    EXPECT_EQ(Hermit::parser::Evaluate("before{{ 1 + 2; }}after", cfg, ctx), "beforeafter");
    EXPECT_THROW(Hermit::parser::Parse("{{ 1 + 2; trailing }}", cfg, ctx), std::exception);
}

TEST(parser_grammar, experimental_expression_statement_helper_requires_complete_input)
{
    Hermit::parser::Grammar grammar;
    Hermit::parser::ExpressionStatement expression_statement;
    EXPECT_TRUE(grammar.ParseExpressionStatement("1 + 2;", expression_statement));
    EXPECT_FALSE(grammar.ParseExpressionStatement("1 + 2; trailing", expression_statement));
}
#endif

#if defined(HERMIT_ENABLE_EXPERIMENTAL_ASSIGNMENTS)
TEST(parser, experimental_simple_assignment_initializes_and_updates_variable)
{
    Hermit::Config cfg;
    Hermit::Context ctx;

    EXPECT_EQ(Hermit::parser::Evaluate("before{{answer=40+2}}after", cfg, ctx), "beforeafter");
    ASSERT_NE(ctx.get("answer"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("answer")), "42");
    EXPECT_EQ(Hermit::parser::Evaluate("{{answer=7}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("answer")), "7");
    EXPECT_EQ(Hermit::parser::Evaluate("{{answer=\"wrong type\"}}", cfg, ctx), "");
    EXPECT_NE(boost::get<int>(ctx.get("answer")), nullptr);
    EXPECT_EQ(*boost::get<int>(ctx.get("answer")), 7);
    EXPECT_EQ(Hermit::parser::Evaluate("{{uninitialized=missing}}", cfg, ctx), "");
    EXPECT_EQ(ctx.get("uninitialized"), nullptr);
    EXPECT_EQ(Hermit::parser::Evaluate("{{first=1 second=2}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("first"), nullptr);
    ASSERT_NE(ctx.get("second"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("first")), "1");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("second")), "2");
}

TEST(parser_grammar, experimental_assignment_requires_identifier_and_complete_statement)
{
    Hermit::parser::Grammar grammar;
    Hermit::parser::Statement statement;
    ASSERT_TRUE(grammar.ParseStatement("value=1+2", statement));
    const auto* assignment{ boost::get<Hermit::parser::SimpleAssignmentStatement>(&statement) };
    ASSERT_NE(assignment, nullptr);
    EXPECT_EQ(assignment->name, "value");
    EXPECT_EQ(assignment->operator_, Hermit::parser::AssignmentOperator::kAssign);
    EXPECT_FALSE(grammar.ParseStatement("1=value", statement));
    EXPECT_FALSE(grammar.ParseStatement("value=1 trailing", statement));
    Hermit::parser::PlaceholderResult placeholder;
    EXPECT_TRUE(grammar.ParseStatementPlaceholder("{{value=1}}", placeholder));
    EXPECT_FALSE(grammar.ParseStatementPlaceholder("{{value=1 trailing}}", placeholder));
}
#endif

#if defined(HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_ASSIGNMENTS)
TEST(parser, experimental_compound_assignments_reuse_checked_assignment_operators)
{
    Hermit::Config cfg;
    Hermit::Context ctx;

    EXPECT_EQ(Hermit::parser::Evaluate("{{value=5 value+=2 value-=1 value*=3 value/=2 value%=5}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("value"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("value")), "4");
    EXPECT_EQ(Hermit::parser::Evaluate("{{bits=1 bits<<=2 bits>>=1 bits|=1 bits&=5 bits^=4}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("bits"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("bits")), "5");
}

TEST(parser, experimental_compound_assignment_errors_preserve_variable)
{
    Hermit::Config cfg;
    Hermit::Context ctx;

    EXPECT_EQ(Hermit::parser::Evaluate("{{value=8 value/=0}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("value"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("value")), "8");
    EXPECT_EQ(Hermit::parser::Evaluate("{{value%=0}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("value")), "8");
    EXPECT_EQ(Hermit::parser::Evaluate("{{value+=\"wrong type\"}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("value")), "8");
    EXPECT_EQ(Hermit::parser::Evaluate("{{undefined+=1}}", cfg, ctx), "");
    EXPECT_EQ(ctx.get("undefined"), nullptr);
}

TEST(parser_grammar, experimental_compound_assignment_keeps_operator_in_ast_and_requires_complete_input)
{
    Hermit::parser::Grammar grammar;
    Hermit::parser::Statement statement;
    ASSERT_TRUE(grammar.ParseStatement("value<<=2", statement));
    const auto* assignment{ boost::get<Hermit::parser::SimpleAssignmentStatement>(&statement) };
    ASSERT_NE(assignment, nullptr);
    EXPECT_EQ(assignment->operator_, Hermit::parser::AssignmentOperator::kShiftLeftAssign);
    EXPECT_FALSE(grammar.ParseStatement("1+=2", statement));
    EXPECT_FALSE(grammar.ParseStatement("value+=2 trailing", statement));
}
#endif

#if defined(HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_STATEMENTS)
TEST(parser, experimental_compound_statements_preserve_nested_order_and_apply_side_effects)
{
    Hermit::Config cfg;
    Hermit::Context ctx;

    EXPECT_EQ(Hermit::parser::Evaluate("{{value=0 {value+=1 {value*=2} value+=3}{value+=4}}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("value"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("value")), "9");
}

TEST(parser_grammar, experimental_compound_statements_build_nested_ast_and_accept_empty_blocks)
{
    Hermit::parser::Grammar grammar;
    Hermit::parser::Statement statement;
    ASSERT_TRUE(grammar.ParseStatement("{first=1 {second=2} first+=3}", statement));
    const auto* block{ boost::get<Hermit::parser::CompoundStatement>(&statement) };
    ASSERT_NE(block, nullptr);
    ASSERT_EQ(block->statements.size(), 3U);
    EXPECT_NE(boost::get<Hermit::parser::SimpleAssignmentStatement>(&block->statements[0]), nullptr);
    const auto* nested_block{ boost::get<Hermit::parser::CompoundStatement>(&block->statements[1]) };
    ASSERT_NE(nested_block, nullptr);
    ASSERT_EQ(nested_block->statements.size(), 1U);
    EXPECT_NE(boost::get<Hermit::parser::SimpleAssignmentStatement>(&nested_block->statements.front()), nullptr);
    EXPECT_NE(boost::get<Hermit::parser::SimpleAssignmentStatement>(&block->statements[2]), nullptr);
    EXPECT_TRUE(grammar.ParseStatement("{}", statement));
    EXPECT_EQ(boost::get<Hermit::parser::CompoundStatement>(&statement)->statements.size(), 0U);
}

TEST(parser_grammar, experimental_compound_statement_requires_complete_input)
{
    Hermit::parser::Grammar grammar;
    Hermit::parser::Statement statement;
    Hermit::parser::PlaceholderResult placeholder;
    EXPECT_FALSE(grammar.ParseStatement("{value=1", statement));
    EXPECT_FALSE(grammar.ParseStatement("{value=1} trailing", statement));
    ASSERT_TRUE(grammar.ParseStatementPlaceholder("{{{value=1}{value+=2}}}", placeholder));
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&placeholder) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 2U);
}
#endif

#if defined(HERMIT_ENABLE_EXPERIMENTAL_IF_STATEMENTS)
TEST(parser, experimental_if_else_runs_only_the_selected_branch)
{
    Hermit::Config cfg;
    Hermit::Context ctx;

    EXPECT_EQ(Hermit::parser::Evaluate("{{if(1){value=1}else{notSelected=2} if(0){notSelected=3}else{value+=3} if(0){notSelected=4}}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("value"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("value")), "4");
    EXPECT_EQ(ctx.get("notSelected"), nullptr);
}

TEST(parser_grammar, experimental_if_else_binds_dangling_else_to_nearest_if)
{
    Hermit::parser::Grammar grammar;
    Hermit::parser::Statement statement;
    ASSERT_TRUE(grammar.ParseStatement("if(1) if(0) first=1 else second=2", statement));
    const auto* outer_if{ boost::get<Hermit::parser::IfStatement>(&statement) };
    ASSERT_NE(outer_if, nullptr);
    EXPECT_FALSE(outer_if->else_statement);
    const auto* inner_if{ boost::get<Hermit::parser::IfStatement>(&outer_if->statement) };
    ASSERT_NE(inner_if, nullptr);
    EXPECT_TRUE(inner_if->else_statement);
    EXPECT_NE(boost::get<Hermit::parser::SimpleAssignmentStatement>(&*inner_if->else_statement), nullptr);
}

TEST(parser_grammar, experimental_if_statement_requires_complete_input)
{
    Hermit::parser::Grammar grammar;
    Hermit::parser::Statement statement;
    Hermit::parser::PlaceholderResult placeholder;
    EXPECT_FALSE(grammar.ParseStatement("if(1)value=1 trailing", statement));
    ASSERT_TRUE(grammar.ParseStatementPlaceholder("{{if(1)value=1 else value=2}}", placeholder));
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&placeholder) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 1U);
}
#endif

#if defined(HERMIT_ENABLE_EXPERIMENTAL_WHILE_STATEMENTS)
TEST(parser, experimental_while_rechecks_condition_and_supports_nested_loops)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("counter", 0);

    EXPECT_EQ(Hermit::parser::Evaluate("{{while(0)counter+=1 while(counter<3){counter+=1} while(counter<5)counter+=1}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("counter"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("counter")), "5");

    ctx.set("outer", 0);
    ctx.set("inner", 0);
    ctx.set("total", 0);
    EXPECT_EQ(Hermit::parser::Evaluate("{{while(outer<3){inner=0 while(inner<2){total+=1 inner+=1} outer+=1}}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("total")), "6");
}

TEST(parser, experimental_while_iteration_budget_is_shared_and_allows_exact_limit)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("counter", 0);

    EXPECT_EQ(Hermit::parser::Evaluate("{{while(counter<5000)counter+=1 while(counter<10000)counter+=1}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("counter")), "10000");
}

TEST(parser, experimental_while_stops_after_budget_and_preserves_completed_side_effects)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("counter", 0);

    EXPECT_EQ(Hermit::parser::Evaluate("{{while(counter<10000)counter+=1 while(1)counter+=1}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("counter"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("counter")), "10000");
}

TEST(parser_grammar, experimental_while_builds_nested_ast_and_requires_complete_input)
{
    Hermit::parser::Grammar grammar;
    Hermit::parser::Statement statement;
    ASSERT_TRUE(grammar.ParseStatement("while(1){while(0)value+=1}", statement));
    const auto* outer_while{ boost::get<Hermit::parser::WhileStatement>(&statement) };
    ASSERT_NE(outer_while, nullptr);
    const auto* body{ boost::get<Hermit::parser::CompoundStatement>(&outer_while->statement) };
    ASSERT_NE(body, nullptr);
    ASSERT_EQ(body->statements.size(), 1U);
    EXPECT_NE(boost::get<Hermit::parser::WhileStatement>(&body->statements.front()), nullptr);
    EXPECT_FALSE(grammar.ParseStatement("while(1)value+=1 trailing", statement));
}
#endif

#if defined(HERMIT_ENABLE_EXPERIMENTAL_INCREMENT_DECREMENT)
TEST(parser, experimental_increment_and_decrement_preserve_prefix_postfix_values)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("value", 5);

    EXPECT_EQ(Hermit::parser::Evaluate("{{++value}}", cfg, ctx), "6");
    EXPECT_EQ(Hermit::parser::Evaluate("{{value++}}", cfg, ctx), "6");
    EXPECT_EQ(Hermit::parser::Evaluate("{{--value}}", cfg, ctx), "6");
    EXPECT_EQ(Hermit::parser::Evaluate("{{value--}}", cfg, ctx), "6");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("value")), "5");

    EXPECT_EQ(Hermit::parser::Evaluate("{{value=1 old=value++ new=++value}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("old")), "1");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("new")), "3");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("value")), "3");
}

TEST(parser, experimental_increment_and_decrement_reject_invalid_targets_and_types)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("integer", 1);
    ctx.set("boolean", true);
    ctx.set("floating", 1.5);

    EXPECT_EQ(Hermit::parser::Evaluate("{{++(integer)}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::parser::Evaluate("{{1++}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::parser::Evaluate("{{integer++++}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::parser::Evaluate("{{++missing}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::parser::Evaluate("{{boolean++}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::parser::Evaluate("{{--floating}}", cfg, ctx), "");
    EXPECT_EQ(ctx.get("missing"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("integer")), "1");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("boolean")), "1");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("floating")), "1.5");
}

TEST(parser, experimental_increment_and_decrement_reject_integer_overflow_without_mutation)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("maximum", (std::numeric_limits<int>::max)());
    ctx.set("minimum", (std::numeric_limits<int>::min)());

    EXPECT_EQ(Hermit::parser::Evaluate("{{maximum++}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::parser::Evaluate("{{--minimum}}", cfg, ctx), "");
    EXPECT_EQ(*boost::get<int>(ctx.get("maximum")), (std::numeric_limits<int>::max)());
    EXPECT_EQ(*boost::get<int>(ctx.get("minimum")), (std::numeric_limits<int>::min)());
}

TEST(parser, experimental_increment_and_decrement_work_in_loop_conditions_and_bodies)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("counter", 0);

    EXPECT_EQ(Hermit::parser::Evaluate("{{while(counter++<3)counter+=1}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("counter")), "5");
}

TEST(parser_grammar, experimental_increment_and_decrement_require_complete_expression_input)
{
    Hermit::parser::Grammar grammar;
    Hermit::parser::PlaceholderResult placeholder;
    EXPECT_TRUE(grammar.ParseStatementPlaceholder("{{value=++value}}", placeholder));
    EXPECT_FALSE(grammar.ParseStatementPlaceholder("{{value=++value trailing}}", placeholder));
}
#endif

// Boost.Spirit requires the nested alias name `type` for transform_attribute test customizations.
namespace boost::spirit::traits
{
    template<>
    struct transform_attribute<hermit::parser::Placeholder, hermit::parser::Expression, boost::spirit::qi::domain>
    {
        using type = hermit::parser::Expression;

        static type pre(hermit::parser::Placeholder&)
        {
            return {};
        }

        static void post(hermit::parser::Placeholder& value, type attribute)
        {
            value.content = std::move(attribute);
        }

        static void fail(hermit::parser::Placeholder&)
        {
        }
    };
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

#if defined(HERMIT_ENABLE_EXPERIMENTAL_STATEMENTS)
TEST(parser_grammar, parses_if_statement_into_condition_and_compound_body_fields)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    const auto ast{ Hermit::parser::Parse("{{if(1){selected=7}}}", cfg, ctx) };
    ASSERT_EQ(ast.size(), 1U);
    const auto* placeholder{ boost::get<Hermit::parser::Placeholder>(&ast.front()) };
    ASSERT_NE(placeholder, nullptr);
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&placeholder->content) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 1U);
    const auto* if_statement{ boost::get<Hermit::parser::IfStatement>(&statements->front()) };
    ASSERT_NE(if_statement, nullptr);
    ASSERT_EQ(if_statement->condition.size(), 1U);
    const auto* body{ boost::get<Hermit::parser::CompoundStatement>(&if_statement->statement) };
    ASSERT_NE(body, nullptr);
    ASSERT_EQ(body->statements.size(), 1U);
    EXPECT_NE(boost::get<Hermit::parser::AssignmentStatement>(&body->statements.front()), nullptr);
}

TEST(parser_grammar, identifies_wrong_control_body_alternative_for_unbraced_adjacent_statements)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    const auto ast{ Hermit::parser::Parse("{{if(1)a=1 b=2}}", cfg, ctx) };
    ASSERT_EQ(ast.size(), 1U);
    const auto* placeholder{ boost::get<Hermit::parser::Placeholder>(&ast.front()) };
    ASSERT_NE(placeholder, nullptr);
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&placeholder->content) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 2U);
    EXPECT_NE(boost::get<Hermit::parser::IfStatement>(&statements->front()), nullptr);
    EXPECT_NE(boost::get<Hermit::parser::AssignmentStatement>(&statements->back()), nullptr);
}

TEST(parser_grammar, records_unbraced_and_nested_if_bodies_as_distinct_ast_nodes)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    const auto ast{ Hermit::parser::Parse("{{if(0)if(1)selected=7}}", cfg, ctx) };
    ASSERT_EQ(ast.size(), 1U);
    const auto* placeholder{ boost::get<Hermit::parser::Placeholder>(&ast.front()) };
    ASSERT_NE(placeholder, nullptr);
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&placeholder->content) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 1U);
    const auto* outer_if{ boost::get<Hermit::parser::IfStatement>(&statements->front()) };
    ASSERT_NE(outer_if, nullptr);
    ASSERT_EQ(outer_if->condition.size(), 1U);
    const auto* inner_if{ boost::get<Hermit::parser::IfStatement>(&outer_if->statement) };
    ASSERT_NE(inner_if, nullptr);
    ASSERT_EQ(inner_if->condition.size(), 1U);
    EXPECT_NE(boost::get<Hermit::parser::AssignmentStatement>(&inner_if->statement), nullptr);
    EXPECT_FALSE(inner_if->else_statement);
    EXPECT_FALSE(outer_if->else_statement);
}

TEST(parser, evaluates_false_if_without_running_its_body)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    EXPECT_EQ(Hermit::parser::Evaluate("{{if(0)selected=7}}after", cfg, ctx), "after");
    EXPECT_EQ(ctx.get("selected"), nullptr);
}

TEST(parser, evaluates_nested_if_and_while_statements)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("counter", 0);
    EXPECT_EQ(Hermit::parser::Evaluate("{{if(1){if(1)counter=counter+1 while(counter<2){counter+=1}}}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("counter"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("counter")), "2");
}

TEST(parser_grammar, parses_else_body_into_if_ast)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    const auto ast{ Hermit::parser::Parse("{{if(0){selected=1}else{selected=2}}}", cfg, ctx) };
    ASSERT_EQ(ast.size(), 1U);
    const auto* placeholder{ boost::get<Hermit::parser::Placeholder>(&ast.front()) };
    ASSERT_NE(placeholder, nullptr);
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&placeholder->content) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 1U);
    const auto* if_statement{ boost::get<Hermit::parser::IfStatement>(&statements->front()) };
    ASSERT_NE(if_statement, nullptr);
    ASSERT_TRUE(if_statement->else_statement);
    EXPECT_NE(boost::get<Hermit::parser::CompoundStatement>(&*if_statement->else_statement), nullptr);
}

TEST(parser, executes_if_and_else_branches_exclusively)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    EXPECT_EQ(Hermit::parser::Evaluate("{{if(1){selected=1}else{selected=2}}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("selected"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("selected")), "1");
    EXPECT_EQ(Hermit::parser::Evaluate("{{if(0){selected=3}else{selected=4}}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("selected")), "4");
}

TEST(parser, binds_else_to_the_nearest_if)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    const auto ast{ Hermit::parser::Parse("{{if(1)if(0)selected=1 else selected=2}}", cfg, ctx) };
    ASSERT_EQ(ast.size(), 1U);
    const auto* placeholder{ boost::get<Hermit::parser::Placeholder>(&ast.front()) };
    ASSERT_NE(placeholder, nullptr);
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&placeholder->content) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 1U);
    const auto* outer_if{ boost::get<Hermit::parser::IfStatement>(&statements->front()) };
    ASSERT_NE(outer_if, nullptr);
    EXPECT_FALSE(outer_if->else_statement);
    const auto* inner_if{ boost::get<Hermit::parser::IfStatement>(&outer_if->statement) };
    ASSERT_NE(inner_if, nullptr);
    ASSERT_TRUE(inner_if->else_statement);
    EXPECT_NE(boost::get<Hermit::parser::AssignmentStatement>(&*inner_if->else_statement), nullptr);
    EXPECT_EQ(Hermit::parser::Evaluate("{{if(1)if(0)selected=1 else selected=2}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("selected"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("selected")), "2");
}

TEST(parser, executes_if_compound_and_while_statements_without_expanding_them)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("counter", 0);
    EXPECT_EQ(Hermit::parser::Evaluate("before{{if(1){selected=7}}}{{while(counter<3)counter+=1}}after", cfg, ctx), "beforeafter");
    ASSERT_NE(ctx.get("selected"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("selected")), "7");
    ASSERT_NE(ctx.get("counter"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("counter")), "3");
}

TEST(parser, evaluates_assignment_and_reuses_context)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    EXPECT_EQ(Hermit::parser::EvaluateRecursive("{{ x = 4 }}{{ x + 3 }}", cfg, 4, ctx), "7");
    ASSERT_NE(ctx.get("x"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("x")), "4");
}

TEST(parser, expands_expression_result_and_discards_statement_result)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    EXPECT_EQ(Hermit::parser::Evaluate("{{ 1 + 2 }}", cfg, ctx), "3");
    EXPECT_EQ(Hermit::parser::Evaluate("{{ assigned = 7 }}{{ assigned }}", cfg, ctx), "7");
}

TEST(parser, evaluates_expression_statement_without_expanding_its_value)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("counter", 0);
    EXPECT_EQ(Hermit::parser::Evaluate("{{ 1 + 2; }}", cfg, ctx), "");
    EXPECT_EQ(Hermit::parser::Evaluate("{{if(1)counter++;else counter--;}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("counter"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("counter")), "1");

    const auto ast{ Hermit::parser::Parse("{{counter++;}}", cfg, ctx) };
    ASSERT_EQ(ast.size(), 1U);
    const auto* placeholder{ boost::get<Hermit::parser::Placeholder>(&ast.front()) };
    ASSERT_NE(placeholder, nullptr);
    const auto* statements{ boost::get<std::vector<Hermit::parser::Statement>>(&placeholder->content) };
    ASSERT_NE(statements, nullptr);
    ASSERT_EQ(statements->size(), 1U);
    const auto* expression_statement{ boost::get<Hermit::parser::ExpressionStatement>(&statements->front()) };
    ASSERT_NE(expression_statement, nullptr);
    EXPECT_EQ(expression_statement->expression.size(), 1U);
}

TEST(parser, backtracks_from_incomplete_statement_placeholder_to_expression)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("value", 5);

    EXPECT_EQ(Hermit::parser::Evaluate("{{value + 1}}", cfg, ctx), "6");
    EXPECT_EQ(Hermit::parser::Evaluate("{{value + 1;}}", cfg, ctx), "");
    EXPECT_THROW(Hermit::parser::Parse("{{if(1)value + }}", cfg, ctx), std::exception);
    EXPECT_THROW(Hermit::parser::Parse("{{while(1){value += 1}}", cfg, ctx), std::exception);
}

TEST(parser, supports_expression_statements_in_compound_control_bodies)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("counter", 0);

    EXPECT_EQ(Hermit::parser::Evaluate("{{if(1){counter++; counter + 100;}}}", cfg, ctx), "");
    EXPECT_EQ(Hermit::parser::Evaluate("{{while(counter<3){counter++;}}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("counter"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("counter")), "3");
}

TEST(parser, supports_expression_statement_as_unbraced_if_body_with_else)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    ctx.set("counter", 0);

    EXPECT_EQ(Hermit::parser::Evaluate("{{if(1)counter++;else counter--;}}", cfg, ctx), "");
    ASSERT_NE(ctx.get("counter"), nullptr);
    EXPECT_EQ(Hermit::ValueToString(*ctx.get("counter")), "1");
}
#endif

#if !defined(HERMIT_ENABLE_EXPERIMENTAL_STATEMENTS) && !defined(HERMIT_ENABLE_EXPERIMENTAL_STAGE8_STATEMENTS) && !defined(HERMIT_ENABLE_EXPERIMENTAL_EXPRESSION_STATEMENTS) && !defined(HERMIT_ENABLE_EXPERIMENTAL_ASSIGNMENTS) && !defined(HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_ASSIGNMENTS) && !defined(HERMIT_ENABLE_EXPERIMENTAL_COMPOUND_STATEMENTS) && !defined(HERMIT_ENABLE_EXPERIMENTAL_IF_STATEMENTS) && !defined(HERMIT_ENABLE_EXPERIMENTAL_WHILE_STATEMENTS) && !defined(HERMIT_ENABLE_EXPERIMENTAL_INCREMENT_DECREMENT)
TEST(parser, rejects_disabled_statement_syntax)
{
    hermit::Config cfg;
    hermit::Context ctx;
    ctx.set("value", 0);

    EXPECT_EQ(hermit::parser::Evaluate("{{1 + 2}}", cfg, ctx), "3");
    EXPECT_EQ(hermit::parser::Evaluate("{{string(42)}}", cfg, ctx), "42");

    EXPECT_THROW(hermit::parser::Parse("{{value = 1}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{value++;}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{value++}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{++value}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{if(1){value=1}}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{while(0)value=1}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{{value=1}}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{1 + 2;}}", cfg, ctx), std::exception);
    ASSERT_NE(ctx.get("value"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*ctx.get("value")), "0");

    hermit::parser::Grammar grammar;
    hermit::parser::ExpressionStatement expression_statement;
    hermit::parser::Statement statement;
    hermit::parser::PlaceholderResult placeholder;
    EXPECT_FALSE(grammar.ParseExpressionStatement("1 + 2;", expression_statement));
    EXPECT_FALSE(grammar.ParseStatement("value = 1", statement));
    EXPECT_FALSE(grammar.ParseStatement("{value=1}", statement));
    EXPECT_FALSE(grammar.ParseStatementPlaceholder("{{value = 1}}", placeholder));
}
#endif

TEST(parser_grammar, reserves_control_and_boolean_keywords_as_identifiers)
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
    EXPECT_THROW(hermit::parser::Parse("{{if}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{else}}", cfg, ctx), std::exception);
    EXPECT_THROW(hermit::parser::Parse("{{while}}", cfg, ctx), std::exception);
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
    EXPECT_EQ(hermit::parser::Evaluate("{{ json_literal(\"a\\\"b\") }}", cfg, ctx), "a\\\"b");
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

#if defined(HERMIT_ENABLE_EXPERIMENTAL_STATEMENTS)
TEST(parser, evaluates_only_the_selected_conditional_branch)
{
    Hermit::Config cfg;
    Hermit::Context ctx;
    EXPECT_EQ(Hermit::parser::Evaluate("{{ 1 ? (selected = 7) : (unselected = 8) }}{{ selected }}", cfg, ctx), "7");
    EXPECT_EQ(ctx.get("unselected"), nullptr);
}

#endif

TEST(parser_grammar, rejects_conditional_expression_without_else_branch)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_THROW(hermit::parser::Parse("{{ 1 ? 2 }}", cfg, ctx), std::exception);
}

