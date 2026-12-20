#include "scoped_temp_directory.hpp"
#include <filesystem>
#include <fstream>
#include <ios>
#include <map>
#include <string>

#include <boost/nowide/iostream.hpp>
#include <gtest/gtest.h>

#include "config.hpp"
#include "llm.hpp"
#include "llm_types.hpp"
#include "tcp.hpp"
#include "test_support.hpp"

TEST(llm, removes_delimited_sections)
{
    EXPECT_EQ(hermit::llm::RemoveDelimitedSections("before<internal>hidden</internal>after", "<internal>", "</internal>"), "beforeafter");
    EXPECT_EQ(hermit::llm::RemoveDelimitedSections(
        "a<section>first</section>b<section>second</section>c", "<section>", "</section>"), "abc");
    EXPECT_EQ(hermit::llm::RemoveDelimitedSections("before<open>kept", "<open>", "</close>"), "before<open>kept");
    EXPECT_EQ(hermit::llm::RemoveDelimitedSections("unchanged", "", "</internal>"), "unchanged");
    EXPECT_EQ(hermit::llm::RemoveDelimitedSections("unchanged", "<internal>", ""), "unchanged");
}

TEST(llm, removes_sections_with_long_overlapping_markers)
{
    const std::string start{ std::string(32, 'a') + "b" };
    const std::string end{ std::string(32, 'a') + "c" };
    const std::string prefix(200000, 'a');
    const std::string input{ prefix + "bhidden" + end + "kept" + start + "unclosed" };
    const std::string expected{ std::string(prefix.size() - 32, 'a') + "kept" + start + "unclosed" };
    EXPECT_EQ(hermit::llm::RemoveDelimitedSections(input, start, end), expected);
    EXPECT_EQ(hermit::llm::RemoveDelimitedSections(prefix, start, end), prefix);
    EXPECT_EQ(hermit::llm::RemoveDelimitedSections(start + "x" + start, start, start), "");
}

TEST(llm, writes_generation_suffix_once_for_tg_and_kc)
{
    for (int backend_index{}; backend_index < 2; ++backend_index)
    {
        const bool use_tg{ backend_index == 0 };
        hermit::Config cfg;
        cfg.llm.backend = use_tg ? static_cast<hermit::LlmBackendParameters*>(&cfg.tg) : &cfg.kc;
        cfg.backend_connection.host = "localhost";
        cfg.backend_connection.port = "8080";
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
        const ScopedOstreamRedirect output{ boost::nowide::cout };

        hermit::llm::CompletionsAndWriteFile(cfg, "prompt", ctx, writer, executor);

        EXPECT_EQ(written_data, "answer_suffix");
        EXPECT_EQ(output.str(), "answer_suffix");
    }
}

TEST(llm, truncates_expanded_prompt_and_prefix_before_generation)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.tg.common.truncation_length = 8;
    cfg.tg.common.max_tokens = 2;
    cfg.llm.max_completion_iterations = 1;
    cfg.llm.min_completion_tokens = 1;
    cfg.llm.generation_prefix = "{{prefix}}";
    cfg.llm.token_count_target = "/count";
    cfg.llm.completions_target = "/complete";
    cfg.llm.output_file = "answer.txt";
    hermit::Context ctx;
    ctx.set("input", std::string{"abc\n"});
    ctx.set("prefix", std::string{"defgh"});
    int generations{};
    const hermit::public_api::HttpExecutor executor{ [&generations](const hermit::public_api::HttpRequestData& request)
    {
        const auto body = nlohmann::json::parse(request.body);
        if (request.target == "/count")
            return hermit::public_api::HttpResponseData{ 200,
                nlohmann::json{{"length", body.at("text").get<std::string>().size()}}.dump(), "application/json" };
        EXPECT_EQ(request.target, "/complete");
        EXPECT_EQ(body.at("prompt"), "abc");
        ++generations;
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"text":"answer"}]})", "application/json" };
    } };
    const hermit::filesystem::FileWriter writer{ [](const auto&, const char*, std::size_t, std::ios_base::openmode) {} };
    const ScopedOstreamRedirect output{ boost::nowide::cout };
    hermit::llm::CompletionsAndWriteFile(cfg, "{{input}}", ctx, writer, executor);
    EXPECT_EQ(generations, 1);
    EXPECT_EQ(output.str(), "answer");
}

TEST(llm, preserves_only_the_retained_prefix_in_generated_output)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.tg.common.truncation_length = 8;
    cfg.tg.common.max_tokens = 2;
    cfg.llm.max_completion_iterations = 1;
    cfg.llm.min_completion_tokens = 1;
    cfg.llm.generation_prefix = "{{prefix}}";
    cfg.llm.token_count_target = "/count";
    cfg.llm.completions_target = "/complete";
    cfg.llm.output_file = "answer.txt";
    hermit::Context ctx;
    ctx.set("prefix", std::string{"de\nfghij"});
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const auto body = nlohmann::json::parse(request.body);
        if (request.target == "/count")
            return hermit::public_api::HttpResponseData{ 200,
                nlohmann::json{{"length", body.at("text").get<std::string>().size()}}.dump(), "application/json" };
        EXPECT_EQ(body.at("prompt"), "abcde");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"text":"answer"}]})", "application/json" };
    } };
    const hermit::filesystem::FileWriter writer{ [](const auto&, const char*, std::size_t, std::ios_base::openmode) {} };
    const ScopedOstreamRedirect output{ boost::nowide::cout };
    hermit::llm::CompletionsAndWriteFile(cfg, "abc", ctx, writer, executor);
    EXPECT_EQ(output.str(), "deanswer");
}

TEST(llm, injects_request_executor_for_completions)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.completions_target = "/completion";
    cfg.backend_connection.api_key = "test-key";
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
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.completions_target = "/completion";
    cfg.backend_connection.api_key = "test-key";
    cfg.http_headers = R"({"X-Proxy-Token":"generate"})";
    hermit::TgParameters parameters;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "localhost");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/completion");
        EXPECT_EQ(request.options.authorization, "Bearer test-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "generate");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"text":"typed completion"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, "prompt", parameters, 16, executor), "typed completion");
}

TEST(llm, sends_openai_compatible_ollama_completion_request)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "11434";
    cfg.llm.completions_target = "/v1/completions";
    cfg.backend_connection.api_key = "test-key";
    cfg.http_headers = R"({"X-Proxy-Token":"generate"})";
    cfg.llm.api_options = R"({"suffix":"!","best_of":2,"echo":true,"n":1,"logit_bias":{"42":-1.5},"user":"session-1"})";
    cfg.tg.openai_compatible = true;
    hermit::TgParameters parameters;
    parameters.openai_compatible = true;
    parameters.common.model = "llama3.2";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/completions");
        EXPECT_EQ(request.options.authorization, "Bearer test-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "generate");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "llama3.2");
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_FALSE(body.at("stream"));
        EXPECT_EQ(body.at("suffix"), "!");
        EXPECT_EQ(body.at("best_of"), 2);
        EXPECT_TRUE(body.at("echo"));
        EXPECT_EQ(body.at("n"), 1);
        EXPECT_EQ(body.at("logit_bias").at("42"), -1.5);
        EXPECT_EQ(body.at("user"), "session-1");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"text":"world"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, "hello", parameters, 16, executor), "world");

    cfg.llm.api_options = R"({"model":"replacement"})";
    bool executor_called{};
    const hermit::public_api::HttpExecutor invalid_executor{ [&executor_called](const hermit::public_api::HttpRequestData&)
    {
        executor_called = true;
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"text":"unexpected"}]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, "hello", parameters, 16, invalid_executor), std::invalid_argument);
    EXPECT_FALSE(executor_called);

    cfg.llm.api_options = R"({"suffix":"!"})";
    cfg.llm.completions_target = "/custom";
    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, "hello", parameters, 16, invalid_executor), std::invalid_argument);
    EXPECT_FALSE(executor_called);
}

TEST(llm, sends_additional_ollama_openai_chat_options)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "11434";
    cfg.llm.chat_completions_target = "/v1/chat/completions";
    cfg.http_headers = R"({"X-Proxy-Token":"generate"})";
    cfg.llm.api_options = R"({"response_format":{"type":"json_object"},"reasoning_effort":"high","reasoning":{"effort":"medium"}})";
    cfg.tg.openai_compatible = true;
    cfg.tg.common.model = "llama3.2";
    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} });
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "generate");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "llama3.2");
        EXPECT_EQ(body.at("response_format").at("type"), "json_object");
        EXPECT_EQ(body.at("reasoning_effort"), "high");
        EXPECT_EQ(body.at("reasoning").at("effort"), "medium");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"message":{"content":"{}"}}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SendChatCompletionsRequest(cfg, cfg.tg, messages, executor), "{}");
}

TEST(llm, injects_type_erased_executor_for_chat_completions)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.chat_completions_target = "/chat";
    hermit::TgParameters parameters;
    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} });
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/chat");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"message":{"content":"typed chat"}}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SendChatCompletionsRequest(cfg, parameters, messages, executor), "typed chat");
}

TEST(llm, attaches_audio_and_video_files_to_multimodal_chat_messages)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.tg.openai_compatible = true;
    cfg.llm.backend = &cfg.tg;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    cfg.llm.chat_file = (temporary_directory.path() / "hermit-missing-chat-history.json").string();
    cfg.llm.output_file = "multimodal-chat-output.txt";
    cfg.llm.audio_file = "audio.pcm";
    cfg.llm.video_file = "clip.mp4";
    std::map<std::string, std::string> written_files;
    const hermit::filesystem::FileWriter writer{ [&written_files](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode)
    {
        written_files[path.string()] = std::string{ data, size };
    } };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        if (path.filename() == "audio.pcm") return std::string{ "audio-bytes" };
        if (path.filename() == "clip.mp4") return std::string{ "video-bytes" };
        ADD_FAILURE() << "unexpected file read: " << path.string();
        return std::string{};
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        const nlohmann::json content = body.at("messages").at(0).at("content") ;
        EXPECT_EQ(content.size(), 3U);
        EXPECT_EQ(content.at(0).at("type"), "text");
        EXPECT_EQ(content.at(1), nlohmann::json({ { "type", "input_audio" },
            { "input_audio", { { "data", "YXVkaW8tYnl0ZXM=" } } } }));
        EXPECT_EQ(content.at(2), nlohmann::json({ { "type", "input_video" },
            { "input_video", { { "data", "dmlkZW8tYnl0ZXM=" } } } }));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"choices":[{"message":{"content":"description"}}]})", "application/json" };
    } };
    hermit::Context ctx;
    hermit::llm::ChatCompletionsAndWriteFile(cfg, "Describe these files.", ctx, writer, executor, reader);
    EXPECT_EQ(written_files.at(cfg.llm.output_file), "description");
    EXPECT_NE(written_files.at(cfg.llm.chat_file).find("input_audio"), std::string::npos);
    EXPECT_NE(written_files.at(cfg.llm.chat_file).find("input_video"), std::string::npos);
}

TEST(llm, rejects_invalid_chat_history_before_sending_or_writing)
{
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto root{ temporary_directory.path() / std::filesystem::path{ hermit::llm::GenerateChatFilename() } };
    ASSERT_TRUE(std::filesystem::create_directory(root));
    const auto history{ root / "history.json" };
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.tg.openai_compatible = true;
    cfg.llm.backend = &cfg.tg;
    cfg.llm.chat_file = history.string();
    bool sent{};
    bool written{};
    const hermit::public_api::HttpExecutor executor{ [&sent](const auto&)
    {
        sent = true;
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::filesystem::FileWriter writer{ [&written](const auto&, const char*, std::size_t, auto)
    {
        written = true;
    } };
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{}; } };
    hermit::Context ctx;
    for (const char* invalid : { R"([{"role":"user","content":"a","content":"b"}])", R"({"role":"user"})" })
    {
        {
            std::ofstream file{ history, std::ios::binary };
            ASSERT_TRUE(file.is_open());
            file << invalid;
        }
        EXPECT_THROW(hermit::llm::ChatCompletionsAndWriteFile(cfg, "hello", ctx, writer, executor, reader),
            hermit::CommandLineException);
        EXPECT_FALSE(sent);
        EXPECT_FALSE(written);
    }
}

TEST(llm, maps_multimodal_files_to_vllm_chat_content_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.tg.openai_compatible = true;
    cfg.llm.backend = &cfg.tg;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    cfg.llm.chat_file = (temporary_directory.path() / "hermit-missing-vllm-chat-history.json").string();
    cfg.llm.output_file = "vllm-multimodal-chat-output.txt";
    cfg.llm.image_file = "image.png";
    cfg.llm.audio_file = "audio.wav";
    cfg.llm.video_file = "clip.mp4";
    const hermit::filesystem::FileWriter writer{ [](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode) {} };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        if (path.filename() == "image.png") return std::string{ "image-bytes" };
        if (path.filename() == "audio.wav") return std::string{ "audio-bytes" };
        if (path.filename() == "clip.mp4") return std::string{ "video-bytes" };
        if (path.filename() == "audio") return std::string{ "audio-bytes" };
        if (path.filename() == "clip.mpeg") return std::string{ "video-bytes" };
        ADD_FAILURE() << "unexpected file read: " << path.string();
        return std::string{};
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        const nlohmann::json content = body.at("messages").at(0).at("content");
        EXPECT_EQ(content.size(), 4U);
        EXPECT_EQ(content.at(1).at("type"), "image_url");
        EXPECT_EQ(content.at(1).at("image_url").at("url"), "data:image/png;base64,aW1hZ2UtYnl0ZXM=");
        EXPECT_EQ(content.at(2), nlohmann::json({ { "type", "input_audio" },
            { "input_audio", { { "data", "YXVkaW8tYnl0ZXM=" }, { "format", "wav" } } } }));
        EXPECT_EQ(content.at(3), nlohmann::json({ { "type", "video_url" },
            { "video_url", { { "url", "data:video/mp4;base64,dmlkZW8tYnl0ZXM=" } } } }));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"choices":[{"message":{"content":"description"}}]})", "application/json" };
    } };
    hermit::Context ctx;
    EXPECT_NO_THROW(hermit::llm::ChatCompletionsAndWriteFile(cfg, "Describe these files.", ctx, writer, executor, reader));

    cfg.llm.audio_file = "audio";
    EXPECT_THROW(hermit::llm::ChatCompletionsAndWriteFile(cfg, "Describe this audio.", ctx, writer, executor, reader),
        std::invalid_argument);
    cfg.llm.audio_file = "audio.wav";
    cfg.llm.video_file = "clip.mpeg";
    EXPECT_THROW(hermit::llm::ChatCompletionsAndWriteFile(cfg, "Describe this video.", ctx, writer, executor, reader),
        std::invalid_argument);
}

TEST(llm, maps_audio_file_to_koboldcpp_openai_chat_content_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.backend = &cfg.kc;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    cfg.llm.chat_file = (temporary_directory.path() / "hermit-missing-koboldcpp-audio-chat-history.json").string();
    cfg.llm.output_file = "koboldcpp-audio-chat-output.txt";
    cfg.llm.audio_file = "audio.wav";
    const hermit::filesystem::FileWriter writer{ [](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode) {} };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        if (path.filename() == "audio.wav") return std::string{ "audio-bytes" };
        ADD_FAILURE() << "unexpected file read: " << path.string();
        return std::string{};
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        const nlohmann::json content = body.at("messages").at(0).at("content");
        EXPECT_EQ(content.size(), 2U);
        EXPECT_EQ(content.at(1), nlohmann::json({ { "type", "input_audio" },
            { "input_audio", { { "data", "YXVkaW8tYnl0ZXM=" } } } }));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"choices":[{"message":{"content":"description"}}]})", "application/json" };
    } };
    hermit::Context ctx;
    EXPECT_NO_THROW(hermit::llm::ChatCompletionsAndWriteFile(cfg, "Describe this audio.", ctx, writer, executor, reader));
}

TEST(llm, maps_audio_file_to_ollama_openai_chat_content_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.tg.openai_compatible = true;
    cfg.tg.common.model = "audio-model";
    cfg.llm.backend = &cfg.tg;
    cfg.llm.chat_completions_target = "/v1/chat/completions";
    const hermit::test::ScopedTempDirectory temporary_directory{};
    cfg.llm.chat_file = (temporary_directory.path() / "hermit-missing-ollama-audio-chat-history.json").string();
    cfg.llm.output_file = "ollama-audio-chat-output.txt";
    cfg.llm.audio_file = "audio.wav";
    const hermit::filesystem::FileWriter writer{ [](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode) {} };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        if (path.filename() == "audio.wav") return std::string{ "audio-bytes" };
        ADD_FAILURE() << "unexpected file read: " << path.string();
        return std::string{};
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/chat/completions");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        const nlohmann::json content = body.at("messages").at(0).at("content");
        EXPECT_EQ(content.size(), 2U);
        EXPECT_EQ(content.at(1), nlohmann::json({ { "type", "input_audio" },
            { "input_audio", { { "data", "YXVkaW8tYnl0ZXM=" } } } }));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"choices":[{"message":{"content":"description"}}]})", "application/json" };
    } };
    hermit::Context ctx;
    EXPECT_NO_THROW(hermit::llm::ChatCompletionsAndWriteFile(cfg, "Describe this audio.", ctx, writer, executor, reader));
}
