#include <filesystem>
#include <ios>
#include <string>

#include <boost/nowide/iostream.hpp>
#include <gtest/gtest.h>

#include "config.hpp"
#include "llm.hpp"
#include "llm_types.hpp"
#include "tcp.hpp"
#include "test_support.hpp"

TEST(llm, parses_markdown_code_blocks_and_removes_reasoning)
{
    const hermit::llm::CodeBlocks blocks{ hermit::llm::ExtractCodeBlockFromMarkdown("```cpp\nint main() {}\n```\n```text\nhello\n```") };
    ASSERT_EQ(blocks.size(), 2U);
    EXPECT_EQ(blocks.at("cpp"), "int main() {}\n");
    EXPECT_EQ(blocks.at("text"), "hello\n");
    const hermit::llm::CodeBlocks unix_unsafe_name{ hermit::llm::ExtractCodeBlockFromMarkdown("```../../outside\npayload\n```") };
    ASSERT_EQ(unix_unsafe_name.size(), 1U);
    EXPECT_EQ(unix_unsafe_name.begin()->first, "....outside");
    const hermit::llm::CodeBlocks windows_unsafe_name{ hermit::llm::ExtractCodeBlockFromMarkdown("```..\\..\\outside\npayload\n```") };
    ASSERT_EQ(windows_unsafe_name.size(), 1U);
    EXPECT_EQ(windows_unsafe_name.begin()->first, "....outside");
    EXPECT_EQ(hermit::llm::RemoveReasoning("before<think>internal</think>after", "<think>", "</think>"), "beforeafter");
    EXPECT_EQ(hermit::llm::RemoveReasoning("unchanged", "", "</think>"), "unchanged");
}

TEST(llm, parses_item_list_with_nested_descriptions)
{
    const std::vector<hermit::Item> items{ hermit::llm::ParseItemList("- first\n  - detail one\n  * detail two\n2. second\n") };
    ASSERT_EQ(items.size(), 2U);
    EXPECT_EQ(items[0].head, "first");
    ASSERT_EQ(items[0].descriptions.size(), 2U);
    EXPECT_EQ(items[0].descriptions[1], "detail two");
    EXPECT_EQ(items[1].head, "second");
}

TEST(llm, sends_named_code_blocks_to_injected_writer)
{
    hermit::Config cfg;
    cfg.base_path = "output";
    cfg.llm.code_block_extract = true;
    std::filesystem::path written_path;
    std::string written_data;
    const hermit::filesystem::FileWriter writer{ [&written_path, &written_data](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode)
    {
        written_path = path;
        written_data.assign(data, size);
    } };

    hermit::llm::WriteCodeBlock(cfg, "```cpp\nint main() {}\n```", writer);

    EXPECT_EQ(written_path, std::filesystem::path{ "output/cpp.cpp" });
    EXPECT_EQ(written_data, "int main() {}\n");
}

TEST(llm, writes_generation_suffix_once_for_tg_and_kc)
{
    for (int backend_index{}; backend_index < 2; ++backend_index)
    {
        const bool use_tg{ backend_index == 0 };
        hermit::Config cfg;
        cfg.llm.backend = use_tg ? static_cast<hermit::LlmBackendParameters*>(&cfg.tg) : &cfg.kc;
        cfg.llm.host = "localhost";
        cfg.llm.port = "8080";
        cfg.llm.token_count_target = "/count";
        cfg.llm.completions_target = "/complete";
        cfg.llm.output_file = "answer.txt";
        cfg.llm.generation_suffix = "_suffix";
        cfg.llm.max_completion_iterations = 1;
        cfg.llm.min_completion_tokens = 1;
        if (use_tg)
        {
            cfg.tg.common.truncation_length = 16;
            cfg.tg.common.max_tokens = 4;
        }
        else
        {
            cfg.kc.common.max_context_length = 16;
            cfg.kc.common.max_length = 4;
        }

        std::string written_data;
        const hermit::filesystem::FileWriter writer{ [&written_data](const std::filesystem::path&,
            const char* data, std::size_t size, std::ios_base::openmode)
        {
            written_data.assign(data, size);
        } };
        const hermit::Tcp::RequestExecutor executor{ [use_tg](std::string_view, std::string_view,
            const hermit::Tcp::Request& request)
        {
            hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
            if (request.target() == "/count")
            {
                response.body() = use_tg ? R"({"length":1})" : R"({"value":1})";
            }
            else
            {
                EXPECT_EQ(request.target(), "/complete");
                response.body() = use_tg
                    ? R"({"choices":[{"text":"answer"}]})"
                    : R"({"results":[{"text":"answer"}]})";
            }
            response.prepare_payload();
            return response;
        } };
        hermit::Context ctx;
        const scoped_ostream_redirect output{ boost::nowide::cout };

        hermit::llm::CompletionsAndWriteFile(cfg, "prompt", ctx, writer, executor);

        EXPECT_EQ(written_data, "answer_suffix");
        EXPECT_EQ(output.str(), "answer_suffix");
    }
}

TEST(llm, injects_request_executor_for_completions)
{
    hermit::Config cfg;
    cfg.llm.host = "localhost";
    cfg.llm.port = "8080";
    cfg.llm.completions_target = "/completion";
    cfg.llm.api_key = "test-key";
    hermit::TgParameters parameters;
    const hermit::Tcp::RequestExecutor executor{ [](std::string_view host, std::string_view port, const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(host, "localhost");
        EXPECT_EQ(port, "8080");
        EXPECT_EQ(request.target(), "/completion");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer test-key");
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = R"({"choices":[{"text":"mock completion"}]})";
        response.prepare_payload();
        return response;
    } };
    EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, "prompt", parameters, 16, executor), "mock completion");
}

TEST(llm, injects_type_erased_executor_for_completions)
{
    hermit::Config cfg;
    cfg.llm.host = "localhost";
    cfg.llm.port = "8080";
    cfg.llm.completions_target = "/completion";
    cfg.llm.api_key = "test-key";
    hermit::TgParameters parameters;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "localhost");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/completion");
        EXPECT_EQ(request.options.authorization, "Bearer test-key");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"text":"typed completion"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, "prompt", parameters, 16, executor), "typed completion");
}

TEST(llm, injects_type_erased_executor_for_chat_completions)
{
    hermit::Config cfg;
    cfg.llm.host = "localhost";
    cfg.llm.port = "8080";
    cfg.llm.chat_completions_target = "/chat";
    hermit::TgParameters parameters;
    const nlohmann::json messages{ nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} }) };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/chat");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"message":{"content":"typed chat"}}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SendChatCompletionsRequest(cfg, parameters, messages, executor), "typed chat");
}
