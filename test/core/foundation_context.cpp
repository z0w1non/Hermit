#include <optional>
#include <string>
#include <gtest/gtest.h>

#include "context.hpp"
#include "config.hpp"
#include "errors.hpp"
#include "public.hpp"
#include "templates.hpp"
#include "value.hpp"

TEST(Context, inherited_values_and_override)
{
    hermit::Context base;
    base.set("name", std::string{"base"});
    hermit::Context child{ base.MakePushed() };

    ASSERT_NE(child.get("name"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*child.get("name")), "base");
    child.set("name", std::string{"child"});
    EXPECT_EQ(hermit::ValueToString(*child.get("name")), "child");
    EXPECT_NE(child.get("name"), base.get("name"));
    EXPECT_EQ(child.get("missing"), nullptr);
}

TEST(macro, global_expansion_toggle_defaults_on_and_preserves_input_when_off)
{
    hermit::Config cfg;
    hermit::Context ctx;
    EXPECT_TRUE(cfg.macros_enabled);
    EXPECT_EQ(hermit::ExpandMacro("{{int(1)}}", cfg, ctx), "1");

    cfg.macros_enabled = false;
    EXPECT_EQ(hermit::ExpandMacro("{{int(1)}}", cfg, ctx), "{{int(1)}}");
}

TEST(Context, typed_access_and_parent_value_lifetime)
{
    hermit::Context base;
    base.set("count", 42);
    hermit::Context child{ base.MakePushed() };

    const hermit::Value* inherited{ child.get("count") };
    ASSERT_NE(inherited, nullptr);
    EXPECT_EQ(&hermit::GetOrThrow<int>(*inherited), boost::get<int>(base.get("count")));
    EXPECT_EQ(hermit::GetOptional<int>(*inherited), std::optional<int>{ 42 });
    EXPECT_FALSE(hermit::GetOptional<std::string>(*inherited).has_value());
    EXPECT_THROW(hermit::GetOrThrow<std::string>(*inherited), hermit::MacroException);
    EXPECT_EQ(child.get("unknown"), nullptr);
}

TEST(Context, erases_only_values_owned_by_current_scope)
{
    hermit::Context base;
    base.set("name", std::string{ "base" });
    hermit::Context child{ base.MakePushed() };
    child.set("temporary", std::string{ "value" });

    child.erase("temporary");
    child.erase("name");

    EXPECT_EQ(child.get("temporary"), nullptr);
    ASSERT_NE(child.get("name"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*child.get("name")), "base");
}

TEST(Context, lookup_and_erase_preserve_string_view_boundaries)
{
    const std::string framed{ "x\0yx", 4 };
    const std::string_view key{ framed.data() + 1, 2 };
    hermit::Context base;
    base.set(key, 17);
    hermit::Context child{ base.MakePushed() };
    child.set(key, 23);
    child.set({}, 31);

    ASSERT_NE(child.get(key), nullptr);
    EXPECT_EQ(hermit::GetOrThrow<int>(*child.get(key)), 23);
    child.erase(key);
    ASSERT_NE(child.get(key), nullptr);
    EXPECT_EQ(hermit::GetOrThrow<int>(*child.get(key)), 17);
    child.erase(key);
    EXPECT_EQ(child.get(std::string_view{ framed.data() + 1, 1 }), nullptr);
    ASSERT_NE(child.get({}), nullptr);
    child.erase({});
    EXPECT_EQ(child.get({}), nullptr);
    child.set(key, 42);
    ASSERT_NE(child.get(key), nullptr);
    EXPECT_EQ(hermit::GetOrThrow<int>(*child.get(key)), 42);
}
