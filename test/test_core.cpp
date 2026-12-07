#include <atomic>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include <boost/exception/diagnostic_information.hpp>
#include <boost/program_options.hpp>
#include <boost/nowide/iostream.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include "app_types.hpp"
#include "builtin.hpp"
#include "cli/command_line_models_internal.hpp"
#include "command_line.hpp"
#include "config.hpp"
#include "context.hpp"
#include "core.hpp"
#include "filesystem.hpp"
#include "errors.hpp"
#include "generation.hpp"
#include "llm.hpp"
#include "llm_types.hpp"
#include "lru.hpp"
#include "lru_impl.hpp"
#include "log.hpp"
#include "media_config.hpp"
#include "parser.hpp"
#include "png.hpp"
#include "runtime.hpp"
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "test_support.hpp"

namespace
{
    class LoopbackHttpServer
    {
    public:
        using Request = boost::beast::http::request<boost::beast::http::string_body>;
        using Response = boost::beast::http::response<boost::beast::http::string_body>;
        using HandlerType = std::function<Response(const Request&)>;

        explicit LoopbackHttpServer(HandlerType handler)
            : acceptor_{ context_, boost::asio::ip::tcp::endpoint{ boost::asio::ip::address_v4::loopback(), 0 } },
              port_{ acceptor_.local_endpoint().port() }, handler_{ std::move(handler) }
        {
            acceptor_.non_blocking(true);
            thread_ = std::thread{ [this] { Serve(); } };
        }

        ~LoopbackHttpServer()
        {
            stop_requested_ = true;
            if (thread_.joinable()) thread_.join();
        }

        LoopbackHttpServer(const LoopbackHttpServer&) = delete;
        LoopbackHttpServer& operator=(const LoopbackHttpServer&) = delete;

        std::string port() const { return std::to_string(port_); }

        void Finish()
        {
            stop_requested_ = true;
            if (thread_.joinable()) thread_.join();
            if (error_) std::rethrow_exception(error_);
        }

    private:
        void Serve() noexcept
        {
            try
            {
                boost::system::error_code error;
                while (!stop_requested_)
                {
                    boost::asio::ip::tcp::socket socket{ context_ };
                    const auto deadline{ std::chrono::steady_clock::now() + std::chrono::seconds{ 5 } };
                    while (!stop_requested_)
                    {
                        acceptor_.accept(socket, error);
                        if (!error) break;
                        if (error != boost::asio::error::would_block && error != boost::asio::error::try_again)
                        {
                            throw boost::system::system_error{ error };
                        }
                        if (std::chrono::steady_clock::now() >= deadline)
                        {
                            throw std::runtime_error{ "loopback HTTP server timed out waiting for a request" };
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
                        error.clear();
                    }
                    if (stop_requested_) break;

                    boost::beast::flat_buffer buffer;
                    Request request;
                    boost::beast::http::read(socket, buffer, request, error);
                    if (error) throw boost::system::system_error{ error };

                    Response response{ handler_(request) };
                    response.version(request.version());
                    response.set(boost::beast::http::field::server, "Hermit loopback test");
                    response.keep_alive(false);
                    response.prepare_payload();
                    boost::beast::http::write(socket, response);
                    socket.shutdown(boost::asio::ip::tcp::socket::shutdown_send, error);
                    socket.non_blocking(true, error);
                    const auto close_deadline{ std::chrono::steady_clock::now() + std::chrono::seconds{ 5 } };
                    std::array<char, 256> trailing_data{};
                    while (true)
                    {
                        const std::size_t received{ socket.read_some(boost::asio::buffer(trailing_data), error) };
                        if (error == boost::asio::error::eof || error == boost::asio::error::connection_reset) break;
                        if (error && error != boost::asio::error::would_block && error != boost::asio::error::try_again)
                        {
                            throw boost::system::system_error{ error };
                        }
                        if (!error && received != 0) continue;
                        if (std::chrono::steady_clock::now() >= close_deadline) break;
                        error.clear();
                        std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
                    }
                }
            }
            catch (...)
            {
                error_ = std::current_exception();
            }
        }

        boost::asio::io_context context_;
        boost::asio::ip::tcp::acceptor acceptor_;
        unsigned short port_{};
        HandlerType handler_;
        std::thread thread_;
        std::atomic_bool stop_requested_{};
        std::exception_ptr error_;
    };
}

TEST(ParseCommandLine, set_verbose)
{
    CommandLineArgs args{ "Hermit.exe", "--logging-console" };
    hermit::Config cfg;
    boost::program_options::options_description od{ hermit::command_line::MakeOptionsDescription(cfg) };
    boost::program_options::variables_map vm;
    hermit::command_line::ParseCommandLine(od, args.argc(), args.argv(), vm);
    boost::program_options::notify(vm);
    EXPECT_EQ(cfg.verbose, true);
}

TEST(ParseCommandLine, backend_help_uses_canonical_names)
{
    hermit::Config cfg;
    std::ostringstream help;
    help << hermit::command_line::MakeOptionsDescription(cfg);
    const std::string text{ help.str() };
    std::string normalized;
    bool previous_space{};
    for (const char character : text)
    {
        const bool whitespace{ character == ' ' || character == '\t' || character == '\r' || character == '\n' };
        if (!whitespace || !previous_space) normalized.push_back(whitespace ? ' ' : character);
        previous_space = whitespace;
    }

    EXPECT_NE(normalized.find("バックエンド ID: text-generation-webui, koboldcpp, stable-diffusion-webui, style-bert-vits2, comfyui, lm-studio, llama-cpp, vllm, ollama"), std::string::npos);
    EXPECT_EQ(normalized.find("バックエンド ID: tg, kc"), std::string::npos);
}

TEST(ParseCommandLine, rejects_legacy_backend_abbreviations)
{
    for (const std::string backend : { "tg", "kc", "lmstudio", "sd", "sd-webui", "sb", "cu", "comfy" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "backend alias: " << backend;
    }
}

TEST(ParseCommandLine, applies_common_defaults_and_values)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--iteration-count", "3", "--network-connect-timeout", "5", "--path-base", "data" };
    hermit::Config cfg;
    const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };

    EXPECT_EQ(result, hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kKc);
    EXPECT_EQ(cfg.number_iterations, 3);
    EXPECT_EQ(cfg.timeout_connect, 5);
    EXPECT_EQ(cfg.base_path, "data");
    EXPECT_EQ(cfg.log_level, hermit::log::SeverityLevel::kInfo);
    EXPECT_FALSE(cfg.allow_process_exec);
}

TEST(ParseCommandLine, configures_koboldcpp_xtts_speech)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp", "--http-path", "/tts_to_audio",
        "--request-json", R"({"text":"Hello","speaker_wav":"kobo","language":"en"})", "--http-headers",
        R"({"X-Proxy-Token":"tts"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateKcTts);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.llm.api_path, "/tts_to_audio");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_options, R"({"text":"Hello","speaker_wav":"kobo","language":"en"})");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"tts"})");

    CommandLineArgs unused_password{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp", "--http-path", "/tts_to_audio",
        "--request-json", R"({"text":"Hello"})", "--api-key", "unused-password" };
    hermit::Config unused_password_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unused_password.argc(), unused_password.argv(), unused_password_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    const std::filesystem::path config_path{ std::filesystem::current_path() / "koboldcpp_xtts_api_key_scope_test.ini" };
    {
        std::ofstream config_file{ config_path };
        ASSERT_TRUE(config_file.is_open());
        config_file << "api-key=unused-password\nrequest-json={\"text\":\"Hello\"}\n";
    }
    CommandLineArgs ini_password{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp", "--http-path", "/tts_to_audio",
        "--config", config_path.string() };
    hermit::Config ini_password_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ini_password.argc(), ini_password.argv(), ini_password_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    std::filesystem::remove(config_path);
}

TEST(ParseCommandLine, configures_koboldcpp_openai_compatible_speech)
{
    for (const std::string& path : std::vector<std::string>{ "/v1/audio/speech", "/audio/speech" })
    {
        CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp", "--http-path", path,
            "--request-json", R"({"input":"Hello","voice":"alloy"})", "--http-headers", R"({"X-Proxy-Token":"tts"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateKcTts);
        EXPECT_EQ(cfg.llm.api_path, path);
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"tts"})");
    }
}

TEST(ParseCommandLine, rejects_api_key_for_koboldcpp_public_speaker_list)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "speakers", "--backend", "koboldcpp", "--api-key", "unused-password" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs proxy_headers{ "Hermit.exe", "speech", "speakers", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Proxy-Token":"speakers"})" };
    hermit::Config proxy_headers_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(proxy_headers.argc(), proxy_headers.argv(), proxy_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(proxy_headers_cfg.http_headers, R"({"X-Proxy-Token":"speakers"})");
}

TEST(ParseCommandLine, configures_koboldcpp_openai_compatible_transcription)
{
    for (const std::string& path : std::vector<std::string>{
        "/api/extra/transcribe", "/v1/audio/transcriptions", "/audio/transcriptions" })
    {
        CommandLineArgs args{ "Hermit.exe", "speech", "transcribe", "--backend", "koboldcpp", "--http-path", path,
            "--input-audio", "speech.wav" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTranscribeKcAudio);
        EXPECT_EQ(cfg.llm.api_path, path);
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    }
}

TEST(ParseCommandLine, configures_koboldcpp_native_json_transcription)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "transcribe", "--backend", "koboldcpp", "--request-json",
        R"({"audio_data":"UklGRg==","language":"ja"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTranscribeKcAudio);
    EXPECT_TRUE(cfg.llm.audio_file.empty());

    CommandLineArgs openai_args{ "Hermit.exe", "speech", "transcribe", "--backend", "koboldcpp",
        "--http-path", "/v1/audio/transcriptions", "--request-json", R"({"audio_data":"UklGRg=="})" };
    hermit::Config openai_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_args.argc(), openai_args.argv(), openai_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_music_transcription_audio_input)
{
    CommandLineArgs args{ "Hermit.exe", "music", "transcribe", "--backend", "koboldcpp", "--input-audio", "music.wav" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTranscribeKcMusic);
    EXPECT_EQ(cfg.llm.audio_file, "music.wav");

    CommandLineArgs inapplicable_args{ "Hermit.exe", "music", "prepare", "--backend", "koboldcpp", "--input-audio", "music.wav" };
    hermit::Config inapplicable_cfg;
    EXPECT_EQ(hermit::command_line::Parse(inapplicable_args.argc(), inapplicable_args.argv(), inapplicable_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs json_args{ "Hermit.exe", "music", "transcribe", "--backend", "koboldcpp", "--request-json",
        R"({"audio_data":"UklGRg==","suppress_non_speech":true})" };
    hermit::Config json_cfg;
    EXPECT_EQ(hermit::command_line::Parse(json_args.argc(), json_args.argv(), json_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(json_cfg.llm.audio_file.empty());

    CommandLineArgs missing_input_args{ "Hermit.exe", "music", "transcribe", "--backend", "koboldcpp" };
    hermit::Config missing_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_input_args.argc(), missing_input_args.argv(), missing_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs both_inputs_args{ "Hermit.exe", "music", "transcribe", "--backend", "koboldcpp",
        "--input-audio", "music.wav", "--request-json", R"({"audio_data":"UklGRg=="})" };
    hermit::Config both_inputs_cfg;
    EXPECT_EQ(hermit::command_line::Parse(both_inputs_args.argc(), both_inputs_args.argv(), both_inputs_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_proxy_headers_for_koboldcpp_music_operations)
{
    const std::string headers{ R"({"X-Proxy-Token":"music-api"})" };
    for (const std::string& action : { "prepare", "generate", "transcribe" })
    {
        const std::vector<std::string> arguments{ "Hermit.exe", "music", action, "--backend", "koboldcpp", "--http-headers", headers,
            "--request-json", action == "transcribe" ? R"({"audio_data":"UklGRg=="})" : R"({"caption":"music"})" };
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.http_headers, headers) << action;

        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "music", action, "koboldcpp") };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers=" + headers + "\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << action;
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, headers) << action;
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(unsupported_cfg, "music", "prepare", "ollama") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "http-headers=" + headers + "\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config, unsupported_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_new_local_llm_backends)
{
    const std::vector<std::pair<std::string, std::string>> backends
    {
        { "lm-studio", "1234" },
        { "llama-cpp", "9931" },
        { "vllm", "8000" }
    };

    for (const auto& [name, port] : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", name, "--model", "served-model" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << name;
        EXPECT_TRUE(cfg.tg.openai_compatible) << name;
        EXPECT_EQ(cfg.llm.backend, &cfg.tg) << name;
        EXPECT_EQ(cfg.backend_connection.port, port) << name;
        EXPECT_EQ(cfg.tg.common.model, "served-model") << name;
        EXPECT_EQ(cfg.llm.completions_target, "/v1/completions") << name;
        EXPECT_EQ(cfg.llm.chat_completions_target, "/v1/chat/completions") << name;
        EXPECT_EQ(cfg.llm.token_count_target, "/v1/completions") << name;
        EXPECT_TRUE(cfg.tg.common.stop.empty()) << name;
    }

    CommandLineArgs lmstudio_rest_v0_args{ "Hermit.exe", "generate", "--backend", "lm-studio", "--model", "served-model",
        "--generation-mode", "chat-completions", "--chat-completions-target", "/api/v0/chat/completions" };
    hermit::Config lmstudio_rest_v0_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_rest_v0_args.argc(), lmstudio_rest_v0_args.argv(), lmstudio_rest_v0_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lmstudio_rest_v0_cfg.llm.chat_completions_target, "/api/v0/chat/completions");

    CommandLineArgs lmstudio_rest_v0_completions_args{ "Hermit.exe", "generate", "--backend", "lm-studio", "--model", "served-model",
        "--generation-mode", "completions", "--completions-target", "/api/v0/completions" };
    hermit::Config lmstudio_rest_v0_completions_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_rest_v0_completions_args.argc(), lmstudio_rest_v0_completions_args.argv(), lmstudio_rest_v0_completions_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lmstudio_rest_v0_completions_cfg.llm.completions_target, "/api/v0/completions");

    CommandLineArgs ollama_args{ "Hermit.exe", "generate", "--backend", "ollama", "--model", "llama3.2" };
    hermit::Config ollama;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(ollama.kc.ollama_compatible);
    EXPECT_EQ(ollama.llm.backend, &ollama.kc);
    EXPECT_EQ(ollama.backend_connection.port, "11434");
    EXPECT_EQ(ollama.kc.model, "llama3.2");
    EXPECT_EQ(ollama.llm.completions_target, "/api/generate");
    EXPECT_EQ(ollama.llm.chat_completions_target, "/api/chat");
    EXPECT_EQ(ollama.llm.token_count_target, "/api/generate");

    CommandLineArgs ollama_openai_args{ "Hermit.exe", "generate", "--backend", "ollama", "--model", "llama3.2",
        "--completions-target", "/v1/completions" };
    hermit::Config ollama_openai;
    EXPECT_EQ(hermit::command_line::Parse(ollama_openai_args.argc(), ollama_openai_args.argv(), ollama_openai),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_openai.llm.backend, &ollama_openai.tg);
    EXPECT_TRUE(ollama_openai.tg.openai_compatible);
    EXPECT_EQ(ollama_openai.llm.completions_target, "/v1/completions");
    EXPECT_EQ(ollama_openai.llm.chat_completions_target, "/v1/chat/completions");
    EXPECT_EQ(ollama_openai.llm.token_count_target, "/v1/completions");

    CommandLineArgs ollama_openai_chat_args{ "Hermit.exe", "generate", "--backend", "ollama", "--model", "llama3.2",
        "--chat-completions-target", "/v1/chat/completions" };
    hermit::Config ollama_openai_chat;
    EXPECT_EQ(hermit::command_line::Parse(ollama_openai_chat_args.argc(), ollama_openai_chat_args.argv(), ollama_openai_chat),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_openai_chat.llm.backend, &ollama_openai_chat.tg);
    EXPECT_TRUE(ollama_openai_chat.tg.openai_compatible);
    EXPECT_EQ(ollama_openai_chat.llm.completions_target, "/v1/completions");
    EXPECT_EQ(ollama_openai_chat.llm.chat_completions_target, "/v1/chat/completions");
}

TEST(ParseCommandLine, scopes_ollama_generate_request_json_to_matching_openai_route)
{
    const std::vector<std::vector<std::string>> compatible_cases
    {
        { "--completions-target", "/v1/completions", "--request-json", R"({"suffix":"<end>"})" },
        { "--generation-mode", "chat-completions", "--chat-completions-target", "/v1/chat/completions",
            "--request-json", R"({"response_format":{"type":"json_object"}})" }
    };
    for (const std::vector<std::string>& options : compatible_cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "ollama", "--model", "llama3.2" };
        arguments.insert(arguments.end(), options.begin(), options.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_TRUE(cfg.tg.openai_compatible);
        EXPECT_EQ(cfg.llm.backend, &cfg.tg);
        EXPECT_FALSE(cfg.llm.api_options.empty());
    }

    const std::vector<std::vector<std::string>> incompatible_cases
    {
        { "--request-json", R"({"suffix":"<end>"})" },
        { "--completions-target", "/api/generate", "--chat-completions-target", "/v1/chat/completions",
            "--request-json", R"({"suffix":"<end>"})" }
    };
    for (const std::vector<std::string>& options : incompatible_cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "ollama", "--model", "llama3.2" };
        arguments.insert(arguments.end(), options.begin(), options.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, configures_tg_internal_token_count_endpoint)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.llm.completions_target, "/v1/completions");
    EXPECT_EQ(cfg.llm.token_count_target, "/v1/internal/token-count");
}

TEST(ParseCommandLine, uses_shared_model_for_text_generation_webui)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--model", "served-model" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.tg.common.model, "served-model");

    CommandLineArgs removed_option_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-model", "served-model" };
    hermit::Config removed_option_cfg;
    EXPECT_EQ(hermit::command_line::Parse(removed_option_args.argc(), removed_option_args.argv(), removed_option_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, uses_descriptive_text_generation_webui_count_options)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-response-count", "3",
        "--text-generation-webui-prompt-lookup-token-count", "4" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.tg.completions.n, 3);
    EXPECT_EQ(cfg.tg.common.prompt_lookup_num_tokens, 4);

    for (const auto& args : std::vector<std::vector<std::string>>
        {
            { "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-best-of", "2" },
            { "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-num-best-of", "2" },
            { "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-n", "3" },
            { "Hermit.exe", "generate", "--backend", "text-generation-webui", "--text-generation-webui-prompt-lookup-num-tokens", "4" }
        })
    {
        CommandLineArgs removed_option_args{ args };
        hermit::Config removed_option_cfg;
        EXPECT_EQ(hermit::command_line::Parse(removed_option_args.argc(), removed_option_args.argv(), removed_option_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, maps_text_generation_webui_native_options_to_request)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--generation-mode", "completions", "--text-generation-webui-echo", "--text-generation-webui-logprobs", "2",
        "--text-generation-webui-response-count", "3", "--text-generation-webui-suffix", "suffix",
        "--text-generation-webui-dynamic-temperature-low", "0.7", "--text-generation-webui-dynamic-temperature-high", "1.3",
        "--text-generation-webui-smoothing-curve", "2.5", "--text-generation-webui-epsilon-cutoff", "0.0003",
        "--text-generation-webui-eta-cutoff", "0.0005", "--text-generation-webui-encoder-repetition-penalty", "1.2",
        "--text-generation-webui-no-repeat-ngram-size", "3", "--text-generation-webui-penalty-alpha", "0.6",
        "--text-generation-webui-prompt-lookup-token-count", "4", "--text-generation-webui-max-tokens-per-second", "20",
        "--text-generation-webui-sampling-enabled", "false", "--text-generation-webui-dynamic-temperature",
        "--text-generation-webui-temperature-last", "--text-generation-webui-auto-max-new-tokens",
        "--text-generation-webui-add-bos-token", "--text-generation-webui-skip-special-tokens", "false",
        "--text-generation-webui-static-cache", "--text-generation-webui-truncation-length", "2048",
        "--text-generation-webui-sampler-priority", "top_p", "temperature",
        "--text-generation-webui-custom-token-bans", "forbidden", "--text-generation-webui-grammar-string", "root ::= \"ok\"" };
    hermit::Config cfg{};
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("prompt", cfg.llm.backend->GetMaxTokens());
    EXPECT_TRUE(request.at("echo").get<bool>());
    EXPECT_DOUBLE_EQ(request.at("logprobs").get<double>(), 2.0);
    EXPECT_EQ(request.at("n").get<int>(), 3);
    EXPECT_EQ(request.at("suffix"), "suffix");
    EXPECT_DOUBLE_EQ(request.at("dynatemp_low").get<double>(), 0.7);
    EXPECT_DOUBLE_EQ(request.at("dynatemp_high").get<double>(), 1.3);
    EXPECT_DOUBLE_EQ(request.at("smoothing_curve").get<double>(), 2.5);
    EXPECT_DOUBLE_EQ(request.at("epsilon_cutoff").get<double>(), 0.0003);
    EXPECT_DOUBLE_EQ(request.at("eta_cutoff").get<double>(), 0.0005);
    EXPECT_DOUBLE_EQ(request.at("encoder_repetition_penalty").get<double>(), 1.2);
    EXPECT_EQ(request.at("no_repeat_ngram_size").get<int>(), 3);
    EXPECT_DOUBLE_EQ(request.at("penalty_alpha").get<double>(), 0.6);
    EXPECT_EQ(request.at("prompt_lookup_num_tokens").get<int>(), 4);
    EXPECT_EQ(request.at("max_tokens_second").get<int>(), 20);
    EXPECT_FALSE(request.at("do_sample").get<bool>());
    EXPECT_TRUE(request.at("dynamic_temperature").get<bool>());
    EXPECT_TRUE(request.at("temperature_last").get<bool>());
    EXPECT_TRUE(request.at("auto_max_new_tokens").get<bool>());
    EXPECT_TRUE(request.at("add_bos_token").get<bool>());
    EXPECT_FALSE(request.at("skip_special_tokens").get<bool>());
    EXPECT_TRUE(request.at("static_cache").get<bool>());
    EXPECT_EQ(request.at("truncation_length").get<int>(), 2048);
    EXPECT_EQ(request.at("sampler_priority").get<std::vector<std::string>>(), (std::vector<std::string>{ "top_p", "temperature" }));
    EXPECT_EQ(request.at("custom_token_bans"), "forbidden");
    EXPECT_EQ(request.at("grammar_string"), "root ::= \"ok\"");

    CommandLineArgs chat_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--generation-mode", "chat-completions",
        "--text-generation-webui-negative-prompt", "avoid" };
    hermit::Config chat_cfg{};
    ASSERT_EQ(hermit::command_line::Parse(chat_args.argc(), chat_args.argv(), chat_cfg), hermit::command_line::ParseResult::kSuccess);
    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "prompt"}} });
    const nlohmann::json chat_request = chat_cfg.llm.backend->GetRequestForChatCompletions(messages);
    EXPECT_EQ(chat_request.at("negative_prompt"), "avoid");

    CommandLineArgs stream_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--generation-mode", "completions", "--text-generation-webui-stream" };
    hermit::Config stream_cfg{};
    ASSERT_EQ(hermit::command_line::Parse(stream_args.argc(), stream_args.argv(), stream_cfg), hermit::command_line::ParseResult::kSuccess);
    const nlohmann::json stream_request = stream_cfg.llm.backend->GetRequestForCompletions("prompt", stream_cfg.llm.backend->GetMaxTokens());
    EXPECT_TRUE(stream_request.at("stream").get<bool>());
    EXPECT_FALSE(stream_request.contains("n"));
}

TEST(ParseCommandLine, rejects_text_generation_webui_response_count_with_streaming)
{
    for (const std::vector<std::string> arguments : {
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
            "--generation-mode", "completions", "--text-generation-webui-stream", "--text-generation-webui-response-count", "1" }
    })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, uses_descriptive_stable_diffusion_iteration_count)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-prompt", "test image", "--stable-diffusion-webui-iteration-count", "2" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.stable_diffusion.common.n_iter, 2);

    CommandLineArgs removed_option_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-prompt", "test image", "--stable-diffusion-webui-n-iter", "2" };
    hermit::Config removed_option_cfg;
    EXPECT_EQ(hermit::command_line::Parse(removed_option_args.argc(), removed_option_args.argv(), removed_option_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_model_list_routes_for_local_llm_backends)
{
    const std::vector<std::tuple<std::string, std::string, std::string>> backends
    {
        { "lm-studio", "1234", "/api/v1/models" },
        { "llama-cpp", "9931", "/v1/models" },
        { "vllm", "8000", "/v1/models" },
        { "ollama", "11434", "/api/tags" },
        { "koboldcpp", "5001", "/api/tags" },
        { "text-generation-webui", "5000", "/v1/internal/model/list" }
    };

    for (const auto& [name, port, target] : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", name };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << name;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListModels) << name;
        EXPECT_EQ(cfg.llm.backend_name, name) << name;
        EXPECT_EQ(cfg.backend_connection.port, port) << name;
        EXPECT_EQ(cfg.llm.models_target, target) << name;
    }

    CommandLineArgs override_args{ "Hermit.exe", "models", "list", "--backend", "ollama", "--backend-port", "12000", "--models-target", "/custom/tags" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.backend_connection.port, "12000");
    EXPECT_EQ(override_cfg.llm.models_target, "/custom/tags");

    CommandLineArgs kobold_public_key{ "Hermit.exe", "models", "list", "--backend", "koboldcpp", "--api-key", "password" };
    hermit::Config kobold_public_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kobold_public_key.argc(), kobold_public_key.argv(), kobold_public_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs kobold_custom_auth{ "Hermit.exe", "models", "list", "--backend", "koboldcpp", "--api-key", "password",
        "--models-target", "/api/v1/model" };
    hermit::Config kobold_custom_auth_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kobold_custom_auth.argc(), kobold_custom_auth.argv(), kobold_custom_auth_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(kobold_custom_auth_cfg.llm.models_target, "/api/v1/model");
    EXPECT_EQ(kobold_custom_auth_cfg.backend_connection.api_key, "password");

    CommandLineArgs kobold_public_query{ "Hermit.exe", "models", "list", "--backend", "koboldcpp", "--api-key", "password",
        "--models-target", "/api/tags?filter=loaded" };
    hermit::Config kobold_public_query_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kobold_public_query.argc(), kobold_public_query.argv(), kobold_public_query_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs tg_args{ "Hermit.exe", "models", "list", "--backend", "text-generation-webui" };
    hermit::Config tg_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_args.argc(), tg_args.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(tg_cfg.tg.admin_api_key.empty());
}

TEST(ParseCommandLine, configures_lmstudio_legacy_rest_v0_model_info)
{
    CommandLineArgs args{ "Hermit.exe", "models", "show", "--backend", "lm-studio", "--model", "publisher/model",
        "--http-headers", R"({"X-Proxy-Token":"lm-model"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kShowModel);
    EXPECT_EQ(cfg.llm.backend_name, "lm-studio");
    EXPECT_EQ(cfg.llm.model, "publisher/model");
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"lm-model"})");

    CommandLineArgs missing_model{ "Hermit.exe", "models", "show", "--backend", "lm-studio" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_textgen_openai_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "text-generation-webui", "--api-key", "api-token" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    EXPECT_EQ(cfg.backend_connection.api_key, "api-token");
}

TEST(ParseCommandLine, configures_proxy_headers_for_model_list_operations)
{
    const std::string headers{ R"({"X-Proxy-Token":"model-list"})" };
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", backend, "--http-headers", headers };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << backend;
        EXPECT_EQ(cfg.http_headers, headers) << backend;
    }
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", backend, "--http-headers", headers };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << backend;
        EXPECT_EQ(cfg.http_headers, headers) << backend;
    }
    for (const std::string& backend : { "text-generation-webui", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", "openai-show", "--backend", backend,
            "--model", "example", "--http-headers", headers };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << backend;
        EXPECT_EQ(cfg.http_headers, headers) << backend;
    }
}

TEST(ParseCommandLine, configures_proxy_headers_for_generate_backends)
{
    const std::string headers{ R"({"X-Proxy-Token":"generate"})" };
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers=" + headers + "\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << backend;
    }
}

TEST(ParseCommandLine, configures_proxy_headers_for_backend_specific_generation_operations)
{
    const std::vector<std::tuple<std::string, std::string, std::string>> operations{
        { "completion", "create", "llama-cpp" }, { "infill", "complete", "llama-cpp" },
        { "chat-control", "reasoning-end", "llama-cpp" },
        { "stream-session", "resume", "llama-cpp" }, { "stream-session", "lookup", "llama-cpp" },
        { "stream-session", "cancel", "llama-cpp" },
        { "generation", "stream", "koboldcpp" }, { "generation", "check", "koboldcpp" },
        { "generation", "abort", "koboldcpp" }, { "generation", "logprobs", "koboldcpp" },
        { "native-generate", "create", "ollama" } };
    for (const auto& [command, action, backend] : operations)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers={\"X-Proxy-Token\":\"generation\"}\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << command << " " << action;
    }

    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generation", "check", "llama-cpp") };
    boost::program_options::variables_map values;
    std::istringstream config{ "http-headers={\"X-Proxy-Token\":\"generation\"}\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_proxy_headers_for_web_search_and_fetch)
{
    const std::string headers{ R"({"X-Proxy-Token":"web-search"})" };
    const std::vector<std::tuple<std::string, std::string, std::string>> operations{
        { "web", "search", "koboldcpp" }, { "web", "search", "ollama" }, { "web", "fetch", "ollama" } };
    for (const auto& [command, action, backend] : operations)
    {
        std::vector<std::string> arguments{ "Hermit.exe", command, action, "--backend", backend,
            "--api-key", "test-key", "--http-headers", headers };
        if (action == "search") arguments.insert(arguments.end(), { "--query", "latest release" });
        else arguments.insert(arguments.end(), { "--ollama-web-url", "https://ollama.com" });
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << command << ' ' << action << ' ' << backend;
        EXPECT_EQ(cfg.http_headers, headers) << command << ' ' << action << ' ' << backend;
    }

    for (const auto& [command, action, backend] : operations)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers=" + headers + "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, headers) << command << ' ' << action << ' ' << backend;
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(unsupported_cfg, "web", "search", "lm-studio") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "http-headers=" + headers + "\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config, unsupported_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_proxy_headers_for_textgen_http_operations)
{
    const std::string headers{ R"({"X-Proxy-Token":"textgen-operation"})" };
    const std::vector<std::pair<std::string, std::string>> operations{
        { "usage", "show" }, { "moderations", "create" }, { "images", "generate" },
        { "models", "info" }, { "models", "load" }, { "models", "unload" },
        { "generation", "stop" }, { "logits", "get" }, { "chat-prompt", "create" },
        { "loras", "list" }, { "loras", "load" }, { "loras", "unload" } };
    for (const auto& [command, action] : operations)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, "text-generation-webui") };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers=" + headers + "\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << command << " " << action;
    }

    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "models", "info", "ollama") };
    boost::program_options::variables_map values;
    std::istringstream config{ "http-headers=" + headers + "\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_textgen_openai_model_detail)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-show", "--backend", "text-generation-webui", "--model", "loaded-model",
        "--api-key", "api-token", "--http-headers", R"({"X-Proxy-Token":"model-detail"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetOpenAiModel);
    EXPECT_EQ(cfg.llm.model, "loaded-model");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    EXPECT_EQ(cfg.backend_connection.api_key, "api-token");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"model-detail"})");

    CommandLineArgs missing_model{ "Hermit.exe", "models", "openai-show", "--backend", "text-generation-webui" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_openai_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "lm-studio", "--api-key", "api-token" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.llm.backend_name, "lm-studio");
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    CommandLineArgs koboldcpp_args{ "Hermit.exe", "messages", "create", "--backend", "koboldcpp", "--api-key", "kobold-token",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config koboldcpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_args.argc(), koboldcpp_args.argv(), koboldcpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(koboldcpp_cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(koboldcpp_cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.backend_connection.api_key, "api-token");
}

TEST(ParseCommandLine, configures_koboldcpp_openai_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "koboldcpp" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    CommandLineArgs with_api_key{ "Hermit.exe", "models", "openai-list", "--backend", "koboldcpp", "--api-key", "password" };
    hermit::Config with_api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(with_api_key.argc(), with_api_key.argv(), with_api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_api_key_for_public_koboldcpp_model_operations)
{
    const std::vector<std::vector<std::string>> arguments{
        { "Hermit.exe", "models", "info", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "max-length", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "max-context-length", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "soft-prompt", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "soft-prompts-list", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "version", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "true-max-context-length", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "performance", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "preloadstory", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "show", "--backend", "koboldcpp", "--model", "example", "--api-key", "password" },
        { "Hermit.exe", "models", "running", "--backend", "koboldcpp", "--api-key", "password" },
        { "Hermit.exe", "models", "ollama-version", "--backend", "koboldcpp", "--api-key", "password" }
    };
    for (const auto& values : arguments)
    {
        CommandLineArgs args{ values };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << values[2];
    }

    CommandLineArgs protected_model{ "Hermit.exe", "models", "model", "--backend", "koboldcpp", "--api-key", "password" };
    hermit::Config protected_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(protected_model.argc(), protected_model.argv(), protected_model_cfg),
        hermit::command_line::ParseResult::kSuccess);
}

TEST(ParseCommandLine, configures_koboldcpp_admin_config_reload)
{
    CommandLineArgs args{ "Hermit.exe", "models", "reload-config", "--backend", "koboldcpp", "--koboldcpp-config-filename", "model.kcpps",
        "--model-action-json", R"({"baseconfig":"base.kcpps"})", "--api-key", "admin-password",
        "--http-headers", R"({"X-Proxy-Token":"admin"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kReloadKcConfig);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.kc.config_filename, "model.kcpps");
    EXPECT_EQ(cfg.llm.model_action_options, R"({"baseconfig":"base.kcpps"})");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.backend_connection.api_key, "admin-password");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"admin"})");

    CommandLineArgs missing_filename{ "Hermit.exe", "models", "reload-config", "--backend", "koboldcpp" };
    hermit::Config missing_filename_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_filename.argc(), missing_filename.argv(), missing_filename_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_admin_option_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "admin-list", "--backend", "koboldcpp", "--api-key", "admin-password",
        "--http-headers", R"({"X-Proxy-Token":"admin"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListKcAdminOptions);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.backend_connection.api_key, "admin-password");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"admin"})");

    CommandLineArgs missing_password{ "Hermit.exe", "models", "admin-list", "--backend", "koboldcpp" };
    hermit::Config missing_password_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_password.argc(), missing_password.argv(), missing_password_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_admin_state_operations)
{
    for (const auto& [action, options] : std::vector<std::pair<std::string, std::string>>{
        { "check", "" }, { "save", R"({"slot":0})" }, { "load", R"({"slot":1})" }, { "clear", "" } })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "admin-state", action, "--backend", "koboldcpp",
            "--api-key", "admin-password", "--http-headers", R"({"X-Proxy-Token":"admin"})" };
        if (!options.empty())
        {
            arguments.push_back("--request-json");
            arguments.push_back(options);
        }
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageKcAdminState) << action;
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.llm.api_options, options);
        EXPECT_EQ(cfg.backend_connection.port, "5001");
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"admin"})");
    }

    CommandLineArgs missing_slot{ "Hermit.exe", "admin-state", "save", "--backend", "koboldcpp", "--api-key", "admin-password" };
    hermit::Config missing_slot_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_slot.argc(), missing_slot.argv(), missing_slot_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_password{ "Hermit.exe", "admin-state", "clear", "--backend", "koboldcpp" };
    hermit::Config missing_password_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_password.argc(), missing_password.argv(), missing_password_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs overridden_path{ "Hermit.exe", "admin-state", "check", "--backend", "koboldcpp", "--api-key", "admin-password",
        "--http-path", "/api/admin/save_state" };
    hermit::Config overridden_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(overridden_path.argc(), overridden_path.argv(), overridden_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_openai_model_routes)
{
    CommandLineArgs list_args{ "Hermit.exe", "models", "openai-list", "--backend", "ollama" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(list_cfg.backend_connection.port, "11434");

    CommandLineArgs detail_args{ "Hermit.exe", "models", "openai-show", "--backend", "ollama",
        "--model", "publisher/model", "--http-headers", R"({"X-Proxy-Token":"model-detail"})" };
    hermit::Config detail_cfg;
    EXPECT_EQ(hermit::command_line::Parse(detail_args.argc(), detail_args.argv(), detail_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(detail_cfg.command_mode, hermit::CommandMode::kGetOpenAiModel);
    EXPECT_EQ(detail_cfg.llm.model, "publisher/model");
    EXPECT_EQ(detail_cfg.backend_connection.port, "11434");
    EXPECT_EQ(detail_cfg.http_headers, R"({"X-Proxy-Token":"model-detail"})");

    CommandLineArgs missing_model{ "Hermit.exe", "models", "openai-show", "--backend", "ollama" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_textgen_embeddings)
{
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "text-generation-webui",
        "--http-headers", R"({"X-Proxy-Token":"embedding"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateEmbeddings);
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    EXPECT_EQ(cfg.llm.embedding_target, "/v1/embeddings");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"embedding"})");

    CommandLineArgs model_args{ "Hermit.exe", "embeddings", "create", "--backend", "text-generation-webui", "--model", "ignored-model" };
    hermit::Config model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(model_args.argc(), model_args.argv(), model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs token_id_args{ "Hermit.exe", "embeddings", "create", "--backend", "text-generation-webui",
        "--embedding-token-ids", "[1,2,3]" };
    hermit::Config token_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(token_id_args.argc(), token_id_args.argv(), token_id_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(token_id_cfg.llm.embedding_token_ids, "[1,2,3]");

    CommandLineArgs unsupported_args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama",
        "--model", "nomic-embed-text", "--embedding-token-ids", "[1,2,3]" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs old_option_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-presence-penalty", "0.5" };
    hermit::Config old_option_cfg;
    EXPECT_EQ(hermit::command_line::Parse(old_option_args.argc(), old_option_args.argv(), old_option_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_model_details_and_running_models)
{
    CommandLineArgs show_args{ "Hermit.exe", "models", "show", "--backend", "ollama", "--model", "gemma4",
        "--ollama-model-info-target", "/proxy/ollama/show", "--ollama-model-info-json",
        R"({"verbose":true,"all_manifests":true})", "--http-headers", R"({"X-Proxy-Token":"ollama"})" };
    hermit::Config show_cfg;
    EXPECT_EQ(hermit::command_line::Parse(show_args.argc(), show_args.argv(), show_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(show_cfg.command_mode, hermit::CommandMode::kShowModel);
    EXPECT_EQ(show_cfg.backend_connection.port, "11434");
    EXPECT_EQ(show_cfg.ollama.model_info_target, "/proxy/ollama/show");
    EXPECT_EQ(show_cfg.ollama.model_info_options, R"({"verbose":true,"all_manifests":true})");
    EXPECT_EQ(show_cfg.http_headers, R"({"X-Proxy-Token":"ollama"})");

    CommandLineArgs running_args{ "Hermit.exe", "models", "running", "--backend", "ollama", "--http-headers",
        R"({"X-Proxy-Token":"ollama"})" };
    hermit::Config running_cfg;
    EXPECT_EQ(hermit::command_line::Parse(running_args.argc(), running_args.argv(), running_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(running_cfg.command_mode, hermit::CommandMode::kListRunningModels);
    EXPECT_EQ(running_cfg.ollama.running_models_target, "/api/ps");
    EXPECT_EQ(running_cfg.http_headers, R"({"X-Proxy-Token":"ollama"})");

    CommandLineArgs version_args{ "Hermit.exe", "models", "version", "--backend", "ollama", "--http-headers",
        R"({"X-Proxy-Token":"ollama"})" };
    hermit::Config version_cfg;
    EXPECT_EQ(hermit::command_line::Parse(version_args.argc(), version_args.argv(), version_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(version_cfg.command_mode, hermit::CommandMode::kGetOllamaVersion);
    EXPECT_EQ(version_cfg.backend_connection.port, "11434");
    EXPECT_EQ(version_cfg.http_headers, R"({"X-Proxy-Token":"ollama"})");

    CommandLineArgs recommendations_args{ "Hermit.exe", "models", "recommendations", "--backend", "ollama", "--backend-port", "12345",
        "--http-headers", R"({"X-Proxy-Token":"recommendations"})" };
    hermit::Config recommendations_cfg;
    EXPECT_EQ(hermit::command_line::Parse(recommendations_args.argc(), recommendations_args.argv(), recommendations_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(recommendations_cfg.command_mode, hermit::CommandMode::kListOllamaModelRecommendations);
    EXPECT_EQ(recommendations_cfg.backend_connection.port, "12345");
    EXPECT_EQ(recommendations_cfg.http_headers, R"({"X-Proxy-Token":"recommendations"})");
}

TEST(ParseCommandLine, configures_ollama_cloud_usage_and_balance)
{
    CommandLineArgs usage_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-usage-range", "24h", "--ollama-usage-scope", "team", "--ollama-usage-group-by", "model",
        "--http-headers", R"({"X-Proxy-Token":"usage"})" };
    hermit::Config usage_cfg;
    EXPECT_EQ(hermit::command_line::Parse(usage_args.argc(), usage_args.argv(), usage_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(usage_cfg.command_mode, hermit::CommandMode::kGetOllamaUsage);
    EXPECT_EQ(usage_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(usage_cfg.backend_connection.host, "https://ollama.com");
    EXPECT_EQ(usage_cfg.backend_connection.port, "443");
    EXPECT_EQ(usage_cfg.ollama.usage_range, "24h");
    EXPECT_EQ(usage_cfg.ollama.usage_scope, "team");
    EXPECT_EQ(usage_cfg.ollama.usage_group_by, "model");
    EXPECT_EQ(usage_cfg.http_headers, R"({"X-Proxy-Token":"usage"})");

    CommandLineArgs balance_args{ "Hermit.exe", "balance", "show", "--backend", "ollama", "--api-key", "test-key",
        "--http-headers", R"({"X-Proxy-Token":"balance"})" };
    hermit::Config balance_cfg;
    EXPECT_EQ(hermit::command_line::Parse(balance_args.argc(), balance_args.argv(), balance_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(balance_cfg.command_mode, hermit::CommandMode::kGetOllamaBalance);
    EXPECT_EQ(balance_cfg.backend_connection.host, "https://ollama.com");
    EXPECT_EQ(balance_cfg.backend_connection.port, "443");
    EXPECT_EQ(balance_cfg.http_headers, R"({"X-Proxy-Token":"balance"})");
}

TEST(ParseCommandLine, configures_textgen_billing_usage)
{
    CommandLineArgs args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui", "--backend-port", "5100",
        "--text-generation-webui-usage-start-date", "2026-11-01", "--text-generation-webui-usage-end-date", "2026-11-28" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetTgBillingUsage);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5100");
    EXPECT_EQ(cfg.tg.billing_start_date, "2026-11-01");
    EXPECT_EQ(cfg.tg.billing_end_date, "2026-11-28");

    CommandLineArgs default_args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui" };
    hermit::Config default_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(default_cfg.backend_connection.port, "5000");

    for (const std::string invalid_date : { "2026-2-01", "2026/02/01", "2026-02-30", "0000-01-01" })
    {
        CommandLineArgs invalid_start_args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui",
            "--text-generation-webui-usage-start-date", invalid_date };
        hermit::Config invalid_start_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_start_args.argc(), invalid_start_args.argv(), invalid_start_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << invalid_date;

        CommandLineArgs invalid_end_args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui",
            "--text-generation-webui-usage-end-date", invalid_date };
        hermit::Config invalid_end_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_end_args.argc(), invalid_end_args.argv(), invalid_end_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << invalid_date;
    }

    CommandLineArgs invalid_args{ "Hermit.exe", "usage", "show", "--backend", "text-generation-webui", "--ollama-usage-range", "30d" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_backend_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--api-key", "test-key",
        "--text-generation-webui-usage-start-date", "2026-11-01" };
    hermit::Config invalid_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_backend_args.argc(), invalid_backend_args.argv(), invalid_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_local_cloud_status)
{
    CommandLineArgs args{ "Hermit.exe", "cloud", "status", "--backend", "ollama", "--http-headers",
        R"({"X-Proxy-Token":"cloud-status"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetOllamaCloudStatus);
    EXPECT_EQ(cfg.llm.backend_name, "ollama");
    EXPECT_EQ(cfg.backend_connection.port, "11434");
    EXPECT_TRUE(cfg.backend_connection.api_key.empty());
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"cloud-status"})");
}

TEST(ParseCommandLine, configures_ollama_account_operations)
{
    CommandLineArgs show_args{ "Hermit.exe", "account", "show", "--backend", "ollama" };
    hermit::Config show_cfg;
    EXPECT_EQ(hermit::command_line::Parse(show_args.argc(), show_args.argv(), show_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(show_cfg.command_mode, hermit::CommandMode::kGetOllamaAccount);
    EXPECT_EQ(show_cfg.backend_connection.port, "11434");

    CommandLineArgs signout_args{ "Hermit.exe", "account", "signout", "--backend", "ollama" };
    hermit::Config signout_cfg;
    EXPECT_EQ(hermit::command_line::Parse(signout_args.argc(), signout_args.argv(), signout_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(signout_cfg.command_mode, hermit::CommandMode::kSignoutOllamaAccount);

    CommandLineArgs disconnect_args{ "Hermit.exe", "account", "disconnect", "--backend", "ollama",
        "--ollama-account-encoded-key", "key/with reserved" };
    hermit::Config disconnect_cfg;
    EXPECT_EQ(hermit::command_line::Parse(disconnect_args.argc(), disconnect_args.argv(), disconnect_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(disconnect_cfg.command_mode, hermit::CommandMode::kDisconnectOllamaAccount);
    EXPECT_EQ(disconnect_cfg.ollama.account_encoded_key, "key/with reserved");
    EXPECT_EQ(disconnect_cfg.backend_connection.port, "11434");

    CommandLineArgs missing_key_args{ "Hermit.exe", "account", "disconnect", "--backend", "ollama" };
    hermit::Config missing_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_key_args.argc(), missing_key_args.argv(), missing_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_args{ "Hermit.exe", "account", "show", "--backend", "text-generation-webui" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_blob_operations)
{
    const std::string digest{ "sha256:" + std::string(64, 'a') };
    CommandLineArgs exists_args{ "Hermit.exe", "blobs", "exists", "--backend", "ollama", "--ollama-blob-digest", digest };
    hermit::Config exists_cfg;
    EXPECT_EQ(hermit::command_line::Parse(exists_args.argc(), exists_args.argv(), exists_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(exists_cfg.command_mode, hermit::CommandMode::kCheckOllamaBlob);
    EXPECT_EQ(exists_cfg.backend_connection.port, "11434");

    CommandLineArgs create_args{ "Hermit.exe", "blobs", "create", "--backend", "ollama", "--ollama-blob-digest", digest,
        "--request-body-file", "weights.bin" };
    hermit::Config create_cfg;
    EXPECT_EQ(hermit::command_line::Parse(create_args.argc(), create_args.argv(), create_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(create_cfg.command_mode, hermit::CommandMode::kCreateOllamaBlob);
    EXPECT_EQ(create_cfg.llm.api_body_file, "weights.bin");

    CommandLineArgs invalid_digest_args{ "Hermit.exe", "blobs", "exists", "--backend", "ollama", "--ollama-blob-digest", "sha256:../escape" };
    hermit::Config invalid_digest_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_digest_args.argc(), invalid_digest_args.argv(), invalid_digest_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    const std::string upper_digest{ "sha256:" + std::string(64, 'A') };
    CommandLineArgs upper_digest_args{ "Hermit.exe", "blobs", "exists", "--backend", "ollama", "--ollama-blob-digest", upper_digest };
    hermit::Config upper_digest_cfg;
    EXPECT_EQ(hermit::command_line::Parse(upper_digest_args.argc(), upper_digest_args.argv(), upper_digest_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_body_args{ "Hermit.exe", "blobs", "create", "--backend", "ollama", "--ollama-blob-digest", digest };
    hermit::Config missing_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_body_args.argc(), missing_body_args.argv(), missing_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body_on_exists_args{ "Hermit.exe", "blobs", "exists", "--backend", "ollama", "--ollama-blob-digest", digest,
        "--request-body-file", "weights.bin" };
    hermit::Config body_on_exists_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body_on_exists_args.argc(), body_on_exists_args.argv(), body_on_exists_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body_on_models_list_args{ "Hermit.exe", "models", "list", "--backend", "ollama", "--request-body-file", "weights.bin" };
    hermit::Config body_on_models_list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body_on_models_list_args.argc(), body_on_models_list_args.argv(), body_on_models_list_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_hosted_web_search_and_fetch)
{
    CommandLineArgs search_args{ "Hermit.exe", "web", "search", "--backend", "ollama", "--api-key", "test-key",
        "--query", "latest Ollama release", "--ollama-web-max-results", "8", "--http-headers", R"({"X-Proxy":"web"})" };
    hermit::Config search_cfg;
    EXPECT_EQ(hermit::command_line::Parse(search_args.argc(), search_args.argv(), search_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(search_cfg.command_mode, hermit::CommandMode::kSearchOllamaWeb);
    EXPECT_EQ(search_cfg.llm.web_query, "latest Ollama release");
    EXPECT_EQ(search_cfg.ollama.web_max_results, 8);
    EXPECT_EQ(search_cfg.http_headers, R"({"X-Proxy":"web"})");
    EXPECT_EQ(search_cfg.backend_connection.host, "https://ollama.com");

    CommandLineArgs fetch_args{ "Hermit.exe", "web", "fetch", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-web-url", "https://ollama.com" };
    hermit::Config fetch_cfg;
    EXPECT_EQ(hermit::command_line::Parse(fetch_args.argc(), fetch_args.argv(), fetch_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(fetch_cfg.command_mode, hermit::CommandMode::kFetchOllamaWeb);
    EXPECT_EQ(fetch_cfg.ollama.web_url, "https://ollama.com");

    for (const std::string& url : { "not-a-url", "ftp://example.com", "https:///missing-host", "//example.com" })
    {
        CommandLineArgs invalid_fetch_args{ "Hermit.exe", "web", "fetch", "--backend", "ollama", "--api-key", "test-key",
            "--ollama-web-url", url };
        hermit::Config invalid_fetch_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_fetch_args.argc(), invalid_fetch_args.argv(), invalid_fetch_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << url;
    }

    CommandLineArgs local_search_args{ "Hermit.exe", "web", "search", "--backend", "ollama", "--ollama-web-target", "local",
        "--query", "latest Ollama release" };
    hermit::Config local_search_cfg;
    EXPECT_EQ(hermit::command_line::Parse(local_search_args.argc(), local_search_args.argv(), local_search_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(local_search_cfg.backend_connection.host, "http://localhost");
    EXPECT_EQ(local_search_cfg.backend_connection.port, "11434");

    CommandLineArgs local_fetch_args{ "Hermit.exe", "web", "fetch", "--backend", "ollama", "--ollama-web-target", "local",
        "--ollama-web-url", "https://ollama.com" };
    hermit::Config local_fetch_cfg;
    EXPECT_EQ(hermit::command_line::Parse(local_fetch_args.argc(), local_fetch_args.argv(), local_fetch_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(local_fetch_cfg.backend_connection.host, "http://localhost");
    EXPECT_EQ(local_fetch_cfg.backend_connection.port, "11434");

    CommandLineArgs hosted_search_without_key{ "Hermit.exe", "web", "search", "--backend", "ollama",
        "--query", "latest Ollama release" };
    hermit::Config hosted_search_without_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(hosted_search_without_key.argc(), hosted_search_without_key.argv(),
        hosted_search_without_key_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs hosted_search_insecure_host{ "Hermit.exe", "web", "search", "--backend", "ollama",
        "--api-key", "test-key", "--backend-host", "http://ollama.com", "--query", "latest Ollama release" };
    hermit::Config hosted_search_insecure_host_cfg;
    EXPECT_EQ(hermit::command_line::Parse(hosted_search_insecure_host.argc(), hosted_search_insecure_host.argv(),
        hosted_search_insecure_host_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs local_search_with_key{ "Hermit.exe", "web", "search", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-web-target", "local", "--query", "latest Ollama release" };
    hermit::Config local_search_with_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(local_search_with_key.argc(), local_search_with_key.argv(),
        local_search_with_key_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_search_target{ "Hermit.exe", "web", "search", "--backend", "ollama", "--api-key", "test-key",
        "--ollama-web-target", "remote", "--query", "latest Ollama release" };
    hermit::Config invalid_search_target_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_search_target.argc(), invalid_search_target.argv(),
        invalid_search_target_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_model_lifecycle_commands)
{
    for (const std::string& action : std::vector<std::string>{ "create", "copy", "delete", "pull", "push" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "ollama", "--model-action-json", "{}",
            "--http-headers", R"({"X-Proxy-Token":"ollama"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageOllamaModel) << action;
        EXPECT_EQ(cfg.llm.model_action, action) << action;
        EXPECT_EQ(cfg.backend_connection.port, "11434") << action;
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"ollama"})") << action;
    }

    for (const std::string& action : std::vector<std::string>{ "create", "copy", "delete" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "ollama", "--model-action-json", "{}",
            "--ollama-model-action-target", "/custom" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << action;
    }
    for (const std::string& action : std::vector<std::string>{ "pull", "push" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "ollama", "--model-action-json", "{}",
            "--ollama-model-action-target", "/custom" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.ollama.model_action_target, "/custom") << action;
    }
}

TEST(ParseCommandLine, configures_lmstudio_model_management_commands)
{
    for (const std::string& action : std::vector<std::string>{ "load", "unload", "download", "download-status" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "lm-studio", "--model-action-json", "{}",
            "--http-headers", R"({"X-Proxy-Token":"lm-studio"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageLmStudioModel) << action;
        EXPECT_EQ(cfg.llm.model_action, action) << action;
        EXPECT_EQ(cfg.backend_connection.port, "1234") << action;
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"lm-studio"})") << action;
    }
    CommandLineArgs override_args{ "Hermit.exe", "models", "load", "--backend", "lm-studio", "--backend-port", "4321",
        "--model-action-json", R"({"model":"catalog/model"})" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.backend_connection.port, "4321");
}

TEST(ParseCommandLine, configures_llama_cpp_router_model_management)
{
    for (const std::string& action : std::vector<std::string>{ "load", "unload" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "llama-cpp", "--model", "catalog/model",
            "--http-headers", R"({"X-Proxy-Token":"llama"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageLlamaCppModel);
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.backend_connection.port, "9931");
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"llama"})");
    }
}

TEST(ParseCommandLine, configures_llama_cpp_router_model_download_and_delete)
{
    CommandLineArgs download_args{ "Hermit.exe", "models", "download", "--backend", "llama-cpp",
        "--model-action-json", R"({"model":"ggml-org/model:Q4_K_M","sidecars":["mmproj"]})",
        "--http-headers", R"({"X-Proxy-Token":"llama"})" };
    hermit::Config download_cfg;
    EXPECT_EQ(hermit::command_line::Parse(download_args.argc(), download_args.argv(), download_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(download_cfg.command_mode, hermit::CommandMode::kDownloadLlamaCppModel);
    EXPECT_EQ(download_cfg.backend_connection.port, "9931");
    EXPECT_EQ(download_cfg.http_headers, R"({"X-Proxy-Token":"llama"})");

    CommandLineArgs delete_args{ "Hermit.exe", "models", "delete", "--backend", "llama-cpp", "--model", "catalog/model",
        "--model-action-json", R"({"sidecar":"mmproj"})", "--http-headers", R"({"X-Proxy-Token":"llama"})" };
    hermit::Config delete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(delete_args.argc(), delete_args.argv(), delete_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(delete_cfg.command_mode, hermit::CommandMode::kDeleteLlamaCppModel);
    EXPECT_EQ(delete_cfg.llm.model_action_options, R"({"sidecar":"mmproj"})");
    EXPECT_EQ(delete_cfg.http_headers, R"({"X-Proxy-Token":"llama"})");

    CommandLineArgs unsupported_args{ "Hermit.exe", "models", "load", "--backend", "llama-cpp", "--model", "catalog/model",
        "--model-action-json", R"({"sidecar":"mmproj"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_slot_status)
{
    CommandLineArgs args{ "Hermit.exe", "server", "slots", "--backend", "llama-cpp", "--http-headers", R"({"X-Proxy":"llama"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetLlamaCppSlots);
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"llama"})");

    CommandLineArgs strict_args{ "Hermit.exe", "server", "slots", "--backend", "llama-cpp", "--llama-cpp-fail-on-no-slot" };
    hermit::Config strict_cfg;
    EXPECT_EQ(hermit::command_line::Parse(strict_args.argc(), strict_args.argv(), strict_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(strict_cfg.llama_cpp.fail_on_no_slot);

    CommandLineArgs unrelated_args{ "Hermit.exe", "models", "list", "--backend", "llama-cpp", "--llama-cpp-fail-on-no-slot" };
    hermit::Config unrelated_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unrelated_args.argc(), unrelated_args.argv(), unrelated_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_slot_cache_actions)
{
    for (const std::string& action : { "save", "restore", "erase" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "slot-cache", action, "--backend", "llama-cpp", "--llama-cpp-slot-id", "3",
            "--http-headers", R"({"X-Proxy":"llama"})" };
        if (action != "erase") arguments.insert(arguments.end(), { "--llama-cpp-slot-cache-file", "prompt-cache.bin" });
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageLlamaCppSlot);
        EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.llama_cpp.slot_id, 3);
        EXPECT_EQ(cfg.backend_connection.port, "9931");
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"llama"})");
    }

    CommandLineArgs missing_id{ "Hermit.exe", "slot-cache", "erase", "--backend", "llama-cpp" };
    hermit::Config missing_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_id.argc(), missing_id.argv(), missing_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_file{ "Hermit.exe", "slot-cache", "save", "--backend", "llama-cpp", "--llama-cpp-slot-id", "0" };
    hermit::Config missing_file_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_file.argc(), missing_file.argv(), missing_file_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "slot-cache", "erase", "--backend", "ollama", "--llama-cpp-slot-id", "0" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_metrics)
{
    CommandLineArgs args{ "Hermit.exe", "server", "metrics", "--backend", "llama-cpp", "--model", "catalog/model",
        "--http-headers", R"({"X-Proxy":"llama"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetLlamaCppMetrics);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.model, "catalog/model");
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"llama"})");

    CommandLineArgs unsupported{ "Hermit.exe", "server", "metrics", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_properties)
{
    CommandLineArgs args{ "Hermit.exe", "server", "properties", "--backend", "llama-cpp", "--model", "catalog/model",
        "--http-headers", R"({"X-Proxy":"llama"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetLlamaCppProperties);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.model, "catalog/model");
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"llama"})");

    CommandLineArgs unsupported_args{ "Hermit.exe", "server", "properties", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_server_properties)
{
    CommandLineArgs args{ "Hermit.exe", "server", "properties", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Proxy-Token":"properties-token"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetKcProperties);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"properties-token"})");

    CommandLineArgs api_key_args{ "Hermit.exe", "server", "properties", "--backend", "koboldcpp", "--api-key", "secret" };
    hermit::Config api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(api_key_args.argc(), api_key_args.argv(), api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body_args{ "Hermit.exe", "server", "properties", "--backend", "koboldcpp", "--request-json", "{}" };
    hermit::Config body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body_args.argc(), body_args.argv(), body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_apply_template)
{
    CommandLineArgs args{ "Hermit.exe", "apply-template", "create", "--backend", "llama-cpp",
        "--request-json", R"({"messages":[{"role":"user","content":"hello"}]})", "--http-headers", R"({"X-Proxy":"llama"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppApplyTemplate);
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"llama"})");
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.backend_connection.port, "9931");

    CommandLineArgs missing_options{ "Hermit.exe", "apply-template", "create", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "apply-template", "create", "--backend", "ollama", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_responses_create)
{
    CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", "lm-studio",
        "--request-json", R"({"model":"test-model","input":"hello"})",
        "--http-headers", R"({"X-Proxy-Token":"responses"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateOpenAiResponse);
    EXPECT_EQ(cfg.llm.backend_name, "lm-studio");
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.llm.api_options, R"({"model":"test-model","input":"hello"})");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"responses"})");

    CommandLineArgs ollama_args{ "Hermit.exe", "responses", "create", "--backend", "ollama",
        "--request-json", R"({"model":"qwen3","input":"hello","tools":[{"type":"function","name":"f"}]})" };
    hermit::Config ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_cfg.command_mode, hermit::CommandMode::kCreateOllamaResponse);
    EXPECT_EQ(ollama_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_cfg.backend_connection.port, "11434");

    CommandLineArgs ollama_compact_args{ "Hermit.exe", "responses", "compact", "--backend", "ollama",
        "--request-json", R"({"model":"qwen3","input":[{"type":"message","role":"user","content":"hello"}]})",
        "--http-headers", R"({"X-Proxy-Token":"compact"})" };
    hermit::Config ollama_compact_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_compact_args.argc(), ollama_compact_args.argv(), ollama_compact_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_compact_cfg.command_mode, hermit::CommandMode::kCompactOllamaResponse);
    EXPECT_EQ(ollama_compact_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_compact_cfg.backend_connection.port, "11434");
    EXPECT_EQ(ollama_compact_cfg.http_headers, R"({"X-Proxy-Token":"compact"})");

    CommandLineArgs ollama_compact_alias_args{ "Hermit.exe", "responses", "compact", "--backend", "ollama",
        "--http-path", "/v1/responses/compact", "--request-json", R"({"model":"qwen3","input":"hello"})" };
    hermit::Config ollama_compact_alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_compact_alias_args.argc(), ollama_compact_alias_args.argv(), ollama_compact_alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_compact_alias_cfg.command_mode, hermit::CommandMode::kCompactOllamaResponse);

    CommandLineArgs unsupported_compact_args{ "Hermit.exe", "responses", "compact", "--backend", "lm-studio",
        "--request-json", R"({"model":"test-model","input":"hello"})" };
    hermit::Config unsupported_compact_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_compact_args.argc(), unsupported_compact_args.argv(), unsupported_compact_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs llama_cpp_args{ "Hermit.exe", "responses", "create", "--backend", "llama-cpp",
        "--request-json", R"({"model":"local-model","input":"hello","extra_params":{"min_p":0.05}})" };
    hermit::Config llama_cpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_cpp_args.argc(), llama_cpp_args.argv(), llama_cpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cpp_cfg.command_mode, hermit::CommandMode::kCreateOpenAiResponse);
    EXPECT_EQ(llama_cpp_cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(llama_cpp_cfg.backend_connection.port, "9931");

    CommandLineArgs llama_alias_args{ "Hermit.exe", "responses", "create", "--backend", "llama-cpp",
        "--http-path", "/responses", "--request-json", R"({"model":"local-model","input":"hello"})" };
    hermit::Config llama_alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_alias_args.argc(), llama_alias_args.argv(), llama_alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_alias_cfg.llm.api_path, "/responses");

    CommandLineArgs missing_options{ "Hermit.exe", "responses", "create", "--backend", "lm-studio" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs wrong_backend{ "Hermit.exe", "responses", "create", "--backend", "vllm", "--request-json", "{}" };
    hermit::Config wrong_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend.argc(), wrong_backend.argv(), wrong_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_kc_responses_create_and_alias)
{
    CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", "koboldcpp",
        "--request-json", R"({"model":"koboldcpp/model","input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateOpenAiResponse);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_path, "/");

    CommandLineArgs alias_args{ "Hermit.exe", "responses", "create", "--backend", "koboldcpp",
        "--http-path", "/responses", "--request-json",
        R"({"model":"koboldcpp/model","input":"hello"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_args.argc(), alias_args.argv(), alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.command_mode, hermit::CommandMode::kCreateOpenAiResponse);
    EXPECT_EQ(alias_cfg.llm.api_path, "/responses");

    CommandLineArgs unsupported_alias_args{ "Hermit.exe", "responses", "create", "--backend", "koboldcpp",
        "--http-path", "/v1/other", "--request-json",
        R"({"model":"koboldcpp/model","input":"hello"})" };
    hermit::Config unsupported_alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_alias_args.argc(), unsupported_alias_args.argv(),
        unsupported_alias_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_kc_image_samplers)
{
    CommandLineArgs args{ "Hermit.exe", "images", "samplers", "--backend", "koboldcpp" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListKcImageSamplers);
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_path, "/");

    CommandLineArgs request_args{ "Hermit.exe", "images", "samplers", "--backend", "koboldcpp", "--request-json", "{}" };
    hermit::Config request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(request_args.argc(), request_args.argv(), request_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs headers_args{ "Hermit.exe", "images", "samplers", "--backend", "koboldcpp", "--http-headers", "{}" };
    hermit::Config headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(headers_args.argc(), headers_args.argv(), headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(headers_cfg.http_headers, "{}");

    CommandLineArgs api_key_args{ "Hermit.exe", "images", "samplers", "--backend", "koboldcpp", "--api-key", "password" };
    hermit::Config api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(api_key_args.argc(), api_key_args.argv(), api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

}

TEST(ParseCommandLine, configures_kc_image_models)
{
    CommandLineArgs args{ "Hermit.exe", "images", "models", "--backend", "koboldcpp" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListKcImageModels);
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_path, "/");

    CommandLineArgs headers_args{ "Hermit.exe", "images", "models", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Proxy-Token":"secret"})" };
    hermit::Config headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(headers_args.argc(), headers_args.argv(), headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(headers_cfg.http_headers, R"({"X-Proxy-Token":"secret"})");

    for (const std::vector<std::string> invalid_options : {
        std::vector<std::string>{ "--request-json", "{}" }, { "--api-key", "password" } })
    {
        std::vector<std::string> argv{ "Hermit.exe", "images", "models", "--backend", "koboldcpp" };
        argv.insert(argv.end(), invalid_options.begin(), invalid_options.end());
        CommandLineArgs invalid_args{ argv };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, configures_kc_image_options)
{
    CommandLineArgs args{ "Hermit.exe", "images", "options", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Proxy-Token":"secret"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetKcImageOptions);
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"secret"})");

    for (const std::vector<std::string> invalid_options : {
        std::vector<std::string>{ "--http-path", "/sdapi/v1/samplers" },
        { "--request-json", "{}" }, { "--api-key", "password" } })
    {
        std::vector<std::string> argv{ "Hermit.exe", "images", "options", "--backend", "koboldcpp" };
        argv.insert(argv.end(), invalid_options.begin(), invalid_options.end());
        CommandLineArgs invalid_args{ argv };
        hermit::Config invalid_cfg;
        EXPECT_NE(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kSuccess);
    }
}

TEST(ParseCommandLine, configures_kc_image_latent_upscale_modes)
{
    CommandLineArgs args{ "Hermit.exe", "images", "latent-upscale-modes", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Proxy-Token":"secret"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListKcImageLatentUpscaleModes);
    EXPECT_EQ(cfg.backend_connection.port, "5001");

}

TEST(ParseCommandLine, configures_kc_image_schedulers)
{
    CommandLineArgs args{ "Hermit.exe", "images", "schedulers", "--backend", "koboldcpp" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListKcImageSchedulers);
    EXPECT_EQ(cfg.backend_connection.port, "5001");

    CommandLineArgs api_key_args{ "Hermit.exe", "images", "schedulers", "--backend", "koboldcpp", "--api-key", "password" };
    hermit::Config api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(api_key_args.argc(), api_key_args.argv(), api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs headers_args{ "Hermit.exe", "images", "schedulers", "--backend", "koboldcpp",
        "--http-headers", "{}" };
    hermit::Config headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(headers_args.argc(), headers_args.argv(), headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(headers_cfg.http_headers, "{}");
}

TEST(ParseCommandLine, rejects_http_path_for_fixed_koboldcpp_image_endpoints)
{
    for (const auto& [action, path, required_arguments] : std::vector<std::tuple<std::string, std::string,
        std::vector<std::string>>>{
        { "interrogate", "/sdapi/v1/interrogate", { "--input-image", "input.png" } },
        { "progress", "/sdapi/v1/progress", {} },
        { "cached-result", "/sdapi/v1/get_last.json", { "--request-json", R"({"genkey":"cached"})" } },
        { "upscale-batch", "/sdapi/v1/extra-batch-images", { "--input-images", "first.png", "second.png" } },
        { "models", "/sdapi/v1/sd-models", {} }, { "options", "/sdapi/v1/options", {} },
        { "latent-upscale-modes", "/sdapi/v1/latent-upscale-modes", {} }, { "samplers", "/sdapi/v1/samplers", {} },
        { "schedulers", "/sdapi/v1/schedulers", {} }, { "upscalers", "/sdapi/v1/upscalers", {} }
    })
    {
        std::vector<std::string> argv{ "Hermit.exe", "images", action, "--backend", "koboldcpp", "--http-path", path };
        argv.insert(argv.end(), required_arguments.begin(), required_arguments.end());
        CommandLineArgs args{ argv };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << action;
    }
}

TEST(ParseCommandLine, rejects_http_path_for_fixed_text_generation_webui_image_endpoint)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "text-generation-webui", "--request-json",
        R"({"prompt":"a blue square"})", "--http-path", "/custom/images" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_output_file_for_text_generation_webui_image_generation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "text-generation-webui", "--request-json",
        R"({"prompt":"a blue square"})", "--output-file", "image.png" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_unused_model_for_text_generation_webui_image_generation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "text-generation-webui", "--request-json",
        R"({"prompt":"a blue square"})", "--model", "unused-model" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, applies_shared_generation_options_to_responses_requests)
{
    using Json = nlohmann::json;
    for (const std::string backend : { "koboldcpp", "lm-studio", "llama-cpp", "ollama" })
    {
        const std::string max_tokens_field = backend == "koboldcpp" ? "max_tokens" : "max_output_tokens";
        const std::string request = std::string{"{\"model\":\"test-model\",\"input\":\"hello\",\""}
            + max_tokens_field + "\":7,\"temperature\":0.6,\"top_p\":0.4,\"vendor_extension\":true}";
        CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", backend, "--request-json", request,
            "--max-tokens", "91", "--temperature", "0.2", "--top-p", "0.8" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << backend;
        const Json body = Json::parse(cfg.llm.api_options);
        EXPECT_EQ(body.at(max_tokens_field), 91) << backend;
        EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.2) << backend;
        EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.8) << backend;
        EXPECT_TRUE(body.at("vendor_extension").get<bool>()) << backend;
        const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& outgoing)
        {
            EXPECT_EQ(outgoing.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(outgoing.target, "/v1/responses");
            EXPECT_EQ(Json::parse(outgoing.body), body);
            return hermit::public_api::HttpResponseData{ 200,
                R"({"id":"resp-test","object":"response","status":"completed","output":[]})", "application/json" };
        } };
        EXPECT_NE(hermit::llm::CreateOpenAiResponse(cfg, executor).find("resp-test"), std::string::npos) << backend;
    }

    CommandLineArgs compact_args{ "Hermit.exe", "responses", "compact", "--backend", "ollama",
        "--request-json", R"({"model":"test-model","input":"hello"})", "--max-tokens", "91" };
    hermit::Config compact_cfg;
    EXPECT_EQ(hermit::command_line::Parse(compact_args.argc(), compact_args.argv(), compact_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_backend_args{ "Hermit.exe", "responses", "create", "--backend", "vllm",
        "--request-json", R"({"model":"test-model","input":"hello"})", "--max-tokens", "91" };
    hermit::Config unsupported_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_backend_args.argc(), unsupported_backend_args.argv(), unsupported_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_sb_editor_version)
{
    CommandLineArgs args{ "Hermit.exe", "editor", "version", "--backend", "style-bert-vits2" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(cfg.llm.backend_name, "style-bert-vits2");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.api_method, "GET");
    EXPECT_EQ(cfg.llm.api_path, "/api/version");
    EXPECT_TRUE(cfg.llm.api_options.empty());
}

TEST(ParseCommandLine, configures_sb_editor_text_operations)
{
    CommandLineArgs g2p_args{ "Hermit.exe", "editor", "g2p", "--backend", "style-bert-vits2", "--prompt", "hello" };
    hermit::Config g2p_cfg;
    EXPECT_EQ(hermit::command_line::Parse(g2p_args.argc(), g2p_args.argv(), g2p_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(g2p_cfg.llm.api_method, "POST");
    EXPECT_EQ(g2p_cfg.llm.api_path, "/api/g2p");
    EXPECT_EQ(g2p_cfg.llm.api_options, R"({"text":"hello"})");

    CommandLineArgs normalize_args{ "Hermit.exe", "editor", "normalize", "--backend", "style-bert-vits2", "--prompt", "hello" };
    hermit::Config normalize_cfg;
    EXPECT_EQ(hermit::command_line::Parse(normalize_args.argc(), normalize_args.argv(), normalize_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(normalize_cfg.llm.api_method, "POST");
    EXPECT_EQ(normalize_cfg.llm.api_path, "/api/normalize");
    EXPECT_EQ(normalize_cfg.llm.api_options, R"({"text":"hello"})");
}

TEST(ParseCommandLine, configures_sb_editor_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "editor-list", "--backend", "style-bert-vits2" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.api_method, "GET");
    EXPECT_EQ(cfg.llm.api_path, "/api/models_info");
}

TEST(ParseCommandLine, configures_sb_editor_synthesis_operations)
{
    const std::string options{ R"({"model":"m","modelFile":"m.safetensors","text":"hello","moraToneList":[]})" };
    CommandLineArgs synthesis_args{ "Hermit.exe", "editor", "synthesis", "--backend", "style-bert-vits2",
        "--request-json", options, "--style-bert-vits2-output-file", "editor/speech.wav" };
    hermit::Config synthesis_cfg;
    EXPECT_EQ(hermit::command_line::Parse(synthesis_args.argc(), synthesis_args.argv(), synthesis_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(synthesis_cfg.command_mode, hermit::CommandMode::kCreateSbEditorSynthesis);
    EXPECT_EQ(synthesis_cfg.backend_connection.port, "8000");
    EXPECT_EQ(synthesis_cfg.llm.api_method, "POST");
    EXPECT_EQ(synthesis_cfg.llm.api_path, "/api/synthesis");
    EXPECT_EQ(synthesis_cfg.llm.api_options, options);
    EXPECT_EQ(synthesis_cfg.sb.output_file, "editor/speech.wav");

    const std::string multi_options{ R"({"lines":[]})" };
    CommandLineArgs multi_args{ "Hermit.exe", "editor", "multi-synthesis", "--backend", "style-bert-vits2",
        "--request-json", multi_options, "--style-bert-vits2-output-file", "editor/multi-speech.wav" };
    hermit::Config multi_cfg;
    EXPECT_EQ(hermit::command_line::Parse(multi_args.argc(), multi_args.argv(), multi_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(multi_cfg.command_mode, hermit::CommandMode::kCreateSbEditorSynthesis);
    EXPECT_EQ(multi_cfg.llm.api_method, "POST");
    EXPECT_EQ(multi_cfg.llm.api_path, "/api/multi_synthesis");
    EXPECT_EQ(multi_cfg.sb.output_file, "editor/multi-speech.wav");
}

TEST(ParseCommandLine, configures_sb_editor_dictionary_operations)
{
    CommandLineArgs list_args{ "Hermit.exe", "editor", "dictionary-list", "--backend", "style-bert-vits2" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.llm.api_method, "GET");
    EXPECT_EQ(list_cfg.llm.api_path, "/api/user_dict");

    const std::string word{ R"({"surface":"猫","pronunciation":"ねこ","accent_type":0})" };
    CommandLineArgs add_args{ "Hermit.exe", "editor", "dictionary-add", "--backend", "style-bert-vits2",
        "--request-json", word };
    hermit::Config add_cfg;
    EXPECT_EQ(hermit::command_line::Parse(add_args.argc(), add_args.argv(), add_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(add_cfg.llm.api_method, "POST");
    EXPECT_EQ(add_cfg.llm.api_path, "/api/user_dict_word");

    constexpr const char* word_id{ "123e4567-e89b-12d3-a456-426614174000" };
    CommandLineArgs update_args{ "Hermit.exe", "editor", "dictionary-update", "--backend", "style-bert-vits2",
        "--style-bert-vits2-editor-word-id", word_id, "--request-json", word };
    hermit::Config update_cfg;
    EXPECT_EQ(hermit::command_line::Parse(update_args.argc(), update_args.argv(), update_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(update_cfg.llm.api_method, "PUT");
    EXPECT_EQ(update_cfg.llm.api_path, "/api/user_dict_word/" + std::string{ word_id });

    CommandLineArgs delete_args{ "Hermit.exe", "editor", "dictionary-delete", "--backend", "style-bert-vits2",
        "--style-bert-vits2-editor-word-id", word_id };
    hermit::Config delete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(delete_args.argc(), delete_args.argv(), delete_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(delete_cfg.llm.api_method, "DELETE");
    EXPECT_EQ(delete_cfg.llm.api_path, "/api/user_dict_word/" + std::string{ word_id });
}

TEST(ParseCommandLine, configures_llama_cpp_responses_count_tokens)
{
    CommandLineArgs args{ "Hermit.exe", "responses", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"local-model","input":"hello"})",
        "--http-headers", R"({"X-Proxy-Token":"response-count"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCountOpenAiResponseInputTokens);
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"response-count"})");

    CommandLineArgs alias_args{ "Hermit.exe", "responses", "count-tokens", "--backend", "llama-cpp",
        "--http-path", "/responses/input_tokens", "--request-json", R"({"model":"local-model","input":"hello"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_args.argc(), alias_args.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/responses/input_tokens");

    CommandLineArgs unsupported_args{ "Hermit.exe", "responses", "count-tokens", "--backend", "ollama",
        "--request-json", R"({"model":"qwen3","input":"hello"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_chat_completions_count_tokens)
{
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})",
        "--http-headers", R"({"X-Proxy-Token":"chat-count"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCountOpenAiChatCompletionInputTokens);
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"chat-count"})");

    CommandLineArgs alias_args{ "Hermit.exe", "chat-completions", "count-tokens", "--backend", "llama-cpp",
        "--http-path", "/chat/completions/input_tokens", "--request-json",
        R"({"model":"local-model","messages":[]})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_args.argc(), alias_args.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/chat/completions/input_tokens");

    CommandLineArgs unsupported_args{ "Hermit.exe", "chat-completions", "count-tokens", "--backend", "ollama",
        "--request-json", R"({"model":"qwen3","messages":[]})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_completions_create_for_openai_compatible_backends)
{
    const std::vector<std::pair<std::string, std::string>> backend_ports{
        { "text-generation-webui", "5000" }, { "koboldcpp", "5001" }, { "lm-studio", "1234" },
        { "llama-cpp", "9931" }, { "vllm", "8000" }, { "ollama", "11434" } };
    for (const auto& [backend, port] : backend_ports)
    {
        CommandLineArgs args{ "Hermit.exe", "completions", "create", "--backend", backend,
            "--request-json", R"({"prompt":"hello"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestLlmApi) << backend;
        EXPECT_EQ(cfg.backend_connection.port, port) << backend;
        EXPECT_EQ(cfg.llm.api_method, "POST") << backend;
        EXPECT_EQ(cfg.llm.api_path, "/v1/completions") << backend;
        EXPECT_EQ(cfg.llm.api_content_type, "application/json") << backend;
    }

    CommandLineArgs streaming_args{ "Hermit.exe", "completions", "create", "--backend", "llama-cpp",
        "--http-path", "/completions", "--request-json", R"({"prompt":"hello","stream":true})" };
    hermit::Config streaming_cfg;
    EXPECT_EQ(hermit::command_line::Parse(streaming_args.argc(), streaming_args.argv(), streaming_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(streaming_cfg.command_mode, hermit::CommandMode::kStreamLlmApi);
    EXPECT_EQ(streaming_cfg.llm.api_path, "/completions");

    CommandLineArgs lm_studio_v0_args{ "Hermit.exe", "completions", "create", "--backend", "lm-studio",
        "--http-path", "/api/v0/completions", "--request-json", R"({"prompt":[1,2,3]})" };
    hermit::Config lm_studio_v0_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lm_studio_v0_args.argc(), lm_studio_v0_args.argv(), lm_studio_v0_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lm_studio_v0_cfg.llm.api_path, "/api/v0/completions");

    CommandLineArgs missing_prompt{ "Hermit.exe", "completions", "create", "--backend", "vllm", "--request-json", R"({})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_prompt.argc(), missing_prompt.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_chat_completions_create_for_openai_compatible_backends)
{
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "create", "--backend", "text-generation-webui",
        "--request-json", R"({"model":"ignored","messages":[{"role":"user","content":"hello"}],"tools":[{"type":"function","function":{"name":"lookup","parameters":{"type":"object"}}}],"tool_choice":"auto"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    EXPECT_EQ(cfg.llm.api_method, "POST");
    EXPECT_EQ(cfg.llm.api_path, "/v1/chat/completions");
    EXPECT_EQ(cfg.llm.api_content_type, "application/json");

    const std::vector<std::pair<std::string, std::string>> backend_ports{
        { "text-generation-webui", "5000" }, { "koboldcpp", "5001" }, { "lm-studio", "1234" },
        { "llama-cpp", "9931" }, { "vllm", "8000" }, { "ollama", "11434" } };
    for (const auto& [backend, port] : backend_ports)
    {
        CommandLineArgs backend_args{ "Hermit.exe", "chat-completions", "create", "--backend", backend,
            "--request-json", R"({"messages":[{"role":"user","content":"hello"}]})" };
        hermit::Config backend_cfg;
        EXPECT_EQ(hermit::command_line::Parse(backend_args.argc(), backend_args.argv(), backend_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        EXPECT_EQ(backend_cfg.backend_connection.port, port) << backend;
        EXPECT_EQ(backend_cfg.llm.api_path, "/v1/chat/completions") << backend;
    }

    CommandLineArgs streaming_args{ "Hermit.exe", "chat-completions", "create", "--backend", "koboldcpp",
        "--http-path", "/chat/completions", "--api-key", "server-password", "--http-headers", R"({"x-client":"hermit"})",
        "--request-json", R"({"messages":[{"role":"user","content":"hello"}],"stream":true})" };
    hermit::Config streaming_cfg;
    EXPECT_EQ(hermit::command_line::Parse(streaming_args.argc(), streaming_args.argv(), streaming_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(streaming_cfg.command_mode, hermit::CommandMode::kStreamLlmApi);
    EXPECT_EQ(streaming_cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(streaming_cfg.backend_connection.port, "5001");
    EXPECT_EQ(streaming_cfg.llm.api_path, "/chat/completions");

    CommandLineArgs lm_studio_v0_args{ "Hermit.exe", "chat-completions", "create", "--backend", "lm-studio",
        "--http-path", "/api/v0/chat/completions", "--request-json",
        R"({"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config lm_studio_v0_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lm_studio_v0_args.argc(), lm_studio_v0_args.argv(), lm_studio_v0_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lm_studio_v0_cfg.backend_connection.port, "1234");
    EXPECT_EQ(lm_studio_v0_cfg.llm.api_path, "/api/v0/chat/completions");

    CommandLineArgs missing_messages{ "Hermit.exe", "chat-completions", "create", "--backend", "vllm", "--request-json", R"({})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_messages.argc(), missing_messages.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_stream_type{ "Hermit.exe", "chat-completions", "create", "--backend", "ollama",
        "--request-json", R"({"messages":[{"role":"user","content":"hello"}],"stream":"true"})" };
    hermit::Config invalid_stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_stream_type.argc(), invalid_stream_type.argv(), invalid_stream_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_native_chat_create)
{
    CommandLineArgs args{ "Hermit.exe", "native-chat", "create", "--backend", "lm-studio",
        "--request-json", R"({"model":"test-model","input":"hello","previous_response_id":"resp-old","vendor_extension":true})",
        "--model", "selected-model", "--max-tokens", "96", "--temperature", "0.2", "--top-p", "0.8",
        "--http-headers", R"({"X-Proxy-Token":"native-chat"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioChat);
    EXPECT_EQ(cfg.llm.backend_name, "lm-studio");
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"native-chat"})");
    const nlohmann::json lmstudio_body = nlohmann::json::parse(cfg.llm.api_options);
    EXPECT_EQ(lmstudio_body.at("model"), "selected-model");
    EXPECT_EQ(lmstudio_body.at("max_output_tokens"), 96);
    EXPECT_DOUBLE_EQ(lmstudio_body.at("temperature").get<double>(), 0.2);
    EXPECT_DOUBLE_EQ(lmstudio_body.at("top_p").get<double>(), 0.8);
    EXPECT_TRUE(lmstudio_body.at("vendor_extension").get<bool>());
    CommandLineArgs wrong_backend{ "Hermit.exe", "native-chat", "create", "--backend", "vllm", "--request-json", "{}" };
    hermit::Config wrong_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend.argc(), wrong_backend.argv(), wrong_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_native_chat_create)
{
    CommandLineArgs args{ "Hermit.exe", "native-chat", "create", "--backend", "ollama",
        "--request-json", R"({"model":"qwen3","messages":[{"role":"user","content":"hello"}],"tools":[],"options":{"num_predict":7,"temperature":0.9,"num_ctx":4096},"keep_alive":"5m"})",
        "--model", "selected-model", "--max-tokens", "96", "--temperature", "0.2", "--top-p", "0.8",
        "--stop-sequence", "END", "<DONE>", "--http-headers", R"({"X-Proxy-Token":"native-chat"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateOllamaChat);
    EXPECT_EQ(cfg.llm.backend_name, "ollama");
    EXPECT_EQ(cfg.backend_connection.port, "11434");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"native-chat"})");
    const nlohmann::json ollama_body = nlohmann::json::parse(cfg.llm.api_options);
    EXPECT_EQ(ollama_body.at("model"), "selected-model");
    EXPECT_EQ(ollama_body.at("options").at("num_predict"), 96);
    EXPECT_DOUBLE_EQ(ollama_body.at("options").at("temperature").get<double>(), 0.2);
    EXPECT_DOUBLE_EQ(ollama_body.at("options").at("top_p").get<double>(), 0.8);
    EXPECT_EQ(ollama_body.at("options").at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
    EXPECT_EQ(ollama_body.at("options").at("num_ctx"), 4096);
    EXPECT_EQ(ollama_body.at("keep_alive"), "5m");
}

TEST(ParseCommandLine, configures_ollama_native_generate_create)
{
    CommandLineArgs args{ "Hermit.exe", "native-generate", "create", "--backend", "ollama",
        "--request-json", R"({"model":"qwen3","prompt":"hello","options":{"num_predict":7,"temperature":0.9,"num_ctx":4096},"keep_alive":"5m"})",
        "--model", "selected-model", "--max-tokens", "96", "--temperature", "0.2", "--top-p", "0.8",
        "--stop-sequence", "END", "<DONE>", "--http-headers", R"({"X-Proxy-Token":"native-generate"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateOllamaGenerate);
    EXPECT_EQ(cfg.llm.backend_name, "ollama");
    EXPECT_EQ(cfg.backend_connection.port, "11434");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"native-generate"})");
    const nlohmann::json ollama_body = nlohmann::json::parse(cfg.llm.api_options);
    EXPECT_EQ(ollama_body.at("model"), "selected-model");
    EXPECT_EQ(ollama_body.at("options").at("num_predict"), 96);
    EXPECT_DOUBLE_EQ(ollama_body.at("options").at("temperature").get<double>(), 0.2);
    EXPECT_DOUBLE_EQ(ollama_body.at("options").at("top_p").get<double>(), 0.8);
    EXPECT_EQ(ollama_body.at("options").at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
    EXPECT_EQ(ollama_body.at("options").at("num_ctx"), 4096);
    EXPECT_EQ(ollama_body.at("keep_alive"), "5m");
}

TEST(ParseCommandLine, rejects_native_ollama_generation_overrides_when_options_are_not_an_object)
{
    CommandLineArgs args{ "Hermit.exe", "native-chat", "create", "--backend", "ollama",
        "--request-json", R"({"model":"qwen3","messages":[{"role":"user","content":"hello"}],"options":[]})",
        "--temperature", "0.2" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, shares_stop_sequences_across_text_generation_backends)
{
    const std::vector<std::string> sequences{ "END\n", "<DONE>" };
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--stop-sequence", "END\n", "<DONE>" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        const auto& actual = backend == "koboldcpp" || backend == "ollama" ? cfg.kc.common.stop_sequence : cfg.tg.common.stop;
        EXPECT_EQ(actual, sequences) << backend;
    }
    CommandLineArgs tg_defaults{ "Hermit.exe", "generate", "--backend", "text-generation-webui" };
    hermit::Config tg_cfg;
    ASSERT_EQ(hermit::command_line::Parse(tg_defaults.argc(), tg_defaults.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_cfg.tg.common.stop, (std::vector<std::string>{ "\n\n", ":", "***" }));
    CommandLineArgs kobold_defaults{ "Hermit.exe", "generate", "--backend", "koboldcpp" };
    hermit::Config kobold_cfg;
    ASSERT_EQ(hermit::command_line::Parse(kobold_defaults.argc(), kobold_defaults.argv(), kobold_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(kobold_cfg.kc.common.stop_sequence.empty());
    for (const std::string obsolete : { "--text-generation-webui-stop", "--koboldcpp-stop-sequence" })
    {
        CommandLineArgs old_option{ "Hermit.exe", "generate", "--backend", "koboldcpp", obsolete, "END" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_option.argc(), old_option.argv(), old_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << obsolete;
    }
}

TEST(ParseCommandLine, rejects_empty_shared_stop_sequences)
{
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "create", "--backend", "ollama",
        "--request-json", R"({"model":"qwen3","messages":[{"role":"user","content":"hello"}]})",
        "--stop-sequence", "" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, limits_openai_compatible_stop_sequences_to_four)
{
    for (const std::string command : { "completions", "chat-completions" })
    {
        const std::string request = command == "completions"
            ? R"({"model":"model-id","prompt":"hello"})"
            : R"({"model":"model-id","messages":[{"role":"user","content":"hello"}]})";
        CommandLineArgs accepted_args{ "Hermit.exe", command, "create", "--backend", "vllm", "--request-json", request,
            "--stop-sequence", "END-1", "END-2", "END-3", "END-4" };
        hermit::Config accepted_cfg;
        ASSERT_EQ(hermit::command_line::Parse(accepted_args.argc(), accepted_args.argv(), accepted_cfg),
            hermit::command_line::ParseResult::kSuccess) << command;
        EXPECT_EQ(nlohmann::json::parse(accepted_cfg.llm.api_options).at("stop"),
            nlohmann::json::array({ "END-1", "END-2", "END-3", "END-4" })) << command;

        CommandLineArgs rejected_args{ "Hermit.exe", command, "create", "--backend", "vllm", "--request-json", request,
            "--stop-sequence", "END-1", "END-2", "END-3", "END-4", "END-5" };
        hermit::Config rejected_cfg;
        EXPECT_EQ(hermit::command_line::Parse(rejected_args.argc(), rejected_args.argv(), rejected_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << command;
    }
}

TEST(ParseCommandLine, enforces_portable_temperature_and_top_p_ranges)
{
    const std::vector<std::pair<std::string, std::string>> invalid_values{
        { "-0.01", "below range" }, { "1.01", "above range" }, { "nan", "non-finite" } };
    for (const auto& option : { "--temperature", "--top-p" })
    {
        for (const auto& [value, reason] : invalid_values)
        {
            const std::vector<std::vector<std::string>> cases{
                { "Hermit.exe", "generate", "--backend", "ollama", option, value },
                { "Hermit.exe", "native-chat", "create", "--backend", "lm-studio", "--request-json",
                    R"({"model":"local-model","input":"hello"})", option, value },
                { "Hermit.exe", "chat-completions", "create", "--backend", "vllm", "--request-json",
                    R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})", option, value }
            };
            for (const auto& arguments : cases)
            {
                CommandLineArgs args{ arguments };
                hermit::Config cfg;
                EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
                    << option << " " << value << " (" << reason << ")";
            }
        }

        for (const auto& value : { "0", "1" })
        {
            CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama", option, value };
            hermit::Config cfg;
            EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << option << " boundary " << value;
        }
    }
}
TEST(ParseCommandLine, enforces_positive_max_tokens_across_text_create_commands)
{
    const std::vector<std::vector<std::string>> operations{
        { "Hermit.exe", "generate", "--backend", "text-generation-webui" },
        { "Hermit.exe", "chat-completions", "create", "--backend", "vllm", "--request-json",
            R"({"model":"model-id","messages":[{"role":"user","content":"hello"}]})" },
        { "Hermit.exe", "responses", "create", "--backend", "ollama", "--request-json",
            R"({"model":"model-id","input":"hello"})" },
        { "Hermit.exe", "native-generate", "create", "--backend", "ollama", "--request-json",
            R"({"model":"model-id","prompt":"hello"})" }
    };

    for (const auto& operation : operations)
    {
        for (const std::string value : { "0", "-1" })
        {
            std::vector<std::string> arguments{ operation };
            arguments.insert(arguments.end(), { "--max-tokens", value });
            CommandLineArgs args{ arguments };
            hermit::Config cfg{};
            EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << value;
        }

        std::vector<std::string> boundary_arguments{ operation };
        boundary_arguments.insert(boundary_arguments.end(), { "--max-tokens", "1" });
        CommandLineArgs boundary_args{ boundary_arguments };
        hermit::Config boundary_cfg{};
        EXPECT_EQ(hermit::command_line::Parse(boundary_args.argc(), boundary_args.argv(), boundary_cfg),
            hermit::command_line::ParseResult::kSuccess);
    }
}
TEST(ParseCommandLine, rejects_generation_options_for_messages_token_counting)
{
    CommandLineArgs args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})",
        "--temperature", "0.2" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}
TEST(ParseCommandLine, rejects_removed_provider_named_native_commands)
{
    const auto expect_removed = [](std::initializer_list<std::string> arguments)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };
        EXPECT_EQ(result, hermit::command_line::ParseResult::kProgramOptionsError);
    };
    expect_removed({ "Hermit.exe", "lm-studio-chat", "create", "--backend", "lm-studio", "--request-json", "{}" });
    expect_removed({ "Hermit.exe", "ollama-chat", "create", "--backend", "ollama", "--request-json", "{}" });
    expect_removed({ "Hermit.exe", "ollama-generate", "create", "--backend", "ollama", "--request-json", "{}" });
}
TEST(ParseCommandLine, configures_lmstudio_decisions_create)
{
    CommandLineArgs args{ "Hermit.exe", "decisions", "create", "--backend", "lm-studio",
        "--http-headers", R"({"X-Proxy-Token":"decision"})",
        "--request-json", R"({"model":"decision-model","input":"hello","questions":[{"type":"predicate","name":"greeting","instructions":"Is this a greeting?"}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioDecision);
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"decision"})");
    CommandLineArgs unsupported{ "Hermit.exe", "decisions", "create", "--backend", "ollama", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs vllm_args{ "Hermit.exe", "decisions", "create", "--backend", "vllm",
        "--http-headers", R"({"X-Proxy-Token":"decision"})",
        "--request-json", R"({"model":"decision-model","input":"hello","questions":[{"type":"predicate","instructions":"is this true?"}]})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateVllmDecision);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.backend_connection.port, "8000");
    EXPECT_EQ(vllm_cfg.http_headers, R"({"X-Proxy-Token":"decision"})");
}

TEST(ParseCommandLine, configures_lmstudio_anthropic_messages_create)
{
    CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", "lm-studio",
        "--request-json", R"({"max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(cfg.llm.backend_name, "lm-studio");
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    CommandLineArgs koboldcpp_args{ "Hermit.exe", "messages", "create", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Client-Name":"Hermit"})",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config koboldcpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_args.argc(), koboldcpp_args.argv(), koboldcpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(koboldcpp_cfg.http_headers, R"({"X-Client-Name":"Hermit"})");
    CommandLineArgs ollama_args{ "Hermit.exe", "messages", "create", "--backend", "ollama",
        "--request-json", R"({"model":"gemma4:31b","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(ollama_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_cfg.backend_connection.port, "11434");
    CommandLineArgs unsupported_count{ "Hermit.exe", "messages", "count-tokens", "--backend", "ollama",
        "--request-json", R"({"model":"gemma4:31b","messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config unsupported_count_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_count.argc(), unsupported_count.argv(), unsupported_count_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs tg_args{ "Hermit.exe", "messages", "create", "--backend", "text-generation-webui", "--api-key", "anthropic-token",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config tg_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_args.argc(), tg_args.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(tg_cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(tg_cfg.backend_connection.port, "5000");

    CommandLineArgs vllm_args{ "Hermit.exe", "messages", "create", "--backend", "vllm", "--api-key", "vllm-token",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.backend_connection.port, "8000");

    CommandLineArgs llama_cpp_args{ "Hermit.exe", "messages", "create", "--backend", "llama-cpp", "--api-key", "llama-token",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config llama_cpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_cpp_args.argc(), llama_cpp_args.argv(), llama_cpp_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cpp_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(llama_cpp_cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(llama_cpp_cfg.backend_connection.port, "9931");
    CommandLineArgs count_tokens_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "vllm",
        "--request-json", R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})",
        "--http-headers", R"({"X-Proxy-Token":"messages-count"})" };
    hermit::Config count_tokens_cfg;
    EXPECT_EQ(hermit::command_line::Parse(count_tokens_args.argc(), count_tokens_args.argv(), count_tokens_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(count_tokens_cfg.command_mode, hermit::CommandMode::kCountAnthropicMessageTokens);
    EXPECT_EQ(count_tokens_cfg.backend_connection.port, "8000");
    EXPECT_EQ(count_tokens_cfg.http_headers, R"({"X-Proxy-Token":"messages-count"})");

    CommandLineArgs llama_count_tokens_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})",
        "--http-headers", R"({"X-Proxy-Token":"messages-count"})" };
    hermit::Config llama_count_tokens_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_count_tokens_args.argc(), llama_count_tokens_args.argv(), llama_count_tokens_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_count_tokens_cfg.command_mode, hermit::CommandMode::kCountAnthropicMessageTokens);
    EXPECT_EQ(llama_count_tokens_cfg.backend_connection.port, "9931");
    EXPECT_EQ(llama_count_tokens_cfg.http_headers, R"({"X-Proxy-Token":"messages-count"})");

    CommandLineArgs unsupported_tg_count{ "Hermit.exe", "messages", "count-tokens", "--backend", "text-generation-webui",
        "--request-json", R"({"model":"m","messages":[]})" };
    hermit::Config unsupported_tg_count_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_tg_count.argc(), unsupported_tg_count.argv(), unsupported_tg_count_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, applies_shared_max_tokens_to_anthropic_messages_requests)
{
    using Json = nlohmann::json;
    const std::vector<std::string> backends{ "text-generation-webui", "koboldcpp", "lm-studio", "vllm", "llama-cpp", "ollama" };
    for (const std::string& backend : backends)
    {
        const std::string request{ R"({"model":"test-model","messages":[{"role":"user","content":"hello"}],"vendor_extension":true})" };
        CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", backend,
            "--request-json", request, "--max-tokens", "96", "--stop-sequence", "END", "<DONE>" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << backend;
        const Json body = Json::parse(cfg.llm.api_options);
        EXPECT_EQ(body.at("max_tokens"), 96) << backend;
        EXPECT_EQ(body.at("stop_sequences"), Json::array({ "END", "<DONE>" })) << backend;
        EXPECT_TRUE(body.at("vendor_extension").get<bool>()) << backend;
    }

    CommandLineArgs temperature_args{ "Hermit.exe", "messages", "create", "--backend", "lm-studio",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})",
        "--temperature", "0.5" };
    hermit::Config temperature_cfg;
    EXPECT_EQ(hermit::command_line::Parse(temperature_args.argc(), temperature_args.argv(), temperature_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs top_p_args{ "Hermit.exe", "messages", "create", "--backend", "lm-studio",
        "--request-json", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})",
        "--top-p", "0.5" };
    hermit::Config top_p_cfg;
    EXPECT_EQ(hermit::command_line::Parse(top_p_args.argc(), top_p_args.argv(), top_p_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs override_args{ "Hermit.exe", "messages", "create", "--backend", "lm-studio",
        "--request-json", R"({"model":"test-model","max_tokens":12,"messages":[{"role":"user","content":"hello"}]})",
        "--max-tokens", "96" };
    hermit::Config override_cfg;
    ASSERT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(Json::parse(override_cfg.llm.api_options).at("max_tokens"), 96);

    CommandLineArgs count_tokens_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})",
        "--max-tokens", "96" };
    hermit::Config count_tokens_cfg;
    EXPECT_EQ(hermit::command_line::Parse(count_tokens_args.argc(), count_tokens_args.argv(), count_tokens_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs count_tokens_stop_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})",
        "--stop-sequence", "END" };
    hermit::Config count_tokens_stop_cfg;
    EXPECT_EQ(hermit::command_line::Parse(count_tokens_stop_args.argc(), count_tokens_stop_args.argv(), count_tokens_stop_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs chat_control_args{ "Hermit.exe", "chat-control", "reasoning-end", "--backend", "llama-cpp",
        "--request-json", R"({"id":"request-123","action":"reasoning_end"})", "--model", "local-model" };
    hermit::Config chat_control_cfg;
    EXPECT_EQ(hermit::command_line::Parse(chat_control_args.argc(), chat_control_args.argv(), chat_control_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(chat_control_cfg.llm.model, "local-model");
}

TEST(ParseCommandLine, applies_shared_model_to_api_create_requests)
{
    using Json = nlohmann::json;
    const std::vector<std::pair<std::string, std::vector<std::string>>> operations{
        { "completions", { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" } },
        { "chat-completions", { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" } },
        { "responses", { "koboldcpp", "lm-studio", "llama-cpp", "ollama" } },
        { "messages", { "text-generation-webui", "koboldcpp", "lm-studio", "vllm", "llama-cpp", "ollama" } },
        { "native-chat", { "lm-studio", "ollama" } },
        { "native-generate", { "ollama" } },
        { "decisions", { "lm-studio", "vllm" } },
        { "systemone", { "lm-studio", "vllm", "ollama" } },
        { "batch-chat", { "vllm" } },
        { "rerank", { "vllm", "llama-cpp" } },
        { "pooling", { "vllm" } },
        { "classify", { "vllm" } },
        { "score", { "vllm" } },
        { "generative-score", { "vllm" } },
        { "cohere-embed", { "vllm" } },
    };

    for (const auto& [command, backends] : operations)
    {
        for (const std::string& backend : backends)
        {
            const std::string request{ command == "completions"
                ? R"({"model":"body-model","prompt":"hello","vendor_extension":true})"
                : command == "chat-completions"
                    ? R"({"model":"body-model","messages":[{"role":"user","content":"hello"}],"vendor_extension":true})"
                : command == "responses"
                        ? R"({"model":"body-model","input":"hello","vendor_extension":true})"
                    : command == "messages"
                        ? R"({"model":"body-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}],"vendor_extension":true})"
                          : command == "native-generate"
                              ? R"({"prompt":"hello","stream":false,"vendor_extension":true})"
                              : command == "batch-chat"
                                  ? R"({"messages":[[{"role":"user","content":"hello"}]],"vendor_extension":true})"
                                  : command == "cohere-embed"
                                      ? R"({"texts":["hello"],"input_type":"search_query","vendor_extension":true})"
                                      : R"({"model":"body-model","vendor_extension":true})" };
            CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", backend,
                "--model", "cli-model", "--request-json", request };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << command << " / " << backend;
            const Json body = Json::parse(cfg.llm.api_options);
            EXPECT_EQ(body.at("model"), "cli-model") << command << " / " << backend;
            EXPECT_TRUE(body.at("vendor_extension").get<bool>()) << command << " / " << backend;
        }
    }

    CommandLineArgs count_tokens_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--request-json", R"({"model":"body-model","messages":[{"role":"user","content":"hello"}]})",
        "--model", "cli-model" };
    hermit::Config count_tokens_cfg;
    EXPECT_EQ(hermit::command_line::Parse(count_tokens_args.argc(), count_tokens_args.argv(), count_tokens_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_systemone_create)
{
    CommandLineArgs args{ "Hermit.exe", "systemone", "create", "--backend", "lm-studio",
        "--http-headers", R"({"X-Proxy-Token":"systemone"})",
        "--request-json", R"({"model":"decision-model","state":"hello","questions":{"greeting":{"type":"noul","instructions":"Is this a greeting?"}}})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioSystemone);
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"systemone"})");
    CommandLineArgs ollama_args{ "Hermit.exe", "systemone", "create", "--backend", "ollama",
        "--http-headers", R"({"X-Proxy-Token":"systemone"})",
        "--request-json", R"({"model":"nimble","state":"ticket","questions":{"urgent":{"type":"noul"}}})" };
    hermit::Config ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_cfg.command_mode, hermit::CommandMode::kCreateOllamaSystemOne);
    EXPECT_EQ(ollama_cfg.backend_connection.port, "11434");
    EXPECT_EQ(ollama_cfg.http_headers, R"({"X-Proxy-Token":"systemone"})");
    CommandLineArgs vllm_args{ "Hermit.exe", "systemone", "create", "--backend", "vllm",
        "--http-headers", R"({"X-Proxy-Token":"systemone"})",
        "--request-json", R"({"model":"qwen","state":"ticket","questions":{"urgent":{"type":"noul"}}})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateVllmSystemOne);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.backend_connection.port, "8000");
    EXPECT_EQ(vllm_cfg.http_headers, R"({"X-Proxy-Token":"systemone"})");
}

TEST(ParseCommandLine, configures_llama_cpp_vertex_ai_predict)
{
    CommandLineArgs args{ "Hermit.exe", "vertex-ai", "predict", "--backend", "llama-cpp",
        "--request-json", R"({"instances":[{"@requestFormat":"chatCompletions","messages":[{"role":"user","content":"hello"}]}]})",
        "--request-content-type", "application/json; charset=utf-8", "--http-headers", R"({"X-Proxy-Token":"vertex-ai"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kPredictLlamaCppVertexAi);
    EXPECT_EQ(cfg.llm.api_method, "POST");
    EXPECT_EQ(cfg.llm.api_path, "/predict");
    EXPECT_EQ(cfg.llm.api_content_type, "application/json; charset=utf-8");
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"vertex-ai"})");

    CommandLineArgs invalid_args{ "Hermit.exe", "vertex-ai", "predict", "--backend", "vllm", "--request-json", "{}" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_batch_chat_create)
{
    CommandLineArgs args{ "Hermit.exe", "batch-chat", "create", "--backend", "vllm",
        "--request-json", R"({"model":"m","messages":[[{"role":"user","content":"a"}]]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmBatchChat);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    CommandLineArgs unsupported{ "Hermit.exe", "batch-chat", "create", "--backend", "lm-studio", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_rerank_create)
{
    CommandLineArgs args{ "Hermit.exe", "rerank", "create", "--backend", "vllm",
        "--request-json", R"({"query":"capital of France","documents":["Paris","Brasilia"]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmRerank);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.api_path, "/v1/rerank");
    for (const std::string& path : { "/rerank", "/v1/rerank", "/v2/rerank" })
    {
        CommandLineArgs route_args{ "Hermit.exe", "rerank", "create", "--backend", "vllm", "--http-path", path,
            "--request-json", R"({"query":"q","documents":["d"]})" };
        hermit::Config route_cfg;
        EXPECT_EQ(hermit::command_line::Parse(route_args.argc(), route_args.argv(), route_cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(route_cfg.llm.api_path, path);
    }
    CommandLineArgs invalid_path{ "Hermit.exe", "rerank", "create", "--backend", "vllm", "--http-path", "/v2/embed",
        "--request-json", R"({"query":"q","documents":["d"]})" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "rerank", "create", "--backend", "lm-studio", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_rerank_create)
{
    CommandLineArgs args{ "Hermit.exe", "rerank", "create", "--backend", "llama-cpp",
        "--request-json", R"({"query":"capital of France","documents":["Paris","Brasilia"]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppRerank);
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.llm.api_path, "/reranking");
    for (const std::string& path : { "/reranking", "/rerank", "/v1/rerank", "/v1/reranking" })
    {
        CommandLineArgs route_args{ "Hermit.exe", "rerank", "create", "--backend", "llama-cpp", "--http-path", path,
            "--request-json", R"({"query":"q","texts":["d"]})" };
        hermit::Config route_cfg;
        EXPECT_EQ(hermit::command_line::Parse(route_args.argc(), route_args.argv(), route_cfg),
            hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(route_cfg.llm.api_path, path);
    }
    CommandLineArgs unsupported{ "Hermit.exe", "rerank", "create", "--backend", "lm-studio", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_pooling_and_classification)
{
    CommandLineArgs pooling_args{ "Hermit.exe", "pooling", "create", "--backend", "vllm",
        "--request-json", R"({"input":["first","second"],"task":"token_embed"})" };
    hermit::Config pooling_cfg;
    EXPECT_EQ(hermit::command_line::Parse(pooling_args.argc(), pooling_args.argv(), pooling_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(pooling_cfg.command_mode, hermit::CommandMode::kCreateVllmPooling);
    EXPECT_EQ(pooling_cfg.backend_connection.port, "8000");

    CommandLineArgs classify_args{ "Hermit.exe", "classify", "create", "--backend", "vllm",
        "--request-json", R"({"input":"How was the product?"})" };
    hermit::Config classify_cfg;
    EXPECT_EQ(hermit::command_line::Parse(classify_args.argc(), classify_args.argv(), classify_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(classify_cfg.command_mode, hermit::CommandMode::kCreateVllmClassify);
    EXPECT_EQ(classify_cfg.backend_connection.port, "8000");

    CommandLineArgs unsupported{ "Hermit.exe", "classify", "create", "--backend", "text-generation-webui", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_score_routes)
{
    CommandLineArgs default_route{ "Hermit.exe", "score", "create", "--backend", "vllm",
        "--request-json", R"({"queries":"question","documents":["answer"]})" };
    hermit::Config default_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_route.argc(), default_route.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(default_cfg.command_mode, hermit::CommandMode::kCreateVllmScore);
    EXPECT_EQ(default_cfg.llm.api_path, "/score");

    CommandLineArgs alias_route{ "Hermit.exe", "score", "create", "--backend", "vllm",
        "--http-path", "/v1/score", "--request-json", R"({"queries":"question","documents":["answer"]})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_route.argc(), alias_route.argv(), alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/v1/score");

    CommandLineArgs unsupported_route{ "Hermit.exe", "score", "create", "--backend", "vllm",
        "--http-path", "/v2/score", "--request-json", R"({"queries":"question","documents":["answer"]})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_route.argc(), unsupported_route.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_generative_score)
{
    CommandLineArgs args{ "Hermit.exe", "generative-score", "create", "--backend", "vllm",
        "--request-json", R"({"query":"Is it true?","items":["yes","no"],"label_token_ids":[1,2]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmGenerativeScore);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
}

TEST(ParseCommandLine, configures_vllm_render_and_derender_routes)
{
    for (const std::string path : { "/v1/completions/render", "/v1/chat/completions/render", "/v1/messages/render",
        "/v1/responses/render", "/cohere/v2/chat/render" })
    {
        const std::string body{ path == "/v1/responses/render" ? R"({"model":"m","input":"hello"})"
            : path == "/v1/completions/render" ? R"({"model":"m","prompt":"hello"})"
            : R"({"model":"m","messages":[{"role":"user","content":"hello"}]})" };
        CommandLineArgs args{ "Hermit.exe", "render", "create", "--backend", "vllm", "--http-path", path,
            "--request-json", body, "--model", "override-model" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmRender);
        EXPECT_EQ(cfg.llm.api_path, path);
        EXPECT_EQ(cfg.llm.model, "override-model");
        EXPECT_EQ(cfg.backend_connection.port, "8000");
    }
    for (const std::string path : { "/v1/completions/derender", "/v1/chat/completions/derender" })
    {
        CommandLineArgs args{ "Hermit.exe", "derender", "create", "--backend", "vllm", "--http-path", path,
            "--request-json", R"({"generate_responses":[]})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmDerender);
        EXPECT_EQ(cfg.llm.api_path, path);
    }
    CommandLineArgs unsupported{ "Hermit.exe", "render", "create", "--backend", "vllm", "--http-path", "/render",
        "--request-json", "{}" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_token_generation)
{
    CommandLineArgs args{ "Hermit.exe", "token-generation", "create", "--backend", "vllm", "--request-json",
        R"({"token_ids":[151644,872,198],"sampling_params":{"max_tokens":16}})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmTokenGeneration);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
}

TEST(ParseCommandLine, maps_shared_text_generation_options_across_backends)
{
    const nlohmann::json messages = nlohmann::json::array({ { { "role", "user" }, { "content", "hello" } } });
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello",
            "--max-tokens", "123", "--temperature", "0.25", "--top-p", "0.8" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
            << "backend: " << backend;

        const nlohmann::json completion_request = cfg.llm.backend->GetRequestForCompletions(
            "hello", cfg.llm.backend->GetMaxTokens());
        const nlohmann::json chat_request = cfg.llm.backend->GetRequestForChatCompletions(messages);

        if (backend == "koboldcpp" || backend == "ollama")
        {
            EXPECT_EQ(cfg.llm.backend, &cfg.kc) << "backend: " << backend;
            EXPECT_EQ(cfg.kc.common.max_length, 123) << "backend: " << backend;
            EXPECT_DOUBLE_EQ(cfg.kc.common.temperature, 0.25) << "backend: " << backend;
            EXPECT_DOUBLE_EQ(cfg.kc.common.top_p, 0.8) << "backend: " << backend;
            if (backend == "ollama")
            {
                for (const nlohmann::json* request : { &completion_request, &chat_request })
                {
                    EXPECT_EQ(request->at("options").at("num_predict"), 123) << "backend: " << backend;
                    EXPECT_DOUBLE_EQ(request->at("options").at("temperature").get<double>(), 0.25) << "backend: " << backend;
                    EXPECT_DOUBLE_EQ(request->at("options").at("top_p").get<double>(), 0.8) << "backend: " << backend;
                }
            }
            else
            {
                EXPECT_EQ(completion_request.at("max_length"), 123) << "backend: " << backend;
                EXPECT_EQ(chat_request.at("max_tokens"), 123) << "backend: " << backend;
                for (const nlohmann::json* request : { &completion_request, &chat_request })
                {
                    EXPECT_DOUBLE_EQ(request->at("temperature").get<double>(), 0.25) << "backend: " << backend;
                    EXPECT_DOUBLE_EQ(request->at("top_p").get<double>(), 0.8) << "backend: " << backend;
                }
            }
        }
        else
        {
            EXPECT_EQ(cfg.llm.backend, &cfg.tg) << "backend: " << backend;
            EXPECT_EQ(cfg.tg.common.max_tokens, 123) << "backend: " << backend;
            EXPECT_DOUBLE_EQ(cfg.tg.common.temperature, 0.25) << "backend: " << backend;
            EXPECT_DOUBLE_EQ(cfg.tg.common.top_p, 0.8) << "backend: " << backend;
            for (const nlohmann::json* request : { &completion_request, &chat_request })
            {
                EXPECT_EQ(request->at("max_tokens"), 123) << "backend: " << backend;
                EXPECT_DOUBLE_EQ(request->at("temperature").get<double>(), 0.25) << "backend: " << backend;
                EXPECT_DOUBLE_EQ(request->at("top_p").get<double>(), 0.8) << "backend: " << backend;
            }
        }
    }

    CommandLineArgs ollama_openai_args{ "Hermit.exe", "generate", "--backend", "ollama", "--prompt", "hello",
        "--chat-completions-target", "/v1/chat/completions", "--max-tokens", "123", "--temperature", "0.25",
        "--top-p", "0.8" };
    hermit::Config ollama_openai_cfg;
    ASSERT_EQ(hermit::command_line::Parse(ollama_openai_args.argc(), ollama_openai_args.argv(), ollama_openai_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_openai_cfg.llm.backend, &ollama_openai_cfg.tg);
    EXPECT_EQ(ollama_openai_cfg.tg.common.max_tokens, 123);
    EXPECT_DOUBLE_EQ(ollama_openai_cfg.tg.common.temperature, 0.25);
    EXPECT_DOUBLE_EQ(ollama_openai_cfg.tg.common.top_p, 0.8);
    const nlohmann::json ollama_openai_request = ollama_openai_cfg.llm.backend->GetRequestForChatCompletions(messages);
    EXPECT_EQ(ollama_openai_request.at("max_tokens"), 123);
    EXPECT_DOUBLE_EQ(ollama_openai_request.at("temperature").get<double>(), 0.25);
    EXPECT_DOUBLE_EQ(ollama_openai_request.at("top_p").get<double>(), 0.8);
}

TEST(ParseCommandLine, applies_shared_generation_options_to_openai_completion_requests)
{
    using Json = nlohmann::json;
    const std::vector<std::string> backends{ "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" };
    for (const std::string command : { "completions", "chat-completions" })
    {
        for (const std::string& backend : backends)
        {
            const Json request = command == "completions"
                ? Json::object({ { "model", "model-id" }, { "prompt", "hello" }, { "max_tokens", 10 },
                    { "temperature", 1.5 }, { "top_p", 0.5 }, { "vendor_extension", Json::object({ { "keep", true } }) } })
                : Json::object({ { "model", "model-id" },
                    { "messages", Json::array({ Json::object({ { "role", "user" }, { "content", "hello" } }) }) },
                    { "max_tokens", 10 }, { "temperature", 1.5 }, { "top_p", 0.5 },
                    { "vendor_extension", Json::object({ { "keep", true } }) } });
            CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", backend, "--request-json", request.dump(),
                "--max-tokens", "123", "--temperature", "0.25", "--top-p", "0.8", "--presence-penalty", "-0.4",
                "--stop-sequence", "END", "<DONE>" };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << command << " backend: " << backend;
            const Json effective_request = Json::parse(cfg.llm.api_options);
            const bool uses_openai_chat_token_limit{ command == "chat-completions" && backend == "vllm" };
            const char* token_limit_field = uses_openai_chat_token_limit ? "max_completion_tokens" : "max_tokens";
            EXPECT_EQ(effective_request.at(token_limit_field), 123) << command << " backend: " << backend;
            if (uses_openai_chat_token_limit) EXPECT_FALSE(effective_request.contains("max_tokens"));
            EXPECT_DOUBLE_EQ(effective_request.at("temperature").get<double>(), 0.25) << command << " backend: " << backend;
            EXPECT_DOUBLE_EQ(effective_request.at("top_p").get<double>(), 0.8) << command << " backend: " << backend;
            EXPECT_DOUBLE_EQ(effective_request.at("presence_penalty").get<double>(), -0.4) << command << " backend: " << backend;
            EXPECT_EQ(effective_request.at("stop"), Json::array({ "END", "<DONE>" })) << command << " backend: " << backend;
            EXPECT_EQ(effective_request.at("vendor_extension"), request.at("vendor_extension"))
                << command << " backend: " << backend;
            const hermit::public_api::HttpExecutor executor{ [&effective_request](const hermit::public_api::HttpRequestData& http_request)
            {
                EXPECT_EQ(http_request.method, hermit::public_api::HttpMethod::kPost);
                EXPECT_EQ(Json::parse(http_request.body), effective_request);
                return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
            } };
            EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, executor).status_code, 200)
                << command << " backend: " << backend;
        }
    }

    CommandLineArgs args{ "Hermit.exe", "completions", "create", "--backend", "llama-cpp",
        "--request-json", R"({"model":"model-id","prompt":"hello","temperature":1.25,"vendor_extension":{"keep":true}})" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    const Json unchanged_request = Json::parse(cfg.llm.api_options);
    EXPECT_EQ(unchanged_request.at("temperature"), 1.25);
    EXPECT_EQ(unchanged_request.at("vendor_extension").at("keep"), true);
    EXPECT_FALSE(unchanged_request.contains("max_tokens"));
    EXPECT_FALSE(unchanged_request.contains("top_p"));
    EXPECT_FALSE(unchanged_request.contains("presence_penalty"));

    for (const std::string value : { "-2.01", "2.01", "nan", "inf" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "chat-completions", "create", "--backend", "vllm",
            "--request-json", R"({"messages":[{"role":"user","content":"hello"}]})", "--presence-penalty", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "value: " << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "responses", "create", "--backend", "llama-cpp",
        "--request-json", R"({"input":"hello"})", "--presence-penalty", "0.5" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}
TEST(ParseCommandLine, maps_koboldcpp_instruct_placeholder_option_to_completion_request)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--prompt", "hello",
        "--koboldcpp-replace-instruct-placeholders" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.kc.completions.replace_instruct_placeholders);
    EXPECT_FALSE(cfg.kc.common.use_default_badwordsids);

    const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
    EXPECT_TRUE(request.at("replace_instruct_placeholders").get<bool>());
    EXPECT_FALSE(request.at("use_default_badwordsids").get<bool>());
}

TEST(ParseCommandLine, rejects_koboldcpp_options_outside_their_generation_mode)
{
    for (const std::vector<std::string> option : {
        std::vector<std::string>{ "--koboldcpp-memory", "memory" },
        std::vector<std::string>{ "--koboldcpp-replace-instruct-placeholders" } })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "koboldcpp",
            "--generation-mode", "chat-completions", "--prompt", "hello" };
        arguments.insert(arguments.end(), option.begin(), option.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option.front();
    }

    CommandLineArgs image_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--generation-mode", "completions",
        "--prompt", "hello", "--koboldcpp-images", "aW1hZ2U=" };
    hermit::Config image_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(image_args.argc(), image_args.argv(), image_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_invalid_koboldcpp_generation_values)
{
    for (const std::vector<std::string> option : {
        std::vector<std::string>{ "--koboldcpp-max-context-length", "0" },
        std::vector<std::string>{ "--koboldcpp-dynamic-temperature-range", "5.1" },
        std::vector<std::string>{ "--koboldcpp-dynamic-temperature-range", "nan" },
        std::vector<std::string>{ "--koboldcpp-dry-penalty-last-n", "-1" },
        std::vector<std::string>{ "--koboldcpp-sampler-order", "0", "1", "2", "3", "4" },
        std::vector<std::string>{ "--koboldcpp-sampler-order", "0", "1", "2", "3", "4", "4" },
        std::vector<std::string>{ "--koboldcpp-sampler-order", "0", "1", "2", "3", "4", "6" } })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--prompt", "hello" };
        arguments.insert(arguments.end(), option.begin(), option.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option.front();
    }

    CommandLineArgs valid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--prompt", "hello",
        "--koboldcpp-max-context-length", "1", "--koboldcpp-dynamic-temperature-range", "-5",
        "--koboldcpp-dry-penalty-last-n", "0", "--koboldcpp-sampler-order", "5", "4", "3", "2", "1", "0" };
    hermit::Config valid_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(valid_args.argc(), valid_args.argv(), valid_cfg), hermit::command_line::ParseResult::kSuccess);
}

TEST(ParseCommandLine, rejects_koboldcpp_completion_only_options_from_ini_in_chat_completions_mode)
{
    const std::filesystem::path config_path{ std::filesystem::current_path() / "koboldcpp_chat_mode_scope_test.ini" };
    {
        std::ofstream config_file{ config_path };
        ASSERT_TRUE(config_file.is_open());
        config_file << "generation-mode=chat-completions\nkoboldcpp-memory=memory\n";
    }

    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--config", config_path.string() };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    std::filesystem::remove(config_path);
}

TEST(ParseCommandLine, rejects_text_generation_webui_options_outside_their_generation_mode)
{
    for (const std::vector<std::string> option : {
        std::vector<std::string>{ "--text-generation-webui-echo" },
        std::vector<std::string>{ "--text-generation-webui-logprobs", "1" },
        std::vector<std::string>{ "--text-generation-webui-response-count", "2" },
        std::vector<std::string>{ "--text-generation-webui-stream" },
        std::vector<std::string>{ "--text-generation-webui-suffix", "suffix" } })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
            "--generation-mode", "chat-completions", "--prompt", "hello" };
        arguments.insert(arguments.end(), option.begin(), option.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option.front();
    }

    CommandLineArgs negative_prompt_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--generation-mode", "completions", "--prompt", "hello", "--text-generation-webui-negative-prompt", "avoid" };
    hermit::Config negative_prompt_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(negative_prompt_args.argc(), negative_prompt_args.argv(), negative_prompt_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_shared_text_generation_inputs_outside_their_mode)
{
    for (const std::vector<std::string> arguments : {
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "chat-completions",
            "--prompt", "hello", "--generation-prefix", "prefix" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "chat-completions",
            "--prompt", "hello", "--generation-suffix", "suffix" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "completions",
            "--prompt", "hello", "--chat-file", "chat.json" }
    })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << arguments.back();
    }

    for (const std::vector<std::string> arguments : {
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "completions",
            "--prompt", "hello", "--generation-prefix", "prefix", "--generation-suffix", "suffix" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "chat-completions",
            "--prompt", "hello", "--chat-file", "chat.json" }
    })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg{};
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    }
}

TEST(ParseCommandLine, rejects_shared_text_generation_inputs_outside_their_mode_from_ini)
{
    const std::filesystem::path config_path{ std::filesystem::current_path() / "shared_text_generation_mode_scope_test.ini" };
    for (const std::string config_contents : {
        "generation-mode=chat-completions\ngeneration-prefix=prefix\n",
        "generation-mode=chat-completions\ngeneration-suffix=suffix\n",
        "generation-mode=completions\nchat-file=chat.json\n" })
    {
        {
            std::ofstream config_file{ config_path };
            ASSERT_TRUE(config_file.is_open());
            config_file << config_contents;
        }
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--config", config_path.string() };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
    std::filesystem::remove(config_path);
}

TEST(ParseCommandLine, rejects_text_generation_webui_mode_specific_options_from_ini)
{
    for (const std::string config_contents : {
        "generation-mode=chat-completions\ntext-generation-webui-response-count=2\n",
        "generation-mode=chat-completions\ntext-generation-webui-stream=true\n",
        "generation-mode=completions\ntext-generation-webui-negative-prompt=avoid\n",
        "generation-mode=completions\ntext-generation-webui-stream=true\ntext-generation-webui-response-count=1\n" })
    {
        const std::filesystem::path config_path{ std::filesystem::current_path() / "text_generation_webui_mode_scope_test.ini" };
        {
            std::ofstream config_file{ config_path };
            ASSERT_TRUE(config_file.is_open());
            config_file << config_contents;
        }

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--config", config_path.string() };
        hermit::Config cfg{};
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
        std::filesystem::remove(config_path);
    }
}

TEST(ParseCommandLine, maps_shared_end_of_sequence_suppression_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        for (const std::string value : { "true", "false" })
        {
            CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
                "--ban-end-of-sequence-token", value, "--prompt", "hello" };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << "backend: " << backend << ", value: " << value;
            const bool expected{ value == "true" };
            const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
            if (backend == "text-generation-webui")
            {
                EXPECT_EQ(cfg.tg.common.ban_eos_token, expected);
                EXPECT_EQ(request.at("ban_eos_token").get<bool>(), expected);
            }
            else
            {
                EXPECT_EQ(cfg.kc.common.use_default_badwordsids, expected);
                EXPECT_EQ(request.at("use_default_badwordsids").get<bool>(), expected);
            }
        }
    }

    for (const std::pair<std::string, std::string> old_option : {
        std::pair<std::string, std::string>{ "text-generation-webui", "--text-generation-webui-ban-eos-token" },
        std::pair<std::string, std::string>{ "koboldcpp", "--koboldcpp-use-default-badwordsids" }
    })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", old_option.first, old_option.second };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << old_option.second;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--ban-end-of-sequence-token", "true" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_smoothing_factor_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_value = backend == "text-generation-webui"
            ? default_cfg.tg.common.smoothing_factor : default_cfg.kc.common.smoothing_factor;
        EXPECT_DOUBLE_EQ(default_value, 0.0) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--smoothing-factor", "0.45" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double configured_value = backend == "text-generation-webui"
            ? cfg.tg.common.smoothing_factor : cfg.kc.common.smoothing_factor;
        EXPECT_DOUBLE_EQ(configured_value, 0.45) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(request.at("smoothing_factor").get<double>(), 0.45) << backend;
    }

    for (const auto& [backend, option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-smoothing-factor" },
        { "koboldcpp", "--koboldcpp-smoothing-factor" } })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, option, "0.45" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const std::string value : { "-0.1", "nan" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--smoothing-factor", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--smoothing-factor", "0.45" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_xtc_controls_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_threshold = backend == "text-generation-webui"
            ? default_cfg.tg.common.xtc_threshold : default_cfg.kc.common.xtc_threshold;
        const double default_probability = backend == "text-generation-webui"
            ? default_cfg.tg.common.xtc_probability : default_cfg.kc.common.xtc_probability;
        EXPECT_DOUBLE_EQ(default_threshold, 0.1) << backend;
        EXPECT_DOUBLE_EQ(default_probability, 0.0) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
            "--xtc-threshold", "0.25", "--xtc-probability", "0.75" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double threshold = backend == "text-generation-webui"
            ? cfg.tg.common.xtc_threshold : cfg.kc.common.xtc_threshold;
        const double probability = backend == "text-generation-webui"
            ? cfg.tg.common.xtc_probability : cfg.kc.common.xtc_probability;
        EXPECT_DOUBLE_EQ(threshold, 0.25) << backend;
        EXPECT_DOUBLE_EQ(probability, 0.75) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(request.at("xtc_threshold").get<double>(), 0.25) << backend;
        EXPECT_DOUBLE_EQ(request.at("xtc_probability").get<double>(), 0.75) << backend;
    }

    for (const auto& [backend, option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-xtc-threshold" },
        { "text-generation-webui", "--text-generation-webui-xtc-probability" },
        { "koboldcpp", "--koboldcpp-xtc-threshold" },
        { "koboldcpp", "--koboldcpp-xtc-probability" } })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, option, "0.2" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const std::string option : { "--xtc-threshold", "--xtc-probability" })
    {
        for (const std::string value : { "-0.1", "1.1", "nan" })
        {
            CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", option, value };
            hermit::Config invalid_cfg;
            EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << option << "=" << value;
        }
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--xtc-threshold", "0.2" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_dry_controls_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_multiplier = backend == "text-generation-webui"
            ? default_cfg.tg.common.dry_multiplier : default_cfg.kc.common.dry_multiplier;
        const int default_allowed_length = backend == "text-generation-webui"
            ? default_cfg.tg.common.dry_allowed_length : default_cfg.kc.common.dry_allowed_length;
        const double default_base = backend == "text-generation-webui"
            ? default_cfg.tg.common.dry_base : default_cfg.kc.common.dry_base;
        EXPECT_DOUBLE_EQ(default_multiplier, 0.0) << backend;
        EXPECT_EQ(default_allowed_length, 2) << backend;
        EXPECT_DOUBLE_EQ(default_base, 1.75) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
            "--dry-multiplier", "0.8", "--dry-allowed-length", "4", "--dry-base", "1.9" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double multiplier = backend == "text-generation-webui"
            ? cfg.tg.common.dry_multiplier : cfg.kc.common.dry_multiplier;
        const int allowed_length = backend == "text-generation-webui"
            ? cfg.tg.common.dry_allowed_length : cfg.kc.common.dry_allowed_length;
        const double base = backend == "text-generation-webui"
            ? cfg.tg.common.dry_base : cfg.kc.common.dry_base;
        EXPECT_DOUBLE_EQ(multiplier, 0.8) << backend;
        EXPECT_EQ(allowed_length, 4) << backend;
        EXPECT_DOUBLE_EQ(base, 1.9) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(request.at("dry_multiplier").get<double>(), 0.8) << backend;
        EXPECT_EQ(request.at("dry_allowed_length").get<int>(), 4) << backend;
        EXPECT_DOUBLE_EQ(request.at("dry_base").get<double>(), 1.9) << backend;
    }

    const std::vector<std::pair<std::string, std::string>> old_options{
        { "text-generation-webui", "--text-generation-webui-dry-multiplier" },
        { "text-generation-webui", "--text-generation-webui-dry-allowed-length" },
        { "text-generation-webui", "--text-generation-webui-dry-base" },
        { "koboldcpp", "--koboldcpp-dry-multiplier" },
        { "koboldcpp", "--koboldcpp-dry-allowed-length" },
        { "koboldcpp", "--koboldcpp-dry-base" }
    };
    for (const auto& [backend, option] : old_options)
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, option, "1" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const auto& [option, value] : std::vector<std::pair<std::string, std::string>>{
        { "--dry-multiplier", "-0.1" }, { "--dry-multiplier", "nan" },
        { "--dry-base", "-0.1" }, { "--dry-base", "nan" }, { "--dry-allowed-length", "-1" } })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", option, value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option << "=" << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--dry-multiplier", "0.8" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_dry_sequence_breakers_to_backend_wire_shapes)
{
    const std::vector<std::string> expected_text_generation_webui_defaults{
        "\n", ":", "\"", "*"
    };

    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        if (backend == "text-generation-webui")
        {
            const nlohmann::json default_values = nlohmann::json::parse(default_cfg.tg.common.dry_sequence_breakers);
            EXPECT_EQ(default_values.get<std::vector<std::string>>(), expected_text_generation_webui_defaults);
        }
        else
        {
            EXPECT_TRUE(default_cfg.kc.common.dry_sequence_breakers.empty());
        }

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
            "--dry-sequence-breakers", "\\n", "END" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const std::vector<std::string> expected_values{ "\n", "END" };
        if (backend == "text-generation-webui")
        {
            const nlohmann::json configured_values = nlohmann::json::parse(cfg.tg.common.dry_sequence_breakers);
            EXPECT_EQ(configured_values.get<std::vector<std::string>>(), expected_values);
        }
        else
        {
            EXPECT_EQ(cfg.kc.common.dry_sequence_breakers, expected_values);
        }

        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        if (backend == "text-generation-webui")
        {
            ASSERT_TRUE(request.at("dry_sequence_breakers").is_string());
            const nlohmann::json wire_values = nlohmann::json::parse(request.at("dry_sequence_breakers").get<std::string>());
            EXPECT_EQ(wire_values.get<std::vector<std::string>>(), expected_values);
        }
        else
        {
            ASSERT_TRUE(request.at("dry_sequence_breakers").is_array());
            EXPECT_EQ(request.at("dry_sequence_breakers").get<std::vector<std::string>>(), expected_values);
        }
    }

    for (const auto& [backend, option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-dry-sequence-breakers" },
        { "koboldcpp", "--koboldcpp-dry-sequence-breakers" } })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, option, "END" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama",
        "--dry-sequence-breakers", "END" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_mirostat_parameters_and_preserves_backend_defaults)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_tau = backend == "text-generation-webui"
            ? default_cfg.tg.common.mirostat_tau : default_cfg.kc.common.mirostat_tau;
        const double default_eta = backend == "text-generation-webui"
            ? default_cfg.tg.common.mirostat_eta : default_cfg.kc.common.mirostat_eta;
        EXPECT_DOUBLE_EQ(default_tau, backend == "text-generation-webui" ? 5.0 : 0.0) << backend;
        EXPECT_DOUBLE_EQ(default_eta, backend == "text-generation-webui" ? 0.1 : 0.0) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
            "--mirostat-tau", "8", "--mirostat-eta", "0.05" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double configured_tau = backend == "text-generation-webui"
            ? cfg.tg.common.mirostat_tau : cfg.kc.common.mirostat_tau;
        const double configured_eta = backend == "text-generation-webui"
            ? cfg.tg.common.mirostat_eta : cfg.kc.common.mirostat_eta;
        EXPECT_DOUBLE_EQ(configured_tau, 8.0) << backend;
        EXPECT_DOUBLE_EQ(configured_eta, 0.05) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(request.at("mirostat_tau").get<double>(), 8.0) << backend;
        EXPECT_DOUBLE_EQ(request.at("mirostat_eta").get<double>(), 0.05) << backend;
    }

    for (const auto& [option, value] : std::vector<std::pair<std::string, std::string>>{
        { "--text-generation-webui-mirostat-tau", "8" },
        { "--text-generation-webui-mirostat-eta", "0.05" },
        { "--koboldcpp-mirostat-tau", "8" },
        { "--koboldcpp-mirostat-eta", "0.05" } })
    {
        const std::string backend = option.find("text-generation-webui") != std::string::npos
            ? "text-generation-webui" : "koboldcpp";
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, option, value };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const auto& [option, value] : std::vector<std::pair<std::string, std::string>>{
        { "--mirostat-tau", "-0.1" }, { "--mirostat-eta", "-0.1" },
        { "--mirostat-tau", "nan" }, { "--mirostat-eta", "nan" } })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", option, value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option << "=" << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--mirostat-tau", "8" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_mirostat_mode_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_value = backend == "text-generation-webui"
            ? default_cfg.tg.common.mirostat_mode : default_cfg.kc.common.mirostat;
        EXPECT_DOUBLE_EQ(default_value, 0.0) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--mirostat-mode", "2" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double configured_value = backend == "text-generation-webui"
            ? cfg.tg.common.mirostat_mode : cfg.kc.common.mirostat;
        EXPECT_DOUBLE_EQ(configured_value, 2.0) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        const std::string api_field = backend == "text-generation-webui" ? "mirostat_mode" : "mirostat";
        EXPECT_EQ(request.at(api_field).get<int>(), 2) << backend;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--mirostat-mode", "2" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    for (const std::string value : { "-1", "3", "1.5" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--mirostat-mode", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }
}

TEST(ParseCommandLine, maps_shared_top_k_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello" };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_value = backend == "text-generation-webui"
            ? default_cfg.tg.common.top_k : default_cfg.kc.common.top_k;
        EXPECT_DOUBLE_EQ(default_value, 0.0) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--top-k", "40", "--prompt", "hello" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double configured_value = backend == "text-generation-webui"
            ? cfg.tg.common.top_k : cfg.kc.common.top_k;
        EXPECT_DOUBLE_EQ(configured_value, 40.0) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(request.at("top_k").get<double>(), 40.0) << backend;
    }

    for (const auto& [backend, old_option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-top-k" },
        { "koboldcpp", "--koboldcpp-top-k" } })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, old_option, "40" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << old_option;
    }

    CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--top-k", "-1" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--top-k", "40" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_min_p_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello" };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double default_value = backend == "text-generation-webui"
            ? default_cfg.tg.common.min_p : default_cfg.kc.common.min_p;
        EXPECT_DOUBLE_EQ(default_value, 0.0) << backend;
        const nlohmann::json default_request = default_cfg.llm.backend->GetRequestForCompletions(
            "hello", default_cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(default_request.at("min_p").get<double>(), 0.0) << backend;

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--min-p", "0.35", "--prompt", "hello" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << backend;
        const double configured_value = backend == "text-generation-webui"
            ? cfg.tg.common.min_p : cfg.kc.common.min_p;
        EXPECT_DOUBLE_EQ(configured_value, 0.35) << backend;
        const nlohmann::json request = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(request.at("min_p").get<double>(), 0.35) << backend;
    }

    for (const auto& [backend, old_option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-min-p" },
        { "koboldcpp", "--koboldcpp-min-p" } })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", backend, old_option, "0.35" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << old_option;
    }

    for (const std::string value : { "-0.01", "1.01", "nan" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--min-p", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--min-p", "0.35" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, maps_shared_typical_p_to_supported_backends)
{
    for (const std::string backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello" };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
            hermit::command_line::ParseResult::kSuccess) << "backend: " << backend;
        if (backend == "text-generation-webui") EXPECT_DOUBLE_EQ(default_cfg.tg.common.typical_p, 1.0);
        else EXPECT_DOUBLE_EQ(default_cfg.kc.common.typical, 1.0);

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
            "--typical-p", "0.65", "--prompt", "hello" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kSuccess) << "backend: " << backend;
        if (backend == "text-generation-webui")
        {
            EXPECT_DOUBLE_EQ(cfg.tg.common.typical_p, 0.65);
            EXPECT_DOUBLE_EQ(cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens()).at("typical_p"), 0.65);
        }
        else
        {
            EXPECT_DOUBLE_EQ(cfg.kc.common.typical, 0.65);
            EXPECT_DOUBLE_EQ(cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens()).at("typical"), 0.65);
        }
    }

    for (const std::pair<std::string, std::string> old_option : {
        std::pair<std::string, std::string>{ "text-generation-webui", "--text-generation-webui-typical-p" },
        std::pair<std::string, std::string>{ "koboldcpp", "--koboldcpp-typical-p" }
    })
    {
        CommandLineArgs old_args{ "Hermit.exe", "generate", "--backend", old_option.first,
            old_option.second, "0.65" };
        hermit::Config old_cfg;
        EXPECT_EQ(hermit::command_line::Parse(old_args.argc(), old_args.argv(), old_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << old_option.second;
    }

    for (const std::string backend : { "ollama", "stable-diffusion-webui" })
    {
        CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", backend, "--typical-p", "0.65" };
        hermit::Config unsupported_cfg;
        EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "backend: " << backend;
    }

    for (const std::string value : { "-0.01", "1.01", "nan" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--typical-p", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "value: " << value;
    }
}

TEST(ParseCommandLine, rejects_text_generation_options_for_non_text_backends)
{
    for (const std::string backend : { "stable-diffusion-webui", "style-bert-vits2", "comfyui" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--prompt", "hello",
            "--max-tokens", "123", "--temperature", "0.25", "--top-p", "0.8" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "backend: " << backend;
    }
}

TEST(ParseCommandLine, configures_vllm_cohere_embed)
{
    CommandLineArgs args{ "Hermit.exe", "cohere-embed", "create", "--backend", "vllm",
        "--request-json", R"({"model":"embed-model","texts":["hello"]})", "--model", "override-embed-model" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmCohereEmbed);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.model, "override-embed-model");
    CommandLineArgs unsupported{ "Hermit.exe", "cohere-embed", "create", "--backend", "text-generation-webui", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs proxy_headers{ "Hermit.exe", "cohere-embed", "create", "--backend", "vllm",
        "--request-json", R"({"model":"embed-model","texts":["hello"]})", "--http-headers", R"({"x-client-name":"Hermit"})" };
    hermit::Config proxy_headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(proxy_headers.argc(), proxy_headers.argv(), proxy_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(nlohmann::json::parse(proxy_headers_cfg.http_headers).at("x-client-name"), "Hermit");
}

TEST(ParseCommandLine, configures_vllm_cohere_chat)
{
    CommandLineArgs args{ "Hermit.exe", "cohere-chat", "create", "--backend", "vllm",
        "--request-json", R"({"model":"chat-model","messages":[{"role":"user","content":[{"type":"text","text":"hello"}]}]})",
        "--model", "override-model", "--http-headers", R"({"x-client-name":"Hermit"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmCohereChat);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.model, "override-model");
    EXPECT_EQ(nlohmann::json::parse(cfg.llm.api_options).at("model"), "override-model");
    EXPECT_EQ(nlohmann::json::parse(cfg.llm.api_options).at("messages").size(), 1U);
    EXPECT_EQ(nlohmann::json::parse(cfg.http_headers).at("x-client-name"), "Hermit");

    CommandLineArgs stream_args{ "Hermit.exe", "cohere-chat", "stream", "--backend", "vllm",
        "--request-json", R"({"model":"chat-model","messages":[{"role":"user","content":"hello"}],"stream":true})",
        "--model", "stream-model", "--http-headers", R"({"x-client-name":"Hermit"})" };
    hermit::Config stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream_args.argc(), stream_args.argv(), stream_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_cfg.command_mode, hermit::CommandMode::kStreamVllmCohereChat);
    EXPECT_EQ(stream_cfg.llm.model, "stream-model");

    CommandLineArgs unsupported{ "Hermit.exe", "cohere-chat", "create", "--backend", "ollama", "--request-json", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_moderations_create)
{
    CommandLineArgs args{ "Hermit.exe", "moderations", "create", "--backend", "text-generation-webui",
        "--request-json", R"({"input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateTgModerations);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    CommandLineArgs unsupported{ "Hermit.exe", "moderations", "create", "--backend", "vllm",
        "--request-json", R"({"input":"hello"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_image_generation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "text-generation-webui",
        "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateTgImageGeneration);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    CommandLineArgs vllm_args{ "Hermit.exe", "images", "generate", "--backend", "vllm",
        "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateVllmOmniImageGeneration);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.backend_connection.port, "8000");
}

TEST(ParseCommandLine, configures_koboldcpp_image_generation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--http-headers", R"({"x-proxy-token":"secret"})", "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateKcImageGeneration);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.http_headers, R"({"x-proxy-token":"secret"})");

    CommandLineArgs api_key_args{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--request-json", R"({"prompt":"blue square"})", "--api-key", "unused-password" };
    hermit::Config api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(api_key_args.argc(), api_key_args.argv(), api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs alias{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--http-path", "/images/generations", "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias.argc(), alias.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/images/generations");

    CommandLineArgs a1111{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--http-path", "/sdapi/v1/txt2img", "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config a1111_cfg;
    EXPECT_EQ(hermit::command_line::Parse(a1111.argc(), a1111.argv(), a1111_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(a1111_cfg.llm.api_path, "/sdapi/v1/txt2img");

    CommandLineArgs invalid_path{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--http-path", "/images/edits", "--request-json", R"({"prompt":"blue square"})" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unused_model{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--request-json", R"({"prompt":"blue square"})", "--model", "unused-model" };
    hermit::Config unused_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unused_model.argc(), unused_model.argv(), unused_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_image_generation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "vllm", "--model", "Qwen/Qwen-Image",
        "--api-key", "omni-token", "--request-json", R"({"prompt":"blue square","n":2})", "--output-file", "images",
        "--http-headers", R"({"X-Proxy-Token":"image-generation"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmOmniImageGeneration);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "Qwen/Qwen-Image");
    EXPECT_EQ(cfg.backend_connection.api_key, "omni-token");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"image-generation"})");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.output_file, "images");

    CommandLineArgs missing_request{ "Hermit.exe", "images", "generate", "--backend", "vllm" };
    hermit::Config missing_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_request.argc(), missing_request.argv(), missing_request_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_image_segmentation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "segment", "--backend", "vllm", "--model", "facebook/sam3",
        "--input-image", "input.png", "--api-key", "omni-token", "--request-json", R"({"prompt":"yellow taxi"})",
        "--http-headers", R"({"X-Proxy-Token":"image-segmentation"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSegmentVllmOmniImage);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "facebook/sam3");
    EXPECT_EQ(cfg.llm.image_file, "input.png");
    EXPECT_EQ(cfg.backend_connection.api_key, "omni-token");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"image-segmentation"})");
    EXPECT_EQ(cfg.backend_connection.port, "8000");

    CommandLineArgs missing_image{ "Hermit.exe", "images", "segment", "--backend", "vllm", "--request-json",
        R"({"prompt":"yellow taxi"})" };
    hermit::Config missing_image_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_image.argc(), missing_image.argv(), missing_image_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_image_edit)
{
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "vllm", "--model", "Qwen/Qwen-Image-Edit-2511",
        "--input-image", "input.png", "--input-mask", "mask.png", "--request-json", R"({"prompt":"make it blue"})",
        "--http-headers", R"({"X-Proxy-Token":"proxy-token"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kEditVllmOmniImage);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "Qwen/Qwen-Image-Edit-2511");
    EXPECT_EQ(cfg.llm.image_file, "input.png");
    EXPECT_EQ(cfg.llm.image_mask_file, "mask.png");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"proxy-token"})");
    EXPECT_EQ(cfg.backend_connection.port, "8000");

    CommandLineArgs missing_request{ "Hermit.exe", "images", "edit", "--backend", "vllm" };
    hermit::Config missing_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_request.argc(), missing_request.argv(), missing_request_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, scopes_output_file_to_generation_and_file_output_operations)
{
    CommandLineArgs video_content{ "Hermit.exe", "videos", "content", "--backend", "vllm", "--video-id", "job-1",
        "--output-file", "result" };
    hermit::Config video_content_cfg;
    EXPECT_EQ(hermit::command_line::Parse(video_content.argc(), video_content.argv(), video_content_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(video_content_cfg.llm.output_file, "result");

    CommandLineArgs video_list_with_output{ "Hermit.exe", "videos", "list", "--backend", "vllm", "--output-file", "result" };
    hermit::Config video_list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(video_list_with_output.argc(), video_list_with_output.argv(), video_list_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs image_upscale{ "Hermit.exe", "images", "upscale", "--backend", "koboldcpp", "--input-image", "input.png",
        "--output-file", "result" };
    hermit::Config image_upscale_cfg;
    EXPECT_EQ(hermit::command_line::Parse(image_upscale.argc(), image_upscale.argv(), image_upscale_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(image_upscale_cfg.llm.output_file, "result");

    CommandLineArgs image_options_with_output{ "Hermit.exe", "images", "options", "--backend", "koboldcpp", "--output-file", "result" };
    hermit::Config image_options_cfg;
    EXPECT_EQ(hermit::command_line::Parse(image_options_with_output.argc(), image_options_with_output.argv(), image_options_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config video_content_ini_cfg;
    const auto video_content_ini_options{ hermit::command_line::MakeOptionsDescription(video_content_ini_cfg, "videos", "content", "vllm") };
    boost::program_options::variables_map video_content_ini_values;
    std::istringstream video_content_ini{ "video-id=job-1\noutput-file=from-config\n" };
    hermit::command_line::ParseConfigStream(video_content_ini_options, video_content_ini, video_content_ini_values);
    boost::program_options::notify(video_content_ini_values);
    EXPECT_EQ(video_content_ini_cfg.llm.output_file, "from-config");

    hermit::Config video_list_ini_cfg;
    const auto video_list_ini_options{ hermit::command_line::MakeOptionsDescription(video_list_ini_cfg, "videos", "list", "vllm") };
    boost::program_options::variables_map video_list_ini_values;
    std::istringstream video_list_ini{ "output-file=unexpected\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(video_list_ini_options, video_list_ini, video_list_ini_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_vllm_omni_video_job_lifecycle)
{
    CommandLineArgs create{ "Hermit.exe", "videos", "create", "--backend", "vllm", "--model", "Wan-AI/video-model",
        "--request-json", R"({"prompt":"a film","num_frames":80})", "--video-upload", "input_reference=still.png",
        "--video-upload", "guide_files=guide.mp4", "--api-key", "video-token",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config create_cfg;
    EXPECT_EQ(hermit::command_line::Parse(create.argc(), create.argv(), create_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(create_cfg.command_mode, hermit::CommandMode::kCreateVllmOmniVideo);
    EXPECT_EQ(create_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(create_cfg.llm.model, "Wan-AI/video-model");
    EXPECT_EQ(create_cfg.backend_connection.port, "8000");
    EXPECT_EQ(create_cfg.backend_connection.api_key, "video-token");
    EXPECT_EQ(create_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");
    EXPECT_EQ(create_cfg.vllm_omni_video.upload_files,
        (std::vector<std::string>{ "input_reference=still.png", "guide_files=guide.mp4" }));

    CommandLineArgs sync{ "Hermit.exe", "videos", "create-sync", "--backend", "vllm", "--request-json",
        R"({"prompt":"a film"})", "--output-file", "clip.mp4", "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config sync_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sync.argc(), sync.argv(), sync_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sync_cfg.command_mode, hermit::CommandMode::kCreateSyncVllmOmniVideo);
    EXPECT_EQ(sync_cfg.llm.output_file, "clip.mp4");
    EXPECT_EQ(sync_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    CommandLineArgs stream{ "Hermit.exe", "videos", "stream", "--backend", "vllm", "--model", "Qwen/Qwen3-Omni",
        "--video-stream-events-file", "video-events.json", "--request-json", R"({"modalities":["text"]})",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream.argc(), stream.argv(), stream_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_cfg.command_mode, hermit::CommandMode::kStreamVllmOmniVideo);
    EXPECT_EQ(stream_cfg.llm.model, "Qwen/Qwen3-Omni");
    EXPECT_EQ(stream_cfg.vllm_omni_video.stream_events_file, "video-events.json");
    EXPECT_EQ(stream_cfg.llm.api_options, R"({"modalities":["text"],"model":"Qwen/Qwen3-Omni"})");
    EXPECT_EQ(stream_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    CommandLineArgs stream_output{ "Hermit.exe", "videos", "stream-output", "--backend", "vllm", "--model", "Helios-Distilled",
        "--request-json", R"({"prompt":"a quiet lake","width":640,"height":384,"fps":16,"num_frames":99})",
        "--output-file", "streamed.mp4", "--video-output-controls-file", "controls.json",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config stream_output_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream_output.argc(), stream_output.argv(), stream_output_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_output_cfg.command_mode, hermit::CommandMode::kStreamVllmOmniVideoOutput);
    EXPECT_EQ(stream_output_cfg.llm.model, "Helios-Distilled");
    EXPECT_EQ(stream_output_cfg.llm.output_file, "streamed.mp4");
    EXPECT_EQ(stream_output_cfg.vllm_omni_video.output_controls_file, "controls.json");
    EXPECT_EQ(stream_output_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    CommandLineArgs wrong_controls_scope{ "Hermit.exe", "videos", "stream", "--backend", "vllm",
        "--video-stream-events-file", "events.json", "--video-output-controls-file", "controls.json" };
    hermit::Config wrong_controls_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_controls_scope.argc(), wrong_controls_scope.argv(), wrong_controls_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs stream_output_missing_request{ "Hermit.exe", "videos", "stream-output", "--backend", "vllm" };
    hermit::Config stream_output_missing_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream_output_missing_request.argc(), stream_output_missing_request.argv(), stream_output_missing_request_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs download{ "Hermit.exe", "videos", "content", "--backend", "vllm", "--video-id", "video-123",
        "--video-variant", "lidar", "--output-file", "depth.npz", "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config download_cfg;
    EXPECT_EQ(hermit::command_line::Parse(download.argc(), download.argv(), download_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(download_cfg.command_mode, hermit::CommandMode::kDownloadVllmOmniVideo);
    EXPECT_EQ(download_cfg.vllm_omni_video.content_variant, "lidar");
    EXPECT_EQ(download_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    for (const std::string& action : { "list", "show", "delete", "segment", "depth", "bodies" })
    {
        hermit::Config scoped_cfg{};
        const auto scoped_options{ hermit::command_line::MakeOptionsDescription(scoped_cfg, "videos", action, "vllm") };
        boost::program_options::variables_map scoped_values;
        std::istringstream scoped_ini{ R"(http-headers={"X-Proxy-Token":"video-token"})" };
        hermit::command_line::ParseConfigStream(scoped_options, scoped_ini, scoped_values);
        boost::program_options::notify(scoped_values);
        EXPECT_EQ(scoped_cfg.http_headers, R"({"X-Proxy-Token":"video-token"})") << action;
    }

    CommandLineArgs missing_video_id{ "Hermit.exe", "videos", "delete", "--backend", "vllm" };
    hermit::Config missing_video_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_video_id.argc(), missing_video_id.argv(), missing_video_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_video_segmentation)
{
    CommandLineArgs args{ "Hermit.exe", "videos", "segment", "--backend", "vllm", "--input-video", "walk.mp4",
        "--model", "facebook/sam3", "--request-json", R"({"prompt":"person","prompts":["bicycle"],"mask_video":true})",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSegmentVllmOmniVideo);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.video_file, "walk.mp4");
    EXPECT_EQ(cfg.llm.model, "facebook/sam3");
    EXPECT_EQ(nlohmann::json::parse(cfg.llm.api_options),
        nlohmann::json::parse(R"({"prompt":"person","prompts":["bicycle"],"mask_video":true,"model":"facebook/sam3"})"));
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    CommandLineArgs missing_input{ "Hermit.exe", "videos", "segment", "--backend", "vllm",
        "--request-json", R"({"prompt":"person"})" };
    hermit::Config missing_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_input.argc(), missing_input.argv(), missing_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs irrelevant_input{ "Hermit.exe", "videos", "list", "--backend", "vllm", "--input-video", "walk.mp4" };
    hermit::Config irrelevant_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(irrelevant_input.argc(), irrelevant_input.argv(), irrelevant_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_video_depth)
{
    CommandLineArgs args{ "Hermit.exe", "videos", "depth", "--backend", "vllm", "--input-video", "walk.mp4",
        "--model", "depth-anything/DA3-LARGE-1.1", "--output-file", "depth-result",
        "--request-json", R"({"input_size":518,"max_res":-1,"frame_stride":2,"colormap":"inferno","return_depth":true})",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kEstimateVllmOmniVideoDepth);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.video_file, "walk.mp4");
    EXPECT_EQ(cfg.llm.model, "depth-anything/DA3-LARGE-1.1");
    EXPECT_EQ(cfg.llm.output_file, "depth-result");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    CommandLineArgs missing_input{ "Hermit.exe", "videos", "depth", "--backend", "vllm" };
    hermit::Config missing_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_input.argc(), missing_input.argv(), missing_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs output_on_segment{ "Hermit.exe", "videos", "segment", "--backend", "vllm",
        "--input-video", "walk.mp4", "--output-file", "invalid" };
    hermit::Config output_on_segment_cfg;
    EXPECT_EQ(hermit::command_line::Parse(output_on_segment.argc(), output_on_segment.argv(), output_on_segment_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_video_bodies)
{
    CommandLineArgs args{ "Hermit.exe", "videos", "bodies", "--backend", "vllm", "--input-video", "walk.mp4",
        "--video-frames-file", "frames.json", "--video-intrinsics-file", "intrinsics.json",
        "--model", "facebook/sam-3d-body-dinov3", "--output-file", "body-result",
        "--http-headers", R"({"X-Proxy-Token":"video-token"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kEstimateVllmOmniVideoBodies);
    EXPECT_EQ(cfg.llm.video_file, "walk.mp4");
    EXPECT_EQ(cfg.vllm_omni_video.frames_file, "frames.json");
    EXPECT_EQ(cfg.vllm_omni_video.intrinsics_file, "intrinsics.json");
    EXPECT_EQ(cfg.llm.model, "facebook/sam-3d-body-dinov3");
    EXPECT_EQ(cfg.llm.output_file, "body-result");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"video-token"})");

    CommandLineArgs missing_frames{ "Hermit.exe", "videos", "bodies", "--backend", "vllm", "--input-video", "walk.mp4" };
    hermit::Config missing_frames_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_frames.argc(), missing_frames.argv(), missing_frames_cfg),
        hermit::command_line::ParseResult::kSuccess);

}

TEST(ParseCommandLine, configures_koboldcpp_image_edit)
{
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "input.png",
        "--input-images", "reference.jpg", "extra.webp", "--input-mask", "mask.png",
        "--request-json", R"({"prompt":"make it blue"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kEditKcImage);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");

    CommandLineArgs a1111{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "input.png",
        "--http-path", "/sdapi/v1/img2img", "--request-json", R"({"prompt":"make it blue"})" };
    hermit::Config a1111_cfg;
    EXPECT_EQ(hermit::command_line::Parse(a1111.argc(), a1111.argv(), a1111_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(a1111_cfg.llm.api_path, "/sdapi/v1/img2img");
    EXPECT_EQ(cfg.llm.image_file, "input.png");
    EXPECT_EQ(cfg.llm.image_files, (std::vector<std::string>{ "reference.jpg", "extra.webp" }));
    EXPECT_EQ(cfg.llm.image_mask_file, "mask.png");

    CommandLineArgs alias{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "input.png",
        "--http-path", "/images/edits", "--request-json", R"({"prompt":"make it blue"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias.argc(), alias.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/images/edits");

    CommandLineArgs missing_image{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp",
        "--request-json", R"({"prompt":"make it blue"})" };
    hermit::Config missing_image_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_image.argc(), missing_image.argv(), missing_image_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_method{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "input.png",
        "--http-method", "PUT", "--request-json", R"({"prompt":"make it blue"})" };
    hermit::Config invalid_method_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method.argc(), invalid_method.argv(), invalid_method_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_batch_image_upscale_inputs)
{
    CommandLineArgs multiple_images{ "Hermit.exe", "images", "upscale-batch", "--backend", "koboldcpp",
        "--input-images", "first.png", "second.jpg", "--output-file", "upscaled" };
    hermit::Config multiple_images_cfg;
    EXPECT_EQ(hermit::command_line::Parse(multiple_images.argc(), multiple_images.argv(), multiple_images_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(multiple_images_cfg.command_mode, hermit::CommandMode::kUpscaleKcImagesBatch);
    EXPECT_EQ(multiple_images_cfg.llm.backend_name, "koboldcpp");
    EXPECT_TRUE(multiple_images_cfg.llm.image_file.empty());
    EXPECT_EQ(multiple_images_cfg.llm.image_files, (std::vector<std::string>{ "first.png", "second.jpg" }));
    EXPECT_EQ(multiple_images_cfg.llm.output_file, "upscaled");

    CommandLineArgs mixed_images{ "Hermit.exe", "images", "upscale-batch", "--backend", "koboldcpp",
        "--input-image", "first.png", "--input-images", "second.jpg" };
    hermit::Config mixed_images_cfg;
    EXPECT_EQ(hermit::command_line::Parse(mixed_images.argc(), mixed_images.argv(), mixed_images_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(mixed_images_cfg.llm.image_file, "first.png");
    EXPECT_EQ(mixed_images_cfg.llm.image_files, (std::vector<std::string>{ "second.jpg" }));

    CommandLineArgs insufficient_images{ "Hermit.exe", "images", "upscale-batch", "--backend", "koboldcpp",
        "--input-images", "only.png" };
    hermit::Config insufficient_images_cfg;
    EXPECT_EQ(hermit::command_line::Parse(insufficient_images.argc(), insufficient_images.argv(), insufficient_images_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_images{ "Hermit.exe", "images", "upscale-batch", "--backend", "koboldcpp" };
    hermit::Config missing_images_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_images.argc(), missing_images.argv(), missing_images_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_action{ "Hermit.exe", "images", "upscale", "--backend", "koboldcpp",
        "--input-image", "first.png", "--input-images", "second.jpg" };
    hermit::Config unsupported_action_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_action.argc(), unsupported_action.argv(), unsupported_action_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_backend{ "Hermit.exe", "images", "upscale-batch", "--backend", "vllm",
        "--input-images", "first.png", "second.png" };
    hermit::Config unsupported_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_backend.argc(), unsupported_backend.argv(), unsupported_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config batch_ini_cfg;
    const auto batch_ini_options{ hermit::command_line::MakeOptionsDescription(batch_ini_cfg, "images", "upscale-batch", "koboldcpp") };
    boost::program_options::variables_map batch_ini_values;
    std::istringstream batch_ini{ "input-images=first.png\ninput-images=second.jpg\n" };
    hermit::command_line::ParseConfigStream(batch_ini_options, batch_ini, batch_ini_values);
    boost::program_options::notify(batch_ini_values);
    EXPECT_EQ(batch_ini_cfg.llm.image_files, (std::vector<std::string>{ "first.png", "second.jpg" }));

    hermit::Config single_upscale_ini_cfg;
    const auto single_upscale_ini_options{ hermit::command_line::MakeOptionsDescription(single_upscale_ini_cfg, "images", "upscale", "koboldcpp") };
    boost::program_options::variables_map single_upscale_ini_values;
    std::istringstream single_upscale_ini{ "input-images=second.jpg\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(single_upscale_ini_options, single_upscale_ini,
        single_upscale_ini_values), boost::program_options::unknown_option);
}

TEST(ParseCommandLine, configures_tg_health_check)
{
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "text-generation-webui",
        "--http-headers", R"({"X-Proxy-Token":"health"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckTgHealth);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"health"})");
    CommandLineArgs unsupported{ "Hermit.exe", "health", "check", "--backend", "koboldcpp" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_health_check)
{
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "ollama" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckOllamaHealth);
    EXPECT_EQ(cfg.llm.backend_name, "ollama");
    EXPECT_EQ(cfg.backend_connection.port, "11434");
    CommandLineArgs proxy_headers{ "Hermit.exe", "health", "check", "--backend", "ollama",
        "--http-headers", R"({"X-Proxy-Token":"health"})" };
    hermit::Config proxy_headers_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(proxy_headers.argc(), proxy_headers.argv(), proxy_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(proxy_headers_cfg.http_headers, R"({"X-Proxy-Token":"health"})");
    CommandLineArgs unused_api_key{ "Hermit.exe", "health", "check", "--backend", "ollama", "--api-key", "unused-token" };
    hermit::Config unused_api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unused_api_key.argc(), unused_api_key.argv(), unused_api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs head_args{ "Hermit.exe", "health", "check", "--backend", "ollama", "--http-method", "HEAD" };
    hermit::Config head_cfg;
    EXPECT_EQ(hermit::command_line::Parse(head_args.argc(), head_args.argv(), head_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(head_cfg.llm.api_method, "HEAD");
    CommandLineArgs invalid_method_args{ "Hermit.exe", "health", "check", "--backend", "ollama", "--http-method", "POST" };
    hermit::Config invalid_method_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method_args.argc(), invalid_method_args.argv(), invalid_method_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported_method_scope{ "Hermit.exe", "health", "check", "--backend", "llama-cpp", "--http-method", "HEAD" };
    hermit::Config unsupported_method_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_method_scope.argc(), unsupported_method_scope.argv(), unsupported_method_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "health", "ready", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_liveness_and_readiness_checks)
{
    for (const auto& [action, expected_port] : std::vector<std::pair<std::string, std::string>>{
        { "check", "8000" }, { "ready", "8000" } })
    {
        CommandLineArgs args{ "Hermit.exe", "health", action, "--backend", "vllm",
            "--http-headers", R"({"X-Proxy-Token":"health"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckVllmHealth);
        EXPECT_EQ(cfg.llm.backend_name, "vllm");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.backend_connection.port, expected_port);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"health"})");

        CommandLineArgs unused_api_key{ "Hermit.exe", "health", action, "--backend", "vllm", "--api-key", "unused-token" };
        hermit::Config unused_api_key_cfg;
        EXPECT_EQ(hermit::command_line::Parse(unused_api_key.argc(), unused_api_key.argv(), unused_api_key_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
    CommandLineArgs readiness_timeout{ "Hermit.exe", "health", "ready", "--backend", "vllm",
        "--vllm-server-health-timeout-seconds", "12.5" };
    hermit::Config readiness_timeout_cfg;
    EXPECT_EQ(hermit::command_line::Parse(readiness_timeout.argc(), readiness_timeout.argv(), readiness_timeout_cfg),
        hermit::command_line::ParseResult::kSuccess);
    ASSERT_TRUE(readiness_timeout_cfg.vllm.health_timeout_s.has_value());
    EXPECT_DOUBLE_EQ(*readiness_timeout_cfg.vllm.health_timeout_s, 12.5);

    for (const std::string invalid_timeout : { "0", "-1", "inf", "nan" })
    {
        CommandLineArgs invalid_timeout_args{ "Hermit.exe", "health", "ready", "--backend", "vllm",
            "--vllm-server-health-timeout-seconds", invalid_timeout };
        hermit::Config invalid_timeout_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_timeout_args.argc(), invalid_timeout_args.argv(), invalid_timeout_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << invalid_timeout;
    }
    CommandLineArgs liveness_timeout{ "Hermit.exe", "health", "check", "--backend", "vllm",
        "--vllm-server-health-timeout-seconds", "10" };
    hermit::Config liveness_timeout_cfg;
    EXPECT_EQ(hermit::command_line::Parse(liveness_timeout.argc(), liveness_timeout.argv(), liveness_timeout_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "health", "ready", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_health_check)
{
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "llama-cpp",
        "--http-headers", R"({"X-Proxy-Token":"health"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckLlamaCppHealth);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.llm.api_path, "/health");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"health"})");
    CommandLineArgs versioned{ "Hermit.exe", "health", "check", "--backend", "llama-cpp", "--http-path", "/v1/health" };
    hermit::Config versioned_cfg;
    EXPECT_EQ(hermit::command_line::Parse(versioned.argc(), versioned.argv(), versioned_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(versioned_cfg.llm.api_path, "/v1/health");
    CommandLineArgs invalid_path{ "Hermit.exe", "health", "check", "--backend", "llama-cpp", "--http-path", "/ready" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "health", "ready", "--backend", "llama-cpp" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_native_completion)
{
    CommandLineArgs args{ "Hermit.exe", "completion", "create", "--backend", "llama-cpp",
        "--request-json", R"({"prompt":"hello","stream":true})", "--llama-cpp-conversation-id", "session-1" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppCompletion);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.llama_cpp.conversation_id, "session-1");
    CommandLineArgs alias_args{ "Hermit.exe", "completion", "create", "--backend", "llama-cpp",
        "--http-path", "/completions", "--request-json", R"({"prompt":"hello"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_args.argc(), alias_args.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/completions");
    CommandLineArgs invalid_path{ "Hermit.exe", "completion", "create", "--backend", "llama-cpp",
        "--http-path", "/v1/completions", "--request-json", R"({"prompt":"hello"})" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "completion", "create", "--backend", "vllm",
        "--request-json", R"({"prompt":"hello"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_infill)
{
    CommandLineArgs args{ "Hermit.exe", "infill", "complete", "--backend", "llama-cpp",
        "--request-json", R"({"input_prefix":"return ","input_suffix":";"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppInfill);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.backend_connection.port, "9931");

    CommandLineArgs missing_options{ "Hermit.exe", "infill", "complete", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "infill", "complete", "--backend", "ollama",
        "--request-json", R"({"input_prefix":"return ","input_suffix":";"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_speech)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp",
        "--request-json", R"({"input":"Hello"})", "--output-file", "hello.wav", "--http-headers", R"({"X-Proxy-Token":"tts"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppSpeech);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.llm.output_file, "hello.wav");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"tts"})");

    CommandLineArgs unversioned_alias{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp",
        "--http-path", "/audio/speech", "--request-json", R"({"input":"Hello"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unversioned_alias.argc(), unversioned_alias.argv(), alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/audio/speech");

    CommandLineArgs transcription{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--request-body-file", "transcription.multipart", "--request-content-type", "multipart/form-data; boundary=HermitBoundary" };
    hermit::Config transcription_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(transcription.argc(), transcription.argv(), transcription_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(transcription_cfg.command_mode, hermit::CommandMode::kCreateLlamaCppTranscription);
    EXPECT_EQ(transcription_cfg.llm.api_body_file, "transcription.multipart");
    EXPECT_EQ(transcription_cfg.llm.api_content_type, "multipart/form-data; boundary=HermitBoundary");

    CommandLineArgs unused_audio_file{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--input-audio", "transcription.wav", "--request-body-file", "transcription.multipart",
        "--request-content-type", "multipart/form-data; boundary=HermitBoundary" };
    hermit::Config unused_audio_file_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(unused_audio_file.argc(), unused_audio_file.argv(), unused_audio_file_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs json_transcription{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--request-json", R"({"file":"transcription.wav"})" };
    hermit::Config json_transcription_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(json_transcription.argc(), json_transcription.argv(), json_transcription_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs native_tts{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp", "--http-path", "/tts",
        "--request-json", R"({"prompt":"Hello"})" };
    hermit::Config native_tts_cfg;
    EXPECT_EQ(hermit::command_line::Parse(native_tts.argc(), native_tts.argv(), native_tts_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(native_tts_cfg.llm.api_path, "/tts");

    CommandLineArgs native_tts_multipart{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp", "--http-path", "/tts",
        "--request-body-file", "speaker-form.bin", "--request-content-type", "multipart/form-data; boundary=HermitBoundary" };
    hermit::Config native_tts_multipart_cfg;
    EXPECT_EQ(hermit::command_line::Parse(native_tts_multipart.argc(), native_tts_multipart.argv(), native_tts_multipart_cfg),
        hermit::command_line::ParseResult::kSuccess);

    CommandLineArgs native_tts_multipart_model{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp", "--http-path", "/tts",
        "--request-body-file", "speaker-form.bin", "--request-content-type", "multipart/form-data; boundary=HermitBoundary",
        "--model", "tts-model" };
    hermit::Config native_tts_multipart_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(native_tts_multipart_model.argc(), native_tts_multipart_model.argv(), native_tts_multipart_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_speech_path{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp",
        "--http-path", "/not-tts", "--request-json", R"({"input":"Hello"})" };
    hermit::Config unsupported_speech_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_speech_path.argc(), unsupported_speech_path.argv(), unsupported_speech_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_options{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs ollama{ "Hermit.exe", "speech", "create", "--backend", "ollama",
        "--request-json", R"({"model":"tts-model","input":"Hello"})", "--http-headers", R"({"X-Proxy-Token":"tts"})" };
    hermit::Config ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama.argc(), ollama.argv(), ollama_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_cfg.command_mode, hermit::CommandMode::kCreateOllamaSpeech);
    EXPECT_EQ(ollama_cfg.backend_connection.port, "11434");
    EXPECT_EQ(ollama_cfg.http_headers, R"({"X-Proxy-Token":"tts"})");

    CommandLineArgs ollama_native{ "Hermit.exe", "speech", "create", "--backend", "ollama", "--http-path", "/tts",
        "--request-json", R"({"model":"tts-model","input":"Hello"})" };
    hermit::Config ollama_native_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_native.argc(), ollama_native.argv(), ollama_native_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_speech)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "vllm", "--model", "tts-model",
        "--request-json", R"({"input":"Hello","voice":"vivian"})", "--output-file", "speech.wav",
        "--http-headers", R"({"X-Proxy-Token":"tts"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmOmniSpeech);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "tts-model");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"tts"})");

    CommandLineArgs batch_args{ "Hermit.exe", "speech", "batch", "--backend", "vllm",
        "--request-json", R"({"items":[{"input":"Hello"}]})", "--output-file", "speech",
        "--http-headers", R"({"X-Proxy-Token":"batch"})" };
    hermit::Config batch_cfg;
    EXPECT_EQ(hermit::command_line::Parse(batch_args.argc(), batch_args.argv(), batch_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(batch_cfg.command_mode, hermit::CommandMode::kCreateVllmOmniSpeechBatch);
    EXPECT_EQ(batch_cfg.http_headers, R"({"X-Proxy-Token":"batch"})");

}

TEST(ParseCommandLine, configures_vllm_omni_audio_generation)
{
    CommandLineArgs args{ "Hermit.exe", "audio", "generate", "--backend", "vllm", "--model", "stable-audio",
        "--request-json", R"({"input":"Ocean waves","audio_length":5})", "--output-file", "waves",
        "--http-headers", R"({"X-Proxy-Token":"audio"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGenerateVllmOmniAudio);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "stable-audio");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"audio"})");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.output_file, "waves");

    CommandLineArgs missing_request{ "Hermit.exe", "audio", "generate", "--backend", "vllm" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_request.argc(), missing_request.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_backend{ "Hermit.exe", "audio", "generate", "--backend", "ollama",
        "--request-json", R"({"input":"Ocean waves"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_backend.argc(), unsupported_backend.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_speech_batch)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "batch", "--backend", "vllm", "--model", "tts-model",
        "--request-json", R"({"items":[{"input":"first"},{"input":"second"}]})", "--output-file", "batch" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmOmniSpeechBatch);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "tts-model");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.output_file, "batch");

    CommandLineArgs missing_body{ "Hermit.exe", "speech", "batch", "--backend", "vllm" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_body.argc(), missing_body.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs wrong_backend{ "Hermit.exe", "speech", "batch", "--backend", "ollama", "--request-json", R"({"items":[{"input":"hello"}]})" };
    hermit::Config wrong_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend.argc(), wrong_backend.argv(), wrong_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_streaming_speech)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "stream", "--backend", "vllm", "--model", "tts-model",
        "--prompt", "Hello there.", "--request-json", R"({"voice":"vivian","response_format":"pcm"})",
        "--output-file", "speech.pcm" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmOmniSpeechStream);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.prompt, "Hello there.");
    EXPECT_EQ(cfg.llm.model, "tts-model");
    EXPECT_EQ(cfg.backend_connection.port, "8000");

    CommandLineArgs prompt_file{ "Hermit.exe", "speech", "stream", "--backend", "vllm", "--prompt-file", "input.txt" };
    hermit::Config prompt_file_cfg;
    EXPECT_EQ(hermit::command_line::Parse(prompt_file.argc(), prompt_file.argv(), prompt_file_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(prompt_file_cfg.llm.prompt_file, "input.txt");
    {
        hermit::Config ini_cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "speech", "stream", "vllm") };
        std::istringstream ini{ "prompt-file=input.txt\n" };
        boost::program_options::variables_map values;
        hermit::command_line::ParseConfigStream(options, ini, values);
        boost::program_options::notify(values);
        EXPECT_EQ(ini_cfg.llm.prompt_file, "input.txt");
    }
    {
        hermit::Config ini_cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "speech", "stream", "llama-cpp") };
        boost::program_options::variables_map values;
        std::istringstream ini{ "prompt-file=input.txt\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, ini, values),
            boost::program_options::unknown_option);
    }
    CommandLineArgs no_text{ "Hermit.exe", "speech", "stream", "--backend", "vllm" };
    hermit::Config no_text_cfg;
    EXPECT_EQ(hermit::command_line::Parse(no_text.argc(), no_text.argv(), no_text_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_voice_listing)
{
    CommandLineArgs args{ "Hermit.exe", "voices", "list", "--backend", "vllm", "--http-headers",
        R"({"X-Proxy-Token":"vllm-voice"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListVllmOmniVoices);
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"vllm-voice"})");
}

TEST(ParseCommandLine, configures_vllm_omni_voice_upload_and_delete)
{
    CommandLineArgs upload{ "Hermit.exe", "voices", "upload", "--backend", "vllm", "--input-audio", "sample.wav",
        "--voice-name", "custom_voice", "--consent-record-id", "consent-1", "--voice-reference-text", "hello",
        "--voice-description", "warm voice", "--replace-voice", "--http-headers", R"({"X-Proxy-Token":"vllm-voice"})" };
    hermit::Config upload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(upload.argc(), upload.argv(), upload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(upload_cfg.command_mode, hermit::CommandMode::kUploadVllmOmniVoice);
    EXPECT_TRUE(upload_cfg.vllm_omni_voice.replace_existing);
    EXPECT_EQ(upload_cfg.vllm_omni_voice.reference_text, "hello");
    EXPECT_EQ(upload_cfg.http_headers, R"({"X-Proxy-Token":"vllm-voice"})");

    CommandLineArgs deletion{ "Hermit.exe", "voices", "delete", "--backend", "vllm", "--voice-name", "custom_voice",
        "--http-headers", R"({"X-Proxy-Token":"vllm-voice"})" };
    hermit::Config delete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(deletion.argc(), deletion.argv(), delete_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(delete_cfg.command_mode, hermit::CommandMode::kDeleteVllmOmniVoice);
    EXPECT_EQ(delete_cfg.http_headers, R"({"X-Proxy-Token":"vllm-voice"})");

    CommandLineArgs irrelevant{ "Hermit.exe", "voices", "list", "--backend", "vllm", "--voice-name", "ignored" };
    hermit::Config irrelevant_cfg;
    EXPECT_EQ(hermit::command_line::Parse(irrelevant.argc(), irrelevant.argv(), irrelevant_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_transcription)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--request-body-file", "audio-form.bin", "--request-content-type", "multipart/form-data; boundary=hermit" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppTranscription);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.backend_connection.port, "9931");
    EXPECT_EQ(cfg.llm.api_body_file, "audio-form.bin");

    CommandLineArgs alias{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--http-path", "/audio/transcriptions", "--request-body-file", "audio-form.bin",
        "--request-content-type", "multipart/form-data; boundary=hermit" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias.argc(), alias.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/audio/transcriptions");

    CommandLineArgs invalid_path{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--http-path", "/v1/audio/speech", "--request-body-file", "audio-form.bin",
        "--request-content-type", "multipart/form-data; boundary=hermit" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_body{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--request-content-type", "multipart/form-data; boundary=hermit" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_body.argc(), missing_body.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "speech", "transcribe", "--backend", "ollama",
        "--request-body-file", "audio-form.bin", "--request-content-type", "multipart/form-data; boundary=hermit" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_audio_transcription_and_translation)
{
    CommandLineArgs transcription{ "Hermit.exe", "speech", "transcribe", "--backend", "vllm",
        "--input-audio", "input.wav", "--model", "asr-model", "--request-json", R"({"language":"en"})",
        "--http-headers", R"({"X-Proxy-Token":"speech"})" };
    hermit::Config transcription_cfg;
    EXPECT_EQ(hermit::command_line::Parse(transcription.argc(), transcription.argv(), transcription_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(transcription_cfg.command_mode, hermit::CommandMode::kTranscribeVllmAudio);
    EXPECT_EQ(transcription_cfg.http_headers, R"({"X-Proxy-Token":"speech"})");
    EXPECT_EQ(transcription_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(transcription_cfg.backend_connection.port, "8000");

    CommandLineArgs fixed_route{ "Hermit.exe", "speech", "transcribe", "--backend", "vllm",
        "--input-audio", "input.wav", "--model", "asr-model", "--http-path", "/v1/audio/transcriptions" };
    hermit::Config fixed_route_cfg;
    EXPECT_EQ(hermit::command_line::Parse(fixed_route.argc(), fixed_route.argv(), fixed_route_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs translation{ "Hermit.exe", "speech", "translate", "--backend", "vllm",
        "--input-audio", "input.mp3", "--model", "translation-model" };
    hermit::Config translation_cfg;
    EXPECT_EQ(hermit::command_line::Parse(translation.argc(), translation.argv(), translation_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(translation_cfg.command_mode, hermit::CommandMode::kTranslateVllmAudio);

    CommandLineArgs missing_model{ "Hermit.exe", "speech", "transcribe", "--backend", "vllm", "--input-audio", "input.wav" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs wrong_route{ "Hermit.exe", "speech", "translate", "--backend", "vllm",
        "--input-audio", "input.wav", "--model", "translation-model", "--http-path", "/v1/audio/transcriptions" };
    hermit::Config wrong_route_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_route.argc(), wrong_route.argv(), wrong_route_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_textgen_audio_transcription)
{
    CommandLineArgs transcription{ "Hermit.exe", "speech", "transcribe", "--backend", "text-generation-webui",
        "--input-audio", "input.wav", "--request-json", R"({"language":"en"})" };
    hermit::Config transcription_cfg;
    EXPECT_EQ(hermit::command_line::Parse(transcription.argc(), transcription.argv(), transcription_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(transcription_cfg.command_mode, hermit::CommandMode::kTranscribeTgAudio);
    EXPECT_EQ(transcription_cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(transcription_cfg.backend_connection.port, "5000");
    EXPECT_TRUE(transcription_cfg.llm.model.empty());

    CommandLineArgs wrong_route{ "Hermit.exe", "speech", "transcribe", "--backend", "text-generation-webui",
        "--input-audio", "input.wav", "--http-path", "/v1/audio/translations" };
    hermit::Config wrong_route_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_route.argc(), wrong_route.argv(), wrong_route_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs fixed_route{ "Hermit.exe", "speech", "transcribe", "--backend", "text-generation-webui",
        "--input-audio", "input.wav", "--http-path", "/v1/audio/transcriptions" };
    hermit::Config fixed_route_cfg;
    EXPECT_EQ(hermit::command_line::Parse(fixed_route.argc(), fixed_route.argv(), fixed_route_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_audio{ "Hermit.exe", "speech", "transcribe", "--backend", "text-generation-webui" };
    hermit::Config missing_audio_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_audio.argc(), missing_audio.argv(), missing_audio_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_audio_transcription_and_translation)
{
    CommandLineArgs transcription{ "Hermit.exe", "speech", "transcribe", "--backend", "ollama",
        "--input-audio", "input.wav", "--model", "asr-model", "--request-json", R"({"language":"ja"})" };
    hermit::Config transcription_cfg;
    EXPECT_EQ(hermit::command_line::Parse(transcription.argc(), transcription.argv(), transcription_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(transcription_cfg.command_mode, hermit::CommandMode::kTranscribeOllamaAudio);
    EXPECT_EQ(transcription_cfg.backend_connection.port, "11434");

    CommandLineArgs translation{ "Hermit.exe", "speech", "translate", "--backend", "ollama",
        "--input-audio", "input.wav", "--model", "asr-model", "--request-json", R"({"to_language":"ja"})" };
    hermit::Config translation_cfg;
    EXPECT_EQ(hermit::command_line::Parse(translation.argc(), translation.argv(), translation_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(translation_cfg.command_mode, hermit::CommandMode::kTranslateOllamaAudio);

    CommandLineArgs wrong_route{ "Hermit.exe", "speech", "translate", "--backend", "ollama",
        "--input-audio", "input.wav", "--model", "asr-model", "--http-path", "/v1/audio/transcriptions" };
    hermit::Config wrong_route_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_route.argc(), wrong_route.argv(), wrong_route_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs fixed_route{ "Hermit.exe", "speech", "transcribe", "--backend", "ollama",
        "--input-audio", "input.wav", "--model", "asr-model", "--http-path", "/v1/audio/transcriptions" };
    hermit::Config fixed_route_cfg;
    EXPECT_EQ(hermit::command_line::Parse(fixed_route.argc(), fixed_route.argv(), fixed_route_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_realtime_transcription)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "llama-cpp",
        "--input-audio", "speech.pcm", "--llama-cpp-realtime-sample-rate", "16000" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTranscribeLlamaCppRealtime);
    EXPECT_EQ(cfg.llama_cpp.realtime_sample_rate, 16000);

    CommandLineArgs unused_model{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "llama-cpp",
        "--input-audio", "speech.pcm", "--llama-cpp-realtime-sample-rate", "16000", "--model", "unused" };
    hermit::Config unused_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unused_model.argc(), unused_model.argv(), unused_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_rate{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "llama-cpp",
        "--input-audio", "speech.pcm" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_rate.argc(), missing_rate.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_rate{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "llama-cpp",
        "--input-audio", "speech.pcm", "--llama-cpp-realtime-sample-rate", "7999" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_rate.argc(), invalid_rate.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs vllm_args{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "vllm",
        "--input-audio", "speech.pcm", "--model", "realtime-asr" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kTranscribeVllmRealtime);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.backend_connection.port, "8000");

    CommandLineArgs explicit_vllm_rate{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "vllm",
        "--input-audio", "speech.pcm", "--model", "realtime-asr", "--llama-cpp-realtime-sample-rate", "16000" };
    hermit::Config explicit_vllm_rate_cfg;
    EXPECT_EQ(hermit::command_line::Parse(explicit_vllm_rate.argc(), explicit_vllm_rate.argv(), explicit_vllm_rate_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(explicit_vllm_rate_cfg.llama_cpp.realtime_sample_rate, 16000);

    CommandLineArgs missing_vllm_model{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "vllm",
        "--input-audio", "speech.pcm" };
    hermit::Config missing_vllm_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_vllm_model.argc(), missing_vllm_model.argv(), missing_vllm_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_vllm_rate{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "vllm",
        "--input-audio", "speech.pcm", "--model", "realtime-asr", "--llama-cpp-realtime-sample-rate", "24000" };
    hermit::Config invalid_vllm_rate_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_vllm_rate.argc(), invalid_vllm_rate.argv(), invalid_vllm_rate_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_chat_control)
{
    CommandLineArgs args{ "Hermit.exe", "chat-control", "reasoning-end", "--backend", "llama-cpp",
        "--request-json", R"({"id":"chatcmpl-123","action":"reasoning_end"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppChatControl);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.backend_connection.port, "9931");

    CommandLineArgs missing_options{ "Hermit.exe", "chat-control", "reasoning-end", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "chat-control", "reasoning-end", "--backend", "vllm",
        "--request-json", R"({"id":"chatcmpl-123","action":"reasoning_end"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_duplex_session)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
        "--request-json", R"({"modalities":["audio","text"]})",
        "--websocket-send", R"({"type":"input_audio_buffer.append","audio":"AQID"})",
        R"({"type":"input_audio_buffer.commit"})", "--vllm-omni-duplex-response-count", "2",
        "--http-headers", R"({"X-Trace":"duplex"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmOmniDuplexSession);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.model, "minicpm-o");
    EXPECT_EQ(cfg.vllm_omni_duplex.response_count, 2);
    EXPECT_EQ(cfg.timeout_request, 600U);
    ASSERT_EQ(cfg.llm.api_websocket_messages.size(), 2U);
    EXPECT_EQ(nlohmann::json::parse(cfg.llm.api_websocket_messages.front()).at("type"), "input_audio_buffer.append");

    CommandLineArgs resume_args{ "Hermit.exe", "speech", "duplex", "--backend", "vllm",
        "--vllm-omni-duplex-session-id", "duplex-session-1", "--vllm-omni-duplex-resume-token", "resume-secret",
        "--vllm-omni-duplex-last-server-event-seq", "40" };
    hermit::Config resume_cfg;
    EXPECT_EQ(hermit::command_line::Parse(resume_args.argc(), resume_args.argv(), resume_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(resume_cfg.vllm_omni_duplex.resume_mode);
    EXPECT_EQ(resume_cfg.vllm_omni_duplex.resume_session_id, "duplex-session-1");
    EXPECT_EQ(resume_cfg.vllm_omni_duplex.resume_token, "resume-secret");
    EXPECT_EQ(resume_cfg.vllm_omni_duplex.last_received_server_event_seq, 40U);

    for (const std::vector<std::string> invalid_args : {
        std::vector<std::string>{ "Hermit.exe", "speech", "duplex", "--backend", "vllm",
            "--vllm-omni-duplex-session-id", "duplex-session-1" },
        std::vector<std::string>{ "Hermit.exe", "speech", "duplex", "--backend", "vllm",
            "--vllm-omni-duplex-session-id", "duplex-session-1", "--vllm-omni-duplex-resume-token", "resume-secret" },
        std::vector<std::string>{ "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
            "--request-json", "{}", "--websocket-send", R"({"type":"response.create"})",
            "--vllm-omni-duplex-session-id", "duplex-session-1", "--vllm-omni-duplex-resume-token", "resume-secret",
            "--vllm-omni-duplex-last-server-event-seq", "40" },
        std::vector<std::string>{ "Hermit.exe", "speech", "duplex", "--backend", "vllm",
            "--vllm-omni-duplex-session-id", "duplex-session-1", "--vllm-omni-duplex-resume-token", "resume-secret",
            "--vllm-omni-duplex-last-server-event-seq", "-1" } })
    {
        CommandLineArgs invalid{ invalid_args };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }

    for (const std::vector<std::string> invalid_args : {
        std::vector<std::string>{ "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
            "--websocket-send", R"({"type":"response.create"})" },
        std::vector<std::string>{ "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
            "--request-json", "[]", "--websocket-send", R"({"type":"response.create"})" },
        std::vector<std::string>{ "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
            "--request-json", "{}", "--websocket-send", "[]" },
        std::vector<std::string>{ "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
            "--request-json", "{}", "--websocket-send", R"({"type":"response.create"})", "--vllm-omni-duplex-response-count", "0" } })
    {
        CommandLineArgs invalid{ invalid_args };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
    CommandLineArgs unsupported{ "Hermit.exe", "speech", "duplex", "--backend", "ollama", "--model", "model",
        "--request-json", "{}", "--websocket-send", R"({"type":"response.create"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_omni_openpi_session)
{
    CommandLineArgs args{ "Hermit.exe", "robot-policy", "session", "--backend", "vllm", "--api-key", "openpi-token",
        "--request-json", R"({"requests":[{"observation":{"prompt":"pick up the cup"}},{"endpoint":"reset"}]})",
        "--http-headers", R"({"X-Trace":"openpi"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRunVllmOmniOpenPiSession);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.backend_connection.api_key, "openpi-token");
    EXPECT_EQ(cfg.timeout_request, 600U);

    for (const std::vector<std::string> invalid_args : {
        std::vector<std::string>{ "Hermit.exe", "robot-policy", "session", "--backend", "vllm" },
        std::vector<std::string>{ "Hermit.exe", "robot-policy", "session", "--backend", "vllm", "--request-json", R"({"requests":[]})" },
        std::vector<std::string>{ "Hermit.exe", "robot-policy", "session", "--backend", "ollama", "--request-json", R"({"requests":[{}]})" } })
    {
        CommandLineArgs invalid{ invalid_args };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, configures_llama_cpp_stream_sessions)
{
    CommandLineArgs resume{ "Hermit.exe", "stream-session", "resume", "--backend", "llama-cpp",
        "--llama-cpp-conversation-id", "session-1", "--llama-cpp-stream-offset", "12" };
    hermit::Config resume_cfg;
    EXPECT_EQ(hermit::command_line::Parse(resume.argc(), resume.argv(), resume_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(resume_cfg.command_mode, hermit::CommandMode::kResumeLlamaCppStream);
    EXPECT_EQ(resume_cfg.llama_cpp.conversation_id, "session-1");
    EXPECT_EQ(resume_cfg.llama_cpp.stream_offset, 12);

    CommandLineArgs lookup{ "Hermit.exe", "stream-session", "lookup", "--backend", "llama-cpp",
        "--request-json", R"({"conversation_ids":["session-1"]})" };
    hermit::Config lookup_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lookup.argc(), lookup.argv(), lookup_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lookup_cfg.command_mode, hermit::CommandMode::kLookupLlamaCppStreams);

    CommandLineArgs missing_id{ "Hermit.exe", "stream-session", "cancel", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_id.argc(), missing_id.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_multimodal_chat_media_files)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--generation-mode", "chat-completions",
        "--input-image", "image.png", "--input-audio", "speech.wav", "--input-video", "clip.mp4" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.llm.image_file, "image.png");
    EXPECT_EQ(cfg.llm.audio_file, "speech.wav");
    EXPECT_EQ(cfg.llm.video_file, "clip.mp4");
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.mode, hermit::LlmMode::kChatCompletions);
}

TEST(ParseCommandLine, rejects_multimodal_media_without_chat_completions_mode)
{
    for (const std::string option : { "--input-image", "--input-audio", "--input-video" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "llama-cpp", option, "media.bin" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << option;
    }
}

TEST(ParseCommandLine, enforces_backend_specific_chat_audio_and_video_contracts)
{
    for (const std::string backend : { "text-generation-webui", "lm-studio" })
    {
        for (const std::string option : { "--input-audio", "--input-video" })
        {
            CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
                "--generation-mode", "chat-completions", option, "media.bin" };
            hermit::Config cfg;
            EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << backend << " " << option;
        }
    }

    {
        CommandLineArgs audio_args{ "Hermit.exe", "generate", "--backend", "koboldcpp",
            "--generation-mode", "chat-completions", "--input-audio", "audio.wav" };
        hermit::Config audio_cfg;
        EXPECT_EQ(hermit::command_line::Parse(audio_args.argc(), audio_args.argv(), audio_cfg),
            hermit::command_line::ParseResult::kSuccess);

        CommandLineArgs video_args{ "Hermit.exe", "generate", "--backend", "koboldcpp",
            "--generation-mode", "chat-completions", "--input-video", "clip.mp4" };
        hermit::Config video_cfg;
        EXPECT_EQ(hermit::command_line::Parse(video_args.argc(), video_args.argv(), video_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }

    {
        CommandLineArgs audio_args{ "Hermit.exe", "generate", "--backend", "ollama",
            "--generation-mode", "chat-completions", "--input-audio", "audio.wav" };
        hermit::Config audio_cfg;
        EXPECT_EQ(hermit::command_line::Parse(audio_args.argc(), audio_args.argv(), audio_cfg),
            hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(audio_cfg.llm.chat_completions_target, "/v1/chat/completions");
        EXPECT_EQ(audio_cfg.llm.backend, &audio_cfg.tg);
        EXPECT_TRUE(audio_cfg.tg.openai_compatible);

        CommandLineArgs incompatible_route_args{ "Hermit.exe", "generate", "--backend", "ollama",
            "--generation-mode", "chat-completions", "--chat-completions-target", "/api/chat",
            "--input-audio", "audio.wav" };
        hermit::Config incompatible_route_cfg;
        EXPECT_EQ(hermit::command_line::Parse(incompatible_route_args.argc(), incompatible_route_args.argv(), incompatible_route_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);

        CommandLineArgs video_args{ "Hermit.exe", "generate", "--backend", "ollama",
            "--generation-mode", "chat-completions", "--input-video", "clip.mp4" };
        hermit::Config video_cfg;
        EXPECT_EQ(hermit::command_line::Parse(video_args.argc(), video_args.argv(), video_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }

    for (const std::string backend : { "llama-cpp", "vllm" })
    {
        for (const std::string option : { "--input-audio", "--input-video" })
        {
            CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend,
                "--generation-mode", "chat-completions", option, "media.bin" };
            hermit::Config cfg;
            EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
                hermit::command_line::ParseResult::kSuccess) << backend << " " << option;
        }
    }
}

TEST(ParseCommandLine, configures_vllm_server_version_and_metrics)
{
    for (const std::string action : { "version", "load", "metrics", "kv-event-sources", "tokenizer-info", "info", "ping", "is-scaling-elastic-ep", "fault-tolerance-status", "pause", "resume", "is-paused", "weight-info", "world-size", "is-sleeping", "sleep", "wake-up", "release-kv-cache", "reset-prefix-cache", "reset-mm-cache", "reset-encoder-cache", "checkpoint-prepare", "checkpoint-status", "checkpoint-restore", "start-profile", "stop-profile", "init-weight-transfer", "start-weight-update", "start-draft-weight-update", "update-weights", "finish-weight-update", "set-weight-version", "shutdown-weight-transfer", "abort-requests", "collective-rpc" })
    {
        CommandLineArgs args{ "Hermit.exe", "server", action, "--backend", "vllm", "--http-headers",
            R"({"X-Proxy-Token":"server"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kExecuteVllmServerAction);
        EXPECT_EQ(cfg.llm.backend_name, "vllm");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.backend_connection.port, "8000");
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"server"})");
        if (action == "pause") EXPECT_EQ(cfg.vllm.pause_mode, "abort");
        if (action == "world-size") EXPECT_TRUE(cfg.vllm.world_size_include_dp);
        if (action == "sleep") EXPECT_EQ(cfg.vllm.sleep_level, 1);
        if (action.starts_with("checkpoint-")) EXPECT_EQ(cfg.vllm.checkpoint_mode, "wait");
    }
    CommandLineArgs omni_sleep{ "Hermit.exe", "server", "omni-sleep", "--backend", "vllm", "--request-json",
        R"({"stage_ids":[0,1],"level":2})", "--http-headers", R"({"X-Proxy-Token":"server"})" };
    hermit::Config omni_sleep_cfg;
    EXPECT_EQ(hermit::command_line::Parse(omni_sleep.argc(), omni_sleep.argv(), omni_sleep_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(omni_sleep_cfg.llm.model_action, "omni-sleep");
    EXPECT_EQ(omni_sleep_cfg.llm.api_options, R"({"stage_ids":[0,1],"level":2})");
    EXPECT_EQ(omni_sleep_cfg.http_headers, R"({"X-Proxy-Token":"server"})");
    CommandLineArgs omni_wake_up{ "Hermit.exe", "server", "omni-wake-up", "--backend", "vllm", "--request-json",
        R"({"stage_ids":[0]})", "--http-headers", R"({"X-Proxy-Token":"server"})" };
    hermit::Config omni_wake_up_cfg;
    EXPECT_EQ(hermit::command_line::Parse(omni_wake_up.argc(), omni_wake_up.argv(), omni_wake_up_cfg),
        hermit::command_line::ParseResult::kSuccess);
    for (const std::string action : { "start", "stop" })
    {
        CommandLineArgs process_action{ "Hermit.exe", "server", action, "--executable", "vllm.exe", "--http-headers",
            R"({"X-Proxy-Token":"server"})" };
        hermit::Config process_action_cfg{};
        EXPECT_EQ(hermit::command_line::Parse(process_action.argc(), process_action.argv(), process_action_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << action;
    }
    for (const std::string request : { "", "[]", R"({"stage_ids":[]})", R"({"stage_ids":[-1],"level":1})",
        R"({"stage_ids":[2147483648],"level":1})",
        R"({"stage_ids":[0],"level":0})", R"({"stage_ids":[0],"level":3})", R"({"stage_ids":[0],"level":1,"extra":true})" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "server", "omni-sleep", "--backend", "vllm", "--request-json", request };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << request;
    }
    CommandLineArgs invalid_wake_up{ "Hermit.exe", "server", "omni-wake-up", "--backend", "vllm", "--request-json",
        R"({"stage_ids":[0],"level":1})" };
    hermit::Config invalid_wake_up_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_wake_up.argc(), invalid_wake_up.argv(), invalid_wake_up_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs wrong_scope{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--request-json", R"({"stage_ids":[0]})" };
    hermit::Config wrong_scope_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_scope.argc(), wrong_scope.argv(), wrong_scope_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    const std::vector<std::pair<std::string, std::vector<std::string>>> out_of_scope_options{
        { "vllm-server-pause-mode", { "keep" } },
        { "vllm-server-checkpoint-mode", { "abort" } },
        { "vllm-server-sleep-level", { "2" } },
        { "vllm-server-sleep-mode", { "keep" } },
        { "vllm-server-sleep-reset-connector", { "false" } },
        { "vllm-server-reset-running-requests", {} },
        { "vllm-server-reset-external-cache", {} },
        { "vllm-server-profile-options", { "{}" } },
        { "vllm-server-elastic-ep-options", { "{}" } },
        { "vllm-server-weight-transfer-options", { "{}" } },
        { "vllm-server-collective-rpc-options", { "{}" } },
        { "vllm-server-weight-checker-options", { "{}" } },
        { "vllm-server-wake-up-tags", { "weights" } },
        { "vllm-server-abort-request-ids", { "request-1" } },
        { "vllm-server-world-size-include-data-parallelism", { "false" } }
    };
    for (const auto& [option, values] : out_of_scope_options)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "server", "metrics", "--backend", "vllm", "--" + option };
        arguments.insert(arguments.end(), values.begin(), values.end());
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;

        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", "metrics", "vllm") };
        boost::program_options::variables_map values_map;
        std::ostringstream config_text;
        config_text << option << '=';
        if (values.empty()) config_text << "true";
        else config_text << values.front();
        std::istringstream config_stream{ config_text.str() };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config_stream, values_map),
            boost::program_options::unknown_option) << option;
    }
    CommandLineArgs release_connector{ "Hermit.exe", "server", "release-kv-cache", "--backend", "vllm",
        "--vllm-server-sleep-reset-connector", "false" };
    hermit::Config release_connector_cfg;
    EXPECT_EQ(hermit::command_line::Parse(release_connector.argc(), release_connector.argv(), release_connector_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(release_connector_cfg.vllm.sleep_reset_connector);
    CommandLineArgs checkpoint_abort{ "Hermit.exe", "server", "checkpoint-prepare", "--backend", "vllm", "--vllm-server-checkpoint-mode", "abort" };
    hermit::Config checkpoint_abort_cfg;
    EXPECT_EQ(hermit::command_line::Parse(checkpoint_abort.argc(), checkpoint_abort.argv(), checkpoint_abort_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(checkpoint_abort_cfg.vllm.checkpoint_mode, "abort");
    CommandLineArgs ping_post{ "Hermit.exe", "server", "ping", "--backend", "vllm", "--http-method", "POST" };
    hermit::Config ping_post_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ping_post.argc(), ping_post.argv(), ping_post_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ping_post_cfg.llm.api_method, "POST");
    CommandLineArgs sagemaker_invocations{ "Hermit.exe", "server", "invocations", "--backend", "vllm", "--request-json",
        R"({"prompt":"hello"})", "--http-headers", R"({"X-Proxy-Token":"server"})" };
    hermit::Config sagemaker_invocations_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sagemaker_invocations.argc(), sagemaker_invocations.argv(), sagemaker_invocations_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sagemaker_invocations_cfg.http_headers, R"({"X-Proxy-Token":"server"})");
    CommandLineArgs run_stage{ "Hermit.exe", "server", "run", "--backend", "vllm", "--request-json",
        R"({"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1})", "--http-headers", R"({"X-Proxy-Token":"server"})" };
    hermit::Config run_stage_cfg;
    EXPECT_EQ(hermit::command_line::Parse(run_stage.argc(), run_stage.argv(), run_stage_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(run_stage_cfg.llm.model_action, "run");
    EXPECT_EQ(run_stage_cfg.http_headers, R"({"X-Proxy-Token":"server"})");
    for (const std::string request : { "", "[]", R"({"prompt":"missing stage_input"})",
        R"({"stage_input":[]})", R"({"stage_input":{},"replica_id":-1})", R"({"stage_input":{},"replica_id":1.5})" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "server", "run", "--backend", "vllm", "--request-json", request };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << request;
    }
    CommandLineArgs missing_run_body{ "Hermit.exe", "server", "run", "--backend", "vllm" };
    hermit::Config missing_run_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_run_body.argc(), missing_run_body.argv(), missing_run_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs fault_tolerance_apply{ "Hermit.exe", "server", "fault-tolerance-apply", "--backend", "vllm", "--request-json",
        R"({"instruction":"retry","request_id":"recovery-1"})", "--http-headers", R"({"X-Proxy-Token":"server"})" };
    hermit::Config fault_tolerance_apply_cfg;
    EXPECT_EQ(hermit::command_line::Parse(fault_tolerance_apply.argc(), fault_tolerance_apply.argv(), fault_tolerance_apply_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(fault_tolerance_apply_cfg.llm.model_action, "fault-tolerance-apply");
    EXPECT_EQ(fault_tolerance_apply_cfg.http_headers, R"({"X-Proxy-Token":"server"})");
    CommandLineArgs missing_fault_tolerance_body{ "Hermit.exe", "server", "fault-tolerance-apply", "--backend", "vllm" };
    hermit::Config missing_fault_tolerance_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_fault_tolerance_body.argc(), missing_fault_tolerance_body.argv(), missing_fault_tolerance_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs elastic_ep_scale{ "Hermit.exe", "server", "scale-elastic-ep", "--backend", "vllm",
        "--vllm-server-elastic-ep-options", R"({"new_data_parallel_size":4})" };
    hermit::Config elastic_ep_scale_cfg;
    EXPECT_EQ(hermit::command_line::Parse(elastic_ep_scale.argc(), elastic_ep_scale.argv(), elastic_ep_scale_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(elastic_ep_scale_cfg.vllm.elastic_ep_options, R"({"new_data_parallel_size":4})");
    CommandLineArgs weight_checker{ "Hermit.exe", "server", "weight-checker", "--backend", "vllm",
        "--vllm-server-weight-checker-options", R"({"action":"checksum"})" };
    hermit::Config weight_checker_cfg;
    EXPECT_EQ(hermit::command_line::Parse(weight_checker.argc(), weight_checker.argv(), weight_checker_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(weight_checker_cfg.vllm.weight_checker_options, R"({"action":"checksum"})");
    CommandLineArgs keep_pause{ "Hermit.exe", "server", "pause", "--backend", "vllm", "--vllm-server-pause-mode", "keep" };
    hermit::Config keep_pause_cfg;
    EXPECT_EQ(hermit::command_line::Parse(keep_pause.argc(), keep_pause.argv(), keep_pause_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(keep_pause_cfg.vllm.pause_mode, "keep");
    CommandLineArgs exclude_dp{ "Hermit.exe", "server", "world-size", "--backend", "vllm", "--vllm-server-world-size-include-data-parallelism", "false" };
    hermit::Config exclude_dp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(exclude_dp.argc(), exclude_dp.argv(), exclude_dp_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(exclude_dp_cfg.vllm.world_size_include_dp);
    CommandLineArgs level_two_sleep{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--vllm-server-sleep-level", "2",
        "--vllm-server-sleep-mode", "keep", "--vllm-server-sleep-reset-connector", "false" };
    hermit::Config level_two_sleep_cfg;
    EXPECT_EQ(hermit::command_line::Parse(level_two_sleep.argc(), level_two_sleep.argv(), level_two_sleep_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(level_two_sleep_cfg.vllm.sleep_level, 2);
    EXPECT_EQ(level_two_sleep_cfg.vllm.sleep_mode, "keep");
    EXPECT_FALSE(level_two_sleep_cfg.vllm.sleep_reset_connector);
    CommandLineArgs partial_wake{ "Hermit.exe", "server", "wake-up", "--backend", "vllm", "--vllm-server-wake-up-tags", "weights", "kv_cache" };
    hermit::Config partial_wake_cfg;
    EXPECT_EQ(hermit::command_line::Parse(partial_wake.argc(), partial_wake.argv(), partial_wake_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(partial_wake_cfg.vllm.wake_up_tags, (std::vector<std::string>{ "weights", "kv_cache" }));
    CommandLineArgs reset_cache{ "Hermit.exe", "server", "reset-prefix-cache", "--backend", "vllm",
        "--vllm-server-reset-running-requests", "--vllm-server-reset-external-cache" };
    hermit::Config reset_cache_cfg;
    EXPECT_EQ(hermit::command_line::Parse(reset_cache.argc(), reset_cache.argv(), reset_cache_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(reset_cache_cfg.vllm.reset_running_requests);
    EXPECT_TRUE(reset_cache_cfg.vllm.reset_external_cache);
    CommandLineArgs profile{ "Hermit.exe", "server", "start-profile", "--backend", "vllm",
        "--vllm-server-profile-options", R"({"profiler_kwargs":{"with_stack":true}})" };
    hermit::Config profile_cfg;
    EXPECT_EQ(hermit::command_line::Parse(profile.argc(), profile.argv(), profile_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(profile_cfg.vllm.profile_options, R"({"profiler_kwargs":{"with_stack":true}})");
    CommandLineArgs transfer{ "Hermit.exe", "server", "update-weights", "--backend", "vllm",
        "--vllm-server-weight-transfer-options", R"({"update_info":{}})" };
    hermit::Config transfer_cfg;
    EXPECT_EQ(hermit::command_line::Parse(transfer.argc(), transfer.argv(), transfer_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(transfer_cfg.vllm.weight_transfer_options, R"({"update_info":{}})");
    CommandLineArgs collective_rpc{ "Hermit.exe", "server", "collective-rpc", "--backend", "vllm", "--vllm-server-collective-rpc-options",
        R"({"method":"get_cache_block_count","args":[],"kwargs":{}})" };
    hermit::Config collective_rpc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(collective_rpc.argc(), collective_rpc.argv(), collective_rpc_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(collective_rpc_cfg.vllm.collective_rpc_options, R"({"method":"get_cache_block_count","args":[],"kwargs":{}})");
    CommandLineArgs abort_ids{ "Hermit.exe", "server", "abort-requests", "--backend", "vllm", "--vllm-server-abort-request-ids", "req-1", "req-2" };
    hermit::Config abort_ids_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_ids.argc(), abort_ids.argv(), abort_ids_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_ids_cfg.vllm.abort_request_ids, (std::vector<std::string>{ "req-1", "req-2" }));
    CommandLineArgs abort_token_ids{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--api-key", "test-token", "--vllm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_ids_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_ids.argc(), abort_token_ids.argv(), abort_token_ids_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_token_ids_cfg.llm.model_action, "abort-token-requests");
    CommandLineArgs abort_token_alias{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--http-path", "/abort_requests", "--vllm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_alias.argc(), abort_token_alias.argv(), abort_token_alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_token_alias_cfg.llm.api_path, "/abort_requests");
    CommandLineArgs abort_token_alias_with_key{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--http-path", "/abort_requests", "--api-key", "unused-token", "--vllm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_alias_with_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_alias_with_key.argc(), abort_token_alias_with_key.argv(), abort_token_alias_with_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs abort_token_invalid_path{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--http-path", "/abort_requests/extra", "--vllm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_invalid_path.argc(), abort_token_invalid_path.argv(), abort_token_invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs abort_token_without_ids{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm" };
    hermit::Config abort_token_without_ids_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_without_ids.argc(), abort_token_without_ids.argv(), abort_token_without_ids_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs abort_token_empty_id{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--vllm-server-abort-request-ids", "" };
    hermit::Config abort_token_empty_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_empty_id.argc(), abort_token_empty_id.argv(), abort_token_empty_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_pause_mode{ "Hermit.exe", "server", "pause", "--backend", "vllm", "--vllm-server-pause-mode", "discard" };
    hermit::Config invalid_pause_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_pause_mode.argc(), invalid_pause_mode.argv(), invalid_pause_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_sleep_level{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--vllm-server-sleep-level", "3" };
    hermit::Config invalid_sleep_level_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_sleep_level.argc(), invalid_sleep_level.argv(), invalid_sleep_level_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_wake_tag{ "Hermit.exe", "server", "wake-up", "--backend", "vllm", "--vllm-server-wake-up-tags", "unknown" };
    hermit::Config invalid_wake_tag_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_wake_tag.argc(), invalid_wake_tag.argv(), invalid_wake_tag_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "server", "metrics", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_api_key_for_vllm_sagemaker_and_elastic_actions)
{
    const std::vector<std::vector<std::string>> arguments{
        { "Hermit.exe", "server", "ping", "--backend", "vllm", "--api-key", "unused-token" },
        { "Hermit.exe", "server", "invocations", "--backend", "vllm", "--request-json", R"({"prompt":"hello"})",
            "--api-key", "unused-token" },
        { "Hermit.exe", "server", "scale-elastic-ep", "--backend", "vllm", "--vllm-server-elastic-ep-options", "{}",
            "--api-key", "unused-token" },
        { "Hermit.exe", "server", "is-scaling-elastic-ep", "--backend", "vllm", "--api-key", "unused-token" }
    };
    for (const auto& values : arguments)
    {
        CommandLineArgs args{ values };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << values[2];
    }
}

TEST(ParseCommandLine, scopes_vllm_server_api_key_to_guarded_routes)
{
    const std::vector<std::string> unauthenticated_actions{
        "version", "load", "metrics", "tokenizer-info", "info", "ping", "invocations", "scale-elastic-ep",
        "is-scaling-elastic-ep", "pause", "resume", "is-paused", "weight-info", "world-size", "is-sleeping",
        "sleep", "wake-up", "release-kv-cache", "reset-prefix-cache", "reset-mm-cache", "reset-encoder-cache",
        "checkpoint-prepare", "checkpoint-status", "checkpoint-restore", "start-profile", "stop-profile",
        "init-weight-transfer", "start-weight-update", "start-draft-weight-update", "update-weights",
        "finish-weight-update", "set-weight-version", "shutdown-weight-transfer", "abort-requests", "collective-rpc",
        "weight-checker"
    };
    for (const std::string& action : unauthenticated_actions)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", action, "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "api-key=unused-token\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option)
            << action;
    }

    for (const std::string& action : { "run", "fault-tolerance-apply", "fault-tolerance-status", "omni-sleep",
             "omni-wake-up", "abort-token-requests" })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "server", action, "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "api-key=server-token\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << action;
    }

    CommandLineArgs cli_args{ "Hermit.exe", "server", "version", "--backend", "vllm", "--api-key", "unused-token" };
    hermit::Config cli_cfg;
    EXPECT_EQ(hermit::command_line::Parse(cli_args.argc(), cli_args.argv(), cli_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_internal_operations)
{
    const std::vector<std::pair<std::vector<std::string>, hermit::CommandMode>> cases{
        {{ "Hermit.exe", "generation", "stop", "--backend", "text-generation-webui" }, hermit::CommandMode::kStopTgGeneration},
        {{ "Hermit.exe", "logits", "get", "--backend", "text-generation-webui", "--request-json", R"({"prompt":"hello"})" }, hermit::CommandMode::kGetTgLogits},
        {{ "Hermit.exe", "chat-prompt", "create", "--backend", "text-generation-webui", "--request-json", R"({"messages":[{"role":"user","content":"hello"}]})" }, hermit::CommandMode::kCreateTgChatPrompt}
    };
    for (const auto& [arguments, mode] : cases)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, mode);
        EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
        EXPECT_EQ(cfg.backend_connection.port, "5000");
    }
    for (const std::vector<std::string> arguments : {
        std::vector<std::string>{ "Hermit.exe", "logits", "get", "--backend", "text-generation-webui" },
        std::vector<std::string>{ "Hermit.exe", "chat-prompt", "create", "--backend", "text-generation-webui" } })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };
        EXPECT_EQ(result, hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, configures_tg_model_info)
{
    CommandLineArgs args{ "Hermit.exe", "models", "info", "--backend", "text-generation-webui" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetTgModelInfo);
    EXPECT_EQ(cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.port, "5000");
    CommandLineArgs unsupported{ "Hermit.exe", "models", "info", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_model_and_runtime_info)
{
    const std::vector<std::string> actions{
        "info", "model", "max-length", "max-context-length", "soft-prompt", "soft-prompts-list",
        "version", "true-max-context-length", "performance", "preloadstory"
    };
    for (const std::string& action : actions)
    {
        const std::vector<std::string> arguments{ "Hermit.exe", "models", action, "--backend", "koboldcpp",
            "--http-headers", R"({"X-Proxy-Token":"model-info"})" };
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetKcInfo) << action;
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
        EXPECT_EQ(cfg.backend_connection.port, "5001");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"model-info"})");
    }

    CommandLineArgs show_args{ "Hermit.exe", "models", "show", "--backend", "koboldcpp", "--model", "model-name",
        "--http-headers", R"({"X-Proxy-Token":"model-info"})" };
    hermit::Config show_cfg;
    EXPECT_EQ(hermit::command_line::Parse(show_args.argc(), show_args.argv(), show_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(show_cfg.command_mode, hermit::CommandMode::kShowModel);
    EXPECT_EQ(show_cfg.http_headers, R"({"X-Proxy-Token":"model-info"})");
}

TEST(ParseCommandLine, configures_koboldcpp_stream_check_and_abort)
{
    const std::vector<std::string> stream_args{ "Hermit.exe", "generation", "stream", "--backend", "koboldcpp",
        "--request-json", R"({"prompt":"hello","genkey":"request-1"})" };
    CommandLineArgs stream{ stream_args };
    hermit::Config stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream.argc(), stream.argv(), stream_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_cfg.command_mode, hermit::CommandMode::kStreamKcGeneration);
    EXPECT_EQ(stream_cfg.backend_connection.port, "5001");

    for (const std::string action : { "check", "abort", "logprobs" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generation", action, "--backend", "koboldcpp" };
        arguments.emplace_back("--request-json");
        arguments.emplace_back(R"({"genkey":"request-1"})");
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, action == "check" ? hermit::CommandMode::kCheckKcGeneration
            : action == "abort" ? hermit::CommandMode::kAbortKcGeneration : hermit::CommandMode::kGetKcLogprobs);
        EXPECT_EQ(cfg.backend_connection.port, "5001");
    }

    CommandLineArgs abort_without_body{ "Hermit.exe", "generation", "abort", "--backend", "koboldcpp" };
    hermit::Config abort_without_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_without_body.argc(), abort_without_body.argv(), abort_without_body_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_without_body_cfg.command_mode, hermit::CommandMode::kAbortKcGeneration);
    CommandLineArgs abort_empty_object{ "Hermit.exe", "generation", "abort", "--backend", "koboldcpp", "--request-json", "{}" };
    hermit::Config abort_empty_object_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_empty_object.argc(), abort_empty_object.argv(), abort_empty_object_cfg),
        hermit::command_line::ParseResult::kSuccess);

    hermit::Config abort_ini_cfg;
    const auto abort_options{ hermit::command_line::MakeOptionsDescription(abort_ini_cfg, "generation", "abort", "koboldcpp") };
    boost::program_options::variables_map abort_ini_values;
    std::istringstream abort_ini{ R"(request-json={"genkey":"request-1"})" "\n" };
    hermit::command_line::ParseConfigStream(abort_options, abort_ini, abort_ini_values);
    boost::program_options::notify(abort_ini_values);
    EXPECT_EQ(abort_ini_cfg.llm.api_options, R"({"genkey":"request-1"})");

    for (const std::string action : { "check", "logprobs" })
    {
        for (const std::string& body : { R"({"other":"genkey"})", R"({"genkey":""})", R"("genkey")", "{" })
        {
            CommandLineArgs invalid{ "Hermit.exe", "generation", action, "--backend", "koboldcpp", "--request-json", body };
            hermit::Config invalid_cfg;
            EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << action << ' ' << body;
        }
    }

    for (const std::string& body : { R"({"other":"prompt"})", R"("prompt")", "{" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "generation", "stream", "--backend", "koboldcpp", "--request-json", body };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << body;
    }

    for (const std::string& body : { "[]", R"({"genkey":""})", R"({"genkey":null})", "{" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "generation", "abort", "--backend", "koboldcpp", "--request-json", body };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << body;
    }
}

TEST(ParseCommandLine, configures_koboldcpp_cached_image_result)
{
    const std::vector<std::string> arguments{ "Hermit.exe", "images", "cached-result", "--backend", "koboldcpp",
        "--request-json", R"({"genkey":"generation-42"})" };
    CommandLineArgs args{ arguments };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetKcImageResult);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_options, R"({"genkey":"generation-42"})");

    CommandLineArgs missing_options{ "Hermit.exe", "images", "cached-result", "--backend", "koboldcpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    for (const std::string& invalid_body : { R"({"other":"generation-42"})", R"({"genkey":""})",
             R"({"genkey":null})", R"({"genkey":"generation-42","extra":true})", R"("generation-42")", "{" })
    {
        CommandLineArgs invalid{ "Hermit.exe", "images", "cached-result", "--backend", "koboldcpp",
            "--request-json", invalid_body };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid.argc(), invalid.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << invalid_body;
    }
}

TEST(ParseCommandLine, configures_tg_model_load_and_unload)
{
    CommandLineArgs load_args{ "Hermit.exe", "models", "load", "--backend", "text-generation-webui", "--text-generation-webui-admin-key", "admin-token",
        "--model-action-json", R"({"model_name":"ExampleModel"})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageTgModel);
    EXPECT_EQ(load_cfg.llm.model_action, "load");
    EXPECT_EQ(load_cfg.backend_connection.port, "5000");
    EXPECT_EQ(load_cfg.tg.admin_api_key, "admin-token");

    CommandLineArgs unload_args{ "Hermit.exe", "models", "unload", "--backend", "text-generation-webui" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.command_mode, hermit::CommandMode::kManageTgModel);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");

    CommandLineArgs missing_load_options{ "Hermit.exe", "models", "load", "--backend", "text-generation-webui" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_load_options.argc(), missing_load_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_lora_list_load_and_unload)
{
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "text-generation-webui" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListTgLoras);
    EXPECT_EQ(list_cfg.backend_connection.port, "5000");
    CommandLineArgs load_args{ "Hermit.exe", "loras", "load", "--backend", "text-generation-webui",
        "--model-action-json", R"({"lora_names":["style-a"]})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageTgLoras);
    EXPECT_EQ(load_cfg.llm.model_action, "load");
    CommandLineArgs unload_args{ "Hermit.exe", "loras", "unload", "--backend", "text-generation-webui" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");
}

TEST(ParseCommandLine, configures_vllm_lora_list_load_and_unload)
{
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "vllm", "--api-key", "api-token",
        "--http-headers", R"({"X-Proxy-Token":"lora-list"})" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListVllmLoras);
    EXPECT_EQ(list_cfg.backend_connection.port, "8000");
    EXPECT_EQ(list_cfg.http_headers, R"({"X-Proxy-Token":"lora-list"})");

    CommandLineArgs load_args{ "Hermit.exe", "loras", "load", "--backend", "vllm",
        "--model-action-json", R"({"lora_name":"sql-adapter","lora_path":"C:/models/sql","load_inplace":true})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageVllmLora);
    EXPECT_EQ(load_cfg.llm.model_action, "load");

    CommandLineArgs unload_args{ "Hermit.exe", "loras", "unload", "--backend", "vllm",
        "--model-action-json", R"({"lora_name":"sql-adapter"})" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.command_mode, hermit::CommandMode::kManageVllmLora);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");

    CommandLineArgs sagemaker_load_args{ "Hermit.exe", "loras", "sagemaker-load", "--backend", "vllm",
        "--model-action-json", R"({"lora_name":"sql-adapter","lora_path":"C:/models/sql"})" };
    hermit::Config sagemaker_load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sagemaker_load_args.argc(), sagemaker_load_args.argv(), sagemaker_load_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sagemaker_load_cfg.llm.model_action, "sagemaker-load");

    CommandLineArgs sagemaker_unload_args{ "Hermit.exe", "loras", "sagemaker-unload", "--backend", "vllm",
        "--model-action-json", R"({"lora_name":"sql-adapter"})" };
    hermit::Config sagemaker_unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sagemaker_unload_args.argc(), sagemaker_unload_args.argv(), sagemaker_unload_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sagemaker_unload_cfg.llm.model_action, "sagemaker-unload");

    CommandLineArgs missing_options{ "Hermit.exe", "loras", "load", "--backend", "vllm" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_lora_list_and_set)
{
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "llama-cpp", "--model", "catalog/model" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListLlamaCppLoras);
    EXPECT_EQ(list_cfg.backend_connection.port, "9931");
    EXPECT_EQ(list_cfg.llm.model, "catalog/model");

    CommandLineArgs list_headers_args{ "Hermit.exe", "loras", "list", "--backend", "llama-cpp",
        "--http-headers", R"({"X-Proxy-Token":"llama-lora-list"})" };
    hermit::Config list_headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_headers_args.argc(), list_headers_args.argv(), list_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_headers_cfg.http_headers, R"({"X-Proxy-Token":"llama-lora-list"})");

    CommandLineArgs set_args{ "Hermit.exe", "loras", "set", "--backend", "llama-cpp", "--request-json",
        R"([{"id":0,"scale":0.35}])" };
    hermit::Config set_cfg;
    EXPECT_EQ(hermit::command_line::Parse(set_args.argc(), set_args.argv(), set_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(set_cfg.command_mode, hermit::CommandMode::kSetLlamaCppLoras);
    EXPECT_EQ(set_cfg.llm.api_options, R"([{"id":0,"scale":0.35}])");

    CommandLineArgs set_headers_args{ "Hermit.exe", "loras", "set", "--backend", "llama-cpp", "--request-json",
        R"([{"id":0,"scale":0.35}])", "--http-headers", R"({"X-Proxy-Token":"llama-lora-set"})" };
    hermit::Config set_headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(set_headers_args.argc(), set_headers_args.argv(), set_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(set_headers_cfg.http_headers, R"({"X-Proxy-Token":"llama-lora-set"})");

    CommandLineArgs missing_options{ "Hermit.exe", "loras", "set", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs wrong_action{ "Hermit.exe", "loras", "load", "--backend", "llama-cpp" };
    hermit::Config wrong_action_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_action.argc(), wrong_action.argv(), wrong_action_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_image_lora_list)
{
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "koboldcpp" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListKcImageLoras);
    EXPECT_EQ(list_cfg.backend_connection.port, "5001");

    CommandLineArgs headers_args{ "Hermit.exe", "loras", "list", "--backend", "koboldcpp",
        "--http-headers", R"({"X-Proxy-Token":"secret"})" };
    hermit::Config headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(headers_args.argc(), headers_args.argv(), headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(headers_cfg.http_headers, R"({"X-Proxy-Token":"secret"})");

    CommandLineArgs wrong_action{ "Hermit.exe", "loras", "load", "--backend", "koboldcpp", "--model-action-json", "{}" };
    hermit::Config wrong_action_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_action.argc(), wrong_action.argv(), wrong_action_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs irrelevant_model{ "Hermit.exe", "loras", "list", "--backend", "koboldcpp", "--model", "catalog/model" };
    hermit::Config irrelevant_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(irrelevant_model.argc(), irrelevant_model.argv(), irrelevant_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config list_ini_cfg;
    const auto list_ini_options{ hermit::command_line::MakeOptionsDescription(list_ini_cfg, "loras", "list", "llama-cpp") };
    boost::program_options::variables_map list_ini_values;
    std::istringstream list_ini{ "model=catalog/model\n" };
    hermit::command_line::ParseConfigStream(list_ini_options, list_ini, list_ini_values);
    boost::program_options::notify(list_ini_values);
    EXPECT_EQ(list_ini_cfg.llm.model, "catalog/model");

    hermit::Config kc_list_ini_cfg;
    const auto kc_list_ini_options{ hermit::command_line::MakeOptionsDescription(kc_list_ini_cfg, "loras", "list", "koboldcpp") };
    boost::program_options::variables_map kc_list_ini_values;
    std::istringstream kc_list_ini{ "model=catalog/model\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(kc_list_ini_options, kc_list_ini, kc_list_ini_values),
        boost::program_options::unknown_option);

    CommandLineArgs with_api_key{ "Hermit.exe", "loras", "list", "--backend", "koboldcpp", "--api-key", "unexpected" };
    hermit::Config with_api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(with_api_key.argc(), with_api_key.argv(), with_api_key_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_model_list_for_unsupported_backends)
{
    CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", "stable-diffusion-webui" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_api_actions)
{
    for (const std::string& action : std::vector<std::string>{ "progress", "interrupt", "skip", "interrogate", "extra-single-image", "extra-batch-images", "png-info", "options", "options-set", "create-embedding", "create-hypernetwork", "train-embedding", "train-hypernetwork", "memory", "scripts", "script-info", "extensions", "cmd-flags", "samplers", "schedulers", "upscalers", "latent-upscale-modes", "stable-diffusion-webui-models", "stable-diffusion-webui-vae", "hypernetworks", "face-restorers", "realesrgan-models", "prompt-styles", "embeddings", "refresh-embeddings", "refresh-checkpoints", "refresh-vae", "unload-checkpoint", "reload-checkpoint", "server-kill", "server-restart", "server-stop" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "stable-diffusion-api", action,
            "--http-headers", R"({"X-Trace":"trace-1"})" };
        if (action == "interrogate")
        {
            arguments.emplace_back("--stable-diffusion-api-options");
            arguments.emplace_back(R"({"image":"aW1hZ2U=","model":"clip"})");
        }
        else if (action == "extra-single-image" || action == "png-info")
        {
            arguments.emplace_back("--stable-diffusion-api-options");
            arguments.emplace_back(R"({"image":"aW1hZ2U="})");
        }
        else if (action == "extra-batch-images")
        {
            arguments.emplace_back("--stable-diffusion-api-options");
            arguments.emplace_back(R"({"imageList":[{"name":"input.png","data":"aW1hZ2U="}]})");
        }
        else if (action == "options-set")
        {
            arguments.emplace_back("--stable-diffusion-api-options");
            arguments.emplace_back(R"({"samples_save":false})");
        }
        else if (action == "create-embedding" || action == "create-hypernetwork" || action == "train-embedding" || action == "train-hypernetwork")
        {
            arguments.emplace_back("--stable-diffusion-api-options");
            arguments.emplace_back(R"({"opaque":"pass-through"})");
        }
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi) << action;
        EXPECT_EQ(cfg.stable_diffusion.api_action, action) << action;
        EXPECT_EQ(cfg.http_headers, R"({"X-Trace":"trace-1"})") << action;
    }
    CommandLineArgs missing_options{ "Hermit.exe", "stable-diffusion-api", "interrogate" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_request)
{
    for (const std::string method : {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"})
    {
        CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-method", method, "--stable-diffusion-api-path", "/extension/custom", "--stable-diffusion-api-options", R"({"value":1})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestSdApi);
        EXPECT_EQ(cfg.stable_diffusion.api_method, method);
        EXPECT_EQ(cfg.stable_diffusion.api_path, "/extension/custom");
    }
    CommandLineArgs invalid_method{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-method", "TRACE" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method.argc(), invalid_method.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs routes{ "Hermit.exe", "stable-diffusion-api", "routes", "--http-headers", R"({"X-Trace":"trace-1"})" };
    hermit::Config routes_cfg;
    EXPECT_EQ(hermit::command_line::Parse(routes.argc(), routes.argv(), routes_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(routes_cfg.stable_diffusion.api_action, "routes");
    EXPECT_EQ(routes_cfg.http_headers, R"({"X-Trace":"trace-1"})");
    CommandLineArgs invalid_server_action{ "Hermit.exe", "server", "request" };
    hermit::Config server_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_server_action.argc(), invalid_server_action.argv(), server_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs obsolete_sd_headers{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-headers", R"({})" };
    hermit::Config obsolete_sd_cfg;
    EXPECT_EQ(hermit::command_line::Parse(obsolete_sd_headers.argc(), obsolete_sd_headers.argv(), obsolete_sd_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs obsolete_comfy_headers{ "Hermit.exe", "comfyui", "request", "--comfyui-api-headers", R"({})" };
    hermit::Config obsolete_comfy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(obsolete_comfy_headers.argc(), obsolete_comfy_headers.argv(), obsolete_comfy_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs multipart{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-method", "POST", "--stable-diffusion-api-path", "/upload", "--stable-diffusion-api-body-file", "payload.bin", "--stable-diffusion-api-content-type", "multipart/form-data; boundary=test", "--http-headers", R"({"X-Trace":"trace-1"})" };
    hermit::Config multipart_cfg;
    EXPECT_EQ(hermit::command_line::Parse(multipart.argc(), multipart.argv(), multipart_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(multipart_cfg.stable_diffusion.api_body_file, "payload.bin");
    EXPECT_EQ(multipart_cfg.stable_diffusion.api_content_type, "multipart/form-data; boundary=test");
    EXPECT_EQ(multipart_cfg.http_headers, R"({"X-Trace":"trace-1"})");
    CommandLineArgs conflicting_body{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-body-file", "payload.bin", "--stable-diffusion-api-options", "{}" };
    hermit::Config conflicting_cfg;
    EXPECT_EQ(hermit::command_line::Parse(conflicting_body.argc(), conflicting_body.argv(), conflicting_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_stream)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "stream", "--stable-diffusion-api-method", "POST", "--stable-diffusion-api-path", "/events", "--stable-diffusion-api-options", R"({"stream":true})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kStreamSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_method, "POST");
    EXPECT_EQ(cfg.stable_diffusion.api_path, "/events");
    EXPECT_EQ(cfg.stable_diffusion.api_options, R"({"stream":true})");
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_websocket)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "websocket", "--stable-diffusion-api-path", "/queue/join",
        "--stable-diffusion-api-websocket-send", R"({"fn_index":0})", "--stable-diffusion-api-websocket-send-binary-file", "frame.bin",
        "--stable-diffusion-api-websocket-receive-count", "2" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kWebsocketSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_path, "/queue/join");
    EXPECT_EQ(cfg.stable_diffusion.api_websocket_messages, (std::vector<std::string>{ R"({"fn_index":0})" }));
    EXPECT_EQ(cfg.stable_diffusion.api_websocket_binary_files, (std::vector<std::string>{ "frame.bin" }));
    EXPECT_EQ(cfg.stable_diffusion.api_websocket_receive_count, 2);
    CommandLineArgs missing_count{ "Hermit.exe", "stable-diffusion-api", "websocket", "--stable-diffusion-api-path", "/queue/join" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_count.argc(), missing_count.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs abbreviated_option{ "Hermit.exe", "stable-diffusion-api", "websocket", "--stable-diffusion-api-ws-receive-count", "2" };
    hermit::Config abbreviated_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abbreviated_option.argc(), abbreviated_option.argv(), abbreviated_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_call)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-api-gradio-function-index", "3",
        "--stable-diffusion-api-options", R"(["prompt",42])", "--stable-diffusion-api-gradio-session-hash", "shared-session",
        "--stable-diffusion-api-gradio-path-prefix", "/webui", "--stable-diffusion-api-gradio-files", R"({"1":"reference.png"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGradioSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_fn_index, 3);
    EXPECT_EQ(cfg.stable_diffusion.api_options, R"(["prompt",42])");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_session_hash, "shared-session");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_path_prefix, "/webui");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_files, R"({"1":"reference.png"})");

CommandLineArgs named_endpoint{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-api-gradio-api-name", "/predict",
        "--stable-diffusion-api-options", R"(["prompt",42])" };
    hermit::Config named_cfg;
    EXPECT_EQ(hermit::command_line::Parse(named_endpoint.argc(), named_endpoint.argv(), named_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(named_cfg.stable_diffusion.api_gradio_fn_index, -1);
    EXPECT_EQ(named_cfg.stable_diffusion.api_gradio_api_name, "/predict");

    CommandLineArgs conflicting_selectors{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-api-gradio-function-index", "0",
        "--stable-diffusion-api-gradio-api-name", "/predict", "--stable-diffusion-api-options", R"(["prompt"])" };
    hermit::Config conflicting_cfg;
    EXPECT_EQ(hermit::command_line::Parse(conflicting_selectors.argc(), conflicting_selectors.argv(), conflicting_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_inputs{ "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-api-gradio-function-index", "0", "--stable-diffusion-api-options", "{}" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_inputs.argc(), invalid_inputs.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_info)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-info", "--stable-diffusion-api-options", R"({"serialize":false})",
        "--stable-diffusion-api-gradio-path-prefix", "/webui/" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_action, "gradio-info");
    EXPECT_EQ(cfg.stable_diffusion.api_options, R"({"serialize":false})");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_path_prefix, "/webui/");

    CommandLineArgs invalid_options{ "Hermit.exe", "stable-diffusion-api", "gradio-info", "--stable-diffusion-api-options", R"({"serialize":"false"})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs cookie_headers{ "Hermit.exe", "stable-diffusion-api", "gradio-info", "--http-headers",
        R"({"Cookie":"access-token-unsecure=test-cookie"})" };
    hermit::Config cookie_cfg;
    EXPECT_EQ(hermit::command_line::Parse(cookie_headers.argc(), cookie_headers.argv(), cookie_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cookie_cfg.http_headers, R"({"Cookie":"access-token-unsecure=test-cookie"})");
}

TEST(ParseCommandLine, configures_modern_stable_diffusion_gradio_call)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-call", "--stable-diffusion-api-gradio-api-name", "predict",
        "--stable-diffusion-api-options", R"(["hello",7])", "--stable-diffusion-api-gradio-files", R"({"1":"input.wav"})",
        "--stable-diffusion-api-gradio-session-hash", "shared-session",
        "--stable-diffusion-api-gradio-path-prefix", "/mounted", "--stable-diffusion-api-gradio-output-dir", "saved" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGradioSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_action, "gradio-call");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_api_name, "predict");
    EXPECT_EQ(cfg.stable_diffusion.api_options, R"(["hello",7])");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_files, R"({"1":"input.wav"})");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_output_dir, "saved");

    CommandLineArgs no_api_name{ "Hermit.exe", "stable-diffusion-api", "gradio-call", "--stable-diffusion-api-options", "[]" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(no_api_name.argc(), no_api_name.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs legacy_selector{ "Hermit.exe", "stable-diffusion-api", "gradio-call", "--stable-diffusion-api-gradio-api-name", "predict",
        "--stable-diffusion-api-gradio-function-index", "0", "--stable-diffusion-api-options", "[]" };
    hermit::Config legacy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(legacy_selector.argc(), legacy_selector.argv(), legacy_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_queue_status)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-queue-status", "--stable-diffusion-api-gradio-path-prefix", "/webui/" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_action, "gradio-queue-status");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_path_prefix, "/webui/");

    CommandLineArgs invalid_options{ "Hermit.exe", "stable-diffusion-api", "gradio-queue-status", "--stable-diffusion-api-options", R"({})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs authenticated_status{ "Hermit.exe", "stable-diffusion-api", "gradio-queue-status", "--http-headers",
        R"({"Cookie":"access-token-unsecure=test-cookie"})" };
    hermit::Config authenticated_cfg;
    EXPECT_EQ(hermit::command_line::Parse(authenticated_status.argc(), authenticated_status.argv(), authenticated_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(authenticated_cfg.http_headers, R"({"Cookie":"access-token-unsecure=test-cookie"})");
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_startup_events)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-startup-events", "--stable-diffusion-api-gradio-path-prefix", "/webui/",
        "--http-headers", R"({"Cookie":"access-token-unsecure=test-cookie"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_action, "gradio-startup-events");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_path_prefix, "/webui/");
    EXPECT_EQ(cfg.http_headers, R"({"Cookie":"access-token-unsecure=test-cookie"})");

    CommandLineArgs invalid_options{ "Hermit.exe", "stable-diffusion-api", "gradio-startup-events", "--stable-diffusion-api-options", "{}" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_reset)
{
    CommandLineArgs args{ "Hermit.exe", "stable-diffusion-api", "gradio-reset", "--stable-diffusion-api-options",
        R"({"session_hash":"shared-session","fn_index":3})", "--stable-diffusion-api-gradio-path-prefix", "/webui" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.stable_diffusion.api_action, "gradio-reset");
    EXPECT_EQ(cfg.stable_diffusion.api_gradio_path_prefix, "/webui");

    CommandLineArgs invalid_options{ "Hermit.exe", "stable-diffusion-api", "gradio-reset", "--stable-diffusion-api-options",
        R"({"session_hash":"shared-session","fn_index":-1})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_method{ "Hermit.exe", "stable-diffusion-api", "gradio-reset", "--stable-diffusion-api-method", "PUT",
        "--stable-diffusion-api-options", R"({"session_hash":"shared-session","fn_index":3})" };
    hermit::Config invalid_method_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method.argc(), invalid_method.argv(), invalid_method_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_response_header_output)
{
    CommandLineArgs request{ "Hermit.exe", "stable-diffusion-api", "request", "--stable-diffusion-api-path", "/login",
        "--stable-diffusion-api-show-response-headers" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(request.argc(), request.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.stable_diffusion.api_show_response_headers);

    CommandLineArgs invalid_action{ "Hermit.exe", "stable-diffusion-api", "gradio-info", "--stable-diffusion-api-show-response-headers" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_action.argc(), invalid_action.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_generic_llm_backend_api_request)
{
    CommandLineArgs lmstudio{ "Hermit.exe", "backend-api", "request", "--backend", "lm-studio",
        "--http-method", "POST", "--http-path", "/v1/responses", "--request-json", R"({"input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio.argc(), lmstudio.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(cfg.backend_connection.port, "1234");
    EXPECT_EQ(cfg.llm.api_path, "/v1/responses");
    CommandLineArgs style_bert_vits2{ "Hermit.exe", "backend-api", "request", "--backend", "style-bert-vits2",
        "--backend-host", "speech-host", "--backend-port", "5100", "--http-path", "/openapi.json" };
    hermit::Config style_bert_vits2_cfg;
    EXPECT_EQ(hermit::command_line::Parse(style_bert_vits2.argc(), style_bert_vits2.argv(), style_bert_vits2_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(style_bert_vits2_cfg.llm.backend_name, "style-bert-vits2");
    EXPECT_EQ(style_bert_vits2_cfg.backend_connection.host, "speech-host");
    EXPECT_EQ(style_bert_vits2_cfg.backend_connection.port, "5100");
    EXPECT_EQ(style_bert_vits2_cfg.llm.api_path, "/openapi.json");
    CommandLineArgs style_bert_vits2_override{ "Hermit.exe", "backend-api", "request", "--backend", "style-bert-vits2",
        "--backend-host", "explicit-host", "--backend-port", "5200" };
    hermit::Config style_bert_vits2_override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(style_bert_vits2_override.argc(), style_bert_vits2_override.argv(), style_bert_vits2_override_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(style_bert_vits2_override_cfg.backend_connection.host, "explicit-host");
    EXPECT_EQ(style_bert_vits2_override_cfg.backend_connection.port, "5200");
    CommandLineArgs llama_cors_proxy{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp",
        "--http-method", "GET", "--http-path", "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp",
        "--http-headers", R"({"X-Llama-Server-Proxy-Header-Authorization":"Bearer remote-token"})" };
    hermit::Config llama_cors_proxy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_cors_proxy.argc(), llama_cors_proxy.argv(), llama_cors_proxy_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cors_proxy_cfg.llm.api_path, "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp");
    EXPECT_EQ(llama_cors_proxy_cfg.http_headers,
        R"({"X-Llama-Server-Proxy-Header-Authorization":"Bearer remote-token"})");
    CommandLineArgs llama_tool_events{ "Hermit.exe", "backend-api", "stream", "--backend", "llama-cpp",
        "--http-method", "GET", "--http-path", "/tools/tasks/events?conv_ids=chat-1" };
    hermit::Config llama_tool_events_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_tool_events.argc(), llama_tool_events.argv(), llama_tool_events_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_tool_events_cfg.command_mode, hermit::CommandMode::kStreamLlmApi);
    EXPECT_EQ(llama_tool_events_cfg.llm.api_method, "GET");
    EXPECT_EQ(llama_tool_events_cfg.llm.api_path, "/tools/tasks/events?conv_ids=chat-1");
    CommandLineArgs stream_json{ "Hermit.exe", "backend-api", "stream", "--backend", "llama-cpp", "--http-method", "POST",
        "--http-path", "/v1/responses", "--request-json", R"({"model":"local-model","input":"hello"})",
        "--request-content-type", "application/json; charset=utf-8" };
    hermit::Config stream_json_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream_json.argc(), stream_json.argv(), stream_json_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_json_cfg.llm.api_options, R"({"model":"local-model","input":"hello"})");
    EXPECT_EQ(stream_json_cfg.llm.api_content_type, "application/json; charset=utf-8");
    CommandLineArgs llama_server_tools{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp",
        "--http-method", "GET", "--http-path", "/tools" };
    hermit::Config llama_server_tools_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_server_tools.argc(), llama_server_tools.argv(), llama_server_tools_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_server_tools_cfg.backend_connection.port, "9931");
    EXPECT_EQ(llama_server_tools_cfg.llm.api_path, "/tools");
    CommandLineArgs llama{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp" };
    hermit::Config llama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama.argc(), llama.argv(), llama_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cfg.backend_connection.port, "9931");
    CommandLineArgs unsupported{ "Hermit.exe", "backend-api", "request", "--backend", "stable-diffusion-webui" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs koboldcpp{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp", "--http-method", "POST",
        "--http-path", "/api/extra/websearch", "--request-json", R"({"q":"local inference"})" };
    hermit::Config koboldcpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp.argc(), koboldcpp.argv(), koboldcpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(koboldcpp_cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(koboldcpp_cfg.backend_connection.port, "5001");
    EXPECT_EQ(koboldcpp_cfg.llm.api_method, "POST");
    EXPECT_EQ(koboldcpp_cfg.llm.api_path, "/api/extra/websearch");

    CommandLineArgs ollama_codex_proxy{ "Hermit.exe", "backend-api", "request", "--backend", "ollama",
        "--http-method", "POST", "--http-path", "/api/codex/v1/responses",
        "--request-json", R"({"model":"qwen3:8b","input":"hello"})" };
    hermit::Config ollama_codex_proxy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_codex_proxy.argc(), ollama_codex_proxy.argv(), ollama_codex_proxy_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_codex_proxy_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(ollama_codex_proxy_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_codex_proxy_cfg.backend_connection.port, "11434");
    EXPECT_EQ(ollama_codex_proxy_cfg.llm.api_method, "POST");
    EXPECT_EQ(ollama_codex_proxy_cfg.llm.api_path, "/api/codex/v1/responses");

    CommandLineArgs ollama_pprof{ "Hermit.exe", "backend-api", "request", "--backend", "ollama",
        "--http-method", "GET", "--http-path", "/debug/pprof/goroutine?debug=1" };
    hermit::Config ollama_pprof_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_pprof.argc(), ollama_pprof.argv(), ollama_pprof_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_pprof_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(ollama_pprof_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_pprof_cfg.llm.api_method, "GET");
    EXPECT_EQ(ollama_pprof_cfg.llm.api_path, "/debug/pprof/goroutine?debug=1");

    CommandLineArgs koboldcpp_legacy{ "Hermit.exe", "backend-api", "request", "--backend", "koboldcpp",
        "--http-method", "POST", "--http-path", "/request", "--request-json", R"({"text":"hello","max":32})" };
    hermit::Config koboldcpp_legacy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_legacy.argc(), koboldcpp_legacy.argv(), koboldcpp_legacy_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_legacy_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(koboldcpp_legacy_cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(koboldcpp_legacy_cfg.llm.api_method, "POST");
    EXPECT_EQ(koboldcpp_legacy_cfg.llm.api_path, "/request");
    EXPECT_EQ(nlohmann::json::parse(koboldcpp_legacy_cfg.llm.api_options),
        nlohmann::json({ { "text", "hello" }, { "max", 32 } }));

    CommandLineArgs tg_stream{ "Hermit.exe", "backend-api", "stream", "--backend", "text-generation-webui", "--http-method", "POST",
        "--http-path", "/v1/chat/completions", "--request-json", R"({"model":"loaded","messages":[{"role":"user","content":"hello"}],"stream":true})" };
    hermit::Config tg_stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_stream.argc(), tg_stream.argv(), tg_stream_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_stream_cfg.command_mode, hermit::CommandMode::kStreamLlmApi);
    EXPECT_EQ(tg_stream_cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(tg_stream_cfg.backend_connection.port, "5000");
}

TEST(ParseCommandLine, configures_koboldcpp_mcp)
{
    const std::string request_body{ R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})" };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "mcp", "--backend", "koboldcpp", "--request-json", request_body,
        "--api-key", "server-password", "--http-headers", R"({"X-Proxy-Token":"mcp"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCallKcMcp);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_method, "POST");
    EXPECT_EQ(cfg.llm.api_path, "/mcp");
    EXPECT_EQ(cfg.llm.api_content_type, "application/json");
    EXPECT_EQ(cfg.llm.api_options, request_body);
    EXPECT_EQ(cfg.backend_connection.api_key, "server-password");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"mcp"})");

    CommandLineArgs custom_content_type{ "Hermit.exe", "backend-api", "mcp", "--backend", "koboldcpp",
        "--request-json", request_body, "--request-content-type", "text/plain" };
    hermit::Config custom_content_type_cfg;
    EXPECT_EQ(hermit::command_line::Parse(custom_content_type.argc(), custom_content_type.argv(), custom_content_type_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_backend{ "Hermit.exe", "backend-api", "mcp", "--backend", "vllm", "--request-json", request_body };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_backend.argc(), unsupported_backend.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs overridden_path{ "Hermit.exe", "backend-api", "mcp", "--backend", "koboldcpp", "--http-path", "/other",
        "--request-json", request_body };
    hermit::Config overridden_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(overridden_path.argc(), overridden_path.argv(), overridden_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_body{ "Hermit.exe", "backend-api", "mcp", "--backend", "koboldcpp" };
    hermit::Config missing_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_body.argc(), missing_body.argv(), missing_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_web_search)
{
    CommandLineArgs args{ "Hermit.exe", "web", "search", "--backend", "koboldcpp", "--query", "latest release",
        "--api-key", "server-password", "--http-headers", R"({"X-Proxy":"web"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSearchKcWeb);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.web_query, "latest release");
    EXPECT_EQ(cfg.backend_connection.api_key, "server-password");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy":"web"})");

    CommandLineArgs missing_query{ "Hermit.exe", "web", "search", "--backend", "koboldcpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_query.argc(), missing_query.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_shared_story_and_server_saves)
{
    const std::vector<std::pair<std::vector<std::string>, std::string>> operations{
        { { "Hermit.exe", "shared-story", "status", "--backend", "koboldcpp" }, "/api/extra/multiplayer/status" },
        { { "Hermit.exe", "shared-story", "status", "--backend", "koboldcpp", "--request-json",
            R"({"sender":"client","senderbusy":false})" }, "/api/extra/multiplayer/status" },
        { { "Hermit.exe", "shared-story", "get", "--backend", "koboldcpp" }, "/api/extra/multiplayer/getstory" },
        { { "Hermit.exe", "shared-story", "set", "--backend", "koboldcpp", "--request-json",
            R"({"full_update":true,"sender":"client","data_format":"kcpp_lzma_b64","data":"eA=="})" },
            "/api/extra/multiplayer/setstory" },
        { { "Hermit.exe", "server-saves", "list", "--backend", "koboldcpp" }, "/api/extra/data/list" },
        { { "Hermit.exe", "server-saves", "load", "--backend", "koboldcpp", "--request-json", R"({"slot":"1"})" },
            "/api/extra/data/load" },
        { { "Hermit.exe", "server-saves", "save", "--backend", "koboldcpp", "--request-json",
            R"({"slot":"1","format":"kcpp_lzma_b64","title":"Story","data":"eA=="})" },
            "/api/extra/data/save" }
    };
    for (const auto& [arguments, expected_path] : operations)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageKcServerFeature);
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
        EXPECT_EQ(cfg.backend_connection.port, "5001");
        EXPECT_EQ(cfg.llm.api_method, "POST");
        EXPECT_EQ(cfg.llm.api_path, expected_path);
        EXPECT_EQ(cfg.llm.api_content_type, "application/json");
    }
    CommandLineArgs missing_body{ "Hermit.exe", "server-saves", "save", "--backend", "koboldcpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_body.argc(), missing_body.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs wrong_backend{ "Hermit.exe", "server-saves", "list", "--backend", "ollama" };
    hermit::Config wrong_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend.argc(), wrong_backend.argv(), wrong_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_backend_api_websocket_handshake)
{
    CommandLineArgs args{ "Hermit.exe", "backend-api", "handshake", "--backend", "koboldcpp", "--http-path", "/ws" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kLlmApiWebSocketHandshake);
    EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.llm.api_method, "GET");
    EXPECT_EQ(cfg.llm.api_path, "/ws");

    CommandLineArgs post{ "Hermit.exe", "backend-api", "handshake", "--backend", "koboldcpp", "--http-method", "POST" };
    hermit::Config post_cfg;
    EXPECT_EQ(hermit::command_line::Parse(post.argc(), post.argv(), post_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body{ "Hermit.exe", "backend-api", "handshake", "--backend", "koboldcpp", "--request-json", "{}" };
    hermit::Config body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body.argc(), body.argv(), body_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_backend_api_websocket_messages)
{
    CommandLineArgs args{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm", "--http-path", "/v1/realtime",
        "--websocket-receive-count", "3", "--websocket-send", R"({"type":"session.update","model":"asr"})",
        R"({"type":"input_audio_buffer.commit","final":true})", "--websocket-send-binary-file", "audio.pcm" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kLlmApiWebSocket);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.backend_connection.port, "8000");
    EXPECT_EQ(cfg.llm.api_websocket_receive_count, 3);
    ASSERT_EQ(cfg.llm.api_websocket_messages.size(), 2U);
    ASSERT_EQ(cfg.llm.api_websocket_binary_files.size(), 1U);
    EXPECT_EQ(cfg.llm.api_websocket_binary_files.front(), "audio.pcm");

    CommandLineArgs no_receive{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm", "--websocket-receive-count", "0" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(no_receive.argc(), no_receive.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm", "--request-json", "{}" };
    hermit::Config body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body.argc(), body.argv(), body_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_user_settings)
{
    CommandLineArgs get{ "Hermit.exe", "comfyui", "settings-get", "--comfyui-setting-id", "theme", "--comfyui-user-id", "user_1" };
    hermit::Config get_cfg;
    EXPECT_EQ(hermit::command_line::Parse(get.argc(), get.argv(), get_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(get_cfg.cu.api_setting_id, "theme");
    EXPECT_EQ(get_cfg.cu.api_user_id, "user_1");

    CommandLineArgs set{ "Hermit.exe", "comfyui", "settings-set", "--comfyui-setting-id", "theme", "--comfyui-api-options", R"("dark")" };
    hermit::Config set_cfg;
    EXPECT_EQ(hermit::command_line::Parse(set.argc(), set.argv(), set_cfg), hermit::command_line::ParseResult::kSuccess);

    CommandLineArgs invalid_merge{ "Hermit.exe", "comfyui", "settings-set", "--comfyui-api-options", "42" };
    hermit::Config invalid_merge_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_merge.argc(), invalid_merge.argv(), invalid_merge_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_value{ "Hermit.exe", "comfyui", "settings-set" };
    hermit::Config missing_value_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_value.argc(), missing_value.argv(), missing_value_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs subgraph{ "Hermit.exe", "comfyui", "subgraph", "--comfyui-subgraph-id", "subgraph-1" };
    hermit::Config subgraph_cfg;
    EXPECT_EQ(hermit::command_line::Parse(subgraph.argc(), subgraph.argv(), subgraph_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(subgraph_cfg.cu.api_subgraph_id, "subgraph-1");

    CommandLineArgs missing_subgraph_id{ "Hermit.exe", "comfyui", "subgraph" };
    hermit::Config missing_subgraph_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_subgraph_id.argc(), missing_subgraph_id.argv(), missing_subgraph_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_preview_path{ "Hermit.exe", "comfyui", "model-preview", "--comfyui-model-folder", "checkpoints",
        "--comfyui-model-path-index", "0" };
    hermit::Config missing_preview_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_preview_path.argc(), missing_preview_path.argv(), missing_preview_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs negative_preview_index{ "Hermit.exe", "comfyui", "model-preview", "--comfyui-model-folder", "checkpoints",
        "--comfyui-model-path-index", "-1", "--comfyui-model-file", "model.safetensors" };
    hermit::Config negative_preview_index_cfg;
    EXPECT_EQ(hermit::command_line::Parse(negative_preview_index.argc(), negative_preview_index.argv(), negative_preview_index_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_proxy_headers_for_comfyui_assets)
{
    const std::string headers{ R"({"X-Proxy-Token":"comfy-asset"})" };
    const std::vector<std::string> actions{
        "asset-upload", "asset-create-from-hash", "asset-list", "asset-get", "asset-content", "asset-update", "asset-delete",
        "asset-hash-exists", "asset-tags", "asset-tags-refine", "asset-tags-add", "asset-tags-remove", "asset-seed",
        "asset-seed-status", "asset-seed-cancel", "asset-prune", "asset-export", "asset-export-status", "asset-export-url",
        "asset-export-download" };
    for (const std::string& action : actions)
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "comfyui", action) };
        boost::program_options::variables_map values;
        std::istringstream config{ "http-headers=" + headers + "\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << action;
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, headers) << action;
    }

    hermit::Config models_cfg;
    const auto models_options{ hermit::command_line::MakeOptionsDescription(models_cfg, "comfyui", "models") };
    boost::program_options::variables_map models_values;
    std::istringstream models_config{ "http-headers=" + headers + "\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(models_options, models_config, models_values));
}

TEST(ParseCommandLine, configures_comfyui_queue_and_control_operations)
{
        for (const std::string& action : std::vector<std::string>{ "request", "queue", "queue-update", "history", "history-item", "history-update", "interrupt", "free", "events", "websocket", "object-info", "models", "models-folder", "models-experimental", "models-experimental-folder", "model-preview", "embeddings", "extensions", "features", "upload-image", "upload-mask", "asset-upload", "asset-create-from-hash", "asset-list", "asset-get", "asset-content", "asset-update", "asset-delete", "asset-hash-exists", "asset-tags", "asset-tags-refine", "asset-tags-add", "asset-tags-remove", "asset-seed", "asset-seed-status", "asset-seed-cancel", "asset-prune", "asset-export", "asset-export-status", "asset-export-url", "asset-export-download", "view", "view-metadata", "system-stats", "default-workflow", "prompt-status", "workflow-templates", "i18n", "web-ui", "template-file", "users", "user-create", "userdata-list", "userdata-list-v2", "userdata-get", "userdata-put", "userdata-delete", "userdata-move", "settings-get", "settings-set", "subgraphs", "subgraph", "node-replacements", "jobs", "job", "job-cancel", "jobs-cancel" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "comfyui", action };
        if (action == "request")
        {
            arguments.emplace_back("--comfyui-api-path");
            arguments.emplace_back("/api/assets");
        }
        else if (action == "websocket")
        {
            arguments.emplace_back("--comfyui-api-path");
            arguments.emplace_back("/api/agent/events");
            arguments.emplace_back("--comfyui-api-websocket-receive-count");
            arguments.emplace_back("2");
            arguments.emplace_back("--comfyui-api-websocket-token");
            arguments.emplace_back("agent-secret");
            arguments.emplace_back("--comfyui-api-websocket-send");
            arguments.emplace_back(R"({"type":"ping"})");
        }
        else if (action == "queue-update")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"clear":true})");
        }
        else if (action == "history")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"max_items":5})");
        }
        else if (action == "history-item" || action == "job" || action == "job-cancel")
        {
            arguments.emplace_back("--comfyui-prompt-id");
            arguments.emplace_back("prompt-1");
        }
        else if (action == "asset-get" || action == "asset-content" || action == "asset-update" || action == "asset-delete"
            || action == "asset-tags-add" || action == "asset-tags-remove")
        {
            arguments.emplace_back("--comfyui-asset-id");
            arguments.emplace_back("01234567-89ab-cdef-0123-456789abcdef");
            if (action == "asset-content")
            {
                arguments.emplace_back("--comfyui-api-options");
                arguments.emplace_back(R"({"disposition":"inline"})");
            }
            else if (action == "asset-update")
            {
                arguments.emplace_back("--comfyui-api-options");
                arguments.emplace_back(R"({"name":"renamed","user_metadata":{"source":"hermit"}})");
            }
            else if (action == "asset-tags-add" || action == "asset-tags-remove")
            {
                arguments.emplace_back("--comfyui-api-options");
                arguments.emplace_back(R"({"tags":["favorite"]})");
            }
        }
        else if (action == "asset-tags")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"prefix":"model_type","include_zero":false})");
        }
        else if (action == "asset-list")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"tags_all":["output"],"limit":50,"sort":"created_at","order":"desc"})");
        }
        else if (action == "asset-seed")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"roots":["output"],"wait":true})");
        }
        else if (action == "asset-export")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"asset_ids":["01234567-89ab-cdef-0123-456789abcdef"],"naming_strategy":"preserve"})");
        }
        else if (action == "asset-export-status")
        {
            arguments.emplace_back("--comfyui-task-id");
            arguments.emplace_back("01234567-89ab-cdef-0123-456789abcdef");
        }
        else if (action == "asset-export-url" || action == "asset-export-download")
        {
            arguments.emplace_back("--comfyui-export-name");
            arguments.emplace_back("comfy-export-2026-12-04-example.zip");
        }
        else if (action == "asset-tags-refine")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"tags_all":["output"],"tags_any":"model_type:checkpoints,model_type:loras","name_contains":"model","limit":40})");
        }
        else if (action == "asset-hash-exists")
        {
            arguments.emplace_back("--comfyui-asset-hash");
            arguments.emplace_back("blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        }
        else if (action == "asset-create-from-hash")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"hash":"blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","tags":["output"]})");
        }
        else if (action == "history-update")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"clear":true})");
        }
        else if (action == "jobs")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"limit":5,"status":"pending"})");
        }
        else if (action == "jobs-cancel")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"job_ids":["job-1"]})");
        }
        else if (action == "user-create")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"username":"Test User"})");
        }
        else if (action == "userdata-list")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"dir":"settings"})");
        }
        else if (action == "userdata-list-v2")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"path":"settings"})");
        }
        else if (action == "settings-set")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"theme":"dark"})");
        }
        else if (action == "subgraph")
        {
            arguments.emplace_back("--comfyui-subgraph-id");
            arguments.emplace_back("subgraph-1");
        }
        else if (action == "userdata-get" || action == "userdata-delete" || action == "userdata-put" || action == "userdata-move")
        {
            arguments.emplace_back("--comfyui-userdata-path");
            arguments.emplace_back("settings/config.json");
            if (action == "userdata-put")
            {
                arguments.emplace_back("--comfyui-upload-file");
                arguments.emplace_back("config.json");
            }
            if (action == "userdata-move")
            {
                arguments.emplace_back("--comfyui-userdata-destination");
                arguments.emplace_back("settings/archive.json");
            }
        }
        else if (action == "events")
        {
            arguments.emplace_back("--comfyui-client-id");
            arguments.emplace_back("client-1");
            arguments.emplace_back("--comfyui-event-count");
            arguments.emplace_back("2");
        }
        else if (action == "object-info")
        {
            arguments.emplace_back("--comfyui-node-class");
            arguments.emplace_back("LoadImage");
        }
        else if (action == "models-folder" || action == "models-experimental-folder" || action == "model-preview")
        {
            arguments.emplace_back("--comfyui-model-folder");
            arguments.emplace_back("checkpoints");
            if (action == "model-preview")
            {
                arguments.emplace_back("--comfyui-model-path-index");
                arguments.emplace_back("0");
                arguments.emplace_back("--comfyui-model-file");
                arguments.emplace_back("nested/model.safetensors");
            }
        }
        else if (action == "template-file")
        {
            arguments.emplace_back("--comfyui-template-path");
            arguments.emplace_back("example-node/example_workflows/example.json");
        }
        else if (action == "view")
        {
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"filename":"image one.png","type":"output"})");
        }
        else if (action == "view-metadata")
        {
            arguments.emplace_back("--comfyui-metadata-folder");
            arguments.emplace_back("checkpoints");
            arguments.emplace_back("--comfyui-api-options");
            arguments.emplace_back(R"({"filename":"model.safetensors"})");
        }
        else if (action == "upload-image" || action == "upload-mask" || action == "asset-upload")
        {
            arguments.emplace_back("--comfyui-upload-file");
            arguments.emplace_back("images/input.png");
            if (action == "upload-mask")
            {
                arguments.emplace_back("--comfyui-api-options");
                arguments.emplace_back(R"({"original_ref":{"filename":"input.png"}})");
            }
        }
        if (action.starts_with("asset-"))
        {
            arguments.emplace_back("--http-headers");
            arguments.emplace_back(R"({"X-Proxy-Token":"comfy-asset"})");
        }
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageComfyuiApi) << action;
        EXPECT_EQ(cfg.cu.api_action, action) << action;
        EXPECT_EQ(cfg.cu.host, "localhost");
        EXPECT_EQ(cfg.cu.port, "8188");
        EXPECT_EQ(cfg.http_headers, action.starts_with("asset-") ? R"({"X-Proxy-Token":"comfy-asset"})" : "") << action;
        if (action == "events")
        {
            EXPECT_EQ(cfg.cu.client_id, "client-1");
            EXPECT_EQ(cfg.cu.event_count, 2);
        }
        if (action == "websocket")
        {
            EXPECT_EQ(cfg.cu.api_path, "/api/agent/events");
            EXPECT_EQ(cfg.cu.api_websocket_receive_count, 2);
            EXPECT_EQ(cfg.cu.api_websocket_token, "agent-secret");
            ASSERT_EQ(cfg.cu.api_websocket_messages.size(), 1U);
            EXPECT_EQ(nlohmann::json::parse(cfg.cu.api_websocket_messages.front()).at("type"), "ping");
        }
        if (action == "object-info") EXPECT_EQ(cfg.cu.api_node_class, "LoadImage");
        if (action == "models-folder") EXPECT_EQ(cfg.cu.api_model_folder, "checkpoints");
        if (action == "models-experimental-folder" || action == "model-preview") EXPECT_EQ(cfg.cu.api_model_folder, "checkpoints");
        if (action == "model-preview")
        {
            EXPECT_EQ(cfg.cu.api_model_path_index, "0");
            EXPECT_EQ(cfg.cu.api_model_file, "nested/model.safetensors");
        }
        if (action == "view-metadata") EXPECT_EQ(cfg.cu.api_metadata_folder, "checkpoints");
        if (action == "asset-get" || action == "asset-content" || action == "asset-update" || action == "asset-delete"
            || action == "asset-tags-add" || action == "asset-tags-remove") EXPECT_EQ(cfg.cu.api_asset_id, "01234567-89ab-cdef-0123-456789abcdef");
        if (action == "asset-content") EXPECT_EQ(cfg.cu.api_options, R"({"disposition":"inline"})");
        if (action == "asset-list") EXPECT_EQ(cfg.cu.api_options, R"({"tags_all":["output"],"limit":50,"sort":"created_at","order":"desc"})");
        if (action == "asset-seed") EXPECT_EQ(cfg.cu.api_options, R"({"roots":["output"],"wait":true})");
        if (action == "asset-export")
        {
            EXPECT_EQ(cfg.cu.api_options, R"({"asset_ids":["01234567-89ab-cdef-0123-456789abcdef"],"naming_strategy":"preserve"})");
        }
        if (action == "asset-export-status") EXPECT_EQ(cfg.cu.api_task_id, "01234567-89ab-cdef-0123-456789abcdef");
        if (action == "asset-export-url" || action == "asset-export-download")
            EXPECT_EQ(cfg.cu.api_export_name, "comfy-export-2026-12-04-example.zip");
        if (action == "asset-tags") EXPECT_EQ(cfg.cu.api_options, R"({"prefix":"model_type","include_zero":false})");
        if (action == "asset-tags-refine") EXPECT_EQ(cfg.cu.api_options, R"({"tags_all":["output"],"tags_any":"model_type:checkpoints,model_type:loras","name_contains":"model","limit":40})");
        if (action == "asset-hash-exists") EXPECT_EQ(cfg.cu.api_asset_hash, "blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        if (action == "asset-create-from-hash") EXPECT_EQ(cfg.cu.api_options, R"({"hash":"blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","tags":["output"]})");
        if (action == "asset-update") EXPECT_EQ(cfg.cu.api_options, R"({"name":"renamed","user_metadata":{"source":"hermit"}})");
        if (action == "asset-tags-add" || action == "asset-tags-remove") EXPECT_EQ(cfg.cu.api_options, R"({"tags":["favorite"]})");
        if (action == "upload-image" || action == "upload-mask") EXPECT_EQ(cfg.cu.upload_file, "images/input.png");
    }

    CommandLineArgs hash_upload_args{ "Hermit.exe", "comfyui", "asset-upload", "--comfyui-api-options",
        R"({"hash":"blake3:0000000000000000000000000000000000000000000000000000000000000000","tags":["output"]})" };
    hermit::Config hash_upload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(hash_upload_args.argc(), hash_upload_args.argv(), hash_upload_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(hash_upload_cfg.cu.api_action, "asset-upload");
    EXPECT_TRUE(hash_upload_cfg.cu.upload_file.empty());
    EXPECT_EQ(hash_upload_cfg.cu.api_options, R"({"hash":"blake3:0000000000000000000000000000000000000000000000000000000000000000","tags":["output"]})");

    CommandLineArgs missing_asset_hash_args{ "Hermit.exe", "comfyui", "asset-upload", "--comfyui-api-options", "{}" };
    hermit::Config missing_asset_hash_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_asset_hash_args.argc(), missing_asset_hash_args.argv(), missing_asset_hash_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_asset_input_args{ "Hermit.exe", "comfyui", "asset-upload" };
    hermit::Config missing_asset_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_asset_input_args.argc(), missing_asset_input_args.argv(), missing_asset_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs api_prefix_args{ "Hermit.exe", "comfyui", "system-stats", "--comfyui-api-prefix", "api" };
    hermit::Config api_prefix_cfg;
    EXPECT_EQ(hermit::command_line::Parse(api_prefix_args.argc(), api_prefix_args.argv(), api_prefix_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(api_prefix_cfg.cu.api_prefix, "api");

    EXPECT_EQ(api_prefix_cfg.cu.api_action, "system-stats");

    CommandLineArgs comfyui_typed_headers{ "Hermit.exe", "comfyui", "system-stats", "--http-headers", R"({"X-Proxy":"test"})" };
    hermit::Config comfyui_typed_headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(comfyui_typed_headers.argc(), comfyui_typed_headers.argv(), comfyui_typed_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(comfyui_typed_headers_cfg.http_headers, R"({"X-Proxy":"test"})");

    CommandLineArgs comfyui_generate_headers{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-prompt", "{}",
        "--http-headers", R"({"X-Proxy":"generate"})" };
    hermit::Config comfyui_generate_headers_cfg;
    EXPECT_EQ(hermit::command_line::Parse(comfyui_generate_headers.argc(), comfyui_generate_headers.argv(), comfyui_generate_headers_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(comfyui_generate_headers_cfg.http_headers, R"({"X-Proxy":"generate"})");

    CommandLineArgs request_args{ "Hermit.exe", "comfyui", "request", "--comfyui-api-method", "POST", "--comfyui-api-path",
        "/api/assets", "--comfyui-api-options", R"({"name":"example"})", "--comfyui-api-content-type", "application/json",
        "--http-headers", R"({"X-Client":"test"})", "--comfyui-api-raw-response" };
    hermit::Config request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(request_args.argc(), request_args.argv(), request_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(request_cfg.cu.api_method, "POST");
    EXPECT_EQ(request_cfg.cu.api_path, "/api/assets");
    EXPECT_EQ(request_cfg.cu.api_options, R"({"name":"example"})");
    EXPECT_EQ(request_cfg.http_headers, R"({"X-Client":"test"})");
    EXPECT_TRUE(request_cfg.cu.api_raw_response);

    CommandLineArgs custom_node_request_args{ "Hermit.exe", "comfyui", "request", "--comfyui-api-method", "POST",
        "--comfyui-api-path", "/example-node/submit", "--comfyui-api-body-file", "custom-node-form.bin",
        "--comfyui-api-content-type", "multipart/form-data; boundary=node-boundary",
        "--http-headers", R"({"X-Node-Token":"node-token"})" };
    hermit::Config custom_node_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(custom_node_request_args.argc(), custom_node_request_args.argv(), custom_node_request_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(custom_node_request_cfg.cu.api_method, "POST");
    EXPECT_EQ(custom_node_request_cfg.cu.api_path, "/example-node/submit");
    EXPECT_EQ(custom_node_request_cfg.cu.api_body_file, "custom-node-form.bin");
    EXPECT_EQ(custom_node_request_cfg.cu.api_content_type, "multipart/form-data; boundary=node-boundary");
    EXPECT_EQ(custom_node_request_cfg.http_headers, R"({"X-Node-Token":"node-token"})");

    CommandLineArgs invalid_request_args{ "Hermit.exe", "comfyui", "request", "--comfyui-api-method", "TRACE", "--comfyui-api-path", "/api/assets" };
    hermit::Config invalid_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_request_args.argc(), invalid_request_args.argv(), invalid_request_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs ambiguous_body_args{ "Hermit.exe", "comfyui", "request", "--comfyui-api-path", "/api/assets",
        "--comfyui-api-options", "{}", "--comfyui-api-body-file", "body.bin" };
    hermit::Config ambiguous_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ambiguous_body_args.argc(), ambiguous_body_args.argv(), ambiguous_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs websocket_missing_count{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-path", "/api/agent/events" };
    hermit::Config websocket_missing_count_cfg;
    EXPECT_EQ(hermit::command_line::Parse(websocket_missing_count.argc(), websocket_missing_count.argv(), websocket_missing_count_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs websocket_valid{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-path", "/api/agent/events",
        "--comfyui-api-websocket-send", R"({"type":"event"})", "--comfyui-api-websocket-send-binary-file", "frame.bin",
        "--comfyui-api-websocket-receive-count", "1" };
    hermit::Config websocket_valid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(websocket_valid.argc(), websocket_valid.argv(), websocket_valid_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(websocket_valid_cfg.cu.api_websocket_binary_files, (std::vector<std::string>{ "frame.bin" }));

    CommandLineArgs websocket_body{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-path", "/api/agent/events",
        "--comfyui-api-websocket-receive-count", "1", "--comfyui-api-options", "{}" };
    hermit::Config websocket_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(websocket_body.argc(), websocket_body.argv(), websocket_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs abbreviated_websocket_option{ "Hermit.exe", "comfyui", "websocket", "--comfyui-api-ws-receive-count", "1" };
    hermit::Config abbreviated_websocket_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abbreviated_websocket_option.argc(), abbreviated_websocket_option.argv(), abbreviated_websocket_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_prefix_args{ "Hermit.exe", "comfyui", "system-stats", "--comfyui-api-prefix", "v2" };
    hermit::Config invalid_prefix_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_prefix_args.argc(), invalid_prefix_args.argv(), invalid_prefix_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_embedding_routes_for_local_llm_backends)
{
    const std::vector<std::tuple<std::string, std::string, std::string>> backends
    {
        { "koboldcpp", "5001", "/api/embed" },
        { "lm-studio", "1234", "/v1/embeddings" },
        { "llama-cpp", "9931", "/v1/embeddings" },
        { "vllm", "8000", "/v1/embeddings" },
        { "ollama", "11434", "/api/embed" }
    };

    for (const auto& [name, port, target] : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", name, "--model", "embed-model", "--prompt", "text",
            "--http-headers", R"({"X-Proxy-Token":"embedding"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << name;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateEmbeddings) << name;
        EXPECT_EQ(cfg.llm.backend_name, name) << name;
        EXPECT_EQ(cfg.backend_connection.port, port) << name;
        EXPECT_EQ(cfg.llm.embedding_target, target) << name;
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"embedding"})") << name;
    }

    CommandLineArgs override_args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--model", "embed-model", "--embedding-target", "/custom/embed" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.llm.embedding_target, "/custom/embed");

    CommandLineArgs openai_ollama_args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--model", "embed-model",
        "--embedding-target", "/v1/embeddings" };
    hermit::Config openai_ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_ollama_args.argc(), openai_ollama_args.argv(), openai_ollama_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(openai_ollama_cfg.llm.embedding_target, "/v1/embeddings");

    CommandLineArgs lmstudio_rest_v0_args{ "Hermit.exe", "embeddings", "create", "--backend", "lm-studio", "--model", "embed-model",
        "--prompt", "text", "--embedding-target", "/api/v0/embeddings" };
    hermit::Config lmstudio_rest_v0_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_rest_v0_args.argc(), lmstudio_rest_v0_args.argv(), lmstudio_rest_v0_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lmstudio_rest_v0_cfg.llm.embedding_target, "/api/v0/embeddings");
}

TEST(ParseCommandLine, requires_model_and_rejects_unsupported_embedding_backends)
{
    CommandLineArgs missing_model{ "Hermit.exe", "embeddings", "create", "--backend", "ollama" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_backend{ "Hermit.exe", "embeddings", "create", "--backend", "stable-diffusion-webui", "--model", "embed-model" };
    hermit::Config unsupported_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_backend.argc(), unsupported_backend.argv(), unsupported_backend_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, accepts_multiple_embedding_inputs_and_json_options)
{
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--model", "embeddinggemma",
        "--embedding-input", "first", "second", "--embedding-options", R"({"truncate":false,"dimensions":256})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.llm.embedding_inputs, (std::vector<std::string>{ "first", "second" }));
    EXPECT_EQ(cfg.llm.embedding_options, R"({"truncate":false,"dimensions":256})");
}

TEST(ParseCommandLine, configures_llama_cpp_tokenize_and_detokenize)
{
    CommandLineArgs encode_args{ "Hermit.exe", "tokenize", "encode", "--backend", "llama-cpp", "--prompt", "hello",
        "--tokenize-json", R"({"with_pieces":true})", "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(encode_args.argc(), encode_args.argv(), encode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(encode_cfg.command_mode, hermit::CommandMode::kTokenize);
    EXPECT_EQ(encode_cfg.backend_connection.port, "9931");
    EXPECT_EQ(encode_cfg.llm.tokenize_target, "/tokenize");
    EXPECT_EQ(encode_cfg.http_headers, R"({"X-Proxy-Token":"token"})");

    CommandLineArgs decode_args{ "Hermit.exe", "tokenize", "decode", "--backend", "llama-cpp", "--token-ids", "5", "6",
        "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(decode_args.argc(), decode_args.argv(), decode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(decode_cfg.command_mode, hermit::CommandMode::kDetokenize);
    EXPECT_EQ(decode_cfg.llm.detokenize_target, "/detokenize");
    EXPECT_EQ(decode_cfg.llm.token_ids, (std::vector<int>{ 5, 6 }));

    CommandLineArgs tg_encode_args{ "Hermit.exe", "tokenize", "encode", "--backend", "text-generation-webui", "--prompt", "hello",
        "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config tg_encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_encode_args.argc(), tg_encode_args.argv(), tg_encode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_encode_cfg.backend_connection.port, "5000");
    EXPECT_EQ(tg_encode_cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(tg_encode_cfg.command_mode, hermit::CommandMode::kTokenize);
    EXPECT_EQ(tg_encode_cfg.http_headers, R"({"X-Proxy-Token":"token"})");

    CommandLineArgs tg_decode_args{ "Hermit.exe", "tokenize", "decode", "--backend", "text-generation-webui", "--token-ids", "5", "6",
        "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config tg_decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_decode_args.argc(), tg_decode_args.argv(), tg_decode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_decode_cfg.backend_connection.port, "5000");
    EXPECT_EQ(tg_decode_cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(tg_decode_cfg.command_mode, hermit::CommandMode::kDetokenize);

    CommandLineArgs kc_encode_args{ "Hermit.exe", "tokenize", "encode", "--backend", "koboldcpp", "--prompt", "hello",
        "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config kc_encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_encode_args.argc(), kc_encode_args.argv(), kc_encode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(kc_encode_cfg.command_mode, hermit::CommandMode::kTokenize);
    EXPECT_EQ(kc_encode_cfg.backend_connection.port, "5001");
    EXPECT_EQ(kc_encode_cfg.llm.tokenize_target, "/api/extra/tokencount");

    CommandLineArgs kc_decode_args{ "Hermit.exe", "tokenize", "decode", "--backend", "koboldcpp", "--token-ids", "3", "4",
        "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config kc_decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_decode_args.argc(), kc_decode_args.argv(), kc_decode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(kc_decode_cfg.command_mode, hermit::CommandMode::kDetokenize);
    EXPECT_EQ(kc_decode_cfg.llm.detokenize_target, "/api/extra/detokenize");

    CommandLineArgs vllm_encode_args{ "Hermit.exe", "tokenize", "encode", "--backend", "vllm", "--model", "served-model",
        "--prompt", "hello", "--tokenize-json", R"({"return_token_strs":true})", "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config vllm_encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_encode_args.argc(), vllm_encode_args.argv(), vllm_encode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_encode_cfg.command_mode, hermit::CommandMode::kTokenize);
    EXPECT_EQ(vllm_encode_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_encode_cfg.backend_connection.port, "8000");
    EXPECT_EQ(vllm_encode_cfg.llm.tokenize_target, "/tokenize");
    EXPECT_EQ(vllm_encode_cfg.http_headers, R"({"X-Proxy-Token":"token"})");

    CommandLineArgs vllm_encode_api_key_args{ "Hermit.exe", "tokenize", "encode", "--backend", "vllm",
        "--prompt", "hello", "--api-key", "unused-token" };
    hermit::Config vllm_encode_api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_encode_api_key_args.argc(), vllm_encode_api_key_args.argv(),
        vllm_encode_api_key_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs vllm_chat_encode_args{ "Hermit.exe", "tokenize", "encode", "--backend", "vllm", "--model", "served-model",
        "--tokenize-json", R"({"messages":[{"role":"user","content":"hello"}],"add_generation_prompt":false})" };
    hermit::Config vllm_chat_encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_chat_encode_args.argc(), vllm_chat_encode_args.argv(), vllm_chat_encode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(vllm_chat_encode_cfg.llm.prompt.empty());
    EXPECT_EQ(vllm_chat_encode_cfg.command_mode, hermit::CommandMode::kTokenize);

    CommandLineArgs vllm_decode_args{ "Hermit.exe", "tokenize", "decode", "--backend", "vllm", "--model", "served-model",
        "--token-ids", "5", "6", "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config vllm_decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_decode_args.argc(), vllm_decode_args.argv(), vllm_decode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_decode_cfg.command_mode, hermit::CommandMode::kDetokenize);
    EXPECT_EQ(vllm_decode_cfg.llm.detokenize_target, "/detokenize");
    EXPECT_EQ(vllm_decode_cfg.llm.token_ids, (std::vector<int>{ 5, 6 }));

    CommandLineArgs vllm_decode_api_key_args{ "Hermit.exe", "tokenize", "decode", "--backend", "vllm",
        "--token-ids", "5", "--api-key", "unused-token" };
    hermit::Config vllm_decode_api_key_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_decode_api_key_args.argc(), vllm_decode_api_key_args.argv(),
        vllm_decode_api_key_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs grammar_args{ "Hermit.exe", "grammar", "convert", "--backend", "koboldcpp", "--koboldcpp-json-to-grammar",
        R"({"schema":{"type":"object"}})", "--http-headers", R"({"X-Proxy-Token":"grammar"})" };
    hermit::Config grammar_cfg;
    EXPECT_EQ(hermit::command_line::Parse(grammar_args.argc(), grammar_args.argv(), grammar_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(grammar_cfg.command_mode, hermit::CommandMode::kConvertKcJsonToGrammar);
    EXPECT_EQ(grammar_cfg.backend_connection.port, "5001");
    EXPECT_EQ(grammar_cfg.kc.json_to_grammar_options, R"({"schema":{"type":"object"}})");
    EXPECT_EQ(grammar_cfg.http_headers, R"({"X-Proxy-Token":"grammar"})");

    CommandLineArgs unsupported_args{ "Hermit.exe", "tokenize", "encode", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, explicitly_enables_exec_macro_process_launch)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--security-allow-process-exec" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.allow_process_exec);
}

TEST(ParseCommandLine, configures_sb_audio_file_retrieval_route)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-audio-path", "D:\\models\\generated.wav",
        "--style-bert-vits2-audio-target", "/tools/GetAudio", "--style-bert-vits2-output-file", "copy.wav",
        "--http-headers", R"({"X-Proxy-Token":"style-bert-vits2"})" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSb);
    EXPECT_EQ(cfg.sb.audio_path, "D:\\models\\generated.wav");
    EXPECT_EQ(cfg.sb.audio_target, "/tools/GetAudio");
    EXPECT_EQ(cfg.sb.output_file, "copy.wav");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"style-bert-vits2"})");
}

TEST(ParseCommandLine, scopes_sb_generation_connection_and_timeout_options)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2",
        "--style-bert-vits2-host", "voice-host", "--style-bert-vits2-port", "5002",
        "--network-connect-timeout", "7", "--network-request-timeout", "30" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.sb.host, "voice-host");
    EXPECT_EQ(cfg.sb.port, "5002");
    EXPECT_EQ(cfg.timeout_connect, 7);
    EXPECT_EQ(cfg.timeout_request, 30);

    for (const auto& option : { std::vector<std::string>{ "--backend-host", "ignored-host" },
             std::vector<std::string>{ "--backend-port", "5002" } })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "generate", "--backend", "style-bert-vits2" };
        arguments.insert(arguments.end(), option.begin(), option.end());
        CommandLineArgs invalid_args{ arguments };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option.front();
    }
}

TEST(ParseCommandLine, configures_proxy_headers_for_style_bert_vits2_typed_commands)
{
    const std::vector<std::vector<std::string>> commands
    {
        { "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--http-headers", R"({"X-Proxy":"generate"})" },
        { "Hermit.exe", "editor", "version", "--backend", "style-bert-vits2", "--http-headers", R"({"X-Proxy":"editor"})" },
        { "Hermit.exe", "models", "editor-list", "--backend", "style-bert-vits2", "--http-headers", R"({"X-Proxy":"models"})" }
    };
    for (const auto& command : commands)
    {
        CommandLineArgs args{ command };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_FALSE(cfg.http_headers.empty());
    }
}

TEST(ParseCommandLine, configures_sb_voice_text_decoding_encoding)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-encoding", "utf-8" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSb);
    EXPECT_EQ(cfg.sb.encoding, "utf-8");
}

TEST(ParseCommandLine, applies_backend_options)
{
    CommandLineArgs sd_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-mode", "img2img", "--stable-diffusion-webui-steps", "40" };
    hermit::Config stable_diffusion_config;
    EXPECT_EQ(hermit::command_line::Parse(sd_args.argc(), sd_args.argv(), stable_diffusion_config), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stable_diffusion_config.command_mode, hermit::CommandMode::kSd);
    EXPECT_EQ(stable_diffusion_config.stable_diffusion.mode, hermit::StableDiffusionMode::kImg2img);
    EXPECT_EQ(stable_diffusion_config.stable_diffusion.common.steps, 40);

    CommandLineArgs sb_args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-language", "JP" };
    hermit::Config sb_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sb_args.argc(), sb_args.argv(), sb_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sb_cfg.sb.language, "JP");

    CommandLineArgs cu_args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-port", "9000" };
    hermit::Config cu_cfg;
    EXPECT_EQ(hermit::command_line::Parse(cu_args.argc(), cu_args.argv(), cu_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cu_cfg.cu.port, "9000");

    CommandLineArgs kc_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--koboldcpp-bypass-eos" };
    hermit::Config kc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_args.argc(), kc_args.argv(), kc_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(kc_cfg.kc.common.bypass_eos);
    EXPECT_TRUE(kc_cfg.kc.common.trim_stop);

    CommandLineArgs wrong_backend_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--koboldcpp-bypass-eos" };
    hermit::Config wrong_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend_args.argc(), wrong_backend_args.argv(), wrong_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, backend_option_names_use_kebab_case)
{
    CommandLineArgs kc_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--koboldcpp-dynamic-temperature-range", "0.5" };
    hermit::Config kc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_args.argc(), kc_args.argv(), kc_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.dynatemp_range, 0.5);

    CommandLineArgs old_kc_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--koboldcpp-dynatemp_range", "0.5" };
    hermit::Config old_kc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(old_kc_args.argc(), old_kc_args.argv(), old_kc_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config scoped_stable_diffusion_config{};
    const auto scoped_sd_options{ hermit::command_line::MakeOptionsDescription(scoped_stable_diffusion_config, "generate", {}, "stable-diffusion-webui") };
    EXPECT_NO_THROW(scoped_sd_options.find("stable-diffusion-webui-batch-size", false, false, false));

    CommandLineArgs sd_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-batch-size", "2" };
    hermit::Config stable_diffusion_config;
    EXPECT_EQ(hermit::command_line::Parse(sd_args.argc(), sd_args.argv(), stable_diffusion_config), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stable_diffusion_config.stable_diffusion.common.batch_size, 2);

    CommandLineArgs old_sd_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-batch_size", "2" };
    hermit::Config old_stable_diffusion_config;
    EXPECT_EQ(hermit::command_line::Parse(old_sd_args.argc(), old_sd_args.argv(), old_stable_diffusion_config),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, uses_descriptive_sampler_parameter_names)
{
    CommandLineArgs tg_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-dynamic-temperature-low", "0.6",
        "--text-generation-webui-dynamic-temperature-high", "1.4",
        "--dynamic-temperature-exponent", "1.2" };
    hermit::Config tg_cfg;
    ASSERT_EQ(hermit::command_line::Parse(tg_args.argc(), tg_args.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(tg_cfg.tg.common.dynatemp_low, 0.6);
    EXPECT_DOUBLE_EQ(tg_cfg.tg.common.dynatemp_high, 1.4);
    EXPECT_DOUBLE_EQ(tg_cfg.tg.common.dynatemp_exponent, 1.2);
    const auto tg_request = tg_cfg.llm.backend->GetRequestForCompletions("hello", tg_cfg.llm.backend->GetMaxTokens());
    EXPECT_DOUBLE_EQ(tg_request.at("dynatemp_exponent"), 1.2);

    CommandLineArgs kc_args{ "Hermit.exe", "generate", "--backend", "koboldcpp",
        "--typical-p", "0.9", "--koboldcpp-dynamic-temperature-range", "0.5",
        "--dynamic-temperature-exponent", "1.3", "--mirostat-mode", "2",
        "--top-a", "0.4", "--top-n-sigma", "1.5" };
    hermit::Config kc_cfg;
    ASSERT_EQ(hermit::command_line::Parse(kc_args.argc(), kc_args.argv(), kc_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.typical, 0.9);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.dynatemp_range, 0.5);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.dynatemp_exponent, 1.3);
    const auto kc_request = kc_cfg.llm.backend->GetRequestForCompletions("hello", kc_cfg.llm.backend->GetMaxTokens());
    EXPECT_DOUBLE_EQ(kc_request.at("dynatemp_exponent"), 1.3);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.mirostat, 2.0);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.top_a, 0.4);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.nsigma, 1.5);

    const std::vector<std::pair<std::string, std::string>> abbreviated_options
    {
        { "text-generation-webui", "--text-generation-webui-dynatemp-low" },
        { "text-generation-webui", "--text-generation-webui-dynatemp-high" },
        { "text-generation-webui", "--text-generation-webui-dynatemp-exponent" },
        { "text-generation-webui", "--text-generation-webui-dynamic-temperature-exponent" },
        { "koboldcpp", "--koboldcpp-typical" },
        { "koboldcpp", "--koboldcpp-dynatemp-range" },
        { "koboldcpp", "--koboldcpp-dynatemp-exponent" },
        { "koboldcpp", "--koboldcpp-dynamic-temperature-exponent" },
        { "koboldcpp", "--koboldcpp-mirostat" },
        { "koboldcpp", "--koboldcpp-mirostat-mode" },
        { "text-generation-webui", "--text-generation-webui-mirostat-mode" },
        { "text-generation-webui", "--text-generation-webui-top-a" },
        { "koboldcpp", "--koboldcpp-top-a" },
        { "text-generation-webui", "--text-generation-webui-top-n-sigma" },
        { "koboldcpp", "--koboldcpp-top-n-sigma" },
        { "koboldcpp", "--koboldcpp-nsigma" }
    };
    for (const auto& [backend, option] : abbreviated_options)
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", backend, option, "1" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const auto& backend : { "text-generation-webui", "koboldcpp" })
    {
        for (const auto& value : { "nan", "inf" })
        {
            CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", backend,
                "--dynamic-temperature-exponent", value };
            hermit::Config invalid_cfg;
            EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << backend << " " << value;
        }
    }
}

TEST(ParseCommandLine, uses_descriptive_style_bert_vits2_parameter_names)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2",
        "--style-bert-vits2-stochastic-duration-predictor-ratio", "0.35",
        "--style-bert-vits2-stochastic-duration-predictor-noise-scale", "0.7" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(cfg.sb.sdp_ratio, 0.35);
    EXPECT_DOUBLE_EQ(cfg.sb.noisew, 0.7);

    for (const auto* obsolete_option : { "--style-bert-vits2-sdp-ratio", "--style-bert-vits2-noisew" })
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", obsolete_option, "0.5" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << obsolete_option;
    }
}

TEST(ParseCommandLine, shares_tail_free_sampling_when_backend_semantics_match)
{
    for (const auto& backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(backend == std::string("text-generation-webui") ? default_cfg.tg.common.tfs : default_cfg.kc.common.tfs, 1.0);
        if (backend == std::string("text-generation-webui"))
        {
            EXPECT_THAT(default_cfg.tg.common.sampler_priority, testing::Contains("tfs"));
        }

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--tail-free-sampling", "0.65" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(backend == std::string("text-generation-webui") ? cfg.tg.common.tfs : cfg.kc.common.tfs, 0.65);
    }

    for (const auto& [backend, option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-tfs" }, { "koboldcpp", "--koboldcpp-tfs" },
        { "text-generation-webui", "--tfs" }, { "koboldcpp", "--tfs" } })
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", backend, option, "0.5" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const auto& value : { "-0.1", "1.1", "nan" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--tail-free-sampling", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--tail-free-sampling", "0.5" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, shares_top_a_and_top_n_sigma_with_backend_defaults)
{
    for (const auto& [backend, expected_top_a, expected_top_n_sigma] : std::vector<std::tuple<std::string, double, double>>{
        { "text-generation-webui", 0.0, 0.0 }, { "koboldcpp", 1.0, 0.0 } })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? default_cfg.tg.common.top_a : default_cfg.kc.common.top_a, expected_top_a);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? default_cfg.tg.common.top_n_sigma : default_cfg.kc.common.nsigma, expected_top_n_sigma);
        const nlohmann::json default_request = default_cfg.llm.backend->GetRequestForCompletions(
            "hello", default_cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(default_request.at(backend == "text-generation-webui" ? "top_n_sigma" : "nsigma"), 0.0);

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--top-a", "2.5", "--top-n-sigma", "2.5" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? cfg.tg.common.top_a : cfg.kc.common.top_a, 2.5);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? cfg.tg.common.top_n_sigma : cfg.kc.common.nsigma, 2.5);
    }

    for (const auto& [backend, option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-top-a" },
        { "koboldcpp", "--koboldcpp-top-a" },
        { "text-generation-webui", "--text-generation-webui-top-n-sigma" },
        { "koboldcpp", "--koboldcpp-top-n-sigma" } })
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", backend, option, "1" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const auto& option : { "--top-a", "--top-n-sigma" })
    {
        for (const auto& value : { "-0.1", "nan" })
        {
            CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", option, value };
            hermit::Config invalid_cfg;
            EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << option << " " << value;
        }
        CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", option, "1" };
        hermit::Config unsupported_cfg;
        EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }
}

TEST(ParseCommandLine, shares_generation_seed_across_text_backends)
{
    const std::vector<std::string> backends{
        "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama"
    };
    for (const auto& backend : backends)
    {
        SCOPED_TRACE(backend);
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--seed", "42" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        ASSERT_TRUE(cfg.text_generation.seed.has_value()) << backend;
        EXPECT_EQ(*cfg.text_generation.seed, 42) << backend;
        hermit::SetSeed(cfg);
        EXPECT_EQ(cfg.tg.common.seed, 42) << backend;
        EXPECT_EQ(cfg.kc.common.sampler_seed, 42) << backend;
        const auto request{ cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens()) };
        const auto& request_body{ request.is_array() ? request.at(0) : request };
        ASSERT_TRUE(request_body.is_object()) << request.dump();
        if (backend == "koboldcpp") EXPECT_EQ(request_body.at("sampler_seed"), 42);
        else if (backend == "ollama") EXPECT_EQ(request_body.at("options").at("seed"), 42);
        else EXPECT_EQ(request_body.at("seed"), 42);
    }

    for (const auto& backend : backends)
    {
        for (const auto& value : { "0", "1000000", "-1" })
        {
            CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--seed", value };
            hermit::Config cfg;
            EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << backend << " " << value;
        }
    }

    for (const auto& command : { "completions", "chat-completions" })
    {
        const std::string request_json{ command == std::string_view{ "completions" }
            ? R"({"prompt":"hello"})" : R"({"messages":[{"role":"user","content":"hello"}]})" };
        for (const auto& backend : backends)
        {
            CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", backend,
                "--request-json", request_json, "--seed", "42" };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << command << " " << backend;
            const nlohmann::json request = nlohmann::json::parse(cfg.llm.api_options);
            ASSERT_TRUE(request.is_object()) << command << " " << backend << " " << request.dump();
            EXPECT_EQ(request.at("seed"), 42) << command << " " << backend;
        }
    }

    CommandLineArgs incompatible_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--seed", "42", "--random-seed", "7" };
    hermit::Config incompatible_cfg;
    EXPECT_EQ(hermit::command_line::Parse(incompatible_args.argc(), incompatible_args.argv(), incompatible_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs request_incompatible_args{ "Hermit.exe", "chat-completions", "create", "--backend", "vllm",
        "--request-json", R"({"messages":[{"role":"user","content":"hello"}]})", "--seed", "42", "--random-seed", "7" };
    hermit::Config request_incompatible_cfg;
    EXPECT_EQ(hermit::command_line::Parse(request_incompatible_args.argc(), request_incompatible_args.argv(), request_incompatible_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs image_backend_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--seed", "42" };
    hermit::Config image_backend_cfg;
    ASSERT_EQ(hermit::command_line::Parse(image_backend_args.argc(), image_backend_args.argv(), image_backend_cfg),
        hermit::command_line::ParseResult::kSuccess);
    hermit::SetSeed(image_backend_cfg);
    EXPECT_EQ(image_backend_cfg.stable_diffusion.common.seed, 42);

    CommandLineArgs fixed_iteration_seed_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--random-seed", "731" };
    hermit::Config fixed_iteration_seed_cfg;
    ASSERT_EQ(hermit::command_line::Parse(fixed_iteration_seed_args.argc(), fixed_iteration_seed_args.argv(), fixed_iteration_seed_cfg),
        hermit::command_line::ParseResult::kSuccess);
    hermit::SetSeed(fixed_iteration_seed_cfg);
    EXPECT_EQ(fixed_iteration_seed_cfg.stable_diffusion.common.seed, 731);

    CommandLineArgs legacy_image_seed_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-seed", "42" };
    hermit::Config legacy_image_seed_cfg;
    EXPECT_EQ(hermit::command_line::Parse(legacy_image_seed_args.argc(), legacy_image_seed_args.argv(), legacy_image_seed_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    for (const auto& value : { "0", "1000000", "-1" })
    {
        CommandLineArgs invalid_image_seed_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--seed", value };
        hermit::Config invalid_image_seed_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_image_seed_args.argc(), invalid_image_seed_args.argv(), invalid_image_seed_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }
    for (const auto& value : { "0", "1000000", "-2" })
    {
        CommandLineArgs invalid_iteration_seed_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--random-seed", value };
        hermit::Config invalid_iteration_seed_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_iteration_seed_args.argc(), invalid_iteration_seed_args.argv(), invalid_iteration_seed_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    for (int iteration{}; iteration < 8; ++iteration)
    {
        hermit::Config random_seed_cfg;
        random_seed_cfg.seed = -1;
        hermit::SetSeed(random_seed_cfg);
        EXPECT_GE(random_seed_cfg.tg.common.seed, 1);
        EXPECT_LE(random_seed_cfg.tg.common.seed, 999999);
        EXPECT_EQ(random_seed_cfg.kc.common.sampler_seed, random_seed_cfg.tg.common.seed);
        EXPECT_EQ(random_seed_cfg.stable_diffusion.common.seed, random_seed_cfg.tg.common.seed);
    }

    CommandLineArgs responses_args{ "Hermit.exe", "responses", "create", "--backend", "llama-cpp",
        "--request-json", R"({"model":"m","input":"hi"})", "--seed", "42" };
    hermit::Config responses_cfg;
    EXPECT_EQ(hermit::command_line::Parse(responses_args.argc(), responses_args.argv(), responses_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, shares_frequency_penalty_only_when_backend_semantics_match)
{
    const std::vector<std::string> backends{
        "text-generation-webui", "lm-studio", "llama-cpp", "vllm", "ollama"
    };
    for (const auto& backend : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--frequency-penalty", "0.75" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        if (backend == "ollama")
        {
            const auto body = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
            EXPECT_DOUBLE_EQ(body.at("options").at("frequency_penalty"), 0.75);
        }
        else
        {
            EXPECT_DOUBLE_EQ(cfg.tg.common.frequency_penalty, 0.75);
        }
    }

    for (const auto& command : { "completions", "chat-completions" })
    {
        const std::string request_json{ command == std::string_view{ "completions" }
            ? R"({"prompt":"hello"})" : R"({"messages":[{"role":"user","content":"hello"}]})" };
        for (const auto& backend : backends)
        {
            CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", backend,
                "--request-json", request_json, "--frequency-penalty", "-1.25" };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << command << " " << backend;
            EXPECT_DOUBLE_EQ(nlohmann::json::parse(cfg.llm.api_options).at("frequency_penalty"), -1.25);
        }
    }

    for (const auto& command : { "native-chat", "native-generate" })
    {
        CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", "ollama",
            "--request-json", command == std::string_view{ "native-chat" }
                ? R"({"messages":[{"role":"user","content":"hello"}],"options":{"temperature":0.4}})"
                : R"({"prompt":"hello","options":{"temperature":0.4}})",
            "--frequency-penalty", "2" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << command;
        const auto body = nlohmann::json::parse(cfg.llm.api_options);
        EXPECT_DOUBLE_EQ(body.at("options").at("frequency_penalty"), 2.0);
        EXPECT_DOUBLE_EQ(body.at("options").at("temperature"), 0.4);
    }

    for (const auto& value : { "-2.01", "2.01", "nan" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--frequency-penalty", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--frequency-penalty", "0.5" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-frequency-penalty", "0.5" };
    hermit::Config obsolete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, shares_presence_penalty_across_all_text_generation_interfaces)
{
    const std::vector<std::string> backends{
        "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama"
    };
    for (const auto& backend : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--presence-penalty", "0.65" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        const auto body = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        const auto& effective_body = body.is_array() ? body.at(0) : body;
        if (backend == "ollama") EXPECT_DOUBLE_EQ(effective_body.at("options").at("presence_penalty"), 0.65);
        else EXPECT_DOUBLE_EQ(effective_body.at("presence_penalty"), 0.65);
    }

    for (const auto& command : { "completions", "chat-completions" })
    {
        const std::string request_json{ command == std::string_view{ "completions" }
            ? R"({"prompt":"hello"})" : R"({"messages":[{"role":"user","content":"hello"}]})" };
        for (const auto& backend : backends)
        {
            CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", backend,
                "--request-json", request_json, "--presence-penalty", "-1.25" };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << command << " " << backend;
            EXPECT_DOUBLE_EQ(nlohmann::json::parse(cfg.llm.api_options).at("presence_penalty"), -1.25);
        }
    }

    for (const auto& command : { "native-chat", "native-generate" })
    {
        CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", "ollama",
            "--request-json", command == std::string_view{ "native-chat" }
                ? R"({"messages":[{"role":"user","content":"hello"}],"options":{"temperature":0.4}})"
                : R"({"prompt":"hello","options":{"temperature":0.4}})",
            "--presence-penalty", "2" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << command;
        const auto body = nlohmann::json::parse(cfg.llm.api_options);
        EXPECT_DOUBLE_EQ(body.at("options").at("presence_penalty"), 2.0);
        EXPECT_DOUBLE_EQ(body.at("options").at("temperature"), 0.4);
    }

    for (const auto& value : { "-2.01", "2.01", "nan" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--presence-penalty", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-presence-penalty", "0.5" };
    hermit::Config obsolete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, shares_repetition_penalty_range_when_backend_semantics_match)
{
    for (const auto& [backend, expected] : std::vector<std::pair<std::string, double>>{
        { "text-generation-webui", 1.0 }, { "koboldcpp", 1.0 } })
    {
        CommandLineArgs defaults{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(defaults.argc(), defaults.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? cfg.tg.common.repetition_penalty : cfg.kc.common.rep_pen, expected);
        const nlohmann::json default_request = cfg.llm.backend->GetRequestForCompletions(
            "hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_DOUBLE_EQ(default_request.at(backend == "text-generation-webui" ? "repetition_penalty" : "rep_pen"), 1.0);
    }

    CommandLineArgs koboldcpp_args{ "Hermit.exe", "generate", "--backend", "koboldcpp",
        "--repetition-penalty", "1.15", "--repetition-penalty-range", "256" };
    hermit::Config koboldcpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_args.argc(), koboldcpp_args.argv(), koboldcpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(koboldcpp_cfg.kc.common.rep_pen, 1.15);

    EXPECT_EQ(koboldcpp_cfg.kc.common.rep_pen_range, 256);

    CommandLineArgs textgen_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--repetition-penalty", "0.8", "--repetition-penalty-range", "128" };
    hermit::Config textgen_cfg;
    EXPECT_EQ(hermit::command_line::Parse(textgen_args.argc(), textgen_args.argv(), textgen_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(textgen_cfg.tg.common.repetition_penalty, 0.8);

    EXPECT_EQ(textgen_cfg.tg.common.repetition_penalty_range, 128);

    for (const auto& [backend, obsolete_option] : std::vector<std::pair<std::string, std::string>>{
        { "koboldcpp", "--koboldcpp-repetition-penalty" },
        { "text-generation-webui", "--text-generation-webui-repetition-penalty" },
        { "koboldcpp", "--koboldcpp-repetition-penalty-range" },
        { "text-generation-webui", "--text-generation-webui-repetition-penalty-range" } })
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", backend, obsolete_option, "64" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << obsolete_option;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama",
        "--repetition-penalty-range", "64" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs negative_args{ "Hermit.exe", "generate", "--backend", "koboldcpp",
        "--repetition-penalty-range", "-1" };
    hermit::Config negative_cfg;
    EXPECT_EQ(hermit::command_line::Parse(negative_args.argc(), negative_args.argv(), negative_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_coefficient{ "Hermit.exe", "generate", "--backend", "ollama", "--repetition-penalty", "1.2" };
    hermit::Config unsupported_coefficient_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_coefficient.argc(), unsupported_coefficient.argv(), unsupported_coefficient_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs koboldcpp_below_minimum{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--repetition-penalty", "0.8" };
    hermit::Config koboldcpp_below_minimum_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_below_minimum.argc(), koboldcpp_below_minimum.argv(), koboldcpp_below_minimum_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs textgen_non_finite{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--repetition-penalty", "nan" };
    hermit::Config textgen_non_finite_cfg;
    EXPECT_EQ(hermit::command_line::Parse(textgen_non_finite.argc(), textgen_non_finite.argv(), textgen_non_finite_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, accepts_explicit_false_for_default_true_boolean_options)
{
    CommandLineArgs text_generation_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-sampling-enabled", "false" };
    hermit::Config text_generation_config;
    EXPECT_EQ(hermit::command_line::Parse(text_generation_args.argc(), text_generation_args.argv(), text_generation_config),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(text_generation_config.tg.common.do_sample);

    CommandLineArgs koboldcpp_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--koboldcpp-trim-stop", "false" };
    hermit::Config koboldcpp_config;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_args.argc(), koboldcpp_args.argv(), koboldcpp_config),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(koboldcpp_config.kc.common.trim_stop);

    CommandLineArgs stable_diffusion_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-send-images", "false" };
    hermit::Config stable_diffusion_config;
    EXPECT_EQ(hermit::command_line::Parse(stable_diffusion_args.argc(), stable_diffusion_args.argv(), stable_diffusion_config),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(stable_diffusion_config.stable_diffusion.common.send_images);
}

TEST(ParseCommandLine, separates_sd_common_and_img2img_seed_resize_options)
{
    CommandLineArgs args
    {
        "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-seed-resize-from-height", "512",
        "--stable-diffusion-webui-seed-resize-from-width", "768",
        "--stable-diffusion-webui-img2img-seed-resize-from-height", "640",
        "--stable-diffusion-webui-img2img-seed-resize-from-width", "896"
    };
    hermit::Config cfg;
    const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };

    EXPECT_EQ(result, hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.stable_diffusion.common.seed_resize_from_h, 512);
    EXPECT_EQ(cfg.stable_diffusion.common.seed_resize_from_w, 768);
    EXPECT_EQ(cfg.stable_diffusion.img2img.seed_resize_from_h, 640);
    EXPECT_EQ(cfg.stable_diffusion.img2img.seed_resize_from_w, 896);
}

TEST(ParseCommandLine, uses_descriptive_stable_diffusion_webui_options)
{
    CommandLineArgs args
    {
        "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-prompt", "portrait",
        "--stable-diffusion-webui-adetailer-enable", "--stable-diffusion-webui-adetailer-model", "face.pt",
        "--stable-diffusion-webui-adetailer-prompt", "detail", "--stable-diffusion-webui-adetailer-negative-prompt", "blur",
        "--stable-diffusion-webui-enable-high-resolution", "--stable-diffusion-webui-first-pass-image", "base64-image",
        "--stable-diffusion-webui-first-phase-width", "640", "--stable-diffusion-webui-first-phase-height", "768",
        "--stable-diffusion-webui-high-resolution-scale", "2", "--stable-diffusion-webui-high-resolution-upscaler", "Lanczos",
        "--stable-diffusion-webui-high-resolution-second-pass-steps", "12",
        "--stable-diffusion-webui-high-resolution-resize-width", "1280",
        "--stable-diffusion-webui-high-resolution-resize-height", "1536",
        "--stable-diffusion-webui-high-resolution-checkpoint-name", "refiner.safetensors",
        "--stable-diffusion-webui-seed-resize-from-height", "512", "--stable-diffusion-webui-seed-resize-from-width", "768",
        "--stable-diffusion-webui-negative-guidance-minimum-sigma", "2", "--stable-diffusion-webui-sigma-churn", "3",
        "--stable-diffusion-webui-sigma-maximum", "4", "--stable-diffusion-webui-sigma-minimum", "5",
        "--stable-diffusion-webui-sigma-noise", "6"
    };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable);
    EXPECT_EQ(cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_model, "face.pt");
    EXPECT_EQ(cfg.stable_diffusion.txt2img.firstpass_image, "base64-image");
    EXPECT_EQ(cfg.stable_diffusion.txt2img.firstphase_width, 640);
    EXPECT_EQ(cfg.stable_diffusion.txt2img.hr_resize_x, 1280);
    EXPECT_EQ(cfg.stable_diffusion.common.s_min_uncond, 2);
    EXPECT_EQ(cfg.stable_diffusion.common.s_tmax, 4);
    EXPECT_EQ(cfg.stable_diffusion.common.s_tmin, 5);
    EXPECT_EQ(cfg.stable_diffusion.common.s_noise, 6);

    CommandLineArgs img2img_args
    {
        "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-mode", "img2img",
        "--stable-diffusion-webui-initial-images", "input.png", "--stable-diffusion-webui-img2img-seed-resize-from-height", "640",
        "--stable-diffusion-webui-img2img-seed-resize-from-width", "896", "--stable-diffusion-webui-inpaint-full-resolution",
        "--stable-diffusion-webui-inpaint-full-resolution-padding", "32"
    };
    hermit::Config img2img_cfg;
    ASSERT_EQ(hermit::command_line::Parse(img2img_args.argc(), img2img_args.argv(), img2img_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(img2img_cfg.stable_diffusion.img2img.init_images, (std::vector<std::string>{ "input.png" }));
    EXPECT_EQ(img2img_cfg.stable_diffusion.img2img.seed_resize_from_h, 640);
    EXPECT_EQ(img2img_cfg.stable_diffusion.img2img.seed_resize_from_w, 896);
    EXPECT_EQ(img2img_cfg.stable_diffusion.img2img.inpaint_full_res_padding, 32);
}

TEST(ParseCommandLine, rejects_stable_diffusion_options_for_inactive_generation_mode)
{
    const std::vector<std::vector<std::string>> incompatible_options
    {
        { "txt2img", "--stable-diffusion-webui-initial-images", "input.png" },
        { "txt2img", "--stable-diffusion-webui-img2img-target", "/custom/img2img" },
        { "img2img", "--stable-diffusion-webui-enable-high-resolution" },
        { "img2img", "--stable-diffusion-webui-txt2img-target", "/custom/txt2img" }
    };
    for (const auto& incompatible : incompatible_options)
    {
        std::vector<std::string> argv{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
            "--stable-diffusion-webui-mode", incompatible[0] };
        argv.insert(argv.end(), incompatible.begin() + 1, incompatible.end());
        CommandLineArgs args{ argv };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << incompatible[0] << " " << incompatible[1];
    }

    const std::filesystem::path config_path{ std::filesystem::current_path() / "runtime-sdwebui-mode-option-scope.ini" };
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove(path); }
    } cleanup{ config_path };
    {
        std::ofstream config{ config_path };
        ASSERT_TRUE(config.is_open());
        config << "stable-diffusion-webui-initial-images=input.png\n";
    }
    CommandLineArgs ini_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-mode", "txt2img", "--config", config_path.string() };
    hermit::Config ini_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ini_args.argc(), ini_args.argv(), ini_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, shares_guidance_scale_across_text_and_image_generation)
{
    CommandLineArgs text_default_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui" };
    hermit::Config text_default_cfg;
    ASSERT_EQ(hermit::command_line::Parse(text_default_args.argc(), text_default_args.argv(), text_default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(text_default_cfg.tg.common.guidance_scale, 1.0);

    CommandLineArgs text_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--guidance-scale", "1.5" };
    hermit::Config text_cfg;
    ASSERT_EQ(hermit::command_line::Parse(text_args.argc(), text_args.argv(), text_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(text_cfg.tg.common.guidance_scale, 1.5);

    CommandLineArgs image_default_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui" };
    hermit::Config image_default_cfg;
    ASSERT_EQ(hermit::command_line::Parse(image_default_args.argc(), image_default_args.argv(), image_default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(image_default_cfg.stable_diffusion.common.cfg_scale, 7.0);
    EXPECT_DOUBLE_EQ(image_default_cfg.stable_diffusion.img2img.image_cfg_scale, 1.0);

    CommandLineArgs image_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--guidance-scale", "8", "--stable-diffusion-webui-image-guidance-scale", "0.75" };
    hermit::Config image_cfg;
    ASSERT_EQ(hermit::command_line::Parse(image_args.argc(), image_args.argv(), image_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(image_cfg.stable_diffusion.common.cfg_scale, 8.0);
    EXPECT_DOUBLE_EQ(image_cfg.stable_diffusion.img2img.image_cfg_scale, 0.75);

    const std::vector<std::pair<std::string, std::string>> obsolete_options
    {
        { "text-generation-webui", "--text-generation-webui-guidance-scale" },
        { "stable-diffusion-webui", "--stable-diffusion-webui-cfg-scale" },
        { "stable-diffusion-webui", "--stable-diffusion-webui-image-cfg-scale" }
    };
    for (const auto& [backend, obsolete_option] : obsolete_options)
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", backend, obsolete_option, "1" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << obsolete_option;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--guidance-scale", "1" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_abbreviated_stable_diffusion_webui_options)
{
    const std::vector<std::pair<std::string, bool>> obsolete_options
    {
        { "--stable-diffusion-webui-ad-enable", false },
        { "--stable-diffusion-webui-ad-model", true },
        { "--stable-diffusion-webui-ad-prompt", true },
        { "--stable-diffusion-webui-ad-negative-prompt", true },
        { "--stable-diffusion-webui-init-images", true },
        { "--stable-diffusion-webui-enable-hr", false },
        { "--stable-diffusion-webui-firstpass-image", true },
        { "--stable-diffusion-webui-firstphase-width", true },
        { "--stable-diffusion-webui-firstphase-height", true },
        { "--stable-diffusion-webui-hr-scale", true },
        { "--stable-diffusion-webui-hr-upscaler", true },
        { "--stable-diffusion-webui-hr-second-pass-steps", true },
        { "--stable-diffusion-webui-hr-resize-x", true },
        { "--stable-diffusion-webui-hr-resize-y", true },
        { "--stable-diffusion-webui-hr-checkpoint-name", true },
        { "--stable-diffusion-webui-seed-resize-from-h", true },
        { "--stable-diffusion-webui-seed-resize-from-w", true },
        { "--stable-diffusion-webui-img2img-seed-resize-from-h", true },
        { "--stable-diffusion-webui-img2img-seed-resize-from-w", true },
        { "--stable-diffusion-webui-inpaint-full-res", false },
        { "--stable-diffusion-webui-inpaint-full-res-padding", true },
        { "--stable-diffusion-webui-s-min-uncond", true },
        { "--stable-diffusion-webui-s-churn", true },
        { "--stable-diffusion-webui-s-tmax", true },
        { "--stable-diffusion-webui-s-tmin", true },
        { "--stable-diffusion-webui-s-noise", true }
    };
    for (const auto& [name, takes_value] : obsolete_options)
    {
        std::vector<std::string> argv{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-prompt", "portrait", name };
        if (takes_value) argv.emplace_back("1");
        CommandLineArgs args{ argv };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << name;
    }

    CommandLineArgs obsolete_function_index
    {
        "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-api-gradio-fn-index", "3",
        "--stable-diffusion-api-options", "[\"prompt\"]"
    };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(obsolete_function_index.argc(), obsolete_function_index.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, accepts_stable_diffusion_webui_generation_options)
{
    CommandLineArgs args
    {
        "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-generation-options", R"({"custom_extension_field":true})",
        "--http-headers", R"({"X-Proxy-Token":"image-generation"})"
    };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.stable_diffusion.generation_options, R"({"custom_extension_field":true})");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"image-generation"})");
}

struct HelpOptionTest : testing::TestWithParam<const char*> {};

TEST_P(HelpOptionTest, help)
{
    const char* option{ GetParam() };
    CommandLineArgs args{ "Hermit.exe", option };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    hermit::command_line::ParseResult result{};
    hermit::Config cfg;
    EXPECT_NO_THROW({
        result = hermit::command_line::Parse(args.argc(), args.argv(), cfg);
        });
    EXPECT_EQ(result, hermit::command_line::ParseResult::kHelp);

    const std::string cout_output{ cout.str() };
    EXPECT_THAT(cout_output, testing::HasSubstr("使い方:"));
}

INSTANTIATE_TEST_SUITE_P(
    parse,
    HelpOptionTest,
    testing::Values("--help", "-h")
);

TEST(parse, unrecognised_options)
{
    CommandLineArgs args{ "Hermit.exe", "--unrecognised-option" };
    const ScopedOstreamRedirect cerr{ boost::nowide::cerr };

    hermit::command_line::ParseResult result{};
    hermit::Config cfg;
    result = hermit::command_line::Parse(args.argc(), args.argv(), cfg);
    EXPECT_EQ(result, hermit::command_line::ParseResult::kProgramOptionsError);

    const std::string cerr_output{ cerr.str() };
    EXPECT_THAT(cerr_output, testing::HasSubstr("unrecognised option"));
    EXPECT_THAT(cerr_output, testing::HasSubstr("--unrecognised-option"));
}

TEST(parse, rejects_invalid_backend_modes)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "create-process" };
    const ScopedOstreamRedirect cerr{ boost::nowide::cerr };
    hermit::Config cfg;

    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(parse, routes_server_and_png_commands)
{
    {
        CommandLineArgs backend_args{ "Hermit.exe", "png", "extract", "--backend", "vllm" };
        hermit::Config backend_cfg;
        EXPECT_EQ(hermit::command_line::Parse(backend_args.argc(), backend_args.argv(), backend_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
    {
        CommandLineArgs args{ "Hermit.exe", "server", "start", "--executable", "server.exe", "--arguments=--model sample",
            "--ready-host", "127.0.0.1", "--ready-port", "5100", "--ready-retry-count", "8", "--ready-retry-delay-ms", "250" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateProcess);
        EXPECT_EQ(cfg.proc.server_executable_file, "server.exe");
        EXPECT_EQ(cfg.proc.server_arguments, "--model sample");
        EXPECT_EQ(cfg.proc.server_host, "127.0.0.1");
        EXPECT_EQ(cfg.proc.server_port, "5100");
        EXPECT_EQ(cfg.proc.server_max_retries, 8);
        EXPECT_EQ(cfg.proc.server_wait_ms, 250);

        for (const auto& removed_option : std::vector<std::vector<std::string>>
            {
                { "Hermit.exe", "server", "start", "--process-executable", "server.exe" },
                { "Hermit.exe", "server", "start", "--process-arguments=--flag" },
                { "Hermit.exe", "server", "start", "--process-host", "localhost" },
                { "Hermit.exe", "server", "start", "--process-port", "5000" },
                { "Hermit.exe", "server", "start", "--process-max-retries", "5" },
                { "Hermit.exe", "server", "start", "--process-wait-ms", "100" }
            })
        {
            CommandLineArgs removed_option_args{ removed_option };
            hermit::Config removed_option_cfg;
            EXPECT_EQ(hermit::command_line::Parse(removed_option_args.argc(), removed_option_args.argv(), removed_option_cfg),
                hermit::command_line::ParseResult::kProgramOptionsError);
        }
    }
    {
        CommandLineArgs missing_executable_args{ "Hermit.exe", "server", "start" };
        hermit::Config missing_executable_cfg;
        EXPECT_EQ(hermit::command_line::Parse(missing_executable_args.argc(), missing_executable_args.argv(), missing_executable_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
    {
        CommandLineArgs args{ "Hermit.exe", "server", "stop", "--executable", "server.exe" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTerminateProcess);
        EXPECT_EQ(cfg.proc.server_executable_file, "server.exe");
    }
    {
        CommandLineArgs args{ "Hermit.exe", "server", "stop", "--executable", "server.exe", "--ready-port", "5100" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
    {
        CommandLineArgs missing_executable_args{ "Hermit.exe", "server", "stop" };
        hermit::Config missing_executable_cfg;
        EXPECT_EQ(hermit::command_line::Parse(missing_executable_args.argc(), missing_executable_args.argv(), missing_executable_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }
    for (const std::string& action : { "start", "stop" })
    {
        CommandLineArgs backend_args{ "Hermit.exe", "server", action, "--backend", "vllm", "--executable", "server.exe" };
        hermit::Config backend_cfg;
        EXPECT_EQ(hermit::command_line::Parse(backend_args.argc(), backend_args.argv(), backend_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << action;
        for (const std::vector<std::string>& connection_option : {
            std::vector<std::string>{ "--api-key", "token" },
            std::vector<std::string>{ "--backend-host", "api.example" },
            std::vector<std::string>{ "--backend-port", "8000" },
            std::vector<std::string>{ "--network-connect-timeout", "5" },
            std::vector<std::string>{ "--network-request-timeout", "10" } })
        {
            std::vector<std::string> arguments{ "Hermit.exe", "server", action, "--backend", "vllm", "--executable", "server.exe" };
            arguments.insert(arguments.end(), connection_option.begin(), connection_option.end());
            CommandLineArgs invalid_args{ arguments };
            hermit::Config invalid_cfg;
            EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << action << " " << connection_option.front();
        }
        for (const std::vector<std::string>& network_option : {
            std::vector<std::string>{ "--network-connect-timeout", "5" },
            std::vector<std::string>{ "--network-request-timeout", "10" } })
        {
            std::vector<std::string> arguments{ "Hermit.exe", "server", action, "--executable", "server.exe" };
            arguments.insert(arguments.end(), network_option.begin(), network_option.end());
            CommandLineArgs invalid_args{ arguments };
            hermit::Config invalid_cfg;
            EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << action << " " << network_option.front();
        }
    }
    {
        CommandLineArgs args{ "Hermit.exe", "server", "shutdown", "--backend", "koboldcpp" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageKcServerFeature);
        EXPECT_EQ(cfg.llm.backend_name, "koboldcpp");
        EXPECT_EQ(cfg.backend_connection.port, "5001");
        EXPECT_EQ(cfg.llm.api_method, "POST");
        EXPECT_EQ(cfg.llm.api_path, "/api/extra/shutdown");
        EXPECT_EQ(cfg.llm.model_action, "server-shutdown");
    }
    {
        CommandLineArgs args{ "Hermit.exe", "server", "shutdown", "--backend", "vllm" };
        const ScopedOstreamRedirect cerr{ boost::nowide::cerr };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
    {
        CommandLineArgs args{ "Hermit.exe", "png", "extract" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kExtractPngParameters);
    }
}

TEST(parse, rejects_legacy_mode_cli_syntax)
{
    for (const std::vector<std::string>& values : {
        std::vector<std::string>{ "Hermit.exe", "--mode", "text-generation-webui" }
    })
    {
        CommandLineArgs args{ values };
        const ScopedOstreamRedirect cerr{ boost::nowide::cerr };
        hermit::Config cfg;
        const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };
        EXPECT_EQ(result, hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(test_exception_safe_main, unrecognised_option)
{
    CommandLineArgs args{ "Hermit.exe", "--unrecognised-option" };
    const ScopedOstreamRedirect cerr{ boost::nowide::cerr };

    int result{};
    EXPECT_NO_THROW({
        result = hermit::ExceptionSafeMain(args.argc(), args.argv());
        });
    EXPECT_NE(result, 0);
}

TEST(ExceptionSafeMain, help)
{
    CommandLineArgs args{ "Hermit.exe", "--help" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    int result{};
    EXPECT_NO_THROW({
        result = hermit::ExceptionSafeMain(args.argc(), args.argv());
        });
    EXPECT_EQ(result, 0);
}

TEST(ExceptionSafeMain, help_short)
{
    CommandLineArgs args{ "Hermit.exe", "-h" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    int result{};
    EXPECT_NO_THROW({
        result = hermit::ExceptionSafeMain(args.argc(), args.argv());
        });
    EXPECT_EQ(result, 0);
}

TEST(ExceptionSafeMain, saves_vllm_generated_text_to_output_file)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-text-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/completions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json; charset=UTF-8");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (body.value("echo", false))
        {
            const std::string prompt{ body.at("prompt").get<std::string>() };
            response.body() = prompt == "integration prompt"
                ? R"({"usage":{"prompt_tokens":2}})"
                : R"({"usage":{"prompt_tokens":4}})";
        }
        else
        {
            EXPECT_EQ(body.at("prompt"), "integration prompt");
            response.body() = R"({"choices":[{"text":"generated answer"}]})";
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--prompt", "integration prompt", "--output-file", "answers/result.txt",
        "--min-completion-tokens", "1", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 3U);
    const std::filesystem::path output_path{ output_root / "answers" / "result.txt" };
    std::ifstream output{ output_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << output_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "generated answer");
}

TEST(ExceptionSafeMain, saves_vllm_generated_images_with_numbered_format_extensions)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-image-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };

    const std::string response_body{ R"({"created":1701234567,"data":[{"b64_json":"/9j/4A=="},{"b64_json":"/9j/4A=="}]})" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/images/generations");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "Qwen/Qwen-Image");
        EXPECT_EQ(body.at("n"), 2);
        EXPECT_EQ(body.at("output_format"), "jpeg");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "Qwen/Qwen-Image", "--request-json",
        R"({"prompt":"portrait","n":2,"output_format":"jpeg"})", "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "renders/portrait.png" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);

    for (const std::string_view filename : { "portrait-1.jpg", "portrait-2.jpg" })
    {
        const std::filesystem::path image_path{ output_root / "renders" / filename };
        std::ifstream image{ image_path, std::ios::binary };
        ASSERT_TRUE(image.is_open()) << image_path;
        const std::string bytes{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} };
        EXPECT_EQ(bytes, (std::string{ "\xFF\xD8\xFF\xE0", 4 }));
    }
}

TEST(ExceptionSafeMain, maps_stable_diffusion_generation_options_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-stable-diffusion-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    {
        const std::string bytes{ "first-pass" };
        std::ofstream input{ output_root / "inputs" / "first-pass.png", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/txt2img");
        EXPECT_EQ(request["X-Proxy-Token"], "sd-webui");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("prompt"), "a blue square");
        EXPECT_EQ(body.at("negative_prompt"), "blurry");
        EXPECT_EQ(body.at("cfg_scale"), 7.5);
        EXPECT_EQ(body.at("steps"), 23);
        EXPECT_EQ(body.at("sampler_name"), "Euler");
        EXPECT_EQ(body.at("width"), 640);
        EXPECT_EQ(body.at("height"), 768);
        EXPECT_EQ(body.at("seed"), 1234);
        EXPECT_EQ(body.at("firstpass_image"), "Zmlyc3QtcGFzcw==");
        EXPECT_EQ(body.at("enable_hr"), true);
        EXPECT_EQ(body.at("firstphase_width"), 320);
        EXPECT_EQ(body.at("firstphase_height"), 384);
        EXPECT_EQ(body.at("hr_scale"), 2.0);
        EXPECT_EQ(body.at("custom_extension_field"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"images":["aW1hZ2U="]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-host", "127.0.0.1",
        "--stable-diffusion-webui-port", server.port(), "--stable-diffusion-webui-prompt", "a blue square", "--stable-diffusion-webui-negative-prompt",
        "blurry", "--guidance-scale", "7.5", "--stable-diffusion-webui-steps", "23", "--stable-diffusion-webui-sampler-name",
        "Euler", "--stable-diffusion-webui-width", "640", "--stable-diffusion-webui-height", "768",
        "--stable-diffusion-webui-enable-high-resolution", "--stable-diffusion-webui-first-pass-image", "inputs/first-pass.png",
        "--stable-diffusion-webui-first-phase-width", "320", "--stable-diffusion-webui-first-phase-height", "384",
        "--stable-diffusion-webui-high-resolution-scale", "2",
        "--seed", "1234", "--stable-diffusion-webui-generation-options",
        R"({"custom_extension_field":true})", "--http-headers", R"({"X-Proxy-Token":"sd-webui"})",
        "--path-base", output_root.string(), "--logging-file", "", "--stable-diffusion-webui-output-file", "renders/result.png" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "result.png", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "image");
}

TEST(ExceptionSafeMain, maps_stable_diffusion_img2img_files_and_options_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-stable-diffusion-img2img-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    for (const auto& [name, bytes] : std::vector<std::pair<std::string, std::string>>{
        { "source.png", "source-image" }, { "mask.png", "mask-image" }, { "latent.png", "latent-mask" } })
    {
        std::ofstream input{ output_root / "inputs" / name, std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/custom/img2img");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("prompt"), "paint a mountain");
        EXPECT_EQ(body.at("negative_prompt"), "low detail");
        EXPECT_EQ(body.at("init_images").size(), 1U);
        EXPECT_EQ(body.at("init_images").at(0), "c291cmNlLWltYWdl");
        EXPECT_EQ(body.at("mask"), "bWFzay1pbWFnZQ==");
        EXPECT_EQ(body.at("latent_mask"), "bGF0ZW50LW1hc2s=");
        EXPECT_EQ(body.at("image_cfg_scale"), 1.4);
        EXPECT_EQ(body.at("resize_mode"), 2);
        EXPECT_EQ(body.at("mask_blur_x"), 9);
        EXPECT_EQ(body.at("mask_blur_y"), 7);
        EXPECT_EQ(body.at("steps"), 18);
        EXPECT_EQ(body.at("sampler_name"), "Euler");
        EXPECT_EQ(body.at("seed"), 1234);
        EXPECT_EQ(body.at("seed_resize_from_h"), 480);
        EXPECT_EQ(body.at("seed_resize_from_w"), 720);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"images":["aW1hZ2U="]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-mode", "img2img",
        "--stable-diffusion-webui-host", "127.0.0.1", "--stable-diffusion-webui-port", server.port(),
        "--stable-diffusion-webui-img2img-target", "/custom/img2img", "--stable-diffusion-webui-prompt", "paint a mountain",
        "--stable-diffusion-webui-negative-prompt", "low detail", "--stable-diffusion-webui-initial-images", "inputs/source.png",
        "--stable-diffusion-webui-mask", "inputs/mask.png", "--stable-diffusion-webui-latent-mask", "inputs/latent.png",
        "--stable-diffusion-webui-image-guidance-scale", "1.4", "--stable-diffusion-webui-resize-mode", "2",
        "--stable-diffusion-webui-mask-blur-x", "9", "--stable-diffusion-webui-mask-blur-y", "7",
        "--stable-diffusion-webui-steps", "18", "--stable-diffusion-webui-sampler-name", "Euler", "--seed", "1234",
        "--stable-diffusion-webui-seed-resize-from-height", "480",
        "--stable-diffusion-webui-img2img-seed-resize-from-width", "720", "--path-base", output_root.string(), "--logging-file", "",
        "--stable-diffusion-webui-output-file", "renders/result.png" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "result.png", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "image");
}

TEST(ExceptionSafeMain, saves_single_koboldcpp_generated_image_with_png_extension)
{
    const auto root = std::filesystem::current_path() / "runtime-koboldcpp-image-output-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    const std::string body{ R"({"created":1,"data":[{"b64_json":"iVBORw0KGgo="}]})" };
    LoopbackHttpServer server{ [&body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.target(), "/v1/images/generations");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("prompt"), "blue square");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp", "--request-json",
        R"({"prompt":"blue square"})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--path-base", root.string(), "--logging-file", "", "--output-file", "renders/image.custom" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "image.custom", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
}

TEST(ExceptionSafeMain, saves_single_vllm_generated_image_with_format_extension)
{
    const auto root = std::filesystem::current_path() / "runtime-vllm-single-image-output-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    const std::string body{ R"({"created":1,"data":[{"b64_json":"/9j/4A=="}]})" };
    LoopbackHttpServer server{ [&body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.target(), "/v1/images/generations");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("output_format"), "jpeg");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "vllm", "--model", "image-model",
        "--request-json", R"({"prompt":"blue square","output_format":"jpeg"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", root.string(), "--logging-file", "", "--output-file", "renders/image" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "image.jpg", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\xff\xd8\xff\xe0", 4 }));
}

TEST(ExceptionSafeMain, saves_koboldcpp_edited_image_after_multipart_upload)
{
    const auto root = std::filesystem::current_path() / "runtime-koboldcpp-image-edit-output-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    std::filesystem::create_directories(root);
    { std::ofstream input{ root / "source.png", std::ios::binary }; input << "source-image"; }
    const std::string body{ R"({"created":1,"data":[{"b64_json":"iVBORw0KGgo="}]})" };
    LoopbackHttpServer server{ [&body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.target(), "/v1/images/edits");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data;"));
        EXPECT_THAT(request.body(), testing::HasSubstr("filename=\"image.png\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("blue background"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "source.png",
        "--request-json", R"({"prompt":"blue background"})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--path-base", root.string(), "--logging-file", "", "--output-file", "renders/edited.custom" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "edited.custom", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
}

TEST(ExceptionSafeMain, saves_vllm_edited_image_with_mime_extension)
{
    const auto root = std::filesystem::current_path() / "runtime-vllm-image-edit-output-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    std::filesystem::create_directories(root);
    { std::ofstream input{ root / "source.png", std::ios::binary }; input << "source-image"; }
    const std::string body{ R"({"created":1,"data":[{"b64_json":"iVBORw0KGgo="}]})" };
    LoopbackHttpServer server{ [&body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.target(), "/v1/images/edits");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data;"));
        EXPECT_THAT(request.body(), testing::HasSubstr("filename=\"image.png\""));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "vllm", "--model", "image-edit-model",
        "--input-image", "source.png", "--request-json", R"({"prompt":"make it blue"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", root.string(), "--logging-file", "", "--output-file", "renders/edited" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "edited.png", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
}

TEST(ExceptionSafeMain, maps_lmstudio_model_load_options_to_cli_request)
{
    const nlohmann::json request_body{ { "model", "catalog/model" }, { "context_length", 8192 }, { "flash_attention", true } };
    LoopbackHttpServer server{ [&request_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/v1/models/load");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-studio-token");
        EXPECT_EQ(request["X-Proxy-Token"], "lm-studio-management");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"type":"llm","instance_id":"catalog/model","load_time_seconds":2.5,"status":"loaded","load_config":{"context_length":8192,"flash_attention":true}})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "load", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model-action-json", request_body.dump(), "--api-key", "lm-studio-token",
        "--http-headers", R"({"X-Proxy-Token":"lm-studio-management"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, applies_ollama_model_info_options_to_cli_request)
{
    const std::string response_body{
        R"({"capabilities":["completion"],"details":{"format":"gguf"},"model_info":{"general.architecture":"gemma4"},"template":"{{ .Prompt }}"})" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/proxy/ollama/show");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["X-Proxy-Token"], "model-info");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "gemma4");
        EXPECT_EQ(body.at("verbose"), true);
        EXPECT_EQ(body.at("all_manifests"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "show", "--backend", "ollama", "--model", "gemma4",
        "--ollama-model-info-target", "/proxy/ollama/show", "--ollama-model-info-json", R"({"verbose":true,"all_manifests":true})",
        "--http-headers", R"({"X-Proxy-Token":"model-info"})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
}

TEST(ExceptionSafeMain, maps_koboldcpp_config_reload_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/admin/reload_config");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer admin-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-admin");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::parse(R"({"filename":"models/chat.kcpps","baseconfig":"base.kcpps"})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"success":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "reload-config", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--koboldcpp-config-filename", "models/chat.kcpps", "--model-action-json",
        R"({"baseconfig":"base.kcpps"})", "--api-key", "admin-password", "--http-headers", R"({"X-Proxy-Token":"kobold-admin"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, sends_koboldcpp_grammar_schema_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/extra/json_to_grammar");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer grammar-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-grammar");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(
            R"({"schema":{"type":"object","properties":{"answer":{"type":"string"}}}})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"grammar":"root ::= \"ok\""})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "grammar", "convert", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--koboldcpp-json-to-grammar",
        R"({"schema":{"type":"object","properties":{"answer":{"type":"string"}}}})", "--api-key", "grammar-password",
        "--http-headers", R"({"X-Proxy-Token":"kobold-grammar"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_wake_up_tags_to_repeated_query_parameters)
{
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/wake_up?tags=weights&tags=kv_cache");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"status":"awake","tags":["weights","kv_cache"]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "wake-up", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-wake-up-tags", "weights", "kv_cache", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
}

TEST(ExceptionSafeMain, sends_api_key_for_vllm_protected_server_action)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/fault_tolerance/status");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer server-token");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-server-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"schema_version":1,"total_engines":1,"engines":[{"id":0,"status":"healthy"}]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "fault-tolerance-status", "--backend", "vllm", "--api-key", "server-token",
        "--http-headers", R"({"X-Proxy-Token":"vllm-server-proxy"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_weight_transfer_options_to_action_body)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/update_weights");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(R"({"update_info":{"version":"policy-42"}})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"message":"Weights updated"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "update-weights", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-weight-transfer-options",
        R"({"update_info":{"version":"policy-42"}})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_readiness_timeout_to_health_query)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/health_generate?timeout_s=12.5");
        EXPECT_EQ(request["X-Proxy-Token"], "readiness-proxy");
        EXPECT_TRUE(request.body().empty());
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    CommandLineArgs args{ "Hermit.exe", "health", "ready", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-health-timeout-seconds", "12.5", "--http-headers",
        R"({"X-Proxy-Token":"readiness-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_cache_reset_flags_to_query_parameters)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/reset_prefix_cache?reset_running_requests=true&reset_external=true");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"success":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "reset-prefix-cache", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-reset-running-requests", "--vllm-server-reset-external-cache",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_checkpoint_mode_to_prepare_query)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/checkpoint/prepare?mode=abort");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"state":"PREPARING"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "checkpoint-prepare", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-checkpoint-mode", "abort", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_profile_options_to_start_profile_body)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/start_profile");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(R"({"profiler_kwargs":{"with_stack":true}})"));
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "start-profile", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-profile-options", R"({"profiler_kwargs":{"with_stack":true}})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_elastic_ep_options_to_scale_body)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/scale_elastic_ep");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::parse(R"({"new_data_parallel_size":4,"drain_timeout":90})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"message":"Scaled to 4 data parallel engines"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "scale-elastic-ep", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-elastic-ep-options",
        R"({"new_data_parallel_size":4,"drain_timeout":90})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_weight_checker_options_to_checksum_contract)
{
    const std::string digest(64, 'a');
    LoopbackHttpServer server{ [&digest](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/weight_checker");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("action"), "checksum");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = nlohmann::json{ { "checksums", { { "tensor", digest } } } }.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "weight-checker", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-weight-checker-options", R"({"action":"checksum"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_collective_rpc_options_to_worker_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/collective_rpc");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("method"), "get_cache_block_count");
        EXPECT_EQ(body.at("args"), nlohmann::json::array());
        EXPECT_EQ(body.at("kwargs"), nlohmann::json::object());
        EXPECT_EQ(body.at("timeout"), 5);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"results":[12,12]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "collective-rpc", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-collective-rpc-options",
        R"({"method":"get_cache_block_count","args":[],"kwargs":{},"timeout":5})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_abort_token_request_ids_and_api_key)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/inference/v1/abort_requests");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer abort-token");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::parse(R"({"request_ids":["generate-tokens-42","generate-tokens-43"]})"));
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm", "--api-key", "abort-token",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--vllm-server-abort-request-ids",
        "generate-tokens-42", "generate-tokens-43", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_world_size_boolean_to_include_dp_query)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/get_world_size?include_dp=false");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"world_size":4})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "world-size", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-world-size-include-data-parallelism", "false", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_pause_sleep_and_cache_release_options_to_queries)
{
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request.target() == "/pause?mode=keep") response.body() = R"({"status":"paused"})";
        else if (request.target() == "/sleep?level=2&mode=wait&reset_connector=false")
            response.body() = R"({"status":"sleeping","level":2})";
        else if (request.target() == "/release_kv_cache_memory?reset_connector=false")
            response.body() = R"({"status":"kv_cache_released"})";
        else ADD_FAILURE() << "unexpected vLLM server control target: " << request.target();
        return response;
    } };
    const std::string host{ "127.0.0.1" };
    const std::string port{ server.port() };
    CommandLineArgs pause_args{ "Hermit.exe", "server", "pause", "--backend", "vllm", "--backend-host", host,
        "--backend-port", port, "--vllm-server-pause-mode", "keep", "--logging-file", "" };
    CommandLineArgs sleep_args{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--backend-host", host,
        "--backend-port", port, "--vllm-server-sleep-level", "2", "--vllm-server-sleep-mode", "wait",
        "--vllm-server-sleep-reset-connector", "false", "--logging-file", "" };
    CommandLineArgs release_args{ "Hermit.exe", "server", "release-kv-cache", "--backend", "vllm", "--backend-host", host,
        "--backend-port", port, "--vllm-server-sleep-reset-connector", "false", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(pause_args.argc(), pause_args.argv()), 0);
    EXPECT_EQ(hermit::ExceptionSafeMain(sleep_args.argc(), sleep_args.argv()), 0);
    EXPECT_EQ(hermit::ExceptionSafeMain(release_args.argc(), release_args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 3U);
}

TEST(ExceptionSafeMain, applies_vllm_video_content_output_extension_rules)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };

    std::string mp4_bytes(12U, 'x');
    mp4_bytes.replace(4U, 4U, "ftyp");
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &mp4_bytes](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/videos/video-123/content");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "video/mp4");
        response.body() = mp4_bytes;
        return response;
    } };
    const auto make_args = [&server, &output_root](std::string output_file)
    {
        return CommandLineArgs{ "Hermit.exe", "videos", "content", "--backend", "vllm", "--video-id", "video-123",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", std::move(output_file) };
    };
    CommandLineArgs args{ make_args("downloads/clip") };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    const std::filesystem::path video_path{ output_root / "downloads" / "clip.mp4" };
    std::ifstream video{ video_path, std::ios::binary };
    ASSERT_TRUE(video.is_open()) << video_path;
    const std::string written_bytes{ std::istreambuf_iterator<char>{ video }, std::istreambuf_iterator<char>{} };
    EXPECT_EQ(written_bytes, mp4_bytes);

    CommandLineArgs custom_suffix_args{ make_args("downloads/custom.wav") };
    EXPECT_EQ(hermit::ExceptionSafeMain(custom_suffix_args.argc(), custom_suffix_args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 2U);
    const std::filesystem::path custom_suffix_path{ output_root / "downloads" / "custom.wav" };
    std::ifstream custom_suffix_file{ custom_suffix_path, std::ios::binary };
    ASSERT_TRUE(custom_suffix_file.is_open()) << custom_suffix_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ custom_suffix_file }, std::istreambuf_iterator<char>{} }), mp4_bytes);
}

TEST(ExceptionSafeMain, saves_vllm_sync_video_output_to_mp4_file)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-sync-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };

    std::string mp4_bytes(12U, 'x');
    mp4_bytes.replace(4U, 4U, "ftyp");
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &mp4_bytes](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/videos/sync");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_NE(request.body().find("name=\"prompt\"\r\n\r\nsunset timelapse\r\n"), std::string::npos);
        EXPECT_NE(request.body().find("name=\"model\"\r\n\r\nvideo-model\r\n"), std::string::npos);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "video/mp4");
        response.body() = mp4_bytes;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "create-sync", "--backend", "vllm", "--model", "video-model",
        "--request-json", R"({"prompt":"sunset timelapse"})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/sunset" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path video_path{ output_root / "renders" / "sunset.mp4" };
    std::ifstream video{ video_path, std::ios::binary };
    ASSERT_TRUE(video.is_open()) << video_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ video }, std::istreambuf_iterator<char>{} }), mp4_bytes);
}

TEST(ExceptionSafeMain, saves_vllm_video_depth_and_npz_outputs)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-depth-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);
    std::string input_video(12U, 'v');
    input_video.replace(4U, 4U, "ftyp");
    std::string mp4_bytes(12U, 'x');
    mp4_bytes.replace(4U, 4U, "ftyp");
    const std::string depth_bytes{ "PK\003\004npz" };
    {
        std::ofstream input{ output_root / "walk.mp4", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(input_video.data(), static_cast<std::streamsize>(input_video.size()));
    }
    const std::string response_body{ R"({"created":1,"model":"depth-model","width":1,"height":1,"num_frames":1,"fps":24,"frame_indices":[0],"metric":false,"inverse":false,"depth_min":0,"depth_max":1,"video":")"
        + hermit::string_utils::Base64Encode(mp4_bytes) + R"(","depth":")"
        + hermit::string_utils::Base64Encode(depth_bytes) + R"(","cameras":null})" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/videos/depth");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_NE(request.body().find("name=\"video\"; filename=\"walk.mp4\""), std::string::npos);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "depth", "--backend", "vllm", "--input-video", "walk.mp4",
        "--model", "depth-model", "--request-json", R"({"return_depth":true})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "results/depth" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    for (const auto& [relative_path, expected] : std::array<std::pair<std::filesystem::path, std::string>, 2>{
        std::pair{ std::filesystem::path{ "results/depth.mp4" }, mp4_bytes },
        std::pair{ std::filesystem::path{ "results/depth.npz" }, depth_bytes } })
    {
        std::ifstream output{ output_root / relative_path, std::ios::binary };
        ASSERT_TRUE(output.is_open()) << relative_path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), expected);
    }
}

TEST(ExceptionSafeMain, saves_vllm_video_body_vertices_output)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-bodies-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);
    std::string input_video(12U, 'v');
    input_video.replace(4U, 4U, "ftyp");
    {
        std::ofstream input{ output_root / "walk.mp4", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(input_video.data(), static_cast<std::streamsize>(input_video.size()));
    }
    {
        std::ofstream frames{ output_root / "frames.json" };
        ASSERT_TRUE(frames.is_open());
        frames << R"([{"frame_index":0,"instances":[{"id":7,"box":[1,2,8,9]}]}])";
        std::ofstream intrinsics{ output_root / "intrinsics.json" };
        ASSERT_TRUE(intrinsics.is_open());
        intrinsics << R"([[[1000,0,320],[0,1000,240],[0,0,1]]])";
    }
    const auto zeros = [](std::size_t count)
    {
        nlohmann::json result = nlohmann::json::array();
        for (std::size_t i{}; i < count; ++i) result.push_back(0.0);
        return result;
    };
    nlohmann::json keypoint_names = nlohmann::json::array();
    nlohmann::json keypoints_3d = nlohmann::json::array();
    nlohmann::json keypoints_2d = nlohmann::json::array();
    for (std::size_t i{}; i < 70U; ++i)
    {
        keypoint_names.push_back("keypoint_" + std::to_string(i));
        keypoints_3d.push_back(zeros(3U));
        keypoints_2d.push_back(zeros(2U));
    }
    const std::string vertices{ "PK\003\004npz" };
    const nlohmann::json body{ { "id", 7 }, { "box", { 1, 2, 8, 9 } }, { "focal_length", 1000.0 },
        { "camera_translation", zeros(3U) }, { "keypoints_3d", keypoints_3d }, { "keypoints_2d", keypoints_2d },
        { "global_rotation", zeros(3U) }, { "body_pose", zeros(133U) }, { "hand_pose", zeros(108U) },
        { "shape", zeros(45U) }, { "scale", zeros(28U) } };
    const nlohmann::json response_json{ { "created", 1 }, { "model", "body-model" }, { "width", 640 }, { "height", 480 },
        { "num_frames", 1 }, { "fps", 24.0 }, { "keypoint_names", keypoint_names },
        { "skeleton", nlohmann::json::array({ nlohmann::json::array({ 0, 1 }) }) }, { "convention", "opencv" },
        { "frames", nlohmann::json::array({ nlohmann::json{ { "frame_index", 0 },
            { "bodies", nlohmann::json::array({ body }) } } }) },
        { "vertices", hermit::string_utils::Base64Encode(vertices) } };
    const std::string response_body{ response_json.dump() };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/videos/bodies");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_NE(request.body().find("name=\"frames\"; filename=\"frames.json\""), std::string::npos);
        EXPECT_NE(request.body().find("name=\"intrinsics\"; filename=\"intrinsics.json\""), std::string::npos);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "bodies", "--backend", "vllm", "--input-video", "walk.mp4",
        "--video-frames-file", "frames.json", "--video-intrinsics-file", "intrinsics.json", "--model", "body-model",
        "--request-json", R"({"return_vertices":true})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--path-base", output_root.string(), "--logging-file", "", "--output-file", "results/bodies" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path vertices_path{ output_root / "results" / "bodies.npz" };
    std::ifstream output{ vertices_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << vertices_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), vertices);
}

TEST(ExceptionSafeMain, saves_vllm_video_stream_output_to_mp4_file)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-stream-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    acceptor.non_blocking(true);
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_upgrade{};
    bool received_expected_start{};
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code accept_error;
            for (unsigned int attempt{}; attempt < 500U; ++attempt)
            {
                acceptor.accept(beast::get_lowest_layer(socket).socket(), accept_error);
                if (!accept_error) break;
                if (accept_error != asio::error::would_block && accept_error != asio::error::try_again)
                    throw boost::system::system_error{ accept_error };
                std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
            }
            if (accept_error) throw boost::system::system_error{ accept_error };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_upgrade = upgrade_request.target() == "/v1/realtime/video"
                && upgrade_request["Authorization"] == "Bearer video-token"
                && upgrade_request["X-Trace"] == "stream-output";
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept(upgrade_request);

            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            const nlohmann::json start = nlohmann::json::parse(beast::buffers_to_string(incoming.data()));
            received_expected_start = start.at("type") == "session.start" && start.at("format") == "m4s"
                && start.at("model") == "Helios-Distilled" && start.at("prompt") == "sunset timelapse";
            const auto send_text = [&socket](const std::string& event)
            {
                socket.text(true);
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.write(asio::buffer(event));
            };
            send_text(R"({"type":"video.start","request_id":"request-1","format":"m4s"})");
            send_text(R"({"type":"video.chunk_metadata","request_id":"request-1","byte_length":3,"num_frames":1})");
            const std::string chunk{ "abc" };
            socket.binary(true);
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(chunk));
            send_text(R"({"type":"session.done","request_id":"request-1","chunks":1,"stopped":true})");
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "stream-output", "--backend", "vllm", "--model", "Helios-Distilled",
        "--request-json", R"({"prompt":"sunset timelapse"})", "--backend-host", "127.0.0.1", "--backend-port", port,
        "--api-key", "video-token", "--http-headers", R"({"X-Trace":"stream-output"})", "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "renders/streamed" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "vLLM video WebSocket loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_upgrade);
    EXPECT_TRUE(received_expected_start);
    EXPECT_TRUE(client_closed);
    const std::filesystem::path video_path{ output_root / "renders" / "streamed.mp4" };
    std::ifstream video{ video_path, std::ios::binary };
    ASSERT_TRUE(video.is_open()) << video_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ video }, std::istreambuf_iterator<char>{} }), "abc");
}

TEST(ExceptionSafeMain, saves_vllm_omni_audio_generation_with_wav_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-audio-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "RIFF\0WAVE\x01\x02", 10 };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &audio](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/generate");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["X-Trace"], "audio-output");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "stable-audio");
        EXPECT_EQ(body.at("input"), "Ocean waves");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav;rate=44100");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "audio", "generate", "--backend", "vllm", "--model", "stable-audio",
        "--request-json", R"({"input":"Ocean waves","audio_length":5})", "--http-headers", R"({"X-Trace":"audio-output"})",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "renders/waves" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path audio_path{ output_root / "renders" / "waves.wav" };
    std::ifstream output{ audio_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << audio_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, saves_vllm_omni_speech_with_mime_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-speech-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "MP3\0voice", 9 };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &audio](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/speech");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["Authorization"], "Bearer speech-token");
        EXPECT_EQ(request["X-Trace"], "speech-create");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "tts-model");
        EXPECT_EQ(body.at("input"), "Hello there.");
        EXPECT_EQ(body.at("response_format"), "mp3");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/mpeg;rate=24000");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "vllm", "--model", "tts-model",
        "--request-json", R"({"input":"Hello there.","voice":"vivian","response_format":"mp3"})",
        "--api-key", "speech-token", "--http-headers", R"({"X-Trace":"speech-create"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/voice" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path audio_path{ output_root / "renders" / "voice.mp3" };
    std::ifstream output{ audio_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << audio_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, saves_ollama_speech_with_mime_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-ollama-speech-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "WAV\0voice", 9 };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &audio](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/speech");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["Authorization"], "Bearer ollama-token");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "tts-model");
        EXPECT_EQ(body.at("input"), "Hello there.");
        EXPECT_EQ(body.at("response_format"), "wav");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav;rate=24000");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "ollama", "--model", "tts-model",
        "--request-json", R"({"input":"Hello there.","response_format":"wav"})", "--api-key", "ollama-token",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "renders/voice" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path audio_path{ output_root / "renders" / "voice.wav" };
    std::ifstream output{ audio_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << audio_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, maps_style_bert_vits2_voice_options_to_cli_request_and_saves_wav)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-sb-synthesis-options-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "RIFF0000WAVE-synthesis-bytes" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &audio](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_THAT(std::string{ request.target() }, testing::StartsWith("/voice/custom?"));
        const std::string target{ request.target() };
        for (const std::string_view query : { "text=hello", "encoding=utf-8", "sdp_ratio=0.35", "noise=0.45", "noisew=0.55",
            "length=1.25", "language=JP", "auto_split=false", "split_interval=0.75", "model_name=demo-model",
            "speaker_name=demo-speaker", "assist_text=assist", "assist_text_weight=0.65", "style=calm", "style_weight=0.85",
            "reference_audio_path=reference.wav" })
        {
            EXPECT_NE(target.find(query), std::string::npos) << query;
        }
        EXPECT_EQ(request["X-Proxy-Token"], "sb-generation");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-host", "127.0.0.1",
        "--style-bert-vits2-port", server.port(), "--style-bert-vits2-target", "/voice/custom", "--style-bert-vits2-text", "hello",
        "--style-bert-vits2-encoding", "utf-8", "--style-bert-vits2-model-name", "demo-model", "--style-bert-vits2-speaker-name",
        "demo-speaker", "--style-bert-vits2-stochastic-duration-predictor-ratio", "0.35", "--style-bert-vits2-noise", "0.45",
        "--style-bert-vits2-stochastic-duration-predictor-noise-scale", "0.55", "--style-bert-vits2-length", "1.25",
        "--style-bert-vits2-language", "JP", "--style-bert-vits2-auto-split", "false", "--style-bert-vits2-split-interval", "0.75",
        "--style-bert-vits2-assist-text", "assist", "--style-bert-vits2-assist-text-weight", "0.65", "--style-bert-vits2-style", "calm",
        "--style-bert-vits2-style-weight", "0.85", "--style-bert-vits2-reference-audio-path", "reference.wav",
        "--http-headers", R"({"X-Proxy-Token":"sb-generation"})", "--path-base", output_root.string(), "--logging-file", "",
        "--style-bert-vits2-output-file", "renders/speech.wav" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    std::ifstream output{ output_root / "renders" / "speech.wav", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, retrieves_style_bert_vits2_audio_path_and_saves_wav)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-sb-audio-path-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string audio{ "RIFF0000WAVE-audio-path-bytes" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &audio](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/tools/GetAudio?path=generated.wav");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2",
        "--style-bert-vits2-host", "127.0.0.1", "--style-bert-vits2-port", server.port(),
        "--style-bert-vits2-audio-path", "generated.wav", "--style-bert-vits2-audio-target", "/tools/GetAudio",
        "--style-bert-vits2-output-file", "renders/copied.wav", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path audio_path{ output_root / "renders" / "copied.wav" };
    std::ifstream output{ audio_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << audio_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, sends_comfyui_custom_request_options_to_loopback)
{
    const std::filesystem::path input_root{ std::filesystem::current_path() / "runtime-comfyui-custom-request-test" };
    std::filesystem::remove_all(input_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ input_root };
    std::filesystem::create_directories(input_root);
    const std::string request_body{
        "--node-boundary\r\n"
        "Content-Disposition: form-data; name=\"message\"\r\n\r\n"
        "hello from CLI\r\n"
        "--node-boundary--\r\n" };
    {
        std::ofstream body_file{ input_root / "custom-node-form.bin", std::ios::binary };
        ASSERT_TRUE(body_file.is_open());
        body_file.write(request_body.data(), static_cast<std::streamsize>(request_body.size()));
        ASSERT_TRUE(body_file.good());
    }
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &request_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::patch);
        EXPECT_EQ(request.target(), "/example-node/submit");
        EXPECT_EQ(request.body(), request_body);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "multipart/form-data; boundary=node-boundary");
        EXPECT_EQ(request["X-Node-Token"], "node-token");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/octet-stream");
        response.body() = "raw response bytes";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "request", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--path-base", input_root.string(), "--comfyui-api-method", "PATCH", "--comfyui-api-path", "/example-node/submit",
        "--comfyui-api-body-file", "custom-node-form.bin", "--comfyui-api-content-type", "multipart/form-data; boundary=node-boundary",
        "--comfyui-api-raw-response", "--http-headers", R"({"X-Node-Token":"node-token"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    EXPECT_EQ(cout.str(), "raw response bytes");
}

TEST(ExceptionSafeMain, maps_comfyui_websocket_options_to_loopback_frames)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    const std::filesystem::path input_root{ std::filesystem::current_path() / "runtime-comfyui-websocket-options-test" };
    std::filesystem::remove_all(input_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ input_root };
    std::filesystem::create_directories(input_root / "inputs");
    {
        const std::string bytes{ "\x00\xFF" "frame", 7 };
        std::ofstream file{ input_root / "inputs" / "frame.bin", std::ios::binary };
        ASSERT_TRUE(file.is_open());
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_handshake{};
    bool received_expected_text{};
    bool received_expected_binary{};
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            acceptor.accept(beast::get_lowest_layer(socket).socket());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_handshake = upgrade_request.target() == "/api/agent/events?cursor=latest&token=a%26b"
                && upgrade_request["comfy-user"] == "user_1" && upgrade_request["X-Proxy-Token"] == "comfy-ws";
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept(upgrade_request);

            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_text = !socket.got_binary()
                && nlohmann::json::parse(beast::buffers_to_string(incoming.data())) == nlohmann::json::parse(R"({"type":"ping","value":7})");
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            received_expected_binary = socket.got_binary() && beast::buffers_to_string(incoming.data()) == std::string{ "\x00\xFF" "frame", 7 };

            socket.text(true);
            const std::string text_response{ R"({"type":"ack"})" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(text_response));
            socket.binary(true);
            const std::string binary_response{ "\x10\x20", 2 };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(binary_response));
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            incoming.consume(incoming.size());
            socket.read(incoming, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "websocket", "--comfyui-host", "127.0.0.1", "--comfyui-port", port,
        "--comfyui-api-path", "/api/agent/events?cursor=latest", "--comfyui-api-websocket-token", "a&b",
        "--comfyui-api-websocket-send", R"({"type":"ping","value":7})", "--comfyui-api-websocket-send-binary-file", "inputs/frame.bin",
        "--comfyui-api-websocket-receive-count", "2", "--comfyui-user-id", "user_1", "--http-headers",
        R"({"X-Proxy-Token":"comfy-ws"})", "--path-base", input_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "ComfyUI generic WebSocket loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_handshake);
    EXPECT_TRUE(received_expected_text);
    EXPECT_TRUE(received_expected_binary);
    EXPECT_TRUE(client_closed);
}

TEST(ExceptionSafeMain, maps_comfyui_event_options_to_loopback_session)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_handshake{};
    std::string received_target;
    std::string received_user;
    std::string received_proxy;
    bool client_closed{};
    std::exception_ptr server_error;
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            acceptor.accept(beast::get_lowest_layer(socket).socket());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_target = upgrade_request.target();
            received_user = upgrade_request["comfy-user"];
            received_proxy = upgrade_request["X-Proxy-Token"];
            received_expected_handshake = received_target == "/api/ws?clientId=cli-client"
                && received_user == "event-user" && received_proxy == "comfy-events";
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept(upgrade_request);

            socket.text(true);
            const std::string progress{ R"({"type":"progress","value":0.5})" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(progress));
            socket.binary(true);
            const std::string payload{ "abc" };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.write(asio::buffer(payload));
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer incoming;
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "events", "--comfyui-host", "127.0.0.1", "--comfyui-port", port,
        "--comfyui-api-prefix", "api", "--comfyui-client-id", "cli-client", "--comfyui-event-count", "2",
        "--comfyui-user-id", "event-user", "--http-headers", R"({"X-Proxy-Token":"comfy-events"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "ComfyUI events loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_handshake);
    EXPECT_EQ(received_target, "/api/ws?clientId=cli-client");
    EXPECT_EQ(received_user, "event-user");
    EXPECT_EQ(received_proxy, "comfy-events");
    EXPECT_TRUE(client_closed);
    EXPECT_NE(cout.str().find(R"({"type":"progress","value":0.5})"), std::string::npos);
    EXPECT_NE(cout.str().find(R"({"data":"YWJj","type":"binary"})"), std::string::npos);
}

TEST(ExceptionSafeMain, maps_comfyui_settings_options_to_api_route_and_user_header)
{
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/settings/theme");
        EXPECT_EQ(request.body(), R"("dark")");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["comfy-user"], "user_123");
        EXPECT_EQ(request["X-Proxy-Token"], "settings-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "comfyui", "settings-set", "--comfyui-host", "127.0.0.1", "--comfyui-port", server.port(),
        "--comfyui-api-prefix", "api", "--comfyui-user-id", "user_123", "--comfyui-setting-id", "theme",
        "--comfyui-api-options", R"("dark")", "--http-headers", R"({"X-Proxy-Token":"settings-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
}

TEST(ExceptionSafeMain, generates_comfyui_workflow_from_cli_and_saves_output)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-comfyui-cli-generation-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string image_bytes{ "PNG\0generated-image", 19 };
    std::vector<std::string> request_targets;
    LoopbackHttpServer server{ [&request_targets, &image_bytes](const LoopbackHttpServer::Request& request)
    {
        request_targets.emplace_back(request.target());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        if (request.target() == "/prompt")
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("prompt").at("1").at("class_type"), "test");
            response.body() = R"({"prompt_id":"prompt-1"})";
        }
        else if (request.target() == "/history/prompt-1")
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            response.body() = R"({"prompt-1":{"outputs":{"node":{"images":[{"filename":"generated.png","type":"output"}]}}}})";
        }
        else
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_THAT(request.target(), testing::StartsWith("/?filename=generated.png"));
            response.body() = image_bytes;
        }
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-host", "127.0.0.1",
        "--comfyui-port", server.port(), "--comfyui-prompt", R"({"1":{"class_type":"test"}})",
        "--comfyui-output-directory", "renders", "--path-base", output_root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    ASSERT_EQ(request_targets.size(), 3U);
    EXPECT_EQ(request_targets[0], "/prompt");
    EXPECT_EQ(request_targets[1], "/history/prompt-1");
    EXPECT_THAT(request_targets[2], testing::StartsWith("/?filename=generated.png"));
    const std::filesystem::path image_path{ output_root / "renders" / "generated.png" };
    std::ifstream image{ image_path, std::ios::binary };
    ASSERT_TRUE(image.is_open()) << image_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} }), image_bytes);
}

TEST(ExceptionSafeMain, saves_koboldcpp_speech_with_mime_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-speech-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    const std::string audio{ "MP3\0voice", 9 };
    LoopbackHttpServer server{ [&audio](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/extra/tts");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("input"), "Hello there.");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/mpeg");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "koboldcpp",
        "--request-json", R"({"input":"Hello there.","response_format":"mp3"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/voice" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "voice.mp3", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, saves_llama_cpp_speech_with_mime_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-llama-speech-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    const std::string audio{ "WAVE\0speech", 11 };
    LoopbackHttpServer server{ [&audio](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/speech");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("input"), "Hello there.");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav;rate=24000");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp",
        "--request-json", R"({"input":"Hello there.","response_format":"wav"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/voice" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "voice.wav", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, saves_koboldcpp_music_with_mime_extension)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-music-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ output_root };
    const std::string audio{ "WAVE\0music", 10 };
    LoopbackHttpServer server{ [&audio](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/extra/music/generate");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("plan"), "generated-plan");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.body() = audio;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "music", "generate", "--backend", "koboldcpp",
        "--request-json", R"({"plan":"generated-plan"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/track" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "track.wav", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), audio);
}

TEST(ExceptionSafeMain, saves_vllm_speech_batch_with_numbered_media_extensions)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-speech-batch-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string wav_bytes{ "WAV\0one", 7 };
    const std::string mp3_bytes{ "MP3\0two", 7 };
    const nlohmann::json usage{ { "input_tokens", 2 }, { "output_tokens", 3 }, { "total_tokens", 5 },
        { "input_token_details", { { "text_tokens", 2 }, { "audio_tokens", 0 } } } };
    const nlohmann::json response_body{ { "id", "speech-batch-1" }, { "total", 2 }, { "succeeded", 2 }, { "failed", 0 },
        { "results", nlohmann::json::array({
            nlohmann::json{ { "index", 0 }, { "status", "success" },
                { "audio_data", hermit::string_utils::Base64Encode(wav_bytes) }, { "media_type", "audio/wav" }, { "usage", usage } },
            nlohmann::json{ { "index", 1 }, { "status", "success" },
                { "audio_data", hermit::string_utils::Base64Encode(mp3_bytes) }, { "media_type", "audio/mpeg" }, { "usage", usage } } }) } };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/audio/speech/batch");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "tts-model");
        EXPECT_EQ(body.at("items").size(), 2U);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "batch", "--backend", "vllm", "--model", "tts-model",
        "--request-json", R"({"items":[{"input":"first"},{"input":"second"}]})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "results/batch.old" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    for (const auto& [relative_path, expected] : std::array<std::pair<std::filesystem::path, std::string>, 2>{
        std::pair{ std::filesystem::path{ "results/batch-0001.wav" }, wav_bytes },
        std::pair{ std::filesystem::path{ "results/batch-0002.mp3" }, mp3_bytes } })
    {
        std::ifstream output{ output_root / relative_path, std::ios::binary };
        ASSERT_TRUE(output.is_open()) << relative_path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), expected);
    }
}

TEST(ExceptionSafeMain, saves_vllm_speech_stream_as_numbered_wav_segments)
{
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace websocket = boost::beast::websocket;
    using Tcp = asio::ip::tcp;
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-speech-stream-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    asio::io_context server_context;
    Tcp::acceptor acceptor{ server_context, { asio::ip::make_address("127.0.0.1"), 0 } };
    acceptor.non_blocking(true);
    const std::string port{ std::to_string(acceptor.local_endpoint().port()) };
    bool received_expected_upgrade{};
    bool received_expected_configuration{};
    bool client_closed{};
    std::exception_ptr server_error;
    const std::array<std::string, 2> segments{ std::string{ "WAV\0first", 9U }, std::string{ "WAV\0second", 10U } };
    std::thread server{ [&]
    {
        try
        {
            websocket::stream<beast::tcp_stream> socket{ server_context };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code accept_error;
            for (unsigned int attempt{}; attempt < 500U; ++attempt)
            {
                acceptor.accept(beast::get_lowest_layer(socket).socket(), accept_error);
                if (!accept_error) break;
                if (accept_error != asio::error::would_block && accept_error != asio::error::try_again)
                    throw boost::system::system_error{ accept_error };
                std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
            }
            if (accept_error) throw boost::system::system_error{ accept_error };
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            beast::flat_buffer handshake_buffer;
            beast::http::request<beast::http::string_body> upgrade_request;
            beast::http::read(socket.next_layer(), handshake_buffer, upgrade_request);
            received_expected_upgrade = upgrade_request.target() == "/v1/audio/speech/stream"
                && upgrade_request["Authorization"] == "Bearer speech-token"
                && upgrade_request["X-Trace"] == "speech-stream";
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.accept(upgrade_request);
            beast::flat_buffer incoming;
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            const nlohmann::json configuration = nlohmann::json::parse(beast::buffers_to_string(incoming.data()));
            received_expected_configuration = configuration.at("type") == "session.config"
                && configuration.at("model") == "tts-model" && configuration.at("response_format") == "wav"
                && configuration.at("stream_audio").get<bool>();
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            EXPECT_EQ(nlohmann::json::parse(beast::buffers_to_string(incoming.data())).dump(), R"({"text":"Hello there.","type":"input.text"})");
            incoming.consume(incoming.size());
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            socket.read(incoming);
            EXPECT_EQ(nlohmann::json::parse(beast::buffers_to_string(incoming.data())).at("type"), "input.done");

            const auto send_text = [&socket](const std::string& event)
            {
                socket.text(true);
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.write(asio::buffer(event));
            };
            for (std::size_t index{}; index < segments.size(); ++index)
            {
                send_text(nlohmann::json{ { "type", "audio.start" }, { "utterance_index", 0 },
                    { "sentence_index", index }, { "format", "wav" }, { "sample_rate", 24000 }, { "channels", 1 } }.dump());
                socket.binary(true);
                beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
                socket.write(asio::buffer(segments[index]));
                send_text(nlohmann::json{ { "type", "audio.done" }, { "utterance_index", 0 },
                    { "sentence_index", index }, { "total_bytes", segments[index].size() }, { "error", false } }.dump());
            }
            send_text(R"({"type":"session.done","utterance_index":0,"total_sentences":2})");
            beast::get_lowest_layer(socket).expires_after(std::chrono::seconds{ 5 });
            boost::system::error_code close_error;
            socket.read(incoming, close_error);
            client_closed = close_error == websocket::error::closed || close_error == asio::error::connection_reset;
            if (close_error && !client_closed) throw boost::system::system_error{ close_error };
        }
        catch (...)
        {
            server_error = std::current_exception();
        }
    } };
    CommandLineArgs args{ "Hermit.exe", "speech", "stream", "--backend", "vllm", "--model", "tts-model", "--prompt", "Hello there.",
        "--request-json", R"({"response_format":"wav","stream_audio":true})", "--api-key", "speech-token",
        "--http-headers", R"({"X-Trace":"speech-stream"})", "--backend-host", "127.0.0.1", "--backend-port", port,
        "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/speech" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.join();
    if (server_error)
    {
        try { std::rethrow_exception(server_error); }
        catch (const std::exception& error) { FAIL() << "vLLM speech WebSocket loopback server: " << error.what(); }
    }
    EXPECT_TRUE(received_expected_upgrade);
    EXPECT_TRUE(received_expected_configuration);
    EXPECT_TRUE(client_closed);
    for (std::size_t index{}; index < segments.size(); ++index)
    {
        const std::string suffix{ index == 0U ? "0001" : "0002" };
        const std::filesystem::path audio_path{ output_root / "renders" / ("speech." + suffix + ".wav") };
        std::ifstream output{ audio_path, std::ios::binary };
        ASSERT_TRUE(output.is_open()) << audio_path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), segments[index]);
    }
}

TEST(ExceptionSafeMain, replaces_koboldcpp_upscale_output_suffix_with_image_format)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-upscale-output-test" };
    std::filesystem::remove_all(output_root);
    std::filesystem::create_directories(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };

    {
        std::ofstream input{ output_root / "input.png", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input << "source-image";
    }
    const std::string response_body{ R"({"image":"/9j/","html_info":"upscaled"})" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/upscale");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("image"), "c291cmNlLWltYWdl");
        EXPECT_EQ(body.at("upscaler_1"), "Lanczos");
        EXPECT_EQ(body.at("upscaling_resize"), 2);
        EXPECT_EQ(body.at("show_extras_results"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "upscale", "--backend", "koboldcpp", "--input-image", "input.png",
        "--request-json", R"({"upscaler_1":"Lanczos","upscaling_resize":2})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "output.png" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);

    const std::filesystem::path image_path{ output_root / "output.jpg" };
    std::ifstream image{ image_path, std::ios::binary };
    ASSERT_TRUE(image.is_open()) << image_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\xFF\xD8\xFF", 3 }));
}

TEST(ExceptionSafeMain, replaces_koboldcpp_upscale_batch_output_suffixes_by_image_format)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-koboldcpp-upscale-batch-output-test" };
    std::filesystem::remove_all(output_root);
    std::filesystem::create_directories(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };

    {
        std::ofstream first{ output_root / "first.png", std::ios::binary };
        ASSERT_TRUE(first.is_open());
        first << "first-image";
        std::ofstream second{ output_root / "second.jpg", std::ios::binary };
        ASSERT_TRUE(second.is_open());
        second << "second-image";
    }
    const std::string response_body{ R"({"images":["iVBORw0KGgo=","/9j/"],"html_info":"upscaled"})" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/extra-batch-images");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("upscaler_1"), "Lanczos");
        EXPECT_EQ(body.at("upscaling_resize"), 2);
        EXPECT_EQ(body.at("show_extras_results"), true);
        EXPECT_EQ(body.at("imageList").size(), 2U);
        EXPECT_EQ(body.at("imageList").at(0).at("name"), "first.png");
        EXPECT_EQ(body.at("imageList").at(0).at("data"), "Zmlyc3QtaW1hZ2U=");
        EXPECT_EQ(body.at("imageList").at(1).at("name"), "second.jpg");
        EXPECT_EQ(body.at("imageList").at(1).at("data"), "c2Vjb25kLWltYWdl");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "upscale-batch", "--backend", "koboldcpp", "--input-image", "first.png",
        "--input-images", "second.jpg", "--request-json", R"({"upscaler_1":"Lanczos","upscaling_resize":2})",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", "upscaled.gif" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);

    for (const auto& [filename, expected_bytes] : {
        std::pair<std::string_view, std::string>{ "upscaled-1.png", std::string{ "\x89PNG\r\n\x1a\n", 8 } },
        std::pair<std::string_view, std::string>{ "upscaled-2.jpg", std::string{ "\xFF\xD8\xFF", 3 } }
    })
    {
        const std::filesystem::path image_path{ output_root / filename };
        std::ifstream image{ image_path, std::ios::binary };
        ASSERT_TRUE(image.is_open()) << image_path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ image }, std::istreambuf_iterator<char>{} }), expected_bytes);
    }
}

TEST(lru_cache, GetTokens)
{
    using Cache = hermit::LruCache<1>;
    constexpr int factor{ 2 };
    const auto callback{ [](std::string_view str) -> int { return static_cast<int>(str.size()) * factor; } };

    Cache cache{ callback };
    const std::string str{ "test" };
    EXPECT_EQ(cache.GetTokens(str), callback(str));
    EXPECT_EQ(cache.GetTokens(str), callback(str));
}

TEST(lru_cache, lru)
{
    using Cache = hermit::LruCache<3>;
    int count{};
    const auto callback{ [&count](std::string_view str) -> int { return count++; } };

    Cache cache{ callback };
    EXPECT_EQ(cache.GetTokens("a"), 0);
    EXPECT_EQ(cache.GetTokens("a"), 0);
    EXPECT_EQ(cache.GetTokens("b"), 1);
    EXPECT_EQ(cache.GetTokens("b"), 1);
    EXPECT_EQ(cache.GetTokens("a"), 0);
    EXPECT_EQ(cache.GetTokens("b"), 1);
    EXPECT_EQ(cache.GetTokens("c"), 2);
    EXPECT_EQ(cache.GetTokens("c"), 2);
    EXPECT_EQ(cache.GetTokens("d"), 3);
    EXPECT_EQ(cache.GetTokens("a"), 4);
}

TEST(lru_cache, persists_entries_and_capacity_through_cbor_file)
{
    using Cache = hermit::LruCache<2>;
    const std::filesystem::path base_path{ std::filesystem::temp_directory_path() / "hermit_lru_persistence_test" };
    std::filesystem::remove_all(base_path);
    hermit::Config cfg;
    cfg.base_path = base_path.string();
    int callback_count{};
    const auto callback{ [&callback_count](std::string_view value) { ++callback_count; return static_cast<int>(value.size()); } };

    Cache cache{ callback };
    EXPECT_EQ(cache.GetTokens("one"), 3);
    EXPECT_EQ(cache.GetTokens("two"), 3);
    cache.ToFile(cfg);

    Cache restored{ callback };
    restored.FromFile(cfg);
    EXPECT_EQ(restored.GetTokens("one"), 3);
    EXPECT_EQ(restored.GetTokens("two"), 3);
    EXPECT_EQ(callback_count, 2);
    restored.GetTokens("three");
    restored.GetTokens("one");
    EXPECT_EQ(callback_count, 4);
    std::filesystem::remove_all(base_path);
}

TEST(lru_cache, persists_and_restores_through_injected_storage)
{
    using Cache = hermit::LruCache<2>;
    hermit::Config cfg;
    cfg.base_path = "memory-store";
    Cache cache{ [](std::string_view value) { return static_cast<int>(value.size()); } };
    EXPECT_EQ(cache.GetTokens("stored"), 6);
    std::filesystem::path stored_path;
    std::string stored_bytes;
    const hermit::filesystem::FileWriter writer{ [&stored_path, &stored_bytes](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode mode)
    {
        stored_path = path;
        EXPECT_EQ(mode, std::ios::binary);
        stored_bytes.assign(data, size);
    } };

    cache.ToFile(cfg, writer);

    EXPECT_EQ(stored_path, std::filesystem::path{ "memory-store/.token_cache.bin" });
    ASSERT_FALSE(stored_bytes.empty());
    Cache restored{ [](std::string_view) { return -1; } };
    const hermit::filesystem::FileReader reader{ [&stored_path, &stored_bytes](const std::filesystem::path& path,
        std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, stored_path);
        EXPECT_EQ(mode, std::ios::binary);
        return stored_bytes;
    } };
    restored.FromFile(cfg, reader);
    EXPECT_EQ(restored.GetTokens("stored"), 6);

    const hermit::filesystem::FileReader corrupt_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "corrupt cbor" };
    } };
    EXPECT_NO_THROW(restored.FromFile(cfg, corrupt_reader));
    EXPECT_EQ(restored.GetTokens("stored"), 6);
}

TEST(lru_cache, ignores_empty_or_corrupt_persistence_without_discarding_entries)
{
    using Cache = hermit::LruCache<2>;
    const std::filesystem::path base_path{ std::filesystem::temp_directory_path() / "hermit_lru_corrupt_test" };
    std::filesystem::remove_all(base_path);
    std::filesystem::create_directories(base_path);
    hermit::Config cfg;
    cfg.base_path = base_path.string();
    Cache cache{ [](std::string_view value) { return static_cast<int>(value.size()); } };
    cache.GetTokens("preserved");
    {
        std::ofstream empty_file{ base_path / ".token_cache.bin", std::ios::binary };
    }
    EXPECT_NO_THROW(cache.FromFile(cfg));
    EXPECT_EQ(cache.GetTokens("preserved"), 9);
    {
        std::ofstream file{ base_path / ".token_cache.bin", std::ios::binary };
        file << "invalid cbor";
    }

    EXPECT_NO_THROW(cache.FromFile(cfg));
    EXPECT_EQ(cache.GetTokens("preserved"), 9);
    std::filesystem::remove_all(base_path);
}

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

TEST(process, injects_port_connection_retries_and_waits)
{
    unsigned int attempts{};
    std::vector<std::pair<unsigned int, unsigned int>> waits;
    EXPECT_TRUE(hermit::WaitForPort(4, 17,
        [&attempts]() { return ++attempts == 3; },
        [&waits](unsigned int retries, unsigned int delay_ms) { waits.emplace_back(retries, delay_ms); }));
    EXPECT_EQ(attempts, 3U);
    EXPECT_EQ(waits, (std::vector<std::pair<unsigned int, unsigned int>>{ { 0, 17 }, { 1, 17 } }));

    attempts = 0;
    waits.clear();
    EXPECT_FALSE(hermit::WaitForPort(2, 5,
        [&attempts]() { ++attempts; return false; },
        [&waits](unsigned int retries, unsigned int delay_ms) { waits.emplace_back(retries, delay_ms); }));
    EXPECT_EQ(attempts, 2U);
    EXPECT_EQ(waits, (std::vector<std::pair<unsigned int, unsigned int>>{ { 0, 5 }, { 1, 5 } }));

    bool resolver_invoked{};
    EXPECT_TRUE(hermit::WaitForPort("mock-host", "1234", 2, 8,
        [&resolver_invoked](std::string_view host, std::string_view port)
        {
            resolver_invoked = true;
            EXPECT_EQ(host, "mock-host");
            EXPECT_EQ(port, "1234");
            return [] { return true; };
        },
        [](unsigned int, unsigned int) {}));
    EXPECT_TRUE(resolver_invoked);
    EXPECT_THROW(hermit::WaitForPort("invalid-host", "1234", 2, 8,
        [](std::string_view, std::string_view) -> hermit::PortConnector { throw std::runtime_error{ "resolve failed" }; },
        [](unsigned int, unsigned int) {}), std::runtime_error);
}

TEST(process, injects_async_process_launcher_and_propagates_failure)
{
    const std::vector<std::string> arguments{ "--flag", "value" };
    bool invoked{};
    hermit::CreateProcessAsync("mock-tool", arguments,
        [&invoked](std::string_view executable, const std::vector<std::string>& actual_arguments)
        {
            invoked = true;
            EXPECT_EQ(executable, "mock-tool");
            EXPECT_EQ(actual_arguments, (std::vector<std::string>{ "--flag", "value" }));
        });
    EXPECT_TRUE(invoked);
    EXPECT_THROW(hermit::CreateProcessAsync("mock-tool", arguments,
        [](std::string_view, const std::vector<std::string>&) { throw std::runtime_error{ "launch failed" }; }), std::runtime_error);
}

TEST(process, create_process_injects_launcher_at_runtime_boundary)
{
    hermit::Config cfg;
    cfg.proc.server_executable_file = "mock-server";
    cfg.proc.server_arguments = "--flag value";
    cfg.proc.server_host = "127.0.0.1";
    cfg.proc.server_port = "0";
    cfg.proc.server_max_retries = 0;

    bool invoked{};
    hermit::LaunchProcess(cfg,
        [&invoked](std::string_view executable_file, const std::vector<std::string>& arguments)
        {
            invoked = true;
            EXPECT_EQ(executable_file, "mock-server");
            EXPECT_EQ(arguments, (std::vector<std::string>{ "--flag", "value" }));
        });

    EXPECT_TRUE(invoked);
    EXPECT_THROW(hermit::LaunchProcess(cfg,
        [](std::string_view, const std::vector<std::string>&) { throw std::runtime_error{ "runtime launch failed" }; }), std::runtime_error);
}

TEST(process, terminate_process_injects_runtime_terminator)
{
    hermit::Config cfg;
    cfg.proc.server_executable_file = "mock-server";
    bool invoked{};
    const std::size_t terminated_count{ hermit::TerminateProcess(cfg,
        [&invoked](const std::filesystem::path& executable_file_path)
        {
            invoked = true;
            EXPECT_EQ(executable_file_path, std::filesystem::path{ "mock-server" });
            return 2U;
        }) };

    EXPECT_TRUE(invoked);
    EXPECT_EQ(terminated_count, 2U);
    EXPECT_EQ(hermit::TerminateProcess(cfg,
        [](const std::filesystem::path&) { return 0U; }), 0U);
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

TEST(runtime, clears_stale_previous_and_next_phase_variables)
{
    hermit::Context ctx;
    ctx.set("prev_phase", std::string{ "stale previous" });
    ctx.set("next_phase", std::string{ "stale next" });
    const std::vector<std::string> phases{ "first", "last" };

    hermit::SetPhaseVariables(phases, 0, ctx);
    EXPECT_EQ(ctx.get("prev_phase"), nullptr);
    ASSERT_NE(ctx.get("next_phase"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*ctx.get("next_phase")), "last");

    hermit::SetPhaseVariables(phases, 1, ctx);
    ASSERT_NE(ctx.get("prev_phase"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*ctx.get("prev_phase")), "first");
    EXPECT_EQ(ctx.get("next_phase"), nullptr);

    const std::vector<std::string> single_phase{ "only" };
    hermit::SetPhaseVariables(single_phase, 0, ctx);
    EXPECT_EQ(ctx.get("prev_phase"), nullptr);
    EXPECT_EQ(ctx.get("next_phase"), nullptr);
}

TEST(command_line, SplitCommandLineArgs)
{
    const auto args{ hermit::command_line::SplitCommandLineArgs("server.exe --model \"model name.gguf\" --flag") };
    ASSERT_EQ(args.size(), 4U);
    EXPECT_EQ(args[0], "server.exe");
    EXPECT_EQ(args[1], "--model");
    EXPECT_EQ(args[2], "model name.gguf");
    EXPECT_EQ(args[3], "--flag");
}

TEST(command_line, parses_user_defined_variables_without_truncating_values)
{
    hermit::Context ctx;
    const std::vector<std::string> definitions{ "name=first", "name=last=value", "=ignored", "missing_separator" };
    hermit::command_line::ParseUserDefinedVariables(definitions, ctx);

    ASSERT_NE(ctx.get("name"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*ctx.get("name")), "last=value");
    EXPECT_EQ(ctx.get("ignored"), nullptr);
    EXPECT_EQ(ctx.get("missing_separator"), nullptr);
}

TEST(command_line, reads_config_stream_and_notifies_kebab_case_llm_options)
{
    hermit::Config cfg;
    const boost::program_options::options_description options{ hermit::command_line::MakeOptionsDescription(cfg) };
    boost::program_options::variables_map variables;
    std::istringstream config_stream{ "backend=koboldcpp\ngeneration-mode=chat-completions\nbackend-host=config.example\nmax-completion-iterations=7\n" };

    hermit::command_line::ParseConfigStream(options, config_stream, variables);
    boost::program_options::notify(variables);

    EXPECT_EQ(variables.at("backend").as<std::string>(), "koboldcpp");
    EXPECT_EQ(cfg.llm.mode, hermit::LlmMode::kChatCompletions);
    EXPECT_EQ(cfg.backend_connection.host, "config.example");
    EXPECT_EQ(cfg.llm.max_completion_iterations, 7);
    EXPECT_EQ(variables.at("backend").as<std::string>(), "koboldcpp");
}

TEST(command_line, scoped_ini_schema_matches_command_backend_options)
{
    for (const auto& [action, expected_max_results] : std::vector<std::pair<std::string, bool>>{
        { "search", true }, { "fetch", false } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "web", action, "ollama") };
        boost::program_options::variables_map values;
        std::istringstream config{ expected_max_results
            ? "ollama-web-target=local\nollama-web-max-results=7\n"
            : "ollama-web-target=local\nollama-web-url=https://example.com\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.ollama.web_target, "local") << action;
        if (expected_max_results) EXPECT_EQ(cfg.ollama.web_max_results, 7);
        else EXPECT_EQ(cfg.ollama.web_url, "https://example.com");
    }
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "web", "search", "ollama") };
        boost::program_options::variables_map values;
        std::istringstream config{ "ollama-web-url=https://example.com\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
    }
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "web", "fetch", "ollama") };
        boost::program_options::variables_map values;
        std::istringstream config{ "ollama-web-max-results=7\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
    }

    for (const auto& [command, action] : std::vector<std::pair<std::string, std::string>>{
        { "responses", "count-tokens" }, { "chat-completions", "count-tokens" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, "llama-cpp") };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"token-count"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"token-count"})") << command;
    }

    for (const std::string& backend : { "vllm", "llama-cpp" })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "messages", "count-tokens", backend) };
        std::istringstream ini{ "http-headers={\"X-Proxy-Token\":\"messages-count\"}\n" };
        boost::program_options::variables_map variables;
        boost::program_options::store(boost::program_options::parse_config_file(ini, options, true), variables);
        boost::program_options::notify(variables);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"messages-count"})") << backend;
    }

    for (const std::string& action : { "list", "upload", "delete" })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "voices", action, "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"vllm-voice"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"vllm-voice"})") << action;
    }

    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "grammar", "convert", "koboldcpp") };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"grammar"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"grammar"})");
    }

    for (const auto& [command, action] : std::vector<std::pair<std::string, std::string>>{
        { "generate", "" }, { "editor", "version" }, { "editor", "g2p" }, { "editor", "normalize" },
        { "editor", "synthesis" }, { "editor", "multi-synthesis" }, { "editor", "dictionary-list" },
        { "editor", "dictionary-add" }, { "editor", "dictionary-update" }, { "editor", "dictionary-delete" },
        { "models", "editor-list" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(
            cfg, command, action, "style-bert-vits2") };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"style-bert-vits2"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"style-bert-vits2"})") << command << ' ' << action;
    }

    hermit::Config image_generation_cfg{};
    const auto image_generation_options{ hermit::command_line::MakeOptionsDescription(
        image_generation_cfg, "generate", "", "stable-diffusion-webui") };
    boost::program_options::variables_map image_generation_values;
    std::istringstream image_generation_config{ R"(http-headers={"X-Proxy-Token":"image-generation"})" "\n" };
    hermit::command_line::ParseConfigStream(image_generation_options, image_generation_config, image_generation_values);
    boost::program_options::notify(image_generation_values);
    EXPECT_EQ(image_generation_cfg.http_headers, R"({"X-Proxy-Token":"image-generation"})");

    hermit::Config vertex_predict_cfg{};
    const auto vertex_predict_options{ hermit::command_line::MakeOptionsDescription(
        vertex_predict_cfg, "vertex-ai", "predict", "llama-cpp") };
    boost::program_options::variables_map vertex_predict_values;
    std::istringstream vertex_predict_config{ R"(http-headers={"X-Proxy-Token":"vertex-ai"})" "\n" };
    hermit::command_line::ParseConfigStream(vertex_predict_options, vertex_predict_config, vertex_predict_values);
    boost::program_options::notify(vertex_predict_values);
    EXPECT_EQ(vertex_predict_cfg.http_headers, R"({"X-Proxy-Token":"vertex-ai"})");

    hermit::Config render_model_cfg{};
    const auto render_model_options{ hermit::command_line::MakeOptionsDescription(
        render_model_cfg, "render", "create", "vllm") };
    boost::program_options::variables_map render_model_values;
    std::istringstream render_model_config{ "model=render-ini-model\n" };
    hermit::command_line::ParseConfigStream(render_model_options, render_model_config, render_model_values);
    boost::program_options::notify(render_model_values);
    EXPECT_EQ(render_model_cfg.llm.model, "render-ini-model");

    for (const auto& [command, backend] : std::vector<std::pair<std::string, std::string>>{
        { "batch-chat", "vllm" }, { "rerank", "vllm" }, { "rerank", "llama-cpp" },
        { "pooling", "vllm" }, { "classify", "vllm" }, { "score", "vllm" },
        { "generative-score", "vllm" }, { "token-generation", "vllm" }, { "render", "vllm" },
        { "derender", "vllm" }, { "cohere-embed", "vllm" },
        { "decisions", "lm-studio" }, { "decisions", "vllm" },
        { "systemone", "lm-studio" }, { "systemone", "ollama" }, { "systemone", "vllm" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, "create", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"task-api"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"task-api"})") << command << ' ' << backend;
    }

    for (const auto& [action, backend] : std::vector<std::pair<std::string, std::string>>{
        { "list", "text-generation-webui" }, { "list", "koboldcpp" }, { "list", "lm-studio" },
        { "list", "llama-cpp" }, { "list", "vllm" }, { "list", "ollama" },
        { "openai-list", "text-generation-webui" }, { "openai-list", "koboldcpp" },
        { "openai-list", "lm-studio" }, { "openai-list", "ollama" }, { "recommendations", "ollama" },
        { "openai-show", "text-generation-webui" }, { "openai-show", "ollama" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "models", action, backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"model-list"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"model-list"})") << action << ' ' << backend;
    }

    hermit::Config ollama_cloud_status_cfg{};
    const auto ollama_cloud_status_options{ hermit::command_line::MakeOptionsDescription(
        ollama_cloud_status_cfg, "cloud", "status", "ollama") };
    boost::program_options::variables_map ollama_cloud_status_values;
    std::istringstream ollama_cloud_status_config{ R"(http-headers={"X-Proxy-Token":"cloud-status"})" "\n" };
    hermit::command_line::ParseConfigStream(ollama_cloud_status_options, ollama_cloud_status_config, ollama_cloud_status_values);
    boost::program_options::notify(ollama_cloud_status_values);
    EXPECT_EQ(ollama_cloud_status_cfg.http_headers, R"({"X-Proxy-Token":"cloud-status"})");

    for (const auto& [command, header_value] : std::vector<std::pair<std::string, std::string>>{
        { "usage", "usage" }, { "balance", "balance" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, "show", "ollama") };
        boost::program_options::variables_map values;
        const std::string config_text{ "http-headers={\"X-Proxy-Token\":\"" + header_value + "\"}\n" };
        std::istringstream config{ config_text };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, "{\"X-Proxy-Token\":\"" + header_value + "\"}") << command;
    }

    for (const auto& [command, action, backend] : std::vector<std::tuple<std::string, std::string, std::string>>{
        { "models", "show", "koboldcpp" }, { "models", "show", "lm-studio" }, { "models", "show", "ollama" },
        { "models", "running", "koboldcpp" }, { "models", "running", "ollama" },
        { "models", "ollama-version", "koboldcpp" }, { "models", "ollama-version", "ollama" }, { "models", "version", "ollama" },
        { "models", "reload-config", "koboldcpp" }, { "models", "admin-list", "koboldcpp" },
        { "admin-state", "check", "koboldcpp" }, { "admin-state", "save", "koboldcpp" },
        { "admin-state", "load", "koboldcpp" }, { "admin-state", "clear", "koboldcpp" },
        { "models", "create", "ollama" }, { "models", "copy", "ollama" }, { "models", "delete", "ollama" },
        { "models", "pull", "ollama" }, { "models", "push", "ollama" },
        { "models", "load", "lm-studio" }, { "models", "unload", "lm-studio" },
        { "models", "download", "lm-studio" }, { "models", "download-status", "lm-studio" },
        { "models", "load", "llama-cpp" }, { "models", "unload", "llama-cpp" },
        { "models", "download", "llama-cpp" }, { "models", "delete", "llama-cpp" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"model-api"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"model-api"})") << command << ' ' << action << ' ' << backend;
    }

    for (const auto& [command, action] : std::vector<std::pair<std::string, std::string>>{
        { "server", "slots" }, { "server", "metrics" }, { "server", "properties" }, { "slot-cache", "save" },
        { "slot-cache", "restore" }, { "slot-cache", "erase" }, { "apply-template", "create" } })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, command, action, "llama-cpp") };
        boost::program_options::variables_map values;
        std::istringstream config{ R"(http-headers={"X-Proxy-Token":"llama-api"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"llama-api"})") << command << ' ' << action;
    }

    hermit::Config ollama_account_cfg{};
    const auto ollama_account_options{ hermit::command_line::MakeOptionsDescription(
        ollama_account_cfg, "account", "disconnect", "ollama") };
    boost::program_options::variables_map ollama_account_values;
    std::istringstream ollama_account_config{ "ollama-account-encoded-key=encoded-key\n" };
    hermit::command_line::ParseConfigStream(ollama_account_options, ollama_account_config, ollama_account_values);
    boost::program_options::notify(ollama_account_values);
    EXPECT_EQ(ollama_account_cfg.ollama.account_encoded_key, "encoded-key");

    hermit::Config wrong_ollama_account_cfg{};
    const auto wrong_ollama_account_options{ hermit::command_line::MakeOptionsDescription(
        wrong_ollama_account_cfg, "account", "signout", "ollama") };
    boost::program_options::variables_map wrong_ollama_account_values;
    std::istringstream wrong_ollama_account_config{ "ollama-account-encoded-key=encoded-key\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ollama_account_options,
        wrong_ollama_account_config, wrong_ollama_account_values), boost::program_options::unknown_option);

    hermit::Config comfy_experimental_folder_cfg{};
    const auto comfy_experimental_folder_options{ hermit::command_line::MakeOptionsDescription(
        comfy_experimental_folder_cfg, "comfyui", "models-experimental-folder") };
    boost::program_options::variables_map comfy_experimental_folder_values;
    std::istringstream comfy_experimental_folder_config{ "comfyui-model-folder=checkpoints\n" };
    hermit::command_line::ParseConfigStream(comfy_experimental_folder_options, comfy_experimental_folder_config,
        comfy_experimental_folder_values);
    boost::program_options::notify(comfy_experimental_folder_values);
    EXPECT_EQ(comfy_experimental_folder_cfg.cu.api_model_folder, "checkpoints");

    hermit::Config wrong_comfy_experimental_folder_cfg{};
    const auto wrong_comfy_experimental_folder_options{ hermit::command_line::MakeOptionsDescription(
        wrong_comfy_experimental_folder_cfg, "comfyui", "models-experimental") };
    boost::program_options::variables_map wrong_comfy_experimental_folder_values;
    std::istringstream wrong_comfy_experimental_folder_config{ "comfyui-model-folder=checkpoints\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_comfy_experimental_folder_options,
        wrong_comfy_experimental_folder_config, wrong_comfy_experimental_folder_values), boost::program_options::unknown_option);

    hermit::Config comfy_model_preview_cfg{};
    const auto comfy_model_preview_options{ hermit::command_line::MakeOptionsDescription(comfy_model_preview_cfg, "comfyui", "model-preview") };
    boost::program_options::variables_map comfy_model_preview_values;
    std::istringstream comfy_model_preview_config{
        "comfyui-model-folder=checkpoints\ncomfyui-model-path-index=0\ncomfyui-model-file=nested/model.safetensors\n" };
    hermit::command_line::ParseConfigStream(comfy_model_preview_options, comfy_model_preview_config, comfy_model_preview_values);
    boost::program_options::notify(comfy_model_preview_values);
    EXPECT_EQ(comfy_model_preview_cfg.cu.api_model_folder, "checkpoints");
    EXPECT_EQ(comfy_model_preview_cfg.cu.api_model_path_index, "0");
    EXPECT_EQ(comfy_model_preview_cfg.cu.api_model_file, "nested/model.safetensors");

    hermit::Config wrong_comfy_model_preview_cfg{};
    const auto wrong_comfy_model_preview_options{ hermit::command_line::MakeOptionsDescription(
        wrong_comfy_model_preview_cfg, "comfyui", "models-experimental-folder") };
    boost::program_options::variables_map wrong_comfy_model_preview_values;
    std::istringstream wrong_comfy_model_preview_config{ "comfyui-model-file=model.safetensors\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_comfy_model_preview_options,
        wrong_comfy_model_preview_config, wrong_comfy_model_preview_values), boost::program_options::unknown_option);

    hermit::Config comfy_subgraph_cfg{};
    const auto comfy_subgraph_options{ hermit::command_line::MakeOptionsDescription(comfy_subgraph_cfg, "comfyui", "subgraph") };
    boost::program_options::variables_map comfy_subgraph_values;
    std::istringstream comfy_subgraph_config{ "comfyui-subgraph-id=subgraph-1\n" };
    hermit::command_line::ParseConfigStream(comfy_subgraph_options, comfy_subgraph_config, comfy_subgraph_values);
    boost::program_options::notify(comfy_subgraph_values);
    EXPECT_EQ(comfy_subgraph_cfg.cu.api_subgraph_id, "subgraph-1");

    hermit::Config wrong_comfy_subgraph_cfg{};
    const auto wrong_comfy_subgraph_options{ hermit::command_line::MakeOptionsDescription(wrong_comfy_subgraph_cfg, "comfyui", "subgraphs") };
    boost::program_options::variables_map wrong_comfy_subgraph_values;
    std::istringstream wrong_comfy_subgraph_config{ "comfyui-subgraph-id=subgraph-1\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_comfy_subgraph_options, wrong_comfy_subgraph_config,
        wrong_comfy_subgraph_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_image_cfg{};
    const auto koboldcpp_image_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_image_cfg, "images", "generate", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_image_values;
    std::istringstream koboldcpp_image_config{ "api-key=unused-password\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(koboldcpp_image_options, koboldcpp_image_config,
        koboldcpp_image_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_music_transcribe_cfg{};
    const auto koboldcpp_music_transcribe_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_music_transcribe_cfg, "music", "transcribe", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_music_transcribe_values;
    std::istringstream koboldcpp_music_transcribe_config{ "input-audio=music.wav\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_music_transcribe_options, koboldcpp_music_transcribe_config,
        koboldcpp_music_transcribe_values);
    boost::program_options::notify(koboldcpp_music_transcribe_values);
    EXPECT_EQ(koboldcpp_music_transcribe_cfg.llm.audio_file, "music.wav");

    hermit::Config llama_cpp_transcribe_cfg{};
    const auto llama_cpp_transcribe_options{ hermit::command_line::MakeOptionsDescription(
        llama_cpp_transcribe_cfg, "speech", "transcribe", "llama-cpp") };
    boost::program_options::variables_map llama_cpp_transcribe_values;
    std::istringstream llama_cpp_transcribe_config{ "input-audio=transcription.wav\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(llama_cpp_transcribe_options, llama_cpp_transcribe_config,
        llama_cpp_transcribe_values), boost::program_options::unknown_option);

    hermit::Config vllm_speech_translate_cfg{};
    const auto vllm_speech_translate_options{ hermit::command_line::MakeOptionsDescription(
        vllm_speech_translate_cfg, "speech", "translate", "vllm") };
    boost::program_options::variables_map vllm_speech_translate_values;
    std::istringstream vllm_speech_translate_config{ R"(http-headers={"X-Proxy-Token":"speech"})" "\n" };
    hermit::command_line::ParseConfigStream(vllm_speech_translate_options, vllm_speech_translate_config,
        vllm_speech_translate_values);
    boost::program_options::notify(vllm_speech_translate_values);
    EXPECT_EQ(vllm_speech_translate_cfg.http_headers, R"({"X-Proxy-Token":"speech"})");

    for (const std::string& backend : std::vector<std::string>{ "text-generation-webui", "koboldcpp", "llama-cpp", "vllm" })
    {
        for (const std::string& action : std::vector<std::string>{ "encode", "decode" })
        {
            hermit::Config tokenize_cfg{};
            const auto tokenize_options{ hermit::command_line::MakeOptionsDescription(
                tokenize_cfg, "tokenize", action, backend) };
            boost::program_options::variables_map tokenize_values;
            std::istringstream tokenize_config{ R"(http-headers={"X-Proxy-Token":"tokenize"})" "\n" };
            hermit::command_line::ParseConfigStream(tokenize_options, tokenize_config, tokenize_values);
            boost::program_options::notify(tokenize_values);
            EXPECT_EQ(tokenize_cfg.http_headers, R"({"X-Proxy-Token":"tokenize"})") << backend << " " << action;
        }
    }

    for (const auto& backend : std::vector<std::string>{ "text-generation-webui", "vllm", "ollama" })
    {
        hermit::Config fixed_route_cfg{};
        const auto fixed_route_options{ hermit::command_line::MakeOptionsDescription(
            fixed_route_cfg, "speech", "transcribe", backend) };
        boost::program_options::variables_map fixed_route_values;
        std::istringstream fixed_route_config{ "http-path=/v1/audio/transcriptions\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(fixed_route_options, fixed_route_config,
            fixed_route_values), boost::program_options::unknown_option) << backend;
    }

    hermit::Config llama_cpp_realtime_cfg{};
    const auto llama_cpp_realtime_options{ hermit::command_line::MakeOptionsDescription(
        llama_cpp_realtime_cfg, "speech", "realtime-transcribe", "llama-cpp") };
    boost::program_options::variables_map llama_cpp_realtime_values;
    std::istringstream llama_cpp_realtime_config{ "model=unused\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(llama_cpp_realtime_options, llama_cpp_realtime_config,
        llama_cpp_realtime_values), boost::program_options::unknown_option);

    for (const auto& [command, action, backend] : std::vector<std::tuple<std::string, std::string, std::string>>{
        { "speech", "create", "vllm" }, { "speech", "batch", "vllm" }, { "audio", "generate", "vllm" },
        { "health", "check", "vllm" }, { "health", "ready", "vllm" }, { "health", "check", "ollama" },
        { "speech", "create", "koboldcpp" }, { "speech", "speakers", "koboldcpp" },
        { "native-chat", "create", "lm-studio" }, { "native-chat", "create", "ollama" },
        { "models", "info", "koboldcpp" }, { "models", "model", "koboldcpp" },
        { "models", "max-length", "koboldcpp" }, { "models", "max-context-length", "koboldcpp" },
        { "models", "soft-prompt", "koboldcpp" }, { "models", "soft-prompts-list", "koboldcpp" },
        { "models", "version", "koboldcpp" }, { "models", "true-max-context-length", "koboldcpp" },
        { "models", "performance", "koboldcpp" }, { "models", "preloadstory", "koboldcpp" },
        { "speech", "create", "llama-cpp" }, { "speech", "create", "ollama" },
        { "responses", "compact", "ollama" },
        { "embeddings", "create", "text-generation-webui" }, { "embeddings", "create", "koboldcpp" },
        { "embeddings", "create", "lm-studio" }, { "embeddings", "create", "llama-cpp" },
        { "embeddings", "create", "vllm" }, { "embeddings", "create", "ollama" } })
    {
        hermit::Config speech_cfg{};
        const auto speech_options{ hermit::command_line::MakeOptionsDescription(speech_cfg, command, action, backend) };
        boost::program_options::variables_map speech_values;
        std::istringstream speech_config{ R"(http-headers={"X-Proxy-Token":"speech"})" "\n" };
        hermit::command_line::ParseConfigStream(speech_options, speech_config, speech_values);
        boost::program_options::notify(speech_values);
        EXPECT_EQ(speech_cfg.http_headers, R"({"X-Proxy-Token":"speech"})") << command << ' ' << action << ' ' << backend;
    }

    hermit::Config wrong_koboldcpp_music_cfg{};
    const auto wrong_koboldcpp_music_options{ hermit::command_line::MakeOptionsDescription(
        wrong_koboldcpp_music_cfg, "music", "prepare", "koboldcpp") };
    boost::program_options::variables_map wrong_koboldcpp_music_values;
    std::istringstream wrong_koboldcpp_music_config{ "input-audio=music.wav\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_koboldcpp_music_options, wrong_koboldcpp_music_config,
        wrong_koboldcpp_music_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_image_models_cfg{};
    const auto koboldcpp_image_models_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_image_models_cfg, "images", "models", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_image_models_values;
    std::istringstream koboldcpp_image_models_config{ R"(http-headers={"X-Proxy-Token":"image-models"})" "\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_image_models_options, koboldcpp_image_models_config,
        koboldcpp_image_models_values);
    boost::program_options::notify(koboldcpp_image_models_values);
    EXPECT_EQ(koboldcpp_image_models_cfg.http_headers, R"({"X-Proxy-Token":"image-models"})");

    for (const auto& [action, path] : std::vector<std::pair<std::string, std::string>>{
        { "interrogate", "/sdapi/v1/interrogate" }, { "progress", "/sdapi/v1/progress" },
        { "cached-result", "/sdapi/v1/get_last.json" }, { "upscale-batch", "/sdapi/v1/extra-batch-images" },
        { "models", "/sdapi/v1/sd-models" }, { "options", "/sdapi/v1/options" },
        { "latent-upscale-modes", "/sdapi/v1/latent-upscale-modes" }, { "samplers", "/sdapi/v1/samplers" },
        { "schedulers", "/sdapi/v1/schedulers" }, { "upscalers", "/sdapi/v1/upscalers" }
    })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "images", action, "koboldcpp") };
        boost::program_options::variables_map values;
        std::istringstream config_stream{ "http-path=" + path + "\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config_stream, values),
            boost::program_options::unknown_option) << action;
    }

    hermit::Config koboldcpp_image_loras_cfg{};
    const auto koboldcpp_image_loras_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_image_loras_cfg, "loras", "list", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_image_loras_values;
    std::istringstream koboldcpp_image_loras_config{ R"(http-headers={"X-Proxy-Token":"image-loras"})" "\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_image_loras_options, koboldcpp_image_loras_config,
        koboldcpp_image_loras_values);
    boost::program_options::notify(koboldcpp_image_loras_values);
    EXPECT_EQ(koboldcpp_image_loras_cfg.http_headers, R"({"X-Proxy-Token":"image-loras"})");

    for (const auto& [action, backend] : std::vector<std::pair<std::string, std::string>>{
        { "list", "vllm" }, { "load", "vllm" }, { "unload", "vllm" },
        { "sagemaker-load", "vllm" }, { "sagemaker-unload", "vllm" },
        { "list", "llama-cpp" }, { "set", "llama-cpp" }
    })
    {
        hermit::Config cfg{};
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "loras", action, backend) };
        boost::program_options::variables_map values;
        std::istringstream config_stream{ R"(http-headers={"X-Proxy-Token":"lora"})" "\n" };
        hermit::command_line::ParseConfigStream(options, config_stream, values);
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"lora"})") << action << ' ' << backend;
    }

    hermit::Config koboldcpp_mcp_cfg{};
    const auto koboldcpp_mcp_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_mcp_cfg, "backend-api", "mcp", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_mcp_values;
    std::istringstream koboldcpp_mcp_config{ "request-content-type=text/plain\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(koboldcpp_mcp_options, koboldcpp_mcp_config,
        koboldcpp_mcp_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_public_models_cfg{};
    const auto koboldcpp_public_models_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_public_models_cfg, "models", "openai-list", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_public_models_values;
    std::istringstream koboldcpp_public_models_config{ "api-key=unused-password\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(koboldcpp_public_models_options, koboldcpp_public_models_config,
        koboldcpp_public_models_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_public_speakers_cfg{};
    const auto koboldcpp_public_speakers_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_public_speakers_cfg, "speech", "speakers", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_public_speakers_values;
    std::istringstream koboldcpp_public_speakers_config{ "api-key=unused-password\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(koboldcpp_public_speakers_options,
        koboldcpp_public_speakers_config, koboldcpp_public_speakers_values), boost::program_options::unknown_option);

    hermit::Config koboldcpp_model_list_cfg{};
    const auto koboldcpp_model_list_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_model_list_cfg, "models", "list", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_model_list_values;
    std::istringstream koboldcpp_model_list_config{ "backend=koboldcpp\napi-key=server-password\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_model_list_options, koboldcpp_model_list_config,
        koboldcpp_model_list_values);
    boost::program_options::notify(koboldcpp_model_list_values);
    EXPECT_EQ(hermit::command_line::internal::ConfigureModelsCommand("list", koboldcpp_model_list_cfg,
        koboldcpp_model_list_values), hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config koboldcpp_custom_model_list_cfg{};
    const auto koboldcpp_custom_model_list_options{ hermit::command_line::MakeOptionsDescription(
        koboldcpp_custom_model_list_cfg, "models", "list", "koboldcpp") };
    boost::program_options::variables_map koboldcpp_custom_model_list_values;
    std::istringstream koboldcpp_custom_model_list_config{
        "backend=koboldcpp\napi-key=server-password\nmodels-target=/api/v1/model\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_custom_model_list_options, koboldcpp_custom_model_list_config,
        koboldcpp_custom_model_list_values);
    boost::program_options::notify(koboldcpp_custom_model_list_values);
    EXPECT_EQ(hermit::command_line::internal::ConfigureModelsCommand("list", koboldcpp_custom_model_list_cfg,
        koboldcpp_custom_model_list_values), hermit::command_line::ParseResult::kSuccess);

    CommandLineArgs wrong_comfy_model_cli{ "Hermit.exe", "comfyui", "models-experimental",
        "--comfyui-model-folder", "checkpoints" };
    hermit::Config wrong_comfy_model_cli_cfg{};
    EXPECT_EQ(hermit::command_line::Parse(wrong_comfy_model_cli.argc(), wrong_comfy_model_cli.argv(), wrong_comfy_model_cli_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config ollama_health_cfg{};
    const auto ollama_health_options{ hermit::command_line::MakeOptionsDescription(ollama_health_cfg, "health", "check", "ollama") };
    boost::program_options::variables_map ollama_health_values;
    std::istringstream ollama_health_config{ "http-method=HEAD\nhttp-headers={\"X-Proxy-Token\":\"health\"}\n" };
    hermit::command_line::ParseConfigStream(ollama_health_options, ollama_health_config, ollama_health_values);
    boost::program_options::notify(ollama_health_values);
    EXPECT_EQ(ollama_health_cfg.llm.api_method, "HEAD");
    EXPECT_EQ(ollama_health_cfg.http_headers, R"({"X-Proxy-Token":"health"})");

    for (const std::string& backend : { "text-generation-webui", "llama-cpp" })
    {
        hermit::Config health_cfg{};
        const auto health_options{ hermit::command_line::MakeOptionsDescription(health_cfg, "health", "check", backend) };
        boost::program_options::variables_map health_values;
        std::istringstream health_config{ R"(http-headers={"X-Proxy-Token":"health"})" "\n" };
        hermit::command_line::ParseConfigStream(health_options, health_config, health_values);
        boost::program_options::notify(health_values);
        EXPECT_EQ(health_cfg.http_headers, R"({"X-Proxy-Token":"health"})") << backend;
    }

    hermit::Config ollama_health_api_key_cfg{};
    const auto ollama_health_api_key_options{ hermit::command_line::MakeOptionsDescription(
        ollama_health_api_key_cfg, "health", "check", "ollama") };
    boost::program_options::variables_map ollama_health_api_key_values;
    std::istringstream ollama_health_api_key_config{ "api-key=unused-token\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(ollama_health_api_key_options, ollama_health_api_key_config,
        ollama_health_api_key_values), boost::program_options::unknown_option);

    for (const std::string& action : { "check", "ready" })
    {
        hermit::Config vllm_health_api_key_cfg{};
        const auto vllm_health_api_key_options{ hermit::command_line::MakeOptionsDescription(
            vllm_health_api_key_cfg, "health", action, "vllm") };
        boost::program_options::variables_map vllm_health_api_key_values;
        std::istringstream vllm_health_api_key_config{ "api-key=unused-token\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(vllm_health_api_key_options,
            vllm_health_api_key_config, vllm_health_api_key_values), boost::program_options::unknown_option) << action;
    }

    for (const std::string& action : { "encode", "decode" })
    {
        hermit::Config vllm_tokenize_api_key_cfg{};
        const auto vllm_tokenize_api_key_options{ hermit::command_line::MakeOptionsDescription(
            vllm_tokenize_api_key_cfg, "tokenize", action, "vllm") };
        boost::program_options::variables_map vllm_tokenize_api_key_values;
        std::istringstream vllm_tokenize_api_key_config{ "api-key=unused-token\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(vllm_tokenize_api_key_options,
            vllm_tokenize_api_key_config, vllm_tokenize_api_key_values), boost::program_options::unknown_option) << action;
    }

    hermit::Config wrong_ollama_health_cfg{};
    const auto wrong_ollama_health_options{ hermit::command_line::MakeOptionsDescription(wrong_ollama_health_cfg, "health", "check", "llama-cpp") };
    boost::program_options::variables_map wrong_ollama_health_values;
    std::istringstream wrong_ollama_health_config{ "http-method=HEAD\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ollama_health_options, wrong_ollama_health_config, wrong_ollama_health_values),
        boost::program_options::unknown_option);

    hermit::Config textgen_cfg{};
    const auto textgen_options{ hermit::command_line::MakeOptionsDescription(textgen_cfg, "generate", {}, "text-generation-webui") };
    boost::program_options::variables_map textgen_values;
    std::istringstream textgen_config{ "text-generation-webui-dynamic-temperature-low=0.6\n" };
    hermit::command_line::ParseConfigStream(textgen_options, textgen_config, textgen_values);
    boost::program_options::notify(textgen_values);
    EXPECT_DOUBLE_EQ(textgen_cfg.tg.common.dynatemp_low, 0.6);

    hermit::Config wrong_textgen_cfg{};
    const auto wrong_textgen_options{ hermit::command_line::MakeOptionsDescription(wrong_textgen_cfg, "generate", {}, "text-generation-webui") };
    boost::program_options::variables_map wrong_textgen_values;
    std::istringstream wrong_textgen_config{ "koboldcpp-dynamic-temperature-range=0.5\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_textgen_options, wrong_textgen_config, wrong_textgen_values),
        boost::program_options::unknown_option);

    hermit::Config koboldcpp_cfg{};
    const auto koboldcpp_options{ hermit::command_line::MakeOptionsDescription(koboldcpp_cfg, "generate", {}, "koboldcpp") };
    boost::program_options::variables_map koboldcpp_values;
    std::istringstream koboldcpp_config{ "koboldcpp-dynamic-temperature-range=0.5\n" };
    hermit::command_line::ParseConfigStream(koboldcpp_options, koboldcpp_config, koboldcpp_values);
    boost::program_options::notify(koboldcpp_values);
    EXPECT_DOUBLE_EQ(koboldcpp_cfg.kc.common.dynatemp_range, 0.5);

    hermit::Config wrong_koboldcpp_cfg{};
    const auto wrong_koboldcpp_options{ hermit::command_line::MakeOptionsDescription(wrong_koboldcpp_cfg, "generate", {}, "koboldcpp") };
    boost::program_options::variables_map wrong_koboldcpp_values;
    std::istringstream wrong_koboldcpp_config{ "text-generation-webui-dynamic-temperature-low=0.6\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_koboldcpp_options, wrong_koboldcpp_config, wrong_koboldcpp_values),
        boost::program_options::unknown_option);

    hermit::Config ollama_cfg{};
    const auto ollama_options{ hermit::command_line::MakeOptionsDescription(ollama_cfg, "generate", {}, "ollama") };
    boost::program_options::variables_map ollama_values;
    std::istringstream ollama_config{ "generation-mode=chat-completions\ninput-audio=audio.wav\nrequest-json={\"response_format\":{\"type\":\"json_object\"}}\n" };
    hermit::command_line::ParseConfigStream(ollama_options, ollama_config, ollama_values);
    boost::program_options::notify(ollama_values);
    EXPECT_EQ(ollama_cfg.llm.mode, hermit::LlmMode::kChatCompletions);
    EXPECT_EQ(ollama_cfg.llm.audio_file, "audio.wav");
    EXPECT_EQ(ollama_cfg.llm.api_options, R"({"response_format":{"type":"json_object"}})");

    hermit::Config wrong_ollama_cfg{};
    const auto wrong_ollama_options{ hermit::command_line::MakeOptionsDescription(wrong_ollama_cfg, "generate", {}, "ollama") };
    boost::program_options::variables_map wrong_ollama_values;
    std::istringstream wrong_ollama_config{ "input-video=clip.mp4\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ollama_options, wrong_ollama_config, wrong_ollama_values),
        boost::program_options::unknown_option);

    hermit::Config vllm_image_edit_cfg{};
    const auto vllm_image_edit_options{ hermit::command_line::MakeOptionsDescription(
        vllm_image_edit_cfg, "images", "edit", "vllm") };
    boost::program_options::variables_map vllm_image_edit_values;
    std::istringstream vllm_image_edit_config{ R"(http-headers={"X-Proxy-Token":"proxy-token"})" };
    hermit::command_line::ParseConfigStream(vllm_image_edit_options, vllm_image_edit_config, vllm_image_edit_values);
    boost::program_options::notify(vllm_image_edit_values);
    EXPECT_EQ(vllm_image_edit_cfg.http_headers, R"({"X-Proxy-Token":"proxy-token"})");

    for (const std::string& action : { "generate", "segment" })
    {
        hermit::Config vllm_image_cfg{};
        const auto vllm_image_options{ hermit::command_line::MakeOptionsDescription(
            vllm_image_cfg, "images", action, "vllm") };
        boost::program_options::variables_map vllm_image_values;
        std::istringstream vllm_image_config{ R"(http-headers={"X-Proxy-Token":"proxy-token"})" };
        hermit::command_line::ParseConfigStream(vllm_image_options, vllm_image_config, vllm_image_values);
        boost::program_options::notify(vllm_image_values);
        EXPECT_EQ(vllm_image_cfg.http_headers, R"({"X-Proxy-Token":"proxy-token"})") << action;
    }

    hermit::Config wrong_vllm_image_models_cfg{};
    const auto wrong_vllm_image_models_options{ hermit::command_line::MakeOptionsDescription(
        wrong_vllm_image_models_cfg, "images", "models", "vllm") };
    boost::program_options::variables_map wrong_vllm_image_models_values;
    std::istringstream wrong_vllm_image_models_config{ R"(http-headers={"X-Proxy-Token":"proxy-token"})" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_vllm_image_models_options,
        wrong_vllm_image_models_config, wrong_vllm_image_models_values), boost::program_options::unknown_option);

    for (const std::string& action : { "version", "invocations", "run", "fault-tolerance-apply", "omni-sleep", "omni-wake-up" })
    {
        hermit::Config server_cfg{};
        const auto server_options{ hermit::command_line::MakeOptionsDescription(server_cfg, "server", action, "vllm") };
        boost::program_options::variables_map server_values;
        std::istringstream server_config{ R"(http-headers={"X-Proxy-Token":"server"})" "\n" };
        hermit::command_line::ParseConfigStream(server_options, server_config, server_values);
        boost::program_options::notify(server_values);
        EXPECT_EQ(server_cfg.http_headers, R"({"X-Proxy-Token":"server"})") << action;
    }

    for (const std::string& action : { "request", "stream", "mcp" })
    {
        hermit::Config backend_api_cfg{};
        const auto backend_api_options{ hermit::command_line::MakeOptionsDescription(backend_api_cfg, "backend-api", action,
            "koboldcpp") };
        boost::program_options::variables_map backend_api_values;
        std::istringstream backend_api_config{ R"(request-json={"input":"hello"})" "\n" };
        hermit::command_line::ParseConfigStream(backend_api_options, backend_api_config, backend_api_values);
        boost::program_options::notify(backend_api_values);
        EXPECT_EQ(backend_api_cfg.llm.api_options, R"({"input":"hello"})") << action;
    }

    hermit::Config tg_image_cfg{};
    const auto tg_image_options{ hermit::command_line::MakeOptionsDescription(
        tg_image_cfg, "images", "generate", "text-generation-webui") };
    boost::program_options::variables_map tg_image_values;
    std::istringstream tg_image_config{ "http-path=/custom/images\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(tg_image_options, tg_image_config, tg_image_values),
        boost::program_options::unknown_option);

    std::istringstream tg_image_output_config{ "output-file=image.png\n" };
    boost::program_options::variables_map tg_image_output_values;
    EXPECT_THROW(hermit::command_line::ParseConfigStream(
        tg_image_options, tg_image_output_config, tg_image_output_values), boost::program_options::unknown_option);
}

TEST(command_line, rejects_dotted_option_names)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--llm.api-options", "{}" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    const boost::program_options::options_description options{ hermit::command_line::MakeOptionsDescription(cfg) };
    std::istringstream config_stream{ "llm.api-options = {}\n" };
    boost::program_options::variables_map variables;
    EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config_stream, variables), boost::program_options::unknown_option);
}

TEST(command_line, after_parse_applies_user_defined_variables)
{
    hermit::Config cfg;
    cfg.user_defined_variables = { "name=value=with=equals", "=ignored" };

    hermit::command_line::AfterParse(cfg);

    ASSERT_NE(cfg.ctx.get("name"), nullptr);
    EXPECT_EQ(hermit::ValueToString(*cfg.ctx.get("name")), "value=with=equals");
    EXPECT_EQ(cfg.ctx.get("ignored"), nullptr);
}

TEST(command_line, command_line_values_take_precedence_over_config_stream)
{
    hermit::Config cfg;
    const boost::program_options::options_description options{ hermit::command_line::MakeOptionsDescription(cfg) };
    boost::program_options::variables_map variables;
    CommandLineArgs arguments{ "Hermit.exe", "generate", "--backend=text-generation-webui", "--backend-host=cli.example" };
    hermit::command_line::ParseCommandLine(options, arguments.argc(), arguments.argv(), variables);
    std::istringstream config_stream{ "backend=koboldcpp\nbackend-host=config.example\n" };

    hermit::command_line::ParseConfigStream(options, config_stream, variables);
    boost::program_options::notify(variables);

    EXPECT_EQ(variables.at("backend").as<std::string>(), "text-generation-webui");
    EXPECT_EQ(cfg.backend_connection.host, "cli.example");
}

TEST(command_line, rejects_invalid_llm_mode_from_config_stream)
{
    hermit::Config cfg;
    const boost::program_options::options_description options{ hermit::command_line::MakeOptionsDescription(cfg) };
    boost::program_options::variables_map variables;
    std::istringstream config_stream{ "generation-mode=unknown\n" };
    hermit::command_line::ParseConfigStream(options, config_stream, variables);

    EXPECT_THROW(boost::program_options::notify(variables), hermit::CommandLineException);
}

TEST(command_mode, string_conversion)
{
    EXPECT_EQ(hermit::StringToCommandMode("text-generation-webui"), hermit::CommandMode::kTg);
    EXPECT_EQ(hermit::StringToCommandMode("koboldcpp"), hermit::CommandMode::kKc);
    EXPECT_EQ(hermit::StringToCommandMode("comfyui"), hermit::CommandMode::kCu);
    EXPECT_EQ(hermit::StringToCommandMode("create-process"), hermit::CommandMode::kCreateProcess);
    EXPECT_EQ(hermit::StringToCommandMode("terminate-process"), hermit::CommandMode::kTerminateProcess);
    EXPECT_EQ(hermit::StringToCommandMode("extract-png-parameters"), hermit::CommandMode::kExtractPngParameters);
    EXPECT_THROW(hermit::StringToCommandMode("unknown"), std::exception);
}

TEST(string_utils, filename_and_language_helpers)
{
    EXPECT_EQ(hermit::SanitizeAsFilename("a:b/c*?"), "abc");
    EXPECT_EQ(hermit::SanitizeAsFilename("..\\..\\secret"), "....secret");
    EXPECT_TRUE(hermit::SanitizeAsFilename("..").empty());
    EXPECT_EQ(hermit::LanguageIdentifierToExtension("cpp"), ".cpp");
    EXPECT_EQ(hermit::LanguageIdentifierToExtension("unknown-language"), "");
}

TEST(media_config, loads_image_data_and_maps_log_severity)
{
    const std::filesystem::path base_path{ std::filesystem::temp_directory_path() / "hermit_media_config_test" };
    std::filesystem::remove_all(base_path);
    std::filesystem::create_directories(base_path);
    const std::string image_data{ "image-bytes" };
    {
        std::ofstream image_file{ base_path / "sample.png", std::ios::binary };
        image_file.write(image_data.data(), static_cast<std::streamsize>(image_data.size()));
    }
    hermit::Config cfg;
    cfg.base_path = base_path.string();

    const hermit::ImageInfo image{ hermit::ImageInfo::FromFile("sample.png", cfg) };
    EXPECT_EQ(image.base64_image, "aW1hZ2UtYnl0ZXM=");
    EXPECT_EQ(image.mime_type, "png");
    EXPECT_THROW(hermit::ImageInfo::FromFile("missing.png", cfg), std::exception);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("trace"), hermit::log::SeverityLevel::kTrace);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("debug"), hermit::log::SeverityLevel::kDebug);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("info"), hermit::log::SeverityLevel::kInfo);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("warning"), hermit::log::SeverityLevel::kWarning);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("error"), hermit::log::SeverityLevel::kError);
    EXPECT_EQ(hermit::log::StringToSeverityLevel("fatal"), hermit::log::SeverityLevel::kFatal);
    EXPECT_THROW(hermit::log::StringToSeverityLevel("unknown"), hermit::LogicError);
    std::filesystem::remove_all(base_path);
}

TEST(media_config, loads_images_through_injected_reader)
{
    hermit::Config cfg;
    cfg.base_path = "memory-images";
    std::filesystem::path captured_path;
    std::ios_base::openmode captured_mode{};
    const hermit::filesystem::FileReader reader{ [&captured_path, &captured_mode](const std::filesystem::path& path,
        std::ios_base::openmode mode)
    {
        captured_path = path;
        captured_mode = mode;
        return std::string{ "png\0data", 8 };
    } };

    const hermit::ImageInfo image{ hermit::ImageInfo::FromFile("images/sample.png", cfg, reader) };

    EXPECT_EQ(captured_path, std::filesystem::path{ "memory-images/images/sample.png" });
    EXPECT_EQ(captured_mode, std::ios::binary);
    EXPECT_EQ(image.base64_image, "cG5nAGRhdGE=");
    EXPECT_EQ(image.mime_type, "png");
    EXPECT_THROW(hermit::ImageInfo::FromFile("images/sample.unknown", cfg, reader), std::exception);
    EXPECT_THROW(hermit::ImageInfo::FromFile("images/sample.png", cfg,
        [](const std::filesystem::path&, std::ios_base::openmode) -> std::string
        {
            throw std::runtime_error{ "injected image reader failure" };
        }), std::runtime_error);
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

TEST(runtime, preserves_legacy_generate_and_output_overloads)
{
    using ConfigOverload = void(*)(const hermit::Config&);
    using WriterOverload = void(*)(const hermit::Config&, const hermit::filesystem::FileWriter&);
    const ConfigOverload generate{ static_cast<ConfigOverload>(&hermit::GenerateAndOutput) };
    const WriterOverload generate_with_writer{ static_cast<WriterOverload>(&hermit::GenerateAndOutput) };

    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kExtractPngParameters;
    int write_count{};
    const hermit::filesystem::FileWriter writer{ [&write_count](const std::filesystem::path&, const char*, std::size_t, std::ios_base::openmode)
    {
        ++write_count;
    } };

    generate(cfg);
    generate_with_writer(cfg, writer);

    EXPECT_EQ(write_count, 0);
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

    const std::filesystem::path base_path{ std::filesystem::temp_directory_path()
        / ("hermit_legacy_runtime_sd_" + hermit::llm::GenerateUuidV4()) };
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
    std::filesystem::remove_all(base_path);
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

    const std::filesystem::path base_path{ std::filesystem::temp_directory_path()
        / ("hermit_legacy_runtime_sb_" + hermit::llm::GenerateUuidV4()) };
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
    std::filesystem::remove_all(base_path);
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

    const std::filesystem::path base_path{ std::filesystem::temp_directory_path()
        / ("hermit_legacy_runtime_cu_" + hermit::llm::GenerateUuidV4()) };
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
    EXPECT_THAT(received_targets[2], testing::StartsWith("/?filename=generated.png"));
    EXPECT_EQ(hermit::filesystem::ReadFileToString(base_path / "images/generated.png", std::ios::binary), "image-bytes");
    std::filesystem::remove_all(base_path);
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
    cfg.sb.audio_path = "C:\\models\\generated speech.wav";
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
        EXPECT_THAT(request.target, testing::Not(testing::HasSubstr("C:\\models\\generated speech.wav")));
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
    cfg.llm.code_block_extract = false;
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

TEST(log, writes_to_injected_stream_factory)
{
    const std::filesystem::path requested_path{ "memory-log/test.log" };
    std::filesystem::path captured_path;
    const std::shared_ptr<std::ostringstream> stream{ std::make_shared<std::ostringstream>() };
    const std::shared_ptr<std::ostream> created_stream{ hermit::log::CreateStream(requested_path,
        [&captured_path, stream](const std::filesystem::path& path)
    {
        captured_path = path;
        return stream;
    }) };
    *created_stream << "injected log output";

    EXPECT_EQ(captured_path, requested_path);
    EXPECT_EQ(created_stream, stream);
    EXPECT_EQ(stream->str(), "injected log output");
    EXPECT_THROW(hermit::log::CreateStream(requested_path,
        [](const std::filesystem::path&) -> std::shared_ptr<std::ostream>
        {
            throw std::runtime_error{ "injected stream factory failure" };
        }), std::runtime_error);
}

TEST(value, conversion)
{
    EXPECT_EQ(hermit::ValueToString(hermit::Value{ 42 }), "42");
    EXPECT_EQ(hermit::ValueToString(hermit::Value{ true }), "1");
    EXPECT_EQ(hermit::ValueToString(hermit::Value{ std::string{"hello"} }), "hello");
    EXPECT_EQ(hermit::GetOptional<int>(hermit::Value{ 7 }), std::optional<int>{ 7 });
    EXPECT_FALSE(hermit::GetOptional<int>(hermit::Value{ std::string{"x"} }).has_value());
}

TEST(string_utils, encoding_and_escaping)
{
    const std::string encoded{ hermit::string_utils::Base64Encode("hello") };
    EXPECT_EQ(encoded, "aGVsbG8=");
    EXPECT_EQ(hermit::string_utils::Base64Decode(encoded), "hello");
    EXPECT_TRUE(hermit::string_utils::IsBase64(encoded, 4));
    EXPECT_TRUE(hermit::string_utils::IsBase64("AQIDBA==", 4));
    EXPECT_TRUE(hermit::string_utils::IsBase64(encoded, encoded.size()));
    EXPECT_FALSE(hermit::string_utils::IsBase64(encoded, encoded.size() + 1));
    EXPECT_FALSE(hermit::string_utils::IsBase64("aGVsbG8!", 4));
    EXPECT_FALSE(hermit::string_utils::IsBase64("AA=A", 4));
    EXPECT_THROW(hermit::string_utils::Base64Decode("!!!!"), std::exception);
    EXPECT_EQ(hermit::string_utils::JsonEscapeString("a\"b\n"), "a\\\"b\\n");
    EXPECT_EQ(hermit::string_utils::UnescapeString("a\\n"), "a\n");
}

TEST(png, validates_signature_and_bounds_chunk_lengths)
{
    std::string image{ "\x89PNG\r\n\x1A\n", 8 };
    image.append("\0\0\0\x0D", 4);
    image += "IHDR";
    image.append(13, '\0');
    image.append(4, '\0');

    const std::string metadata{ "parameters\0prompt", 17 };
    image.append("\0\0\0\x11", 4);
    image += "tEXt";
    image += metadata;
    image.append(4, '\0');

    const std::string& with_metadata{ image };
    EXPECT_EQ(hermit::png_text::ExtractParameters(with_metadata, "parameters"), "prompt");
    EXPECT_THROW(hermit::png_text::ExtractParameters(with_metadata, "missing"), hermit::PngException);

    std::string invalid_signature{ image };
    invalid_signature[7] = '\0';
    EXPECT_THROW(hermit::png_text::ExtractParameters(invalid_signature, "parameters"), std::exception);

    std::string oversized_chunk{ "\x89PNG\r\n\x1A\n", 8 };
    oversized_chunk.append("\xFF\xFF\xFF\xFFtEXt", 8);
    oversized_chunk.append(4, '\0');
    EXPECT_THROW(hermit::png_text::ExtractParameters(oversized_chunk, "parameters"), std::exception);
}

TEST(core, converts_all_public_backend_modes)
{
    EXPECT_EQ(hermit::StringToLlmMode("completions"), hermit::LlmMode::kCompletions);
    EXPECT_EQ(hermit::StringToLlmMode("chat-completions"), hermit::LlmMode::kChatCompletions);
    EXPECT_EQ(hermit::StringToStableDiffusionMode("txt2img"), hermit::StableDiffusionMode::kTxt2img);
    EXPECT_EQ(hermit::StringToStableDiffusionMode("img2img"), hermit::StableDiffusionMode::kImg2img);
    EXPECT_THROW(hermit::StringToLlmMode("invalid"), std::exception);
    EXPECT_THROW(hermit::StringToStableDiffusionMode("invalid"), std::exception);
}

TEST(core, resolves_backend_request_targets)
{
    hermit::Config cfg;
    cfg.llm.completions_target = "/v1/completions";
    cfg.llm.chat_completions_target = "/v1/chat/completions";
    cfg.stable_diffusion.txt2img.target = "/sdapi/v1/txt2img";
    cfg.stable_diffusion.img2img.target = "/sdapi/v1/img2img";

    EXPECT_EQ(hermit::LlmModeToTarget(hermit::LlmMode::kCompletions, cfg), "/v1/completions");
    EXPECT_EQ(hermit::LlmModeToTarget(hermit::LlmMode::kChatCompletions, cfg), "/v1/chat/completions");
    EXPECT_EQ(hermit::StableDiffusionModeToTarget(hermit::StableDiffusionMode::kTxt2img, cfg), "/sdapi/v1/txt2img");
    EXPECT_EQ(hermit::StableDiffusionModeToTarget(hermit::StableDiffusionMode::kImg2img, cfg), "/sdapi/v1/img2img");
}

