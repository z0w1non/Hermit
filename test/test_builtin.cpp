#include <string>
#include <string_view>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>

#include <gtest/gtest.h>

#include "public.hpp"
#include "errors.hpp"

#include "builtin.hpp"
#include "config.hpp"
#include "context.hpp"
#include "filesystem.hpp"

TEST(builtin, injects_environment_accessors)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> get_arguments{ std::string{"NAME"} };
    const hermit::builtin::MacroArgument get_args{ get_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::GetEnv(get_args, [](std::string_view key) -> std::optional<std::string> { EXPECT_EQ(key, "NAME"); return std::string{"injected"}; })), "injected");
    const std::vector<hermit::Value> set_arguments{ std::string{"NAME"}, std::string{"value"} };
    const hermit::builtin::MacroArgument set_args{ set_arguments, cfg, ctx };
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::SetEnv(set_args, [](std::string_view key, std::string_view value) { EXPECT_EQ(key, "NAME"); EXPECT_EQ(value, "value"); return true; })).empty());
}

TEST(builtin, returns_empty_for_missing_environment_and_ignores_setter_result)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> get_arguments{ std::string{ "MISSING" } };
    const hermit::builtin::MacroArgument get_args{ get_arguments, cfg, ctx };
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::GetEnv(get_args, [](std::string_view) { return std::optional<std::string>{}; })).empty());

    const std::vector<hermit::Value> set_arguments{ std::string{ "NAME" }, std::string{ "value" } };
    const hermit::builtin::MacroArgument set_args{ set_arguments, cfg, ctx };
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::SetEnv(set_args, [](std::string_view, std::string_view) { return false; })).empty());
}

TEST(builtin, injects_text_file_reader_with_configured_path)
{
    hermit::Config cfg;
    cfg.base_path = "configured-base";
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "input" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::File(args, [](std::string_view path, const hermit::Config& reader_cfg) {
        EXPECT_EQ(path, "input");
        EXPECT_EQ(reader_cfg.base_path, "configured-base");
        return std::string{ "macro content" };
    })), "macro content");
}

TEST(builtin, propagates_text_file_reader_failure)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "missing.txt" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::File(args, [](std::string_view, const hermit::Config&) -> std::string { throw std::runtime_error{ "read failed" }; }), std::runtime_error);
}

TEST(builtin, file_macro_default_reader_complements_extension_and_base_path)
{
    const std::filesystem::path base_path{ std::filesystem::temp_directory_path() / "hermit_builtin_file_macro_test" };
    std::filesystem::remove_all(base_path);
    std::filesystem::create_directories(base_path);
    const std::filesystem::path input_path{ base_path / "input.txt" };
    {
        std::ofstream output{ input_path };
        ASSERT_TRUE(output.is_open());
        output << "default file content";
    }

    hermit::Config cfg;
    cfg.base_path = base_path.string();
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "input" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };

    EXPECT_EQ(hermit::ValueToString(hermit::builtin::File(args)), "default file content");

    std::filesystem::remove_all(base_path);
}

TEST(builtin, generate_macro_injects_completion_requests)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.completions_target = "/completion";
    cfg.llm.token_count_target = "/token-count";
    cfg.llm.max_completion_iterations = 2;
    cfg.llm.min_completion_tokens = 5;
    cfg.llm.generation_suffix = "!";
    cfg.tg.common.max_tokens = 16;
    cfg.tg.common.truncation_length = 100;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "generated prompt" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    int request_count{};
    const hermit::public_api::HttpExecutor executor{ [&request_count](const hermit::public_api::HttpRequestData& request)
    {
        ++request_count;
        if (request.target == "/token-count")
        {
            const int length{ request_count == 1 ? 0 : 5 };
            return hermit::public_api::HttpResponseData{ 200, "{\"length\":" + std::to_string(length) + "}" };
        }
        EXPECT_EQ(request.target, "/completion");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("prompt"), "generated prompt");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"text":"mock result"}]})" };
    } };

    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Generated(args, executor)), "mock result!");
    EXPECT_EQ(request_count, 3);
}

TEST(builtin, generate_macro_propagates_injected_http_failure)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.token_count_target = "/token-count";
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "generated prompt" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "unavailable" };
    } };

    EXPECT_THROW(hermit::builtin::Generated(args, executor), hermit::HttpStatusException);
}

TEST(builtin, generate_macro_rejects_ignored_extra_arguments_before_io)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "prompt" }, std::string{ "ignored" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    bool executor_called{};
    const hermit::public_api::HttpExecutor executor{ [&executor_called](const hermit::public_api::HttpRequestData&)
    {
        executor_called = true;
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"text":"unexpected"}]})" };
    } };

    EXPECT_THROW(hermit::builtin::Generated(args), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::Generated(args, executor), hermit::MacroException);
    EXPECT_FALSE(executor_called);
}

TEST(builtin, summarize_macro_injects_completion_and_expands_temporary_variables)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.completions_target = "/completion";
    cfg.llm.token_count_target = "/token-count";
    cfg.llm.max_completion_iterations = 1;
    cfg.llm.min_completion_tokens = 1;
    cfg.llm.strip_section_start = "[reason]";
    cfg.llm.strip_section_end = "[/reason]";
    cfg.tg.common.max_tokens = 16;
    cfg.tg.common.truncation_length = 100;
    cfg.lru_cache = hermit::Config::Cache{ [](std::string_view value) { return static_cast<int>(value.size()); } };
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "{{target}}\nmax={{max_tokens}}" },
        std::string{ "source text" }, 5 };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    std::vector<std::string> targets;
    const hermit::public_api::HttpExecutor executor{ [&targets](const hermit::public_api::HttpRequestData& request)
    {
        targets.push_back(request.target);
        if (request.target == "/token-count")
        {
            return hermit::public_api::HttpResponseData{ 200, R"({"length":0})" };
        }
        EXPECT_EQ(nlohmann::json::parse(request.body).at("prompt"), "source text\nmax=5");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"choices":[{"text":"[reason]private[/reason]one\nsummary words"}]})" };
    } };

    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Summary(args, executor)), "one");
    ASSERT_EQ(targets.size(), 3U);
    EXPECT_EQ(targets[0], "/token-count");
    EXPECT_EQ(targets[1], "/completion");
    EXPECT_EQ(targets[2], "/token-count");
    EXPECT_EQ(ctx.get("target"), nullptr);
    EXPECT_EQ(ctx.get("max_tokens"), nullptr);
}

TEST(builtin, summarize_macro_propagates_injected_http_failure)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.token_count_target = "/token-count";
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "{{target}}" }, std::string{ "source" }, 5 };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "unavailable" };
    } };

    EXPECT_THROW(hermit::builtin::Summary(args, executor), hermit::HttpStatusException);
    EXPECT_EQ(ctx.get("target"), nullptr);
    EXPECT_EQ(ctx.get("max_tokens"), nullptr);
}

TEST(builtin, llm_request_macros_require_text_backend_before_io)
{
    hermit::Config cfg;
    bool token_counter_called{};
    bool http_executor_called{};
    cfg.lru_cache = hermit::Config::Cache{ [&token_counter_called](std::string_view value)
    {
        token_counter_called = true;
        return static_cast<int>(value.size());
    } };
    hermit::Context ctx;
    const std::vector<hermit::Value> generated_arguments{ std::string{ "prompt" } };
    const hermit::builtin::MacroArgument generated_args{ generated_arguments, cfg, ctx };
    const std::vector<hermit::Value> summary_arguments{ std::string{ "prompt" }, std::string{ "target" }, 8 };
    const hermit::builtin::MacroArgument summary_args{ summary_arguments, cfg, ctx };
    const hermit::public_api::HttpExecutor executor{ [&http_executor_called](const hermit::public_api::HttpRequestData&)
    {
        http_executor_called = true;
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"text":"unexpected"}]})" };
    } };

    EXPECT_THROW(hermit::builtin::Generated(generated_args), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::Generated(generated_args, executor), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::Summary(summary_args), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::Summary(summary_args, executor), hermit::MacroException);
    EXPECT_FALSE(token_counter_called);
    EXPECT_FALSE(http_executor_called);

    EXPECT_EQ(hermit::ExpandMacro("before{{generate(\"prompt\")}}/{{summarize(\"prompt\", \"target\", 8)}}after", cfg, ctx), "before/after");
    EXPECT_FALSE(token_counter_called);
    EXPECT_FALSE(http_executor_called);
}

TEST(builtin, injects_random_source)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> random_arguments{ 1, 9 };
    const hermit::builtin::MacroArgument random_args{ random_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Random(random_args, [](std::int64_t min, std::int64_t max) { EXPECT_EQ(min, 1); EXPECT_EQ(max, 9); return std::int64_t{ 4 }; })), "4");
    const std::vector<hermit::Value> choice_arguments{ std::string{"first"}, std::string{"second"} };
    const hermit::builtin::MacroArgument choice_args{ choice_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Choice(choice_args, [](std::int64_t min, std::int64_t max) { EXPECT_EQ(min, 0); EXPECT_EQ(max, 1); return std::int64_t{ 1 }; })), "second");
}

TEST(builtin, registry_exposes_supported_macros_and_rejects_unknown_names)
{
    for (const std::string_view name : { "int", "double", "char", "string", "file", "head", "tail", "head_and_tail", "json_escape", "get_env", "set_env", "generate", "random", "choice", "summarize", "root_path", "parent_path", "file_stem", "file_extension" })
        EXPECT_TRUE(hermit::builtin::GetMacro(name).has_value()) << name;
    for (const std::string_view name : { "head_tail", "json_literal", "getenv", "setenv", "generated", "summary", "root", "parent", "stem", "extension" })
        EXPECT_FALSE(hermit::builtin::GetMacro(name).has_value()) << name;
    EXPECT_FALSE(hermit::builtin::GetMacro("unknown_macro").has_value());
    EXPECT_FALSE(hermit::builtin::GetMacro("code_block").has_value());
}

TEST(builtin, descriptive_path_macro_names_return_expected_components)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_EQ(hermit::ExpandMacro("{{root_path(\"folder/example.txt\")}}|{{parent_path(\"folder/example.txt\")}}|{{file_stem(\"folder/example.txt\")}}|{{file_extension(\"folder/example.txt\")}}", cfg, ctx), "|folder|example|.txt");
    EXPECT_EQ(hermit::ExpandMacro("{{json_escape(\"text\")}}", cfg, ctx), "text");
}

TEST(builtin, invokes_registry_macro_through_type_erased_callable)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ 123 };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    const std::optional<hermit::builtin::Macro> macro{ hermit::builtin::GetMacro("string") };
    ASSERT_TRUE(macro.has_value());
    EXPECT_EQ(hermit::ValueToString((*macro)(args)), "123");
}

TEST(builtin, converts_macro_arguments_and_rejects_invalid_argument_counts)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> int_arguments{ std::string{ "42" } };
    const std::vector<hermit::Value> double_arguments{ 7 };
    const hermit::builtin::MacroArgument int_args{ int_arguments, cfg, ctx };
    const hermit::builtin::MacroArgument double_args{ double_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Int(int_args)), "42");
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Double(double_args)), "7");

    const std::vector<hermit::Value> char_arguments{ 'A' };
    const hermit::builtin::MacroArgument char_args{ char_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Char(char_args)), "A");

    const std::vector<hermit::Value> string_arguments{ 7 };
    const hermit::builtin::MacroArgument string_args{ string_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::String(string_args)), "7");

}

TEST(builtin, rejects_missing_required_arguments_before_side_effects)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> no_arguments;
    const hermit::builtin::MacroArgument args{ no_arguments, cfg, ctx };

    EXPECT_THROW(hermit::builtin::File(args), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::GetEnv(args), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::SetEnv(args), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::Generated(args), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::Choice(args), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::JsonLiteral(args), hermit::MacroException);

    const std::vector<hermit::Value> too_many_arguments{ std::string{ "a" }, std::string{ "b" }, std::string{ "c" } };
    const hermit::builtin::MacroArgument too_many_args{ too_many_arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::File(too_many_args), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::Random(too_many_args), hermit::MacroException);
}

TEST(builtin, set_env_macro_rejects_ignored_extra_arguments_before_side_effects)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "NAME" }, std::string{ "value" }, std::string{ "ignored" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    bool setter_called{};

    EXPECT_THROW(hermit::builtin::SetEnv(args,
        [&setter_called](std::string_view, std::string_view)
        {
            setter_called = true;
            return true;
        }), hermit::MacroException);
    EXPECT_FALSE(setter_called);
}

TEST(builtin, rejects_invalid_value_types_before_invoking_injected_boundaries)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> invalid_file_arguments{ 7 };
    const hermit::builtin::MacroArgument invalid_file_args{ invalid_file_arguments, cfg, ctx };
    bool reader_invoked{};
    EXPECT_THROW(hermit::builtin::File(invalid_file_args,
        [&reader_invoked](std::string_view, const hermit::Config&)
        {
            reader_invoked = true;
            return std::string{};
        }), std::exception);
    EXPECT_FALSE(reader_invoked);

    const std::vector<hermit::Value> invalid_getenv_arguments{ 7 };
    const hermit::builtin::MacroArgument invalid_getenv_args{ invalid_getenv_arguments, cfg, ctx };
    bool getter_invoked{};
    EXPECT_THROW(hermit::builtin::GetEnv(invalid_getenv_args,
        [&getter_invoked](std::string_view)
        {
            getter_invoked = true;
            return std::optional<std::string>{};
        }), std::exception);
    EXPECT_FALSE(getter_invoked);

    const std::vector<hermit::Value> invalid_setenv_arguments{ std::string{ "NAME" }, 7 };
    const hermit::builtin::MacroArgument invalid_setenv_args{ invalid_setenv_arguments, cfg, ctx };
    bool setter_invoked{};
    EXPECT_THROW(hermit::builtin::SetEnv(invalid_setenv_args,
        [&setter_invoked](std::string_view, std::string_view)
        {
            setter_invoked = true;
            return true;
        }), std::exception);
    EXPECT_FALSE(setter_invoked);

    const std::vector<hermit::Value> invalid_path_arguments{ 7 };
    const hermit::builtin::MacroArgument invalid_path_args{ invalid_path_arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::Parent(invalid_path_args), std::exception);

    const std::vector<hermit::Value> invalid_json_arguments{ 7 };
    const hermit::builtin::MacroArgument invalid_json_args{ invalid_json_arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::JsonLiteral(invalid_json_args), std::exception);

    bool executor_invoked{};
    const hermit::public_api::HttpExecutor executor{ [&executor_invoked](const hermit::public_api::HttpRequestData&)
    {
        executor_invoked = true;
        return hermit::public_api::HttpResponseData{};
    } };
    const std::vector<hermit::Value> invalid_generated_arguments{ 7 };
    const hermit::builtin::MacroArgument invalid_generated_args{ invalid_generated_arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::Generated(invalid_generated_args, executor), std::exception);
    EXPECT_FALSE(executor_invoked);

    const std::vector<hermit::Value> invalid_summary_arguments{ std::string{ "prompt" }, 7, 5 };
    const hermit::builtin::MacroArgument invalid_summary_args{ invalid_summary_arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::Summary(invalid_summary_args, executor), std::exception);
    EXPECT_FALSE(executor_invoked);
}

TEST(builtin, escapes_json)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> json_arguments{ std::string{ "a\"b\n" } };
    const hermit::builtin::MacroArgument json_args{ json_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::JsonLiteral(json_args)), "a\\\"b\\n");

}

TEST(builtin, escapes_json_control_characters_and_backslashes)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "\\\"\t\r" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::JsonLiteral(args)), "\\\\\\\"\\t\\r");
}

TEST(builtin, applies_path_macros_to_relative_paths)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "dir/file.txt" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Parent(args)), "dir");
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Stem(args)), "file");
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Extension(args)), ".txt");
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::Root(args)).empty());
}

TEST(builtin, handles_extensionless_relative_paths)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "README" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::Parent(args)).empty());
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Stem(args)), "README");
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::Extension(args)).empty());
}

TEST(builtin, returns_platform_root_for_absolute_paths)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::filesystem::path absolute_path{ std::filesystem::temp_directory_path() / "macro.txt" };
    const std::vector<hermit::Value> arguments{ absolute_path.string() };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Root(args)), absolute_path.root_path().string());
}

TEST(builtin, returns_empty_components_for_empty_path)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{} };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::Root(args)).empty());
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::Parent(args)).empty());
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::Stem(args)).empty());
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::Extension(args)).empty());
}

TEST(builtin, preserves_compound_stem_before_final_extension)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "archive.tar.gz" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Stem(args)), "archive.tar");
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Extension(args)), ".gz");
}

TEST(builtin, uses_injected_random_bounds_for_default_arguments)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments;
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Random(args, [](std::int64_t min, std::int64_t max) {
        EXPECT_EQ(min, 0);
        EXPECT_EQ(max, static_cast<std::int64_t>((std::numeric_limits<std::uint32_t>::max)()));
        return std::int64_t{ 3 };
    })), "3");
}

TEST(builtin, choice_returns_the_only_candidate_without_random_selection)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> arguments{ std::string{ "only" } };
    const hermit::builtin::MacroArgument args{ arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Choice(args, [](std::int64_t min, std::int64_t max) {
        EXPECT_EQ(min, 0);
        EXPECT_EQ(max, 0);
        return std::int64_t{ 0 };
    })), "only");
}

TEST(builtin, supports_partial_random_bounds_and_non_string_choice_values)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> random_arguments{ 5 };
    const hermit::builtin::MacroArgument random_args{ random_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Random(random_args, [](std::int64_t min, std::int64_t max) {
        EXPECT_EQ(min, 5);
        EXPECT_EQ(max, static_cast<std::int64_t>((std::numeric_limits<std::uint32_t>::max)()));
        return std::int64_t{ 6 };
    })), "6");

    const std::vector<hermit::Value> choice_arguments{ 11, true };
    const hermit::builtin::MacroArgument choice_args{ choice_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Choice(choice_args, [](std::int64_t, std::int64_t) { return std::int64_t{ 1 }; })), "1");
}

TEST(builtin, rejects_injected_random_results_outside_requested_bounds)
{
    hermit::Config cfg;
    hermit::Context ctx;
    const std::vector<hermit::Value> random_arguments{ 2, 4 };
    const hermit::builtin::MacroArgument random_args{ random_arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::Random(random_args, [](std::int64_t, std::int64_t) { return std::int64_t{ 5 }; }), std::exception);

    const std::vector<hermit::Value> choice_arguments{ std::string{ "only" } };
    const hermit::builtin::MacroArgument choice_args{ choice_arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::Choice(choice_args, [](std::int64_t, std::int64_t) { return std::int64_t{ 1 }; }), std::exception);

    const std::vector<hermit::Value> reversed_arguments{ 5, 2 };
    const hermit::builtin::MacroArgument reversed_args{ reversed_arguments, cfg, ctx };
    bool source_invoked{};
    EXPECT_THROW(hermit::builtin::Random(reversed_args, [&source_invoked](std::int64_t, std::int64_t) {
        source_invoked = true;
        return std::int64_t{ 3 };
    }), std::exception);
    EXPECT_FALSE(source_invoked);
}

TEST(builtin, truncates_head_and_tail_macros_using_cached_token_counts)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.lru_cache = hermit::Config::Cache{ [](std::string_view value) { return static_cast<int>(value.size()); } };
    hermit::Context ctx;
    const std::vector<hermit::Value> head_arguments{ std::string{ "aa\nbbb\ncccc" }, 2 };
    const hermit::builtin::MacroArgument head_args{ head_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Head(head_args)), "aa");

    const std::vector<hermit::Value> tail_arguments{ std::string{ "aa\nbbb\ncccc" }, 4 };
    const hermit::builtin::MacroArgument tail_args{ tail_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::Tail(tail_args)), "cccc");

    const std::vector<hermit::Value> head_and_tail_arguments{ std::string{ "aa\nbbb\ncccc" }, 1, 1 };
    const hermit::builtin::MacroArgument head_and_tail_args{ head_and_tail_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::HeadTail(head_and_tail_args)), "..." );

    const std::vector<hermit::Value> unchanged_arguments{ std::string{ "aa\nbbb\ncccc" }, 20, 20 };
    const hermit::builtin::MacroArgument unchanged_args{ unchanged_arguments, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::HeadTail(unchanged_args)), "aa\nbbb\ncccc");
    EXPECT_EQ(hermit::ExpandMacro("{{head_and_tail(\"aa\\nbbb\\ncccc\", 2, 4)}}", cfg, ctx), "aa...cccc");
}

TEST(builtin, truncation_budgets_reject_negative_and_do_not_overflow)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.lru_cache = hermit::Config::Cache{ [](std::string_view value) { return static_cast<int>(value.size()); } };
    hermit::Context ctx;
    const std::vector<hermit::Value> negative{ std::string{ "sample" }, -1 };
    const hermit::builtin::MacroArgument negative_args{ negative, cfg, ctx };
    EXPECT_THROW(hermit::builtin::Head(negative_args), hermit::MacroException);
    EXPECT_THROW(hermit::builtin::Tail(negative_args), hermit::MacroException);
    const std::vector<hermit::Value> negative_pair{ std::string{ "sample" }, 0, -1 };
    const hermit::builtin::MacroArgument negative_pair_args{ negative_pair, cfg, ctx };
    EXPECT_THROW(hermit::builtin::HeadTail(negative_pair_args), hermit::MacroException);
    const std::vector<hermit::Value> large{ std::string{ "sample" }, std::numeric_limits<int>::max(),
        std::numeric_limits<int>::max() };
    const hermit::builtin::MacroArgument large_args{ large, cfg, ctx };
    EXPECT_EQ(hermit::ValueToString(hermit::builtin::HeadTail(large_args)), "sample");
}

TEST(builtin, preserves_empty_input_in_truncation_macros)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.lru_cache = hermit::Config::Cache{ [](std::string_view value) { return static_cast<int>(value.size()); } };
    hermit::Context ctx;
    const std::vector<hermit::Value> head_arguments{ std::string{}, 1 };
    const hermit::builtin::MacroArgument head_args{ head_arguments, cfg, ctx };
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::Head(head_args)).empty());

    const std::vector<hermit::Value> tail_arguments{ std::string{}, 1 };
    const hermit::builtin::MacroArgument tail_args{ tail_arguments, cfg, ctx };
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::Tail(tail_args)).empty());

    const std::vector<hermit::Value> head_and_tail_arguments{ std::string{}, 1, 1 };
    const hermit::builtin::MacroArgument head_and_tail_args{ head_and_tail_arguments, cfg, ctx };
    EXPECT_TRUE(hermit::ValueToString(hermit::builtin::HeadTail(head_and_tail_args)).empty());
}

TEST(builtin, token_count_macros_require_text_backend_before_using_cache)
{
    hermit::Config cfg;
    bool token_counter_called{};
    cfg.lru_cache = hermit::Config::Cache{ [&token_counter_called](std::string_view value)
    {
        token_counter_called = true;
        return static_cast<int>(value.size());
    } };
    hermit::Context ctx;

    const std::vector<hermit::Value> head_arguments{ std::string{ "one" }, 1 };
    const hermit::builtin::MacroArgument head_args{ head_arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::Head(head_args), hermit::MacroException);

    const std::vector<hermit::Value> tail_arguments{ std::string{ "one" }, 1 };
    const hermit::builtin::MacroArgument tail_args{ tail_arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::Tail(tail_args), hermit::MacroException);

    const std::vector<hermit::Value> head_and_tail_arguments{ std::string{ "one" }, 1, 1 };
    const hermit::builtin::MacroArgument head_and_tail_args{ head_and_tail_arguments, cfg, ctx };
    EXPECT_THROW(hermit::builtin::HeadTail(head_and_tail_args), hermit::MacroException);

    EXPECT_FALSE(token_counter_called);
    EXPECT_EQ(hermit::ExpandMacro("before{{tail(\"one\", 1)}}after", cfg, ctx), "beforeafter");
    EXPECT_FALSE(token_counter_called);
}
