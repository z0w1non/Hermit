#include "../scoped_temp_directory.hpp"
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <sstream>
#include <streambuf>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include "app_types.hpp"
#include "config.hpp"
#include "filesystem.hpp"
#include "generation.hpp"
#include "llm_types.hpp"
#include "runtime.hpp"
#include "runtime_output_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "public_http_adapter.hpp"
#include "tcp.hpp"
#include "stable_diffusion_config.hpp"
#include "tg_kc_config.hpp"
#include "test_support.hpp"
#include "core/loopback_http_server.hpp"

TEST(runtime, disabled_macros_do_not_initialize_stdin_builtin)
{
    hermit::Config cfg;
    cfg.macros_enabled = false;
    cfg.ctx.set("stdin", std::string{ "existing" });
    hermit::SetStaticBuiltinVariables(cfg);
    const auto* value{ cfg.ctx.get("stdin") };
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(hermit::ValueToString(*value), "existing");
}

TEST(runtime, stream_output_reports_write_and_flush_failures)
{
    struct FailingBuffer final : std::streambuf
    {
        explicit FailingBuffer(bool fail_sync) : fail_sync_{ fail_sync } {}
        std::streamsize xsputn(const char*, std::streamsize count) override { return fail_sync_ ? count : 0; }
        int sync() override { return fail_sync_ ? -1 : 0; }
        bool fail_sync_;
    };
    std::ostringstream successful;
    hermit::runtime_internal::WriteStreamOutput(successful, "sample", true);
    EXPECT_EQ(successful.str(), "sample\n");
    for (const bool fail_sync : { false, true })
    {
        FailingBuffer buffer{ fail_sync };
        std::ostream output{ &buffer };
        EXPECT_THROW(hermit::runtime_internal::WriteStreamOutput(output, "sample"), hermit::IoException);
        std::ostream throwing_output{ &buffer };
        throwing_output.exceptions(std::ios::badbit | std::ios::failbit);
        EXPECT_THROW(hermit::runtime_internal::WriteStreamOutput(throwing_output, "sample"), hermit::IoException);
    }
}

TEST(runtime, embedding_requests_use_their_own_loopback_endpoint)
{
    const auto respond = [](const LoopbackHttpServer::Request& request, const char* key)
    {
        EXPECT_EQ(request.target(), "/api/embed");
        EXPECT_EQ(request[boost::beast::http::field::authorization], key);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"model":"fixture","embeddings":[[0.1]],"total_duration":1,"load_duration":0,"prompt_eval_count":1})";
        return response;
    };
    LoopbackHttpServer first{ [&](const auto& request) { return respond(request, "Bearer first"); } };
    LoopbackHttpServer second{ [&](const auto& request) { return respond(request, "Bearer second"); } };
    const auto executor = hermit::public_api::MakeHttpExecutor([](std::string_view host, std::string_view port,
        const hermit::Tcp::Request& request)
    {
        hermit::Tcp transport;
        transport.expires_after(std::chrono::seconds{ 3 }).Connect(host, port);
        return transport.expires_after(std::chrono::seconds{ 3 }).PerformRequest(request);
    });
    const auto run = [&executor](const std::string& port, const char* key)
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "ollama";
        cfg.llm.embedding_target = "/api/embed";
        cfg.llm.model = "fixture";
        cfg.llm.prompt = "sample";
        cfg.backend_connection.host = "127.0.0.1";
        cfg.backend_connection.port = port;
        cfg.backend_connection.api_key = key;
        return hermit::llm::CreateEmbeddings(cfg, executor);
    };
    EXPECT_FALSE(run(first.port(), "first").empty());
    EXPECT_FALSE(run(second.port(), "second").empty());
    first.Finish();
    second.Finish();
}
TEST(runtime, generate_and_output_uses_injected_http_and_file_boundaries)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kSd;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kImg2img;
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.img2img.target = "/sdapi/v1/img2img";
    cfg.base_path = "runtime-images";
    cfg.stable_diffusion.common.prompt = "runtime prompt";
    cfg.stable_diffusion.common.negative_prompt = "runtime negative";
    cfg.stable_diffusion.img2img.init_images = { "init.png" };
    cfg.stable_diffusion.output_file = "result.png";

    std::vector<std::filesystem::path> reads;
    const hermit::filesystem::FileReader reader{ [&reads](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        reads.push_back(path);
        return std::string{ "init-bytes" };
    } };
    std::filesystem::path written_path;
    std::string written_data;
    std::ios_base::openmode written_mode{};
    const hermit::filesystem::FileWriter writer{ [&written_path, &written_data, &written_mode](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode mode)
    {
        written_path = path;
        written_data.assign(data, size);
        written_mode = mode;
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), "runtime prompt");
        EXPECT_EQ(body.at("init_images").at(0), "aW5pdC1ieXRlcw==");
        return hermit::public_api::HttpResponseData{ 200, R"({"images":["Z2VuZXJhdGVkLWltYWdl"]})" };
    } };

    hermit::GenerateAndOutput(cfg, writer, executor, reader);

    ASSERT_EQ(reads.size(), 1U);
    EXPECT_EQ(reads.front(), std::filesystem::path{ "runtime-images/init.png" });
    EXPECT_EQ(written_path, std::filesystem::path{ "runtime-images/result.png" });
    EXPECT_EQ(written_data, "generated-image");
    EXPECT_EQ(written_mode, std::ios::binary);
}

TEST(runtime, parallel_binary_generation_keeps_output_failures_and_paths_isolated)
{
    std::mutex mutex;
    std::condition_variable rendezvous;
    int arrived{};
    const auto run = [&](const std::string& name, bool fail)
    {
        hermit::Config cfg;
        cfg.command_mode = hermit::CommandMode::kSd;
        cfg.base_path = name;
        cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
        cfg.stable_diffusion.txt2img.target = "/txt2img";
        cfg.stable_diffusion.common.prompt = name;
        cfg.stable_diffusion.common.negative_prompt = "negative";
        cfg.stable_diffusion.output_file = "result.png";
        int requests{}, writes{};
        std::filesystem::path destination;
        std::string bytes;
        const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
        {
            ++requests;
            EXPECT_EQ(nlohmann::json::parse(request.body).at("prompt"), name);
            std::unique_lock lock{ mutex };
            ++arrived;
            rendezvous.notify_all();
            if (!rendezvous.wait_for(lock, std::chrono::seconds{ 5 }, [&] { return arrived == 2; }))
                throw std::runtime_error{ "parallel fixture timed out" };
            return hermit::public_api::HttpResponseData{ 200, R"({"images":["aW1hZ2U="]})" };
        } };
        const hermit::filesystem::FileWriter writer{ [&](const auto& path, const char* data, std::size_t size, auto mode)
        {
            ++writes;
            destination = path;
            bytes.assign(data, size);
            EXPECT_TRUE((mode & std::ios::binary) != 0);
            if (fail) throw std::runtime_error{ "injected save failure" };
        } };
        bool failed{};
        try { hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{}); }
        catch (const std::runtime_error&) { failed = true; }
        EXPECT_EQ(failed, fail);
        EXPECT_EQ(requests, 1);
        EXPECT_EQ(writes, 1);
        EXPECT_EQ(destination, std::filesystem::path{ name } / "result.png");
        EXPECT_EQ(bytes, "image");
    };
    auto first = std::async(std::launch::async, run, "first", true);
    auto second = std::async(std::launch::async, run, "second", false);
    first.get();
    second.get();
}

TEST(runtime, propagates_generated_file_writer_failure)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kSd;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.txt2img.target = "/txt2img";
    cfg.stable_diffusion.common.prompt = "runtime prompt";
    cfg.stable_diffusion.common.negative_prompt = "runtime negative";
    cfg.stable_diffusion.output_file = "result.png";
    const hermit::filesystem::FileWriter writer{ [](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode)
    {
        throw std::runtime_error{ "injected runtime writer failure" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/txt2img");
        return hermit::public_api::HttpResponseData{ 200, R"({"images":["aW1hZ2U="]})" };
    } };

    EXPECT_THROW(hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{}), std::runtime_error);
}

TEST(runtime, exposes_legacy_generate_and_output_overloads)
{
    using ConfigOverload = void(*)(const hermit::Config&);
    using WriterOverload = void(*)(const hermit::Config&, const hermit::filesystem::FileWriter&);
    const ConfigOverload generate{ static_cast<ConfigOverload>(&hermit::GenerateAndOutput) };
    const WriterOverload generate_with_writer{ static_cast<WriterOverload>(&hermit::GenerateAndOutput) };

    EXPECT_NE(generate, nullptr);
    EXPECT_NE(generate_with_writer, nullptr);
}

TEST(runtime, legacy_writer_overload_uses_default_tcp_for_llm)
{
    std::string received_target;
    std::string received_body;
    LoopbackHttpServer server{ [&received_target, &received_body](const LoopbackHttpServer::Request& request)
    {
        received_target = request.target();
        received_body = request.body();
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = R"({"choices":[{"message":{"content":"loopback answer"}}]})";
        return response;
    } };

    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kTg;
    cfg.llm.mode = hermit::LlmMode::kChatCompletions;
    cfg.llm.backend = &cfg.tg;
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = server.port();
    cfg.llm.chat_completions_target = "/chat";
    cfg.llm.prompt = "loopback prompt";
    cfg.llm.chat_file = "chat.json";
    cfg.llm.output_file = "answer.txt";
    cfg.base_path = "runtime-legacy-llm";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 2;

    std::vector<std::filesystem::path> written_paths;
    std::vector<std::string> written_data;
    const hermit::filesystem::FileWriter writer{ [&written_paths, &written_data](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode)
    {
        written_paths.push_back(path);
        written_data.emplace_back(data, size);
    } };

    std::string client_error;
    try { hermit::GenerateAndOutput(cfg, writer); }
    catch (const boost::exception& error) { client_error = boost::diagnostic_information(error); }
    catch (const std::exception& error) { client_error = error.what(); }
    std::string server_error;
    try { server.Finish(); }
    catch (const std::exception& error) { server_error = error.what(); }

    EXPECT_TRUE(client_error.empty()) << client_error;
    EXPECT_TRUE(server_error.empty()) << server_error;
    EXPECT_EQ(received_target, "/chat");
    const nlohmann::json body = nlohmann::json::parse(received_body);
    EXPECT_EQ(body.at("messages").at(0).at("content").at(0).at("text"), "loopback prompt");
    ASSERT_EQ(written_paths.size(), 2U);
    EXPECT_EQ(written_paths[0], std::filesystem::path{ "runtime-legacy-llm/chat.json" });
    EXPECT_EQ(written_paths[1], std::filesystem::path{ "runtime-legacy-llm/answer.txt" });
    EXPECT_EQ(written_data[1], "loopback answer");
}

TEST(runtime, legacy_no_writer_overload_uses_default_tcp_for_sd)
{
    std::string received_target;
    LoopbackHttpServer server{ [&received_target](const LoopbackHttpServer::Request& request)
    {
        received_target = request.target();
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = R"({"images":["b2xkLW91dHB1dA=="]})";
        return response;
    } };

    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& base_path = temporary_directory.path();
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kSd;
    cfg.base_path = base_path.string();
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.host = "127.0.0.1";
    cfg.stable_diffusion.port = server.port();
    cfg.stable_diffusion.txt2img.target = "/txt2img";
    cfg.stable_diffusion.common.prompt = "loopback prompt";
    cfg.stable_diffusion.common.negative_prompt = "loopback negative";
    cfg.stable_diffusion.output_file = "result.png";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 2;

    std::string client_error;
    try
    {
        hermit::GenerateAndOutput(cfg);
    }
    catch (const boost::exception& error)
    {
        client_error = boost::diagnostic_information(error);
    }
    catch (const std::exception& error)
    {
        client_error = error.what();
    }
    std::string server_error;
    try { server.Finish(); }
    catch (const std::exception& error) { server_error = error.what(); }

    EXPECT_TRUE(client_error.empty()) << client_error;
    EXPECT_TRUE(server_error.empty()) << server_error;
    EXPECT_EQ(received_target, "/txt2img");
    EXPECT_EQ(hermit::filesystem::ReadFileToString(base_path / "result.png", std::ios::binary), "old-output");
}

TEST(runtime, legacy_no_writer_overload_uses_default_tcp_for_sb)
{
    std::string received_target;
    LoopbackHttpServer server{ [&received_target](const LoopbackHttpServer::Request& request)
    {
        received_target = request.target();
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = "RIFF0000WAVE-speech-bytes";
        return response;
    } };

    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& base_path = temporary_directory.path();
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kSb;
    cfg.base_path = base_path.string();
    cfg.sb.host = "127.0.0.1";
    cfg.sb.port = server.port();
    cfg.sb.target = "/voice";
    cfg.sb.text = "loopback speech";
    cfg.sb.output_file = "result.wav";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 2;

    std::string client_error;
    try { hermit::GenerateAndOutput(cfg); }
    catch (const boost::exception& error) { client_error = boost::diagnostic_information(error); }
    catch (const std::exception& error) { client_error = error.what(); }
    std::string server_error;
    try { server.Finish(); }
    catch (const std::exception& error) { server_error = error.what(); }

    EXPECT_TRUE(client_error.empty()) << client_error;
    EXPECT_TRUE(server_error.empty()) << server_error;
    EXPECT_THAT(received_target, testing::HasSubstr("/voice?text=loopback+speech"));
    EXPECT_EQ(hermit::filesystem::ReadFileToString(base_path / "result.wav", std::ios::binary), "RIFF0000WAVE-speech-bytes");
}

TEST(runtime, legacy_no_writer_overload_uses_default_tcp_for_comfyui)
{
    std::vector<std::string> received_targets;
    LoopbackHttpServer server{ [&received_targets](const LoopbackHttpServer::Request& request)
    {
        received_targets.emplace_back(request.target());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        if (request.target() == "/prompt")
        {
            response.body() = R"({"prompt_id":"prompt-1"})";
        }
        else if (request.target() == "/history/prompt-1")
        {
            response.body() = R"({"prompt-1":{"outputs":{"node":{"images":[{"filename":"generated.png","type":"output"}]}}}})";
        }
        else
        {
            response.body() = "image-bytes";
        }
        return response;
    } };

    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& base_path = temporary_directory.path();
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kCu;
    cfg.base_path = base_path.string();
    cfg.cu.host = "127.0.0.1";
    cfg.cu.port = server.port();
    cfg.cu.prompt_target = "/prompt";
    cfg.cu.prompt = R"({"1":{"class_type":"test"}})";
    cfg.cu.output_directory = "images";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 2;

    std::string client_error;
    try { hermit::GenerateAndOutput(cfg); }
    catch (const boost::exception& error) { client_error = boost::diagnostic_information(error); }
    catch (const std::exception& error) { client_error = error.what(); }
    std::string server_error;
    try { server.Finish(); }
    catch (const std::exception& error) { server_error = error.what(); }

    EXPECT_TRUE(client_error.empty()) << client_error;
    EXPECT_TRUE(server_error.empty()) << server_error;
    ASSERT_EQ(received_targets.size(), 3U);
    EXPECT_EQ(received_targets[0], "/prompt");
    EXPECT_EQ(received_targets[1], "/history/prompt-1");
    EXPECT_THAT(received_targets[2], testing::StartsWith("/view?filename=generated.png"));
    EXPECT_EQ(hermit::filesystem::ReadFileToString(base_path / "images/generated.png", std::ios::binary), "image-bytes");
}

TEST(runtime, generate_and_output_injects_sb_http_and_binary_writer)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kSb;
    cfg.base_path = "runtime-audio";
    cfg.sb.host = "localhost";
    cfg.sb.port = "5000";
    cfg.sb.target = "/voice";
    cfg.sb.text = "hello";
    cfg.sb.output_file = "speech.wav";
    std::filesystem::path written_path;
    std::string written_data;
    std::ios_base::openmode written_mode{};
    const hermit::filesystem::FileWriter writer{ [&written_path, &written_data, &written_mode](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode mode)
    {
        written_path = path;
        written_data.assign(data, size);
        written_mode = mode;
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "localhost");
        EXPECT_EQ(request.port, "5000");
        EXPECT_THAT(request.target, testing::HasSubstr("text=hello"));
        return hermit::public_api::HttpResponseData{ 200, "RIFF0000WAVE-audio-bytes", "audio/wav" };
    } };

    hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{});

    EXPECT_EQ(written_path, std::filesystem::path{ "runtime-audio/speech.wav" });
    EXPECT_EQ(written_data, "RIFF0000WAVE-audio-bytes");
    EXPECT_EQ(written_mode, std::ios::binary);
}

TEST(runtime, generate_and_output_retrieves_configured_sb_audio_path)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kSb;
    cfg.base_path = "runtime-audio-retrieval";
    cfg.sb.host = "localhost";
    cfg.sb.port = "5000";
    cfg.sb.audio_target = "/tools/GetAudio";
    cfg.sb.audio_path = "/srv/models/generated speech.wav";
    cfg.sb.output_file = "speech.wav";
    std::filesystem::path written_path;
    std::string written_data;
    const hermit::filesystem::FileWriter writer{ [&written_path, &written_data](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode)
    {
        written_path = path;
        written_data.assign(data, size);
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "localhost");
        EXPECT_EQ(request.port, "5000");
        EXPECT_THAT(request.target, testing::StartsWith("/tools/GetAudio?path="));
        EXPECT_THAT(request.target, testing::Not(testing::HasSubstr("/srv/models/generated speech.wav")));
        return hermit::public_api::HttpResponseData{ 200, "RIFF0000WAVE-retrieved-bytes", "audio/wav" };
    } };

    hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{});

    EXPECT_EQ(written_path, std::filesystem::path{ "runtime-audio-retrieval/speech.wav" });
    EXPECT_EQ(written_data, "RIFF0000WAVE-retrieved-bytes");
}

TEST(runtime, propagates_sb_binary_writer_failure)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kSb;
    cfg.base_path = "runtime-style-bert-vits2-writer-failure";
    cfg.sb.host = "localhost";
    cfg.sb.port = "5000";
    cfg.sb.target = "/voice";
    cfg.sb.text = "hello";
    cfg.sb.output_file = "speech.wav";
    const hermit::filesystem::FileWriter writer{ [](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode)
    {
        throw std::runtime_error{ "injected SB binary writer failure" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "RIFF0000WAVE-audio-bytes", "audio/wav" };
    } };

    EXPECT_THROW(hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{}), std::runtime_error);
}

TEST(runtime, generate_and_output_injects_llm_http_and_file_boundaries)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kTg;
    cfg.llm.mode = hermit::LlmMode::kChatCompletions;
    cfg.llm.backend = &cfg.tg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.chat_completions_target = "/chat";
    cfg.llm.prompt = "runtime prompt";
    cfg.llm.image_file = "input.png";
    cfg.llm.chat_file = "chat.json";
    cfg.llm.output_file = "answer.txt";
    cfg.base_path = "runtime-llm";

    std::vector<std::filesystem::path> written_paths;
    std::vector<std::string> written_data;
    const hermit::filesystem::FileWriter writer{ [&written_paths, &written_data](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode)
    {
        written_paths.push_back(path);
        written_data.emplace_back(data, size);
    } };
    std::filesystem::path read_path;
    const hermit::filesystem::FileReader reader{ [&read_path](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        read_path = path;
        return std::string{ "png-bytes" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "localhost");
        EXPECT_EQ(request.target, "/chat");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("messages").at(0).at("content").at(0).at("text"), "runtime prompt");
        EXPECT_EQ(body.at("messages").at(0).at("content").at(1).at("image_url").at("url"), "data:image/png;base64,cG5nLWJ5dGVz");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"message":{"content":"runtime answer"}}]})" };
    } };

    hermit::GenerateAndOutput(cfg, writer, executor, reader);

    EXPECT_EQ(read_path, std::filesystem::path{ "runtime-llm/input.png" });
    ASSERT_EQ(written_paths.size(), 2U);
    EXPECT_EQ(written_paths[0], std::filesystem::path{ "runtime-llm/chat.json" });
    EXPECT_EQ(written_paths[1], std::filesystem::path{ "runtime-llm/answer.txt" });
    EXPECT_EQ(written_data[1], "runtime answer");
}

TEST(runtime, propagates_llm_text_writer_failure)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kTg;
    cfg.llm.mode = hermit::LlmMode::kChatCompletions;
    cfg.llm.backend = &cfg.tg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.chat_completions_target = "/chat";
    cfg.llm.prompt = "runtime prompt";
    cfg.llm.chat_file = "chat.json";
    cfg.llm.output_file = "answer.txt";
    const hermit::filesystem::FileWriter writer{ [](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode)
    {
        throw std::runtime_error{ "injected LLM writer failure" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/chat");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"message":{"content":"runtime answer"}}]})" };
    } };

    EXPECT_THROW(hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{}), std::runtime_error);
}

TEST(runtime, generate_and_output_injects_completion_and_token_count_http_requests)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kTg;
    cfg.llm.mode = hermit::LlmMode::kCompletions;
    cfg.llm.backend = &cfg.tg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.completions_target = "/completion";
    cfg.llm.token_count_target = "/token-count";
    cfg.llm.prompt = "runtime prompt";
    cfg.llm.output_file = "answer.txt";
    cfg.llm.max_completion_iterations = 1;
    cfg.llm.min_completion_tokens = 5;
    cfg.tg.common.max_tokens = 12;
    cfg.tg.common.truncation_length = 100;
    cfg.base_path = "runtime-completion";

    std::vector<std::string> request_targets;
    std::filesystem::path written_path;
    std::string written_data;
    const hermit::filesystem::FileWriter writer{ [&written_path, &written_data](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode)
    {
        written_path = path;
        written_data.assign(data, size);
    } };
    const hermit::public_api::HttpExecutor executor{ [&request_targets](const hermit::public_api::HttpRequestData& request)
    {
        request_targets.push_back(request.target);
        if (request.target == "/token-count")
        {
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_TRUE(body.contains("text"));
            return hermit::public_api::HttpResponseData{ 200, R"({"length":0})" };
        }
        EXPECT_EQ(request.target, "/completion");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"text":"runtime completion"}]})" };
    } };

    hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{});

    ASSERT_EQ(request_targets.size(), 4U);
    EXPECT_EQ(request_targets[0], "/token-count");
    EXPECT_EQ(request_targets[1], "/token-count");
    EXPECT_EQ(request_targets[2], "/completion");
    EXPECT_EQ(request_targets[3], "/token-count");
    EXPECT_EQ(written_path, std::filesystem::path{ "runtime-completion/answer.txt" });
    EXPECT_EQ(written_data, "runtime completion");
}

TEST(runtime, completion_token_count_http_failure_propagates_without_writing)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kTg;
    cfg.llm.mode = hermit::LlmMode::kCompletions;
    cfg.llm.backend = &cfg.tg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.token_count_target = "/token-count";
    cfg.llm.prompt = "runtime prompt";

    int write_count{};
    const hermit::filesystem::FileWriter writer{ [&write_count](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode)
    {
        ++write_count;
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "unavailable" };
    } };

    EXPECT_THROW(hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{}), hermit::HttpStatusException);
    EXPECT_EQ(write_count, 0);
}

TEST(runtime, generate_and_output_injects_completion_and_token_count_tcp_requests)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kTg;
    cfg.llm.mode = hermit::LlmMode::kCompletions;
    cfg.llm.backend = &cfg.tg;
    cfg.backend_connection.host = "localhost";
    cfg.backend_connection.port = "8080";
    cfg.llm.completions_target = "/completion";
    cfg.llm.token_count_target = "/token-count";
    cfg.llm.prompt = "runtime prompt";
    cfg.llm.output_file = "answer.txt";
    cfg.llm.max_completion_iterations = 1;
    cfg.llm.min_completion_tokens = 5;
    cfg.tg.common.max_tokens = 12;
    cfg.tg.common.truncation_length = 100;

    std::vector<std::string> request_targets;
    const hermit::filesystem::FileWriter writer{ [](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode) {} };
    const hermit::Tcp::RequestExecutor executor{ [&request_targets](std::string_view host, std::string_view port,
        const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(host, "localhost");
        EXPECT_EQ(port, "8080");
        request_targets.emplace_back(request.target());
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
        if (request.target() == "/token-count")
        {
            EXPECT_TRUE(nlohmann::json::parse(request.body()).contains("text"));
            response.body() = R"({"length":0})";
        }
        else
        {
            EXPECT_EQ(request.target(), "/completion");
            response.body() = R"({"choices":[{"text":"tcp completion"}]})";
        }
        response.prepare_payload();
        return response;
    } };

    hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{});

    ASSERT_EQ(request_targets.size(), 4U);
    EXPECT_EQ(request_targets[0], "/token-count");
    EXPECT_EQ(request_targets[1], "/token-count");
    EXPECT_EQ(request_targets[2], "/completion");
    EXPECT_EQ(request_targets[3], "/token-count");
}

TEST(runtime, generate_and_output_injects_comfyui_http_and_binary_writer)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kCu;
    cfg.base_path = "runtime-comfyui";
    cfg.cu.host = "localhost";
    cfg.cu.port = "8188";
    cfg.cu.prompt_target = "/prompt";
    cfg.cu.prompt = R"({"1":{"class_type":"test"}})";
    cfg.cu.output_directory = "images";
    cfg.http_headers = R"({"X-Proxy-Token":"comfy-generate"})";

    std::vector<std::filesystem::path> written_paths;
    std::vector<std::string> written_data;
    std::vector<std::string> request_targets;
    const hermit::filesystem::FileWriter writer{ [&written_paths, &written_data](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        written_paths.push_back(path);
        written_data.emplace_back(data, size);
    } };
    const hermit::public_api::HttpExecutor executor{ [&request_targets](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "comfy-generate");
        request_targets.push_back(request.target);
        if (request.target == "/prompt")
        {
            return hermit::public_api::HttpResponseData{ 200, R"({"prompt_id":"prompt-1"})" };
        }
        if (request.target == "/history/prompt-1")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"({"prompt-1":{"outputs":{"node":{"images":[{"filename":"generated.png","type":"output"}]}}}})" };
        }
        EXPECT_THAT(request.target, testing::HasSubstr("filename=generated.png"));
        return hermit::public_api::HttpResponseData{ 200, "image-bytes" };
    } };

    hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{});

    ASSERT_EQ(request_targets.size(), 3U);
    EXPECT_EQ(request_targets[0], "/prompt");
    EXPECT_EQ(request_targets[1], "/history/prompt-1");
    ASSERT_EQ(written_paths.size(), 1U);
    EXPECT_EQ(written_paths.front(), std::filesystem::path{ "runtime-comfyui/images/generated.png" });
    EXPECT_EQ(written_data.front(), "image-bytes");
}

TEST(runtime, propagates_comfyui_binary_storage_failure)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kCu;
    cfg.cu.host = "localhost";
    cfg.cu.port = "8188";
    cfg.cu.prompt_target = "/prompt";
    cfg.cu.prompt = R"({"1":{"class_type":"test"}})";
    cfg.cu.output_directory = "images";
    int request_count{};
    const hermit::filesystem::FileWriter writer{ [](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode)
    {
        throw std::runtime_error{ "injected ComfyUI storage failure" };
    } };
    const hermit::public_api::HttpExecutor executor{ [&request_count](const hermit::public_api::HttpRequestData& request)
    {
        ++request_count;
        if (request.target == "/prompt") return hermit::public_api::HttpResponseData{ 200, R"({"prompt_id":"prompt-1"})" };
        if (request.target == "/history/prompt-1")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"({"prompt-1":{"outputs":{"node":{"images":[{"filename":"generated.png","type":"output"}]}}}})" };
        }
        return hermit::public_api::HttpResponseData{ 200, "image-bytes" };
    } };

    EXPECT_THROW(hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{}), std::runtime_error);
    EXPECT_EQ(request_count, 3);
}

