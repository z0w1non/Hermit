#include <atomic>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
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

#include "app_types.hpp"
#include "builtin.hpp"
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
#include "sd_config.hpp"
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

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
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

TEST(ParseCommandLine, applies_common_defaults_and_values)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "kc", "--iteration-count", "3", "--network-connect-timeout", "5", "--path-base", "data" };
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
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "kc", "--llm-api-path", "/tts_to_audio",
        "--llm-api-options", R"({"text":"Hello","speaker_wav":"kobo","language":"en"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateKcTts);
    EXPECT_EQ(cfg.llm.backend_name, "kc");
    EXPECT_EQ(cfg.llm.api_path, "/tts_to_audio");
    EXPECT_EQ(cfg.llm.port, "5001");
    EXPECT_EQ(cfg.llm.api_options, R"({"text":"Hello","speaker_wav":"kobo","language":"en"})");
}

TEST(ParseCommandLine, configures_new_local_llm_backends)
{
    const std::vector<std::pair<std::string, std::string>> backends
    {
        { "lmstudio", "1234" },
        { "llama-cpp", "9931" },
        { "vllm", "8000" }
    };

    for (const auto& [name, port] : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", name, "--llm-model", "served-model" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << name;
        EXPECT_TRUE(cfg.tg.openai_compatible) << name;
        EXPECT_EQ(cfg.llm.backend, &cfg.tg) << name;
        EXPECT_EQ(cfg.llm.port, port) << name;
        EXPECT_EQ(cfg.tg.common.model, "served-model") << name;
        EXPECT_EQ(cfg.llm.completions_target, "/v1/completions") << name;
        EXPECT_EQ(cfg.llm.chat_completions_target, "/v1/chat/completions") << name;
        EXPECT_EQ(cfg.llm.token_count_target, "/v1/completions") << name;
        EXPECT_TRUE(cfg.tg.common.stop.empty()) << name;
    }

    CommandLineArgs lmstudio_rest_v0_args{ "Hermit.exe", "generate", "--backend", "lmstudio", "--llm-model", "served-model",
        "--llm-mode", "chat-completions", "--llm-chat-completions-target", "/api/v0/chat/completions" };
    hermit::Config lmstudio_rest_v0_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_rest_v0_args.argc(), lmstudio_rest_v0_args.argv(), lmstudio_rest_v0_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lmstudio_rest_v0_cfg.llm.chat_completions_target, "/api/v0/chat/completions");

    CommandLineArgs lmstudio_rest_v0_completions_args{ "Hermit.exe", "generate", "--backend", "lmstudio", "--llm-model", "served-model",
        "--llm-mode", "completions", "--llm-completions-target", "/api/v0/completions" };
    hermit::Config lmstudio_rest_v0_completions_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_rest_v0_completions_args.argc(), lmstudio_rest_v0_completions_args.argv(), lmstudio_rest_v0_completions_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lmstudio_rest_v0_completions_cfg.llm.completions_target, "/api/v0/completions");

    CommandLineArgs ollama_args{ "Hermit.exe", "generate", "--backend", "ollama", "--llm-model", "llama3.2" };
    hermit::Config ollama;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(ollama.kc.ollama_compatible);
    EXPECT_EQ(ollama.llm.backend, &ollama.kc);
    EXPECT_EQ(ollama.llm.port, "11434");
    EXPECT_EQ(ollama.kc.model, "llama3.2");
    EXPECT_EQ(ollama.llm.completions_target, "/api/generate");
    EXPECT_EQ(ollama.llm.chat_completions_target, "/api/chat");
    EXPECT_EQ(ollama.llm.token_count_target, "/api/generate");

    CommandLineArgs ollama_openai_args{ "Hermit.exe", "generate", "--backend", "ollama", "--llm-model", "llama3.2",
        "--llm-completions-target", "/v1/completions" };
    hermit::Config ollama_openai;
    EXPECT_EQ(hermit::command_line::Parse(ollama_openai_args.argc(), ollama_openai_args.argv(), ollama_openai),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_openai.llm.backend, &ollama_openai.tg);
    EXPECT_TRUE(ollama_openai.tg.openai_compatible);
    EXPECT_EQ(ollama_openai.llm.completions_target, "/v1/completions");
    EXPECT_EQ(ollama_openai.llm.chat_completions_target, "/v1/chat/completions");
    EXPECT_EQ(ollama_openai.llm.token_count_target, "/v1/completions");

    CommandLineArgs ollama_openai_chat_args{ "Hermit.exe", "generate", "--backend", "ollama", "--llm-model", "llama3.2",
        "--llm-chat-completions-target", "/v1/chat/completions" };
    hermit::Config ollama_openai_chat;
    EXPECT_EQ(hermit::command_line::Parse(ollama_openai_chat_args.argc(), ollama_openai_chat_args.argv(), ollama_openai_chat),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_openai_chat.llm.backend, &ollama_openai_chat.tg);
    EXPECT_TRUE(ollama_openai_chat.tg.openai_compatible);
    EXPECT_EQ(ollama_openai_chat.llm.completions_target, "/v1/completions");
    EXPECT_EQ(ollama_openai_chat.llm.chat_completions_target, "/v1/chat/completions");
}

TEST(ParseCommandLine, configures_tg_internal_token_count_endpoint)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "tg" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.llm.completions_target, "/v1/completions");
    EXPECT_EQ(cfg.llm.token_count_target, "/v1/internal/token-count");
}

TEST(ParseCommandLine, configures_model_list_routes_for_local_llm_backends)
{
    const std::vector<std::tuple<std::string, std::string, std::string>> backends
    {
        { "lmstudio", "1234", "/api/v1/models" },
        { "llama-cpp", "9931", "/v1/models" },
        { "vllm", "8000", "/v1/models" },
        { "ollama", "11434", "/api/tags" },
        { "tg", "5000", "/v1/internal/model/list" }
    };

    for (const auto& [name, port, target] : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", name };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << name;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListModels) << name;
        EXPECT_EQ(cfg.llm.backend_name, name) << name;
        EXPECT_EQ(cfg.llm.port, port) << name;
        EXPECT_EQ(cfg.llm.models_target, target) << name;
    }

    CommandLineArgs override_args{ "Hermit.exe", "models", "list", "--backend", "ollama", "--llm-port", "12000", "--llm-models-target", "/custom/tags" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.llm.port, "12000");
    EXPECT_EQ(override_cfg.llm.models_target, "/custom/tags");

    CommandLineArgs tg_args{ "Hermit.exe", "models", "list", "--backend", "tg", "--llm-admin-key", "admin-token" };
    hermit::Config tg_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_args.argc(), tg_args.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_cfg.llm.admin_api_key, "admin-token");
}

TEST(ParseCommandLine, configures_lmstudio_legacy_rest_v0_model_info)
{
    CommandLineArgs args{ "Hermit.exe", "models", "show", "--backend", "lmstudio", "--llm-model", "publisher/model" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kShowModel);
    EXPECT_EQ(cfg.llm.backend_name, "lmstudio");
    EXPECT_EQ(cfg.llm.model, "publisher/model");
    EXPECT_EQ(cfg.llm.port, "1234");

    CommandLineArgs missing_model{ "Hermit.exe", "models", "show", "--backend", "lmstudio" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_textgen_openai_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "tg", "--llm-api-key", "api-token" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.llm.port, "5000");
    EXPECT_EQ(cfg.llm.api_key, "api-token");
}

TEST(ParseCommandLine, configures_textgen_openai_model_detail)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-show", "--backend", "tg", "--llm-model", "loaded-model",
        "--llm-api-key", "api-token" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetOpenAiModel);
    EXPECT_EQ(cfg.llm.model, "loaded-model");
    EXPECT_EQ(cfg.llm.port, "5000");
    EXPECT_EQ(cfg.llm.api_key, "api-token");

    CommandLineArgs missing_model{ "Hermit.exe", "models", "openai-show", "--backend", "tg" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_openai_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "lmstudio", "--llm-api-key", "api-token" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.llm.backend_name, "lmstudio");
    EXPECT_EQ(cfg.llm.port, "1234");
    EXPECT_EQ(cfg.llm.api_key, "api-token");
}

TEST(ParseCommandLine, configures_koboldcpp_openai_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "kc", "--llm-api-key", "server-password" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.llm.backend_name, "kc");
    EXPECT_EQ(cfg.llm.port, "5001");
    EXPECT_EQ(cfg.llm.api_key, "server-password");
}

TEST(ParseCommandLine, configures_koboldcpp_admin_config_reload)
{
    CommandLineArgs args{ "Hermit.exe", "models", "reload-config", "--backend", "kc", "--llm-model", "model.kcpps",
        "--llm-model-action-options", R"({"baseconfig":"base.kcpps"})", "--llm-api-key", "admin-password" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kReloadKcConfig);
    EXPECT_EQ(cfg.llm.backend_name, "kc");
    EXPECT_EQ(cfg.llm.model, "model.kcpps");
    EXPECT_EQ(cfg.llm.model_action_options, R"({"baseconfig":"base.kcpps"})");
    EXPECT_EQ(cfg.llm.port, "5001");
    EXPECT_EQ(cfg.llm.api_key, "admin-password");

    CommandLineArgs missing_model{ "Hermit.exe", "models", "reload-config", "--backend", "kc" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_admin_option_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "admin-list", "--backend", "kc", "--llm-api-key", "admin-password" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListKcAdminOptions);
    EXPECT_EQ(cfg.llm.backend_name, "kc");
    EXPECT_EQ(cfg.llm.port, "5001");
    EXPECT_EQ(cfg.llm.api_key, "admin-password");

    CommandLineArgs missing_password{ "Hermit.exe", "models", "admin-list", "--backend", "kc" };
    hermit::Config missing_password_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_password.argc(), missing_password.argv(), missing_password_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_admin_state_operations)
{
    for (const auto& [action, options] : std::vector<std::pair<std::string, std::string>>{
        { "check", "" }, { "save", R"({"slot":0})" }, { "load", R"({"slot":1})" }, { "clear", "" } })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "admin-state", action, "--backend", "kc",
            "--llm-api-key", "admin-password" };
        if (!options.empty())
        {
            arguments.push_back("--llm-api-options");
            arguments.push_back(options);
        }
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageKcAdminState) << action;
        EXPECT_EQ(cfg.llm.backend_name, "kc");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.llm.api_options, options);
        EXPECT_EQ(cfg.llm.port, "5001");
    }

    CommandLineArgs missing_slot{ "Hermit.exe", "admin-state", "save", "--backend", "kc", "--llm-api-key", "admin-password" };
    hermit::Config missing_slot_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_slot.argc(), missing_slot.argv(), missing_slot_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_password{ "Hermit.exe", "admin-state", "clear", "--backend", "kc" };
    hermit::Config missing_password_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_password.argc(), missing_password.argv(), missing_password_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs overridden_path{ "Hermit.exe", "admin-state", "check", "--backend", "kc", "--llm-api-key", "admin-password",
        "--llm-api-path", "/api/admin/save_state" };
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
    EXPECT_EQ(list_cfg.llm.port, "11434");

    CommandLineArgs detail_args{ "Hermit.exe", "models", "openai-show", "--backend", "ollama",
        "--llm-model", "publisher/model" };
    hermit::Config detail_cfg;
    EXPECT_EQ(hermit::command_line::Parse(detail_args.argc(), detail_args.argv(), detail_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(detail_cfg.command_mode, hermit::CommandMode::kGetOpenAiModel);
    EXPECT_EQ(detail_cfg.llm.model, "publisher/model");
    EXPECT_EQ(detail_cfg.llm.port, "11434");

    CommandLineArgs missing_model{ "Hermit.exe", "models", "openai-show", "--backend", "ollama" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_textgen_embeddings)
{
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "tg" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateEmbeddings);
    EXPECT_EQ(cfg.llm.port, "5000");
    EXPECT_EQ(cfg.llm.embedding_target, "/v1/embeddings");
}

TEST(ParseCommandLine, configures_ollama_model_details_and_running_models)
{
    CommandLineArgs show_args{ "Hermit.exe", "models", "show", "--backend", "ollama", "--llm-model", "gemma4",
        "--llm-model-info-options", R"({"verbose":true})" };
    hermit::Config show_cfg;
    EXPECT_EQ(hermit::command_line::Parse(show_args.argc(), show_args.argv(), show_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(show_cfg.command_mode, hermit::CommandMode::kShowModel);
    EXPECT_EQ(show_cfg.llm.port, "11434");
    EXPECT_EQ(show_cfg.llm.model_info_target, "/api/show");

    CommandLineArgs running_args{ "Hermit.exe", "models", "running", "--backend", "ollama" };
    hermit::Config running_cfg;
    EXPECT_EQ(hermit::command_line::Parse(running_args.argc(), running_args.argv(), running_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(running_cfg.command_mode, hermit::CommandMode::kListRunningModels);
    EXPECT_EQ(running_cfg.llm.running_models_target, "/api/ps");

    CommandLineArgs version_args{ "Hermit.exe", "models", "version", "--backend", "ollama" };
    hermit::Config version_cfg;
    EXPECT_EQ(hermit::command_line::Parse(version_args.argc(), version_args.argv(), version_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(version_cfg.command_mode, hermit::CommandMode::kGetOllamaVersion);
    EXPECT_EQ(version_cfg.llm.port, "11434");

    CommandLineArgs recommendations_args{ "Hermit.exe", "models", "recommendations", "--backend", "ollama", "--llm-port", "12345" };
    hermit::Config recommendations_cfg;
    EXPECT_EQ(hermit::command_line::Parse(recommendations_args.argc(), recommendations_args.argv(), recommendations_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(recommendations_cfg.command_mode, hermit::CommandMode::kListOllamaModelRecommendations);
    EXPECT_EQ(recommendations_cfg.llm.port, "12345");
}

TEST(ParseCommandLine, configures_ollama_cloud_usage_and_balance)
{
    CommandLineArgs usage_args{ "Hermit.exe", "usage", "show", "--backend", "ollama", "--llm-api-key", "test-key",
        "--ollama-usage-range", "24h", "--ollama-usage-scope", "team", "--ollama-usage-group-by", "model" };
    hermit::Config usage_cfg;
    EXPECT_EQ(hermit::command_line::Parse(usage_args.argc(), usage_args.argv(), usage_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(usage_cfg.command_mode, hermit::CommandMode::kGetOllamaUsage);
    EXPECT_EQ(usage_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(usage_cfg.llm.host, "https://ollama.com");
    EXPECT_EQ(usage_cfg.llm.port, "443");
    EXPECT_EQ(usage_cfg.llm.ollama_usage_range, "24h");
    EXPECT_EQ(usage_cfg.llm.ollama_usage_scope, "team");
    EXPECT_EQ(usage_cfg.llm.ollama_usage_group_by, "model");

    CommandLineArgs balance_args{ "Hermit.exe", "balance", "show", "--backend", "ollama", "--llm-api-key", "test-key" };
    hermit::Config balance_cfg;
    EXPECT_EQ(hermit::command_line::Parse(balance_args.argc(), balance_args.argv(), balance_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(balance_cfg.command_mode, hermit::CommandMode::kGetOllamaBalance);
    EXPECT_EQ(balance_cfg.llm.host, "https://ollama.com");
    EXPECT_EQ(balance_cfg.llm.port, "443");
}

TEST(ParseCommandLine, configures_ollama_local_cloud_status)
{
    CommandLineArgs args{ "Hermit.exe", "cloud", "status", "--backend", "ollama" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetOllamaCloudStatus);
    EXPECT_EQ(cfg.llm.backend_name, "ollama");
    EXPECT_EQ(cfg.llm.port, "11434");
    EXPECT_TRUE(cfg.llm.api_key.empty());
}

TEST(ParseCommandLine, configures_ollama_account_operations)
{
    CommandLineArgs show_args{ "Hermit.exe", "account", "show", "--backend", "ollama" };
    hermit::Config show_cfg;
    EXPECT_EQ(hermit::command_line::Parse(show_args.argc(), show_args.argv(), show_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(show_cfg.command_mode, hermit::CommandMode::kGetOllamaAccount);
    EXPECT_EQ(show_cfg.llm.port, "11434");

    CommandLineArgs signout_args{ "Hermit.exe", "account", "signout", "--backend", "ollama" };
    hermit::Config signout_cfg;
    EXPECT_EQ(hermit::command_line::Parse(signout_args.argc(), signout_args.argv(), signout_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(signout_cfg.command_mode, hermit::CommandMode::kSignoutOllamaAccount);

    CommandLineArgs unsupported_args{ "Hermit.exe", "account", "show", "--backend", "tg" };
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
    EXPECT_EQ(exists_cfg.llm.port, "11434");

    CommandLineArgs create_args{ "Hermit.exe", "blobs", "create", "--backend", "ollama", "--ollama-blob-digest", digest,
        "--llm-api-body-file", "weights.bin" };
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
}

TEST(ParseCommandLine, configures_ollama_hosted_web_search_and_fetch)
{
    CommandLineArgs search_args{ "Hermit.exe", "web", "search", "--backend", "ollama", "--llm-api-key", "test-key",
        "--ollama-web-query", "latest Ollama release", "--ollama-web-max-results", "8" };
    hermit::Config search_cfg;
    EXPECT_EQ(hermit::command_line::Parse(search_args.argc(), search_args.argv(), search_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(search_cfg.command_mode, hermit::CommandMode::kSearchOllamaWeb);
    EXPECT_EQ(search_cfg.llm.ollama_web_query, "latest Ollama release");
    EXPECT_EQ(search_cfg.llm.ollama_web_max_results, 8);
    EXPECT_EQ(search_cfg.llm.host, "https://ollama.com");

    CommandLineArgs fetch_args{ "Hermit.exe", "web", "fetch", "--backend", "ollama", "--llm-api-key", "test-key",
        "--ollama-web-url", "https://ollama.com" };
    hermit::Config fetch_cfg;
    EXPECT_EQ(hermit::command_line::Parse(fetch_args.argc(), fetch_args.argv(), fetch_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(fetch_cfg.command_mode, hermit::CommandMode::kFetchOllamaWeb);
    EXPECT_EQ(fetch_cfg.llm.ollama_web_url, "https://ollama.com");

    CommandLineArgs local_search_args{ "Hermit.exe", "web", "search", "--backend", "ollama", "--ollama-web-target", "local",
        "--ollama-web-query", "latest Ollama release" };
    hermit::Config local_search_cfg;
    EXPECT_EQ(hermit::command_line::Parse(local_search_args.argc(), local_search_args.argv(), local_search_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(local_search_cfg.llm.host, "http://localhost");
    EXPECT_EQ(local_search_cfg.llm.port, "11434");

    CommandLineArgs local_fetch_args{ "Hermit.exe", "web", "fetch", "--backend", "ollama", "--ollama-web-target", "local",
        "--ollama-web-url", "https://ollama.com" };
    hermit::Config local_fetch_cfg;
    EXPECT_EQ(hermit::command_line::Parse(local_fetch_args.argc(), local_fetch_args.argv(), local_fetch_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(local_fetch_cfg.llm.host, "http://localhost");
    EXPECT_EQ(local_fetch_cfg.llm.port, "11434");
}

TEST(ParseCommandLine, configures_ollama_model_lifecycle_commands)
{
    for (const std::string& action : std::vector<std::string>{ "create", "copy", "delete", "pull", "push" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "ollama", "--llm-model-action-options", "{}" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageOllamaModel) << action;
        EXPECT_EQ(cfg.llm.model_action, action) << action;
        EXPECT_EQ(cfg.llm.port, "11434") << action;
    }
}

TEST(ParseCommandLine, configures_lmstudio_model_management_commands)
{
    for (const std::string& action : std::vector<std::string>{ "load", "unload", "download", "download-status" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "lmstudio", "--llm-model-action-options", "{}" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageLmStudioModel) << action;
        EXPECT_EQ(cfg.llm.model_action, action) << action;
        EXPECT_EQ(cfg.llm.port, "1234") << action;
    }
    CommandLineArgs override_args{ "Hermit.exe", "models", "load", "--backend", "lmstudio", "--llm-port", "4321",
        "--llm-model-action-options", R"({"model":"catalog/model"})" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.llm.port, "4321");
}

TEST(ParseCommandLine, configures_llama_cpp_router_model_management)
{
    for (const std::string& action : std::vector<std::string>{ "load", "unload" })
    {
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "llama-cpp", "--llm-model", "catalog/model" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageLlamaCppModel);
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.llm.port, "9931");
    }
}

TEST(ParseCommandLine, configures_llama_cpp_router_model_download_and_delete)
{
    CommandLineArgs download_args{ "Hermit.exe", "models", "download", "--backend", "llama-cpp",
        "--llm-model-action-options", R"({"model":"ggml-org/model:Q4_K_M","sidecars":["mmproj"]})" };
    hermit::Config download_cfg;
    EXPECT_EQ(hermit::command_line::Parse(download_args.argc(), download_args.argv(), download_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(download_cfg.command_mode, hermit::CommandMode::kDownloadLlamaCppModel);
    EXPECT_EQ(download_cfg.llm.port, "9931");

    CommandLineArgs delete_args{ "Hermit.exe", "models", "delete", "--backend", "llama-cpp", "--llm-model", "catalog/model" };
    hermit::Config delete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(delete_args.argc(), delete_args.argv(), delete_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(delete_cfg.command_mode, hermit::CommandMode::kDeleteLlamaCppModel);
}

TEST(ParseCommandLine, configures_llama_cpp_slot_status)
{
    CommandLineArgs args{ "Hermit.exe", "server", "slots", "--backend", "llama-cpp" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetLlamaCppSlots);
    EXPECT_EQ(cfg.llm.port, "9931");
}

TEST(ParseCommandLine, configures_llama_cpp_slot_cache_actions)
{
    for (const std::string& action : { "save", "restore", "erase" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "slot-cache", action, "--backend", "llama-cpp", "--llm-slot-id", "3" };
        if (action != "erase") arguments.insert(arguments.end(), { "--llm-slot-cache-file", "prompt-cache.bin" });
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageLlamaCppSlot);
        EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.llm.llama_cpp_slot_id, 3);
        EXPECT_EQ(cfg.llm.port, "9931");
    }

    CommandLineArgs missing_id{ "Hermit.exe", "slot-cache", "erase", "--backend", "llama-cpp" };
    hermit::Config missing_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_id.argc(), missing_id.argv(), missing_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_file{ "Hermit.exe", "slot-cache", "save", "--backend", "llama-cpp", "--llm-slot-id", "0" };
    hermit::Config missing_file_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_file.argc(), missing_file.argv(), missing_file_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "slot-cache", "erase", "--backend", "ollama", "--llm-slot-id", "0" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_metrics)
{
    CommandLineArgs args{ "Hermit.exe", "server", "metrics", "--backend", "llama-cpp", "--llm-model", "catalog/model" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetLlamaCppMetrics);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.model, "catalog/model");
    EXPECT_EQ(cfg.llm.port, "9931");

    CommandLineArgs unsupported{ "Hermit.exe", "server", "metrics", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_properties)
{
    CommandLineArgs args{ "Hermit.exe", "server", "properties", "--backend", "llama-cpp", "--llm-model", "catalog/model" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetLlamaCppProperties);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.model, "catalog/model");
    EXPECT_EQ(cfg.llm.port, "9931");

    CommandLineArgs unsupported_args{ "Hermit.exe", "server", "properties", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_apply_template)
{
    CommandLineArgs args{ "Hermit.exe", "apply-template", "create", "--backend", "llama-cpp",
        "--llm-api-options", R"({"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppApplyTemplate);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.port, "9931");

    CommandLineArgs missing_options{ "Hermit.exe", "apply-template", "create", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "apply-template", "create", "--backend", "ollama", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_responses_create)
{
    CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", "lmstudio",
        "--llm-api-options", R"({"model":"test-model","input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateOpenAiResponse);
    EXPECT_EQ(cfg.llm.backend_name, "lmstudio");
    EXPECT_EQ(cfg.llm.port, "1234");
    EXPECT_EQ(cfg.llm.api_options, R"({"model":"test-model","input":"hello"})");

    CommandLineArgs ollama_args{ "Hermit.exe", "responses", "create", "--backend", "ollama",
        "--llm-api-options", R"({"model":"qwen3","input":"hello","tools":[{"type":"function","name":"f"}]})" };
    hermit::Config ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_cfg.command_mode, hermit::CommandMode::kCreateOllamaResponse);
    EXPECT_EQ(ollama_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_cfg.llm.port, "11434");

    CommandLineArgs ollama_compact_args{ "Hermit.exe", "responses", "compact", "--backend", "ollama",
        "--llm-api-options", R"({"model":"qwen3","input":[{"type":"message","role":"user","content":"hello"}]})" };
    hermit::Config ollama_compact_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_compact_args.argc(), ollama_compact_args.argv(), ollama_compact_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_compact_cfg.command_mode, hermit::CommandMode::kCompactOllamaResponse);
    EXPECT_EQ(ollama_compact_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_compact_cfg.llm.port, "11434");

    CommandLineArgs ollama_compact_alias_args{ "Hermit.exe", "responses", "compact", "--backend", "ollama",
        "--llm-api-path", "/v1/responses/compact", "--llm-api-options", R"({"model":"qwen3","input":"hello"})" };
    hermit::Config ollama_compact_alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_compact_alias_args.argc(), ollama_compact_alias_args.argv(), ollama_compact_alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_compact_alias_cfg.command_mode, hermit::CommandMode::kCompactOllamaResponse);

    CommandLineArgs unsupported_compact_args{ "Hermit.exe", "responses", "compact", "--backend", "lmstudio",
        "--llm-api-options", R"({"model":"test-model","input":"hello"})" };
    hermit::Config unsupported_compact_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_compact_args.argc(), unsupported_compact_args.argv(), unsupported_compact_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs llama_cpp_args{ "Hermit.exe", "responses", "create", "--backend", "llama-cpp",
        "--llm-api-options", R"({"model":"local-model","input":"hello","extra_params":{"min_p":0.05}})" };
    hermit::Config llama_cpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_cpp_args.argc(), llama_cpp_args.argv(), llama_cpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cpp_cfg.command_mode, hermit::CommandMode::kCreateOpenAiResponse);
    EXPECT_EQ(llama_cpp_cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(llama_cpp_cfg.llm.port, "9931");

    CommandLineArgs llama_alias_args{ "Hermit.exe", "responses", "create", "--backend", "llama-cpp",
        "--llm-api-path", "/responses", "--llm-api-options", R"({"model":"local-model","input":"hello"})" };
    hermit::Config llama_alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_alias_args.argc(), llama_alias_args.argv(), llama_alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_alias_cfg.llm.api_path, "/responses");

    CommandLineArgs missing_options{ "Hermit.exe", "responses", "create", "--backend", "lmstudio" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs wrong_backend{ "Hermit.exe", "responses", "create", "--backend", "vllm", "--llm-api-options", "{}" };
    hermit::Config wrong_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend.argc(), wrong_backend.argv(), wrong_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_kc_responses_create_and_alias)
{
    CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", "kc",
        "--llm-api-options", R"({"model":"koboldcpp/model","input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateOpenAiResponse);
    EXPECT_EQ(cfg.llm.backend_name, "kc");
    EXPECT_EQ(cfg.llm.port, "5001");
    EXPECT_EQ(cfg.llm.api_path, "/");

    CommandLineArgs alias_args{ "Hermit.exe", "responses", "create", "--backend", "kc",
        "--llm-api-path", "/responses", "--llm-api-options",
        R"({"model":"koboldcpp/model","input":"hello"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_args.argc(), alias_args.argv(), alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.command_mode, hermit::CommandMode::kCreateOpenAiResponse);
    EXPECT_EQ(alias_cfg.llm.api_path, "/responses");

    CommandLineArgs unsupported_alias_args{ "Hermit.exe", "responses", "create", "--backend", "kc",
        "--llm-api-path", "/v1/other", "--llm-api-options",
        R"({"model":"koboldcpp/model","input":"hello"})" };
    hermit::Config unsupported_alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_alias_args.argc(), unsupported_alias_args.argv(),
        unsupported_alias_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_sb_editor_version)
{
    CommandLineArgs args{ "Hermit.exe", "editor", "version", "--backend", "sb" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(cfg.llm.backend_name, "sb");
    EXPECT_EQ(cfg.llm.port, "8000");
    EXPECT_EQ(cfg.llm.api_method, "GET");
    EXPECT_EQ(cfg.llm.api_path, "/api/version");
    EXPECT_TRUE(cfg.llm.api_options.empty());
}

TEST(ParseCommandLine, configures_sb_editor_text_operations)
{
    CommandLineArgs g2p_args{ "Hermit.exe", "editor", "g2p", "--backend", "sb", "--llm-prompt", "hello" };
    hermit::Config g2p_cfg;
    EXPECT_EQ(hermit::command_line::Parse(g2p_args.argc(), g2p_args.argv(), g2p_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(g2p_cfg.llm.api_method, "POST");
    EXPECT_EQ(g2p_cfg.llm.api_path, "/api/g2p");
    EXPECT_EQ(g2p_cfg.llm.api_options, R"({"text":"hello"})");

    CommandLineArgs normalize_args{ "Hermit.exe", "editor", "normalize", "--backend", "sb", "--llm-prompt", "hello" };
    hermit::Config normalize_cfg;
    EXPECT_EQ(hermit::command_line::Parse(normalize_args.argc(), normalize_args.argv(), normalize_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(normalize_cfg.llm.api_method, "POST");
    EXPECT_EQ(normalize_cfg.llm.api_path, "/api/normalize");
    EXPECT_EQ(normalize_cfg.llm.api_options, R"({"text":"hello"})");
}

TEST(ParseCommandLine, configures_sb_editor_model_list)
{
    CommandLineArgs args{ "Hermit.exe", "models", "editor-list", "--backend", "sb" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(cfg.llm.port, "8000");
    EXPECT_EQ(cfg.llm.api_method, "GET");
    EXPECT_EQ(cfg.llm.api_path, "/api/models_info");
}

TEST(ParseCommandLine, configures_sb_editor_synthesis_operations)
{
    const std::string options{ R"({"model":"m","modelFile":"m.safetensors","text":"hello","moraToneList":[]})" };
    CommandLineArgs synthesis_args{ "Hermit.exe", "editor", "synthesis", "--backend", "sb",
        "--llm-api-options", options };
    hermit::Config synthesis_cfg;
    EXPECT_EQ(hermit::command_line::Parse(synthesis_args.argc(), synthesis_args.argv(), synthesis_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(synthesis_cfg.command_mode, hermit::CommandMode::kCreateSbEditorSynthesis);
    EXPECT_EQ(synthesis_cfg.llm.port, "8000");
    EXPECT_EQ(synthesis_cfg.llm.api_method, "POST");
    EXPECT_EQ(synthesis_cfg.llm.api_path, "/api/synthesis");
    EXPECT_EQ(synthesis_cfg.llm.api_options, options);

    const std::string multi_options{ R"({"lines":[]})" };
    CommandLineArgs multi_args{ "Hermit.exe", "editor", "multi-synthesis", "--backend", "sb",
        "--llm-api-options", multi_options };
    hermit::Config multi_cfg;
    EXPECT_EQ(hermit::command_line::Parse(multi_args.argc(), multi_args.argv(), multi_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(multi_cfg.command_mode, hermit::CommandMode::kCreateSbEditorSynthesis);
    EXPECT_EQ(multi_cfg.llm.api_method, "POST");
    EXPECT_EQ(multi_cfg.llm.api_path, "/api/multi_synthesis");
}

TEST(ParseCommandLine, configures_sb_editor_dictionary_operations)
{
    CommandLineArgs list_args{ "Hermit.exe", "editor", "dictionary-list", "--backend", "sb" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.llm.api_method, "GET");
    EXPECT_EQ(list_cfg.llm.api_path, "/api/user_dict");

    const std::string word{ R"({"surface":"猫","pronunciation":"ねこ","accent_type":0})" };
    CommandLineArgs add_args{ "Hermit.exe", "editor", "dictionary-add", "--backend", "sb",
        "--llm-api-options", word };
    hermit::Config add_cfg;
    EXPECT_EQ(hermit::command_line::Parse(add_args.argc(), add_args.argv(), add_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(add_cfg.llm.api_method, "POST");
    EXPECT_EQ(add_cfg.llm.api_path, "/api/user_dict_word");

    constexpr const char* word_id{ "123e4567-e89b-12d3-a456-426614174000" };
    CommandLineArgs update_args{ "Hermit.exe", "editor", "dictionary-update", "--backend", "sb",
        "--sb-editor-word-id", word_id, "--llm-api-options", word };
    hermit::Config update_cfg;
    EXPECT_EQ(hermit::command_line::Parse(update_args.argc(), update_args.argv(), update_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(update_cfg.llm.api_method, "PUT");
    EXPECT_EQ(update_cfg.llm.api_path, "/api/user_dict_word/" + std::string{ word_id });

    CommandLineArgs delete_args{ "Hermit.exe", "editor", "dictionary-delete", "--backend", "sb",
        "--sb-editor-word-id", word_id };
    hermit::Config delete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(delete_args.argc(), delete_args.argv(), delete_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(delete_cfg.llm.api_method, "DELETE");
    EXPECT_EQ(delete_cfg.llm.api_path, "/api/user_dict_word/" + std::string{ word_id });
}

TEST(ParseCommandLine, configures_llama_cpp_responses_count_tokens)
{
    CommandLineArgs args{ "Hermit.exe", "responses", "count-tokens", "--backend", "llama-cpp",
        "--llm-api-options", R"({"model":"local-model","input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCountOpenAiResponseInputTokens);
    EXPECT_EQ(cfg.llm.port, "9931");

    CommandLineArgs alias_args{ "Hermit.exe", "responses", "count-tokens", "--backend", "llama-cpp",
        "--llm-api-path", "/responses/input_tokens", "--llm-api-options", R"({"model":"local-model","input":"hello"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_args.argc(), alias_args.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/responses/input_tokens");

    CommandLineArgs unsupported_args{ "Hermit.exe", "responses", "count-tokens", "--backend", "ollama",
        "--llm-api-options", R"({"model":"qwen3","input":"hello"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_chat_completions_count_tokens)
{
    CommandLineArgs args{ "Hermit.exe", "chat-completions", "count-tokens", "--backend", "llama-cpp",
        "--llm-api-options", R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCountOpenAiChatCompletionInputTokens);
    EXPECT_EQ(cfg.llm.port, "9931");

    CommandLineArgs alias_args{ "Hermit.exe", "chat-completions", "count-tokens", "--backend", "llama-cpp",
        "--llm-api-path", "/chat/completions/input_tokens", "--llm-api-options",
        R"({"model":"local-model","messages":[]})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_args.argc(), alias_args.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/chat/completions/input_tokens");

    CommandLineArgs unsupported_args{ "Hermit.exe", "chat-completions", "count-tokens", "--backend", "ollama",
        "--llm-api-options", R"({"model":"qwen3","messages":[]})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_native_chat_create)
{
    CommandLineArgs args{ "Hermit.exe", "lmstudio-chat", "create", "--backend", "lmstudio",
        "--llm-api-options", R"({"model":"test-model","input":"hello","previous_response_id":"resp-old"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioChat);
    EXPECT_EQ(cfg.llm.backend_name, "lmstudio");
    EXPECT_EQ(cfg.llm.port, "1234");
    CommandLineArgs wrong_backend{ "Hermit.exe", "lmstudio-chat", "create", "--backend", "ollama", "--llm-api-options", "{}" };
    hermit::Config wrong_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend.argc(), wrong_backend.argv(), wrong_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_native_chat_create)
{
    CommandLineArgs args{ "Hermit.exe", "ollama-chat", "create", "--backend", "ollama",
        "--llm-api-options", R"({"model":"qwen3","messages":[{"role":"user","content":"hello"}],"tools":[]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateOllamaChat);
    EXPECT_EQ(cfg.llm.backend_name, "ollama");
    EXPECT_EQ(cfg.llm.port, "11434");
}

TEST(ParseCommandLine, configures_ollama_native_generate_create)
{
    CommandLineArgs args{ "Hermit.exe", "ollama-generate", "create", "--backend", "ollama",
        "--llm-api-options", R"({"model":"qwen3","prompt":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateOllamaGenerate);
    EXPECT_EQ(cfg.llm.backend_name, "ollama");
    EXPECT_EQ(cfg.llm.port, "11434");
}

TEST(ParseCommandLine, configures_lmstudio_decisions_create)
{
    CommandLineArgs args{ "Hermit.exe", "decisions", "create", "--backend", "lmstudio",
        "--llm-api-options", R"({"model":"decision-model","input":"hello","questions":[{"type":"predicate","name":"greeting","instructions":"Is this a greeting?"}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioDecision);
    EXPECT_EQ(cfg.llm.port, "1234");
    CommandLineArgs unsupported{ "Hermit.exe", "decisions", "create", "--backend", "ollama", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs vllm_args{ "Hermit.exe", "decisions", "create", "--backend", "vllm",
        "--llm-api-options", R"({"model":"decision-model","input":"hello","questions":[{"type":"predicate","instructions":"is this true?"}]})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateVllmDecision);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.llm.port, "8000");
}

TEST(ParseCommandLine, configures_lmstudio_anthropic_messages_create)
{
    CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", "lmstudio",
        "--llm-api-options", R"({"max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(cfg.llm.backend_name, "lmstudio");
    EXPECT_EQ(cfg.llm.port, "1234");
    CommandLineArgs ollama_args{ "Hermit.exe", "messages", "create", "--backend", "ollama",
        "--llm-api-options", R"({"model":"gemma4:31b","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(ollama_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_cfg.llm.port, "11434");
    CommandLineArgs unsupported_count{ "Hermit.exe", "messages", "count-tokens", "--backend", "ollama",
        "--llm-api-options", R"({"model":"gemma4:31b","messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config unsupported_count_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_count.argc(), unsupported_count.argv(), unsupported_count_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs tg_args{ "Hermit.exe", "messages", "create", "--backend", "tg", "--llm-api-key", "anthropic-token",
        "--llm-api-options", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config tg_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_args.argc(), tg_args.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(tg_cfg.llm.backend_name, "tg");
    EXPECT_EQ(tg_cfg.llm.port, "5000");

    CommandLineArgs vllm_args{ "Hermit.exe", "messages", "create", "--backend", "vllm", "--llm-api-key", "vllm-token",
        "--llm-api-options", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.llm.port, "8000");

    CommandLineArgs llama_cpp_args{ "Hermit.exe", "messages", "create", "--backend", "llama-cpp", "--llm-api-key", "llama-token",
        "--llm-api-options", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config llama_cpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_cpp_args.argc(), llama_cpp_args.argv(), llama_cpp_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cpp_cfg.command_mode, hermit::CommandMode::kCreateAnthropicMessages);
    EXPECT_EQ(llama_cpp_cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(llama_cpp_cfg.llm.port, "9931");
    CommandLineArgs count_tokens_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "vllm",
        "--llm-api-options", R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config count_tokens_cfg;
    EXPECT_EQ(hermit::command_line::Parse(count_tokens_args.argc(), count_tokens_args.argv(), count_tokens_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(count_tokens_cfg.command_mode, hermit::CommandMode::kCountAnthropicMessageTokens);
    EXPECT_EQ(count_tokens_cfg.llm.port, "8000");

    CommandLineArgs llama_count_tokens_args{ "Hermit.exe", "messages", "count-tokens", "--backend", "llama-cpp",
        "--llm-api-options", R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config llama_count_tokens_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_count_tokens_args.argc(), llama_count_tokens_args.argv(), llama_count_tokens_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_count_tokens_cfg.command_mode, hermit::CommandMode::kCountAnthropicMessageTokens);
    EXPECT_EQ(llama_count_tokens_cfg.llm.port, "9931");

    CommandLineArgs unsupported_tg_count{ "Hermit.exe", "messages", "count-tokens", "--backend", "tg",
        "--llm-api-options", R"({"model":"m","messages":[]})" };
    hermit::Config unsupported_tg_count_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_tg_count.argc(), unsupported_tg_count.argv(), unsupported_tg_count_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_systemone_create)
{
    CommandLineArgs args{ "Hermit.exe", "systemone", "create", "--backend", "lmstudio",
        "--llm-api-options", R"({"model":"decision-model","state":"hello","questions":{"greeting":{"type":"noul","instructions":"Is this a greeting?"}}})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioSystemone);
    EXPECT_EQ(cfg.llm.port, "1234");
    CommandLineArgs ollama_args{ "Hermit.exe", "systemone", "create", "--backend", "ollama",
        "--llm-api-options", R"({"model":"nimble","state":"ticket","questions":{"urgent":{"type":"noul"}}})" };
    hermit::Config ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_cfg.command_mode, hermit::CommandMode::kCreateOllamaSystemOne);
    EXPECT_EQ(ollama_cfg.llm.port, "11434");
    CommandLineArgs vllm_args{ "Hermit.exe", "systemone", "create", "--backend", "vllm",
        "--llm-api-options", R"({"model":"qwen","state":"ticket","questions":{"urgent":{"type":"noul"}}})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateVllmSystemOne);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.llm.port, "8000");
}

TEST(ParseCommandLine, configures_llama_cpp_vertex_ai_predict)
{
    CommandLineArgs args{ "Hermit.exe", "vertex-ai", "predict", "--backend", "llama-cpp",
        "--llm-api-options", R"({"instances":[{"@requestFormat":"chatCompletions","messages":[{"role":"user","content":"hello"}]}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kPredictLlamaCppVertexAi);
    EXPECT_EQ(cfg.llm.api_method, "POST");
    EXPECT_EQ(cfg.llm.api_path, "/predict");
    EXPECT_EQ(cfg.llm.api_content_type, "application/json");
    EXPECT_EQ(cfg.llm.port, "9931");

    CommandLineArgs invalid_args{ "Hermit.exe", "vertex-ai", "predict", "--backend", "vllm", "--llm-api-options", "{}" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_batch_chat_create)
{
    CommandLineArgs args{ "Hermit.exe", "batch-chat", "create", "--backend", "vllm",
        "--llm-api-options", R"({"model":"m","messages":[[{"role":"user","content":"a"}]]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmBatchChat);
    EXPECT_EQ(cfg.llm.port, "8000");
    CommandLineArgs unsupported{ "Hermit.exe", "batch-chat", "create", "--backend", "lmstudio", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_rerank_create)
{
    CommandLineArgs args{ "Hermit.exe", "rerank", "create", "--backend", "vllm",
        "--llm-api-options", R"({"query":"capital of France","documents":["Paris","Brasilia"]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmRerank);
    EXPECT_EQ(cfg.llm.port, "8000");
    EXPECT_EQ(cfg.llm.api_path, "/v1/rerank");
    for (const std::string& path : { "/rerank", "/v1/rerank", "/v2/rerank" })
    {
        CommandLineArgs route_args{ "Hermit.exe", "rerank", "create", "--backend", "vllm", "--llm-api-path", path,
            "--llm-api-options", R"({"query":"q","documents":["d"]})" };
        hermit::Config route_cfg;
        EXPECT_EQ(hermit::command_line::Parse(route_args.argc(), route_args.argv(), route_cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(route_cfg.llm.api_path, path);
    }
    CommandLineArgs invalid_path{ "Hermit.exe", "rerank", "create", "--backend", "vllm", "--llm-api-path", "/v2/embed",
        "--llm-api-options", R"({"query":"q","documents":["d"]})" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "rerank", "create", "--backend", "lmstudio", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_rerank_create)
{
    CommandLineArgs args{ "Hermit.exe", "rerank", "create", "--backend", "llama-cpp",
        "--llm-api-options", R"({"query":"capital of France","documents":["Paris","Brasilia"]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppRerank);
    EXPECT_EQ(cfg.llm.port, "9931");
    EXPECT_EQ(cfg.llm.api_path, "/reranking");
    for (const std::string& path : { "/reranking", "/rerank", "/v1/rerank", "/v1/reranking" })
    {
        CommandLineArgs route_args{ "Hermit.exe", "rerank", "create", "--backend", "llama-cpp", "--llm-api-path", path,
            "--llm-api-options", R"({"query":"q","texts":["d"]})" };
        hermit::Config route_cfg;
        EXPECT_EQ(hermit::command_line::Parse(route_args.argc(), route_args.argv(), route_cfg),
            hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(route_cfg.llm.api_path, path);
    }
    CommandLineArgs unsupported{ "Hermit.exe", "rerank", "create", "--backend", "lmstudio", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_pooling_and_classification)
{
    CommandLineArgs pooling_args{ "Hermit.exe", "pooling", "create", "--backend", "vllm",
        "--llm-api-options", R"({"input":["first","second"],"task":"token_embed"})" };
    hermit::Config pooling_cfg;
    EXPECT_EQ(hermit::command_line::Parse(pooling_args.argc(), pooling_args.argv(), pooling_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(pooling_cfg.command_mode, hermit::CommandMode::kCreateVllmPooling);
    EXPECT_EQ(pooling_cfg.llm.port, "8000");

    CommandLineArgs classify_args{ "Hermit.exe", "classify", "create", "--backend", "vllm",
        "--llm-api-options", R"({"input":"How was the product?"})" };
    hermit::Config classify_cfg;
    EXPECT_EQ(hermit::command_line::Parse(classify_args.argc(), classify_args.argv(), classify_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(classify_cfg.command_mode, hermit::CommandMode::kCreateVllmClassify);
    EXPECT_EQ(classify_cfg.llm.port, "8000");

    CommandLineArgs unsupported{ "Hermit.exe", "classify", "create", "--backend", "tg", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_score_routes)
{
    CommandLineArgs default_route{ "Hermit.exe", "score", "create", "--backend", "vllm",
        "--llm-api-options", R"({"queries":"question","documents":["answer"]})" };
    hermit::Config default_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_route.argc(), default_route.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(default_cfg.command_mode, hermit::CommandMode::kCreateVllmScore);
    EXPECT_EQ(default_cfg.llm.api_path, "/score");

    CommandLineArgs alias_route{ "Hermit.exe", "score", "create", "--backend", "vllm",
        "--llm-api-path", "/v1/score", "--llm-api-options", R"({"queries":"question","documents":["answer"]})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_route.argc(), alias_route.argv(), alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/v1/score");

    CommandLineArgs unsupported_route{ "Hermit.exe", "score", "create", "--backend", "vllm",
        "--llm-api-path", "/v2/score", "--llm-api-options", R"({"queries":"question","documents":["answer"]})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_route.argc(), unsupported_route.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_generative_score)
{
    CommandLineArgs args{ "Hermit.exe", "generative-score", "create", "--backend", "vllm",
        "--llm-api-options", R"({"query":"Is it true?","items":["yes","no"],"label_token_ids":[1,2]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmGenerativeScore);
    EXPECT_EQ(cfg.llm.port, "8000");
}

TEST(ParseCommandLine, configures_vllm_render_and_derender_routes)
{
    for (const std::string path : { "/v1/completions/render", "/v1/chat/completions/render", "/v1/responses/render" })
    {
        const std::string body{ path == "/v1/responses/render" ? R"({"model":"m","input":"hello"})"
            : path == "/v1/completions/render" ? R"({"model":"m","prompt":"hello"})"
            : R"({"model":"m","messages":[{"role":"user","content":"hello"}]})" };
        CommandLineArgs args{ "Hermit.exe", "render", "create", "--backend", "vllm", "--llm-api-path", path,
            "--llm-api-options", body };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmRender);
        EXPECT_EQ(cfg.llm.api_path, path);
        EXPECT_EQ(cfg.llm.port, "8000");
    }
    for (const std::string path : { "/v1/completions/derender", "/v1/chat/completions/derender" })
    {
        CommandLineArgs args{ "Hermit.exe", "derender", "create", "--backend", "vllm", "--llm-api-path", path,
            "--llm-api-options", R"({"generate_responses":[]})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmDerender);
        EXPECT_EQ(cfg.llm.api_path, path);
    }
    CommandLineArgs unsupported{ "Hermit.exe", "render", "create", "--backend", "vllm", "--llm-api-path", "/render",
        "--llm-api-options", "{}" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_token_generation)
{
    CommandLineArgs args{ "Hermit.exe", "token-generation", "create", "--backend", "vllm", "--llm-api-options",
        R"({"token_ids":[151644,872,198],"sampling_params":{"max_tokens":16}})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmTokenGeneration);
    EXPECT_EQ(cfg.llm.port, "8000");
}

TEST(ParseCommandLine, configures_vllm_cohere_embed)
{
    CommandLineArgs args{ "Hermit.exe", "cohere-embed", "create", "--backend", "vllm",
        "--llm-api-options", R"({"model":"embed-model","texts":["hello"]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmCohereEmbed);
    EXPECT_EQ(cfg.llm.port, "8000");
    CommandLineArgs unsupported{ "Hermit.exe", "cohere-embed", "create", "--backend", "tg", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_moderations_create)
{
    CommandLineArgs args{ "Hermit.exe", "moderations", "create", "--backend", "tg",
        "--llm-api-options", R"({"input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateTgModerations);
    EXPECT_EQ(cfg.llm.backend_name, "tg");
    EXPECT_EQ(cfg.llm.port, "5000");
    CommandLineArgs unsupported{ "Hermit.exe", "moderations", "create", "--backend", "vllm",
        "--llm-api-options", R"({"input":"hello"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_image_generation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "tg",
        "--llm-api-options", R"({"prompt":"blue square"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateTgImageGeneration);
    EXPECT_EQ(cfg.llm.backend_name, "tg");
    EXPECT_EQ(cfg.llm.port, "5000");
    CommandLineArgs unsupported{ "Hermit.exe", "images", "generate", "--backend", "vllm",
        "--llm-api-options", R"({"prompt":"blue square"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_image_generation)
{
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "kc",
        "--llm-api-options", R"({"prompt":"blue square"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateKcImageGeneration);
    EXPECT_EQ(cfg.llm.backend_name, "kc");
    EXPECT_EQ(cfg.llm.port, "5001");

    CommandLineArgs alias{ "Hermit.exe", "images", "generate", "--backend", "kc",
        "--llm-api-path", "/images/generations", "--llm-api-options", R"({"prompt":"blue square"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias.argc(), alias.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/images/generations");

    CommandLineArgs invalid_path{ "Hermit.exe", "images", "generate", "--backend", "kc",
        "--llm-api-path", "/images/edits", "--llm-api-options", R"({"prompt":"blue square"})" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_image_edit)
{
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "kc", "--llm-image-file", "input.png",
        "--llm-image-files", "reference.jpg", "extra.webp", "--llm-image-mask-file", "mask.png",
        "--llm-api-options", R"({"prompt":"make it blue"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kEditKcImage);
    EXPECT_EQ(cfg.llm.backend_name, "kc");
    EXPECT_EQ(cfg.llm.port, "5001");
    EXPECT_EQ(cfg.llm.image_file, "input.png");
    EXPECT_EQ(cfg.llm.image_files, (std::vector<std::string>{ "reference.jpg", "extra.webp" }));
    EXPECT_EQ(cfg.llm.image_mask_file, "mask.png");

    CommandLineArgs alias{ "Hermit.exe", "images", "edit", "--backend", "kc", "--llm-image-file", "input.png",
        "--llm-api-path", "/images/edits", "--llm-api-options", R"({"prompt":"make it blue"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias.argc(), alias.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/images/edits");

    CommandLineArgs missing_image{ "Hermit.exe", "images", "edit", "--backend", "kc",
        "--llm-api-options", R"({"prompt":"make it blue"})" };
    hermit::Config missing_image_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_image.argc(), missing_image.argv(), missing_image_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_method{ "Hermit.exe", "images", "edit", "--backend", "kc", "--llm-image-file", "input.png",
        "--llm-api-method", "PUT", "--llm-api-options", R"({"prompt":"make it blue"})" };
    hermit::Config invalid_method_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method.argc(), invalid_method.argv(), invalid_method_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_health_check)
{
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "tg" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckTgHealth);
    EXPECT_EQ(cfg.llm.backend_name, "tg");
    EXPECT_EQ(cfg.llm.port, "5000");
    CommandLineArgs unsupported{ "Hermit.exe", "health", "check", "--backend", "ollama" };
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
    EXPECT_EQ(cfg.llm.port, "11434");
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
        CommandLineArgs args{ "Hermit.exe", "health", action, "--backend", "vllm" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckVllmHealth);
        EXPECT_EQ(cfg.llm.backend_name, "vllm");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.llm.port, expected_port);
    }
    CommandLineArgs unsupported{ "Hermit.exe", "health", "ready", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_health_check)
{
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "llama-cpp" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckLlamaCppHealth);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.port, "9931");
    EXPECT_EQ(cfg.llm.api_path, "/health");
    CommandLineArgs versioned{ "Hermit.exe", "health", "check", "--backend", "llama-cpp", "--llm-api-path", "/v1/health" };
    hermit::Config versioned_cfg;
    EXPECT_EQ(hermit::command_line::Parse(versioned.argc(), versioned.argv(), versioned_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(versioned_cfg.llm.api_path, "/v1/health");
    CommandLineArgs invalid_path{ "Hermit.exe", "health", "check", "--backend", "llama-cpp", "--llm-api-path", "/ready" };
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
        "--llm-api-options", R"({"prompt":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppCompletion);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.port, "9931");
    CommandLineArgs alias_args{ "Hermit.exe", "completion", "create", "--backend", "llama-cpp",
        "--llm-api-path", "/completions", "--llm-api-options", R"({"prompt":"hello"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias_args.argc(), alias_args.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/completions");
    CommandLineArgs invalid_path{ "Hermit.exe", "completion", "create", "--backend", "llama-cpp",
        "--llm-api-path", "/v1/completions", "--llm-api-options", R"({"prompt":"hello"})" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "completion", "create", "--backend", "vllm",
        "--llm-api-options", R"({"prompt":"hello"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_infill)
{
    CommandLineArgs args{ "Hermit.exe", "infill", "complete", "--backend", "llama-cpp",
        "--llm-api-options", R"({"input_prefix":"return ","input_suffix":";"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppInfill);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.port, "9931");

    CommandLineArgs missing_options{ "Hermit.exe", "infill", "complete", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "infill", "complete", "--backend", "ollama",
        "--llm-api-options", R"({"input_prefix":"return ","input_suffix":";"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_speech)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp",
        "--llm-api-options", R"({"input":"Hello"})", "--llm-output-file", "hello.wav" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppSpeech);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.port, "9931");
    EXPECT_EQ(cfg.llm.output_file, "hello.wav");

    CommandLineArgs unversioned_alias{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp",
        "--llm-api-path", "/audio/speech", "--llm-api-options", R"({"input":"Hello"})" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unversioned_alias.argc(), unversioned_alias.argv(), alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/audio/speech");

    CommandLineArgs native_tts{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp", "--llm-api-path", "/tts",
        "--llm-api-options", R"({"prompt":"Hello"})" };
    hermit::Config native_tts_cfg;
    EXPECT_EQ(hermit::command_line::Parse(native_tts.argc(), native_tts.argv(), native_tts_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(native_tts_cfg.llm.api_path, "/tts");

    CommandLineArgs native_tts_multipart{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp", "--llm-api-path", "/tts",
        "--llm-api-body-file", "speaker-form.bin", "--llm-api-content-type", "multipart/form-data; boundary=HermitBoundary" };
    hermit::Config native_tts_multipart_cfg;
    EXPECT_EQ(hermit::command_line::Parse(native_tts_multipart.argc(), native_tts_multipart.argv(), native_tts_multipart_cfg),
        hermit::command_line::ParseResult::kSuccess);

    CommandLineArgs unsupported_speech_path{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp",
        "--llm-api-path", "/not-tts", "--llm-api-options", R"({"input":"Hello"})" };
    hermit::Config unsupported_speech_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_speech_path.argc(), unsupported_speech_path.argv(), unsupported_speech_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_options{ "Hermit.exe", "speech", "create", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs ollama{ "Hermit.exe", "speech", "create", "--backend", "ollama",
        "--llm-api-options", R"({"model":"tts-model","input":"Hello"})" };
    hermit::Config ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama.argc(), ollama.argv(), ollama_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_cfg.command_mode, hermit::CommandMode::kCreateOllamaSpeech);
    EXPECT_EQ(ollama_cfg.llm.port, "11434");

    CommandLineArgs ollama_native{ "Hermit.exe", "speech", "create", "--backend", "ollama", "--llm-api-path", "/tts",
        "--llm-api-options", R"({"model":"tts-model","input":"Hello"})" };
    hermit::Config ollama_native_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_native.argc(), ollama_native.argv(), ollama_native_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_transcription)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--llm-api-body-file", "audio-form.bin", "--llm-api-content-type", "multipart/form-data; boundary=hermit" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppTranscription);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.port, "9931");
    EXPECT_EQ(cfg.llm.api_body_file, "audio-form.bin");

    CommandLineArgs alias{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--llm-api-path", "/audio/transcriptions", "--llm-api-body-file", "audio-form.bin",
        "--llm-api-content-type", "multipart/form-data; boundary=hermit" };
    hermit::Config alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(alias.argc(), alias.argv(), alias_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(alias_cfg.llm.api_path, "/audio/transcriptions");

    CommandLineArgs invalid_path{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--llm-api-path", "/v1/audio/speech", "--llm-api-body-file", "audio-form.bin",
        "--llm-api-content-type", "multipart/form-data; boundary=hermit" };
    hermit::Config invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_path.argc(), invalid_path.argv(), invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_body{ "Hermit.exe", "speech", "transcribe", "--backend", "llama-cpp",
        "--llm-api-content-type", "multipart/form-data; boundary=hermit" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_body.argc(), missing_body.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "speech", "transcribe", "--backend", "ollama",
        "--llm-api-body-file", "audio-form.bin", "--llm-api-content-type", "multipart/form-data; boundary=hermit" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_audio_transcription_and_translation)
{
    CommandLineArgs transcription{ "Hermit.exe", "speech", "transcribe", "--backend", "vllm",
        "--llm-audio-file", "input.wav", "--llm-model", "asr-model", "--llm-api-options", R"({"language":"en"})" };
    hermit::Config transcription_cfg;
    EXPECT_EQ(hermit::command_line::Parse(transcription.argc(), transcription.argv(), transcription_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(transcription_cfg.command_mode, hermit::CommandMode::kTranscribeVllmAudio);
    EXPECT_EQ(transcription_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(transcription_cfg.llm.port, "8000");

    CommandLineArgs translation{ "Hermit.exe", "speech", "translate", "--backend", "vllm",
        "--llm-audio-file", "input.mp3", "--llm-model", "translation-model" };
    hermit::Config translation_cfg;
    EXPECT_EQ(hermit::command_line::Parse(translation.argc(), translation.argv(), translation_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(translation_cfg.command_mode, hermit::CommandMode::kTranslateVllmAudio);

    CommandLineArgs missing_model{ "Hermit.exe", "speech", "transcribe", "--backend", "vllm", "--llm-audio-file", "input.wav" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs wrong_route{ "Hermit.exe", "speech", "translate", "--backend", "vllm",
        "--llm-audio-file", "input.wav", "--llm-model", "translation-model", "--llm-api-path", "/v1/audio/transcriptions" };
    hermit::Config wrong_route_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_route.argc(), wrong_route.argv(), wrong_route_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_textgen_audio_transcription)
{
    CommandLineArgs transcription{ "Hermit.exe", "speech", "transcribe", "--backend", "tg",
        "--llm-audio-file", "input.wav", "--llm-api-options", R"({"language":"en"})" };
    hermit::Config transcription_cfg;
    EXPECT_EQ(hermit::command_line::Parse(transcription.argc(), transcription.argv(), transcription_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(transcription_cfg.command_mode, hermit::CommandMode::kTranscribeTgAudio);
    EXPECT_EQ(transcription_cfg.llm.backend_name, "tg");
    EXPECT_EQ(transcription_cfg.llm.port, "5000");
    EXPECT_TRUE(transcription_cfg.llm.model.empty());

    CommandLineArgs wrong_route{ "Hermit.exe", "speech", "transcribe", "--backend", "tg",
        "--llm-audio-file", "input.wav", "--llm-api-path", "/v1/audio/translations" };
    hermit::Config wrong_route_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_route.argc(), wrong_route.argv(), wrong_route_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_audio{ "Hermit.exe", "speech", "transcribe", "--backend", "tg" };
    hermit::Config missing_audio_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_audio.argc(), missing_audio.argv(), missing_audio_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_ollama_audio_transcription_and_translation)
{
    CommandLineArgs transcription{ "Hermit.exe", "speech", "transcribe", "--backend", "ollama",
        "--llm-audio-file", "input.wav", "--llm-model", "asr-model", "--llm-api-options", R"({"language":"ja"})" };
    hermit::Config transcription_cfg;
    EXPECT_EQ(hermit::command_line::Parse(transcription.argc(), transcription.argv(), transcription_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(transcription_cfg.command_mode, hermit::CommandMode::kTranscribeOllamaAudio);
    EXPECT_EQ(transcription_cfg.llm.port, "11434");

    CommandLineArgs translation{ "Hermit.exe", "speech", "translate", "--backend", "ollama",
        "--llm-audio-file", "input.wav", "--llm-model", "asr-model", "--llm-api-options", R"({"to_language":"ja"})" };
    hermit::Config translation_cfg;
    EXPECT_EQ(hermit::command_line::Parse(translation.argc(), translation.argv(), translation_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(translation_cfg.command_mode, hermit::CommandMode::kTranslateOllamaAudio);

    CommandLineArgs wrong_route{ "Hermit.exe", "speech", "translate", "--backend", "ollama",
        "--llm-audio-file", "input.wav", "--llm-model", "asr-model", "--llm-api-path", "/v1/audio/transcriptions" };
    hermit::Config wrong_route_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_route.argc(), wrong_route.argv(), wrong_route_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_realtime_transcription)
{
    CommandLineArgs args{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "llama-cpp",
        "--llm-audio-file", "speech.pcm", "--llm-realtime-sample-rate", "16000" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTranscribeLlamaCppRealtime);
    EXPECT_EQ(cfg.llm.llama_cpp_realtime_sample_rate, 16000);

    CommandLineArgs missing_rate{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "llama-cpp",
        "--llm-audio-file", "speech.pcm" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_rate.argc(), missing_rate.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_rate{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "llama-cpp",
        "--llm-audio-file", "speech.pcm", "--llm-realtime-sample-rate", "7999" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_rate.argc(), invalid_rate.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs vllm_args{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "vllm",
        "--llm-audio-file", "speech.pcm", "--llm-model", "realtime-asr" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kTranscribeVllmRealtime);
    EXPECT_EQ(vllm_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_cfg.llm.port, "8000");

    CommandLineArgs missing_vllm_model{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "vllm",
        "--llm-audio-file", "speech.pcm" };
    hermit::Config missing_vllm_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_vllm_model.argc(), missing_vllm_model.argv(), missing_vllm_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_vllm_rate{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "vllm",
        "--llm-audio-file", "speech.pcm", "--llm-model", "realtime-asr", "--llm-realtime-sample-rate", "24000" };
    hermit::Config invalid_vllm_rate_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_vllm_rate.argc(), invalid_vllm_rate.argv(), invalid_vllm_rate_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_chat_control)
{
    CommandLineArgs args{ "Hermit.exe", "chat-control", "reasoning-end", "--backend", "llama-cpp",
        "--llm-api-options", R"({"id":"chatcmpl-123","action":"reasoning_end"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLlamaCppChatControl);
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.port, "9931");

    CommandLineArgs missing_options{ "Hermit.exe", "chat-control", "reasoning-end", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported{ "Hermit.exe", "chat-control", "reasoning-end", "--backend", "vllm",
        "--llm-api-options", R"({"id":"chatcmpl-123","action":"reasoning_end"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_llama_cpp_stream_sessions)
{
    CommandLineArgs resume{ "Hermit.exe", "stream-session", "resume", "--backend", "llama-cpp",
        "--llm-conversation-id", "session-1", "--llm-stream-offset", "12" };
    hermit::Config resume_cfg;
    EXPECT_EQ(hermit::command_line::Parse(resume.argc(), resume.argv(), resume_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(resume_cfg.command_mode, hermit::CommandMode::kResumeLlamaCppStream);
    EXPECT_EQ(resume_cfg.llm.llama_cpp_conversation_id, "session-1");
    EXPECT_EQ(resume_cfg.llm.llama_cpp_stream_offset, 12);

    CommandLineArgs lookup{ "Hermit.exe", "stream-session", "lookup", "--backend", "llama-cpp",
        "--llm-api-options", R"({"conversation_ids":["session-1"]})" };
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
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--llm-mode", "chat-completions",
        "--llm-audio-file", "speech.wav", "--llm-video-file", "clip.mp4" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.llm.audio_file, "speech.wav");
    EXPECT_EQ(cfg.llm.video_file, "clip.mp4");
    EXPECT_EQ(cfg.llm.backend_name, "llama-cpp");
    EXPECT_EQ(cfg.llm.mode, hermit::LlmMode::kChatCompletions);
}

TEST(ParseCommandLine, configures_vllm_server_version_and_metrics)
{
    for (const std::string action : { "version", "load", "metrics", "kv-event-sources", "tokenizer-info", "info", "ping", "is-scaling-elastic-ep", "fault-tolerance-status", "pause", "resume", "is-paused", "weight-info", "world-size", "is-sleeping", "sleep", "wake-up", "release-kv-cache", "reset-prefix-cache", "reset-mm-cache", "reset-encoder-cache", "checkpoint-prepare", "checkpoint-status", "checkpoint-restore", "start-profile", "stop-profile", "init-weight-transfer", "start-weight-update", "start-draft-weight-update", "update-weights", "finish-weight-update", "set-weight-version", "shutdown-weight-transfer", "abort-requests", "collective-rpc" })
    {
        CommandLineArgs args{ "Hermit.exe", "server", action, "--backend", "vllm" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kExecuteVllmServerAction);
        EXPECT_EQ(cfg.llm.backend_name, "vllm");
        EXPECT_EQ(cfg.llm.model_action, action);
        EXPECT_EQ(cfg.llm.port, "8000");
        if (action == "pause") EXPECT_EQ(cfg.llm.server_pause_mode, "abort");
        if (action == "world-size") EXPECT_TRUE(cfg.llm.server_world_size_include_dp);
        if (action == "sleep") EXPECT_EQ(cfg.llm.server_sleep_level, 1);
        if (action.starts_with("checkpoint-")) EXPECT_EQ(cfg.llm.server_checkpoint_mode, "wait");
    }
    CommandLineArgs checkpoint_abort{ "Hermit.exe", "server", "checkpoint-prepare", "--backend", "vllm", "--llm-server-checkpoint-mode", "abort" };
    hermit::Config checkpoint_abort_cfg;
    EXPECT_EQ(hermit::command_line::Parse(checkpoint_abort.argc(), checkpoint_abort.argv(), checkpoint_abort_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(checkpoint_abort_cfg.llm.server_checkpoint_mode, "abort");
    CommandLineArgs ping_post{ "Hermit.exe", "server", "ping", "--backend", "vllm", "--llm-api-method", "POST" };
    hermit::Config ping_post_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ping_post.argc(), ping_post.argv(), ping_post_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ping_post_cfg.llm.api_method, "POST");
    CommandLineArgs sagemaker_invocations{ "Hermit.exe", "server", "invocations", "--backend", "vllm", "--llm-api-options", R"({"prompt":"hello"})" };
    hermit::Config sagemaker_invocations_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sagemaker_invocations.argc(), sagemaker_invocations.argv(), sagemaker_invocations_cfg),
        hermit::command_line::ParseResult::kSuccess);
    CommandLineArgs fault_tolerance_apply{ "Hermit.exe", "server", "fault-tolerance-apply", "--backend", "vllm", "--llm-api-options",
        R"({"instruction":"retry","request_id":"recovery-1"})" };
    hermit::Config fault_tolerance_apply_cfg;
    EXPECT_EQ(hermit::command_line::Parse(fault_tolerance_apply.argc(), fault_tolerance_apply.argv(), fault_tolerance_apply_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(fault_tolerance_apply_cfg.llm.model_action, "fault-tolerance-apply");
    CommandLineArgs missing_fault_tolerance_body{ "Hermit.exe", "server", "fault-tolerance-apply", "--backend", "vllm" };
    hermit::Config missing_fault_tolerance_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_fault_tolerance_body.argc(), missing_fault_tolerance_body.argv(), missing_fault_tolerance_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs elastic_ep_scale{ "Hermit.exe", "server", "scale-elastic-ep", "--backend", "vllm",
        "--llm-server-elastic-ep-options", R"({"new_data_parallel_size":4})" };
    hermit::Config elastic_ep_scale_cfg;
    EXPECT_EQ(hermit::command_line::Parse(elastic_ep_scale.argc(), elastic_ep_scale.argv(), elastic_ep_scale_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(elastic_ep_scale_cfg.llm.server_elastic_ep_options, R"({"new_data_parallel_size":4})");
    CommandLineArgs weight_checker{ "Hermit.exe", "server", "weight-checker", "--backend", "vllm",
        "--llm-server-weight-checker-options", R"({"action":"checksum"})" };
    hermit::Config weight_checker_cfg;
    EXPECT_EQ(hermit::command_line::Parse(weight_checker.argc(), weight_checker.argv(), weight_checker_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(weight_checker_cfg.llm.server_weight_checker_options, R"({"action":"checksum"})");
    CommandLineArgs keep_pause{ "Hermit.exe", "server", "pause", "--backend", "vllm", "--llm-server-pause-mode", "keep" };
    hermit::Config keep_pause_cfg;
    EXPECT_EQ(hermit::command_line::Parse(keep_pause.argc(), keep_pause.argv(), keep_pause_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(keep_pause_cfg.llm.server_pause_mode, "keep");
    CommandLineArgs exclude_dp{ "Hermit.exe", "server", "world-size", "--backend", "vllm", "--llm-server-world-size-include-dp", "false" };
    hermit::Config exclude_dp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(exclude_dp.argc(), exclude_dp.argv(), exclude_dp_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(exclude_dp_cfg.llm.server_world_size_include_dp);
    CommandLineArgs level_two_sleep{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--llm-server-sleep-level", "2",
        "--llm-server-sleep-mode", "keep", "--llm-server-sleep-reset-connector", "false" };
    hermit::Config level_two_sleep_cfg;
    EXPECT_EQ(hermit::command_line::Parse(level_two_sleep.argc(), level_two_sleep.argv(), level_two_sleep_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(level_two_sleep_cfg.llm.server_sleep_level, 2);
    EXPECT_EQ(level_two_sleep_cfg.llm.server_sleep_mode, "keep");
    EXPECT_FALSE(level_two_sleep_cfg.llm.server_sleep_reset_connector);
    CommandLineArgs partial_wake{ "Hermit.exe", "server", "wake-up", "--backend", "vllm", "--llm-server-wake-up-tags", "weights", "kv_cache" };
    hermit::Config partial_wake_cfg;
    EXPECT_EQ(hermit::command_line::Parse(partial_wake.argc(), partial_wake.argv(), partial_wake_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(partial_wake_cfg.llm.server_wake_up_tags, (std::vector<std::string>{ "weights", "kv_cache" }));
    CommandLineArgs reset_cache{ "Hermit.exe", "server", "reset-prefix-cache", "--backend", "vllm",
        "--llm-server-reset-running-requests", "--llm-server-reset-external-cache" };
    hermit::Config reset_cache_cfg;
    EXPECT_EQ(hermit::command_line::Parse(reset_cache.argc(), reset_cache.argv(), reset_cache_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(reset_cache_cfg.llm.server_reset_running_requests);
    EXPECT_TRUE(reset_cache_cfg.llm.server_reset_external_cache);
    CommandLineArgs profile{ "Hermit.exe", "server", "start-profile", "--backend", "vllm",
        "--llm-server-profile-options", R"({"profiler_kwargs":{"with_stack":true}})" };
    hermit::Config profile_cfg;
    EXPECT_EQ(hermit::command_line::Parse(profile.argc(), profile.argv(), profile_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(profile_cfg.llm.server_profile_options, R"({"profiler_kwargs":{"with_stack":true}})");
    CommandLineArgs transfer{ "Hermit.exe", "server", "update-weights", "--backend", "vllm",
        "--llm-server-weight-transfer-options", R"({"update_info":{}})" };
    hermit::Config transfer_cfg;
    EXPECT_EQ(hermit::command_line::Parse(transfer.argc(), transfer.argv(), transfer_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(transfer_cfg.llm.server_weight_transfer_options, R"({"update_info":{}})");
    CommandLineArgs collective_rpc{ "Hermit.exe", "server", "collective-rpc", "--backend", "vllm", "--llm-server-collective-rpc-options",
        R"({"method":"get_cache_block_count","args":[],"kwargs":{}})" };
    hermit::Config collective_rpc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(collective_rpc.argc(), collective_rpc.argv(), collective_rpc_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(collective_rpc_cfg.llm.server_collective_rpc_options, R"({"method":"get_cache_block_count","args":[],"kwargs":{}})");
    CommandLineArgs abort_ids{ "Hermit.exe", "server", "abort-requests", "--backend", "vllm", "--llm-server-abort-request-ids", "req-1", "req-2" };
    hermit::Config abort_ids_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_ids.argc(), abort_ids.argv(), abort_ids_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_ids_cfg.llm.server_abort_request_ids, (std::vector<std::string>{ "req-1", "req-2" }));
    CommandLineArgs abort_token_ids{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--llm-api-key", "test-token", "--llm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_ids_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_ids.argc(), abort_token_ids.argv(), abort_token_ids_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_token_ids_cfg.llm.model_action, "abort-token-requests");
    CommandLineArgs abort_token_alias{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--llm-api-path", "/abort_requests", "--llm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_alias_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_alias.argc(), abort_token_alias.argv(), abort_token_alias_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(abort_token_alias_cfg.llm.api_path, "/abort_requests");
    CommandLineArgs abort_token_invalid_path{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--llm-api-path", "/abort_requests/extra", "--llm-server-abort-request-ids", "generate-tokens-42" };
    hermit::Config abort_token_invalid_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_invalid_path.argc(), abort_token_invalid_path.argv(), abort_token_invalid_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs abort_token_without_ids{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm" };
    hermit::Config abort_token_without_ids_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_without_ids.argc(), abort_token_without_ids.argv(), abort_token_without_ids_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs abort_token_empty_id{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm",
        "--llm-server-abort-request-ids", "" };
    hermit::Config abort_token_empty_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(abort_token_empty_id.argc(), abort_token_empty_id.argv(), abort_token_empty_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_pause_mode{ "Hermit.exe", "server", "pause", "--backend", "vllm", "--llm-server-pause-mode", "discard" };
    hermit::Config invalid_pause_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_pause_mode.argc(), invalid_pause_mode.argv(), invalid_pause_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_sleep_level{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--llm-server-sleep-level", "3" };
    hermit::Config invalid_sleep_level_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_sleep_level.argc(), invalid_sleep_level.argv(), invalid_sleep_level_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_wake_tag{ "Hermit.exe", "server", "wake-up", "--backend", "vllm", "--llm-server-wake-up-tags", "unknown" };
    hermit::Config invalid_wake_tag_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_wake_tag.argc(), invalid_wake_tag.argv(), invalid_wake_tag_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs unsupported{ "Hermit.exe", "server", "metrics", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_internal_operations)
{
    const std::vector<std::pair<std::vector<std::string>, hermit::CommandMode>> cases{
        {{ "Hermit.exe", "generation", "stop", "--backend", "tg" }, hermit::CommandMode::kStopTgGeneration},
        {{ "Hermit.exe", "logits", "get", "--backend", "tg", "--llm-api-options", R"({"prompt":"hello"})" }, hermit::CommandMode::kGetTgLogits},
        {{ "Hermit.exe", "chat-prompt", "create", "--backend", "tg", "--llm-api-options", R"({"messages":[{"role":"user","content":"hello"}]})" }, hermit::CommandMode::kCreateTgChatPrompt}
    };
    for (const auto& [arguments, mode] : cases)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, mode);
        EXPECT_EQ(cfg.llm.backend_name, "tg");
        EXPECT_EQ(cfg.llm.port, "5000");
    }
    for (const std::vector<std::string> arguments : {
        std::vector<std::string>{ "Hermit.exe", "logits", "get", "--backend", "tg" },
        std::vector<std::string>{ "Hermit.exe", "chat-prompt", "create", "--backend", "tg" } })
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, configures_tg_model_info)
{
    CommandLineArgs args{ "Hermit.exe", "models", "info", "--backend", "tg" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetTgModelInfo);
    EXPECT_EQ(cfg.llm.backend_name, "tg");
    EXPECT_EQ(cfg.llm.port, "5000");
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
        CommandLineArgs args{ "Hermit.exe", "models", action, "--backend", "kc" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetKcInfo) << action;
        EXPECT_EQ(cfg.llm.backend_name, "kc");
        EXPECT_EQ(cfg.llm.port, "5001");
        EXPECT_EQ(cfg.llm.model_action, action);
    }
}

TEST(ParseCommandLine, configures_koboldcpp_stream_check_and_abort)
{
    const std::vector<std::string> stream_args{ "Hermit.exe", "generation", "stream", "--backend", "kc",
        "--llm-api-options", R"({"prompt":"hello","genkey":"request-1"})" };
    CommandLineArgs stream{ stream_args };
    hermit::Config stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream.argc(), stream.argv(), stream_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_cfg.command_mode, hermit::CommandMode::kStreamKcGeneration);
    EXPECT_EQ(stream_cfg.llm.port, "5001");

    for (const std::string action : { "check", "abort", "logprobs" })
    {
        CommandLineArgs args{ "Hermit.exe", "generation", action, "--backend", "kc", "--llm-api-options", R"({"genkey":"request-1"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, action == "check" ? hermit::CommandMode::kCheckKcGeneration
            : action == "abort" ? hermit::CommandMode::kAbortKcGeneration : hermit::CommandMode::kGetKcLogprobs);
        EXPECT_EQ(cfg.llm.port, "5001");
    }
}

TEST(ParseCommandLine, configures_tg_model_load_and_unload)
{
    CommandLineArgs load_args{ "Hermit.exe", "models", "load", "--backend", "tg", "--llm-admin-key", "admin-token",
        "--llm-model-action-options", R"({"model_name":"ExampleModel"})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageTgModel);
    EXPECT_EQ(load_cfg.llm.model_action, "load");
    EXPECT_EQ(load_cfg.llm.port, "5000");
    EXPECT_EQ(load_cfg.llm.admin_api_key, "admin-token");

    CommandLineArgs unload_args{ "Hermit.exe", "models", "unload", "--backend", "tg" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.command_mode, hermit::CommandMode::kManageTgModel);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");

    CommandLineArgs missing_load_options{ "Hermit.exe", "models", "load", "--backend", "tg" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_load_options.argc(), missing_load_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_lora_list_load_and_unload)
{
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "tg", "--llm-admin-key", "admin-key" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListTgLoras);
    EXPECT_EQ(list_cfg.llm.port, "5000");
    CommandLineArgs load_args{ "Hermit.exe", "loras", "load", "--backend", "tg",
        "--llm-model-action-options", R"({"lora_names":["style-a"]})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageTgLoras);
    EXPECT_EQ(load_cfg.llm.model_action, "load");
    CommandLineArgs unload_args{ "Hermit.exe", "loras", "unload", "--backend", "tg" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");
}

TEST(ParseCommandLine, configures_vllm_lora_list_load_and_unload)
{
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "vllm", "--llm-api-key", "api-token" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListVllmLoras);
    EXPECT_EQ(list_cfg.llm.port, "8000");

    CommandLineArgs load_args{ "Hermit.exe", "loras", "load", "--backend", "vllm",
        "--llm-model-action-options", R"({"lora_name":"sql-adapter","lora_path":"C:/models/sql","load_inplace":true})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageVllmLora);
    EXPECT_EQ(load_cfg.llm.model_action, "load");

    CommandLineArgs unload_args{ "Hermit.exe", "loras", "unload", "--backend", "vllm",
        "--llm-model-action-options", R"({"lora_name":"sql-adapter"})" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.command_mode, hermit::CommandMode::kManageVllmLora);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");

    CommandLineArgs sagemaker_load_args{ "Hermit.exe", "loras", "sagemaker-load", "--backend", "vllm",
        "--llm-model-action-options", R"({"lora_name":"sql-adapter","lora_path":"C:/models/sql"})" };
    hermit::Config sagemaker_load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sagemaker_load_args.argc(), sagemaker_load_args.argv(), sagemaker_load_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sagemaker_load_cfg.llm.model_action, "sagemaker-load");

    CommandLineArgs sagemaker_unload_args{ "Hermit.exe", "loras", "sagemaker-unload", "--backend", "vllm",
        "--llm-model-action-options", R"({"lora_name":"sql-adapter"})" };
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
    CommandLineArgs list_args{ "Hermit.exe", "loras", "list", "--backend", "llama-cpp" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListLlamaCppLoras);
    EXPECT_EQ(list_cfg.llm.port, "9931");

    CommandLineArgs set_args{ "Hermit.exe", "loras", "set", "--backend", "llama-cpp", "--llm-api-options",
        R"([{"id":0,"scale":0.35}])" };
    hermit::Config set_cfg;
    EXPECT_EQ(hermit::command_line::Parse(set_args.argc(), set_args.argv(), set_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(set_cfg.command_mode, hermit::CommandMode::kSetLlamaCppLoras);
    EXPECT_EQ(set_cfg.llm.api_options, R"([{"id":0,"scale":0.35}])");

    CommandLineArgs missing_options{ "Hermit.exe", "loras", "set", "--backend", "llama-cpp" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs wrong_action{ "Hermit.exe", "loras", "load", "--backend", "llama-cpp" };
    hermit::Config wrong_action_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_action.argc(), wrong_action.argv(), wrong_action_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_model_list_for_unsupported_backends)
{
    CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", "sd" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_api_actions)
{
    for (const std::string& action : std::vector<std::string>{ "progress", "interrupt", "skip", "interrogate", "extra-single-image", "extra-batch-images", "png-info", "options", "options-set", "create-embedding", "create-hypernetwork", "train-embedding", "train-hypernetwork", "memory", "scripts", "script-info", "extensions", "cmd-flags", "samplers", "schedulers", "upscalers", "latent-upscale-modes", "sd-models", "sd-vae", "hypernetworks", "face-restorers", "realesrgan-models", "prompt-styles", "embeddings", "refresh-embeddings", "refresh-checkpoints", "refresh-vae", "unload-checkpoint", "reload-checkpoint", "server-kill", "server-restart", "server-stop" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "sd-api", action };
        if (action == "interrogate")
        {
            arguments.emplace_back("--sd-api-options");
            arguments.emplace_back(R"({"image":"aW1hZ2U=","model":"clip"})");
        }
        else if (action == "extra-single-image" || action == "png-info")
        {
            arguments.emplace_back("--sd-api-options");
            arguments.emplace_back(R"({"image":"aW1hZ2U="})");
        }
        else if (action == "extra-batch-images")
        {
            arguments.emplace_back("--sd-api-options");
            arguments.emplace_back(R"({"imageList":[{"name":"input.png","data":"aW1hZ2U="}]})");
        }
        else if (action == "options-set")
        {
            arguments.emplace_back("--sd-api-options");
            arguments.emplace_back(R"({"samples_save":false})");
        }
        else if (action == "create-embedding" || action == "create-hypernetwork" || action == "train-embedding" || action == "train-hypernetwork")
        {
            arguments.emplace_back("--sd-api-options");
            arguments.emplace_back(R"({"opaque":"pass-through"})");
        }
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi) << action;
        EXPECT_EQ(cfg.sd.api_action, action) << action;
    }
    CommandLineArgs missing_options{ "Hermit.exe", "sd-api", "interrogate" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_request)
{
    for (const std::string method : {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"})
    {
        CommandLineArgs args{ "Hermit.exe", "sd-api", "request", "--sd-api-method", method, "--sd-api-path", "/extension/custom", "--sd-api-options", R"({"value":1})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestSdApi);
        EXPECT_EQ(cfg.sd.api_method, method);
        EXPECT_EQ(cfg.sd.api_path, "/extension/custom");
    }
    CommandLineArgs invalid_method{ "Hermit.exe", "sd-api", "request", "--sd-api-method", "TRACE" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method.argc(), invalid_method.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs routes{ "Hermit.exe", "sd-api", "routes" };
    hermit::Config routes_cfg;
    EXPECT_EQ(hermit::command_line::Parse(routes.argc(), routes.argv(), routes_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(routes_cfg.sd.api_action, "routes");
    CommandLineArgs invalid_server_action{ "Hermit.exe", "server", "request" };
    hermit::Config server_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_server_action.argc(), invalid_server_action.argv(), server_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs multipart{ "Hermit.exe", "sd-api", "request", "--sd-api-method", "POST", "--sd-api-path", "/upload", "--sd-api-body-file", "payload.bin", "--sd-api-content-type", "multipart/form-data; boundary=test", "--sd-api-headers", R"({"X-Trace":"trace-1"})" };
    hermit::Config multipart_cfg;
    EXPECT_EQ(hermit::command_line::Parse(multipart.argc(), multipart.argv(), multipart_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(multipart_cfg.sd.api_body_file, "payload.bin");
    EXPECT_EQ(multipart_cfg.sd.api_content_type, "multipart/form-data; boundary=test");
    EXPECT_EQ(multipart_cfg.sd.api_headers, R"({"X-Trace":"trace-1"})");
    CommandLineArgs conflicting_body{ "Hermit.exe", "sd-api", "request", "--sd-api-body-file", "payload.bin", "--sd-api-options", "{}" };
    hermit::Config conflicting_cfg;
    EXPECT_EQ(hermit::command_line::Parse(conflicting_body.argc(), conflicting_body.argv(), conflicting_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_stream)
{
    CommandLineArgs args{ "Hermit.exe", "sd-api", "stream", "--sd-api-method", "POST", "--sd-api-path", "/events", "--sd-api-options", R"({"stream":true})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kStreamSdApi);
    EXPECT_EQ(cfg.sd.api_method, "POST");
    EXPECT_EQ(cfg.sd.api_path, "/events");
    EXPECT_EQ(cfg.sd.api_options, R"({"stream":true})");
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_websocket)
{
    CommandLineArgs args{ "Hermit.exe", "sd-api", "websocket", "--sd-api-path", "/queue/join",
        "--sd-api-ws-send", R"({"fn_index":0})", "--sd-api-ws-receive-count", "2" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kWebsocketSdApi);
    EXPECT_EQ(cfg.sd.api_path, "/queue/join");
    EXPECT_EQ(cfg.sd.api_websocket_messages, (std::vector<std::string>{ R"({"fn_index":0})" }));
    EXPECT_EQ(cfg.sd.api_websocket_receive_count, 2);
    CommandLineArgs missing_count{ "Hermit.exe", "sd-api", "websocket", "--sd-api-path", "/queue/join" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_count.argc(), missing_count.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_call)
{
    CommandLineArgs args{ "Hermit.exe", "sd-api", "gradio", "--sd-api-gradio-fn-index", "3",
        "--sd-api-options", R"(["prompt",42])", "--sd-api-gradio-session-hash", "shared-session",
        "--sd-api-gradio-path-prefix", "/webui", "--sd-api-gradio-files", R"({"1":"reference.png"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGradioSdApi);
    EXPECT_EQ(cfg.sd.api_gradio_fn_index, 3);
    EXPECT_EQ(cfg.sd.api_options, R"(["prompt",42])");
    EXPECT_EQ(cfg.sd.api_gradio_session_hash, "shared-session");
    EXPECT_EQ(cfg.sd.api_gradio_path_prefix, "/webui");
    EXPECT_EQ(cfg.sd.api_gradio_files, R"({"1":"reference.png"})");

CommandLineArgs named_endpoint{ "Hermit.exe", "sd-api", "gradio", "--sd-api-gradio-api-name", "/predict",
        "--sd-api-options", R"(["prompt",42])" };
    hermit::Config named_cfg;
    EXPECT_EQ(hermit::command_line::Parse(named_endpoint.argc(), named_endpoint.argv(), named_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(named_cfg.sd.api_gradio_fn_index, -1);
    EXPECT_EQ(named_cfg.sd.api_gradio_api_name, "/predict");

    CommandLineArgs conflicting_selectors{ "Hermit.exe", "sd-api", "gradio", "--sd-api-gradio-fn-index", "0",
        "--sd-api-gradio-api-name", "/predict", "--sd-api-options", R"(["prompt"])" };
    hermit::Config conflicting_cfg;
    EXPECT_EQ(hermit::command_line::Parse(conflicting_selectors.argc(), conflicting_selectors.argv(), conflicting_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_inputs{ "Hermit.exe", "sd-api", "gradio", "--sd-api-gradio-fn-index", "0", "--sd-api-options", "{}" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_inputs.argc(), invalid_inputs.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_info)
{
    CommandLineArgs args{ "Hermit.exe", "sd-api", "gradio-info", "--sd-api-options", R"({"serialize":false})",
        "--sd-api-gradio-path-prefix", "/webui/" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.sd.api_action, "gradio-info");
    EXPECT_EQ(cfg.sd.api_options, R"({"serialize":false})");
    EXPECT_EQ(cfg.sd.api_gradio_path_prefix, "/webui/");

    CommandLineArgs invalid_options{ "Hermit.exe", "sd-api", "gradio-info", "--sd-api-options", R"({"serialize":"false"})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs cookie_headers{ "Hermit.exe", "sd-api", "gradio-info", "--sd-api-headers",
        R"({"Cookie":"access-token-unsecure=test-cookie"})" };
    hermit::Config cookie_cfg;
    EXPECT_EQ(hermit::command_line::Parse(cookie_headers.argc(), cookie_headers.argv(), cookie_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cookie_cfg.sd.api_headers, R"({"Cookie":"access-token-unsecure=test-cookie"})");
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_queue_status)
{
    CommandLineArgs args{ "Hermit.exe", "sd-api", "gradio-queue-status", "--sd-api-gradio-path-prefix", "/webui/" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.sd.api_action, "gradio-queue-status");
    EXPECT_EQ(cfg.sd.api_gradio_path_prefix, "/webui/");

    CommandLineArgs invalid_options{ "Hermit.exe", "sd-api", "gradio-queue-status", "--sd-api-options", R"({})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs authenticated_status{ "Hermit.exe", "sd-api", "gradio-queue-status", "--sd-api-headers",
        R"({"Cookie":"access-token-unsecure=test-cookie"})" };
    hermit::Config authenticated_cfg;
    EXPECT_EQ(hermit::command_line::Parse(authenticated_status.argc(), authenticated_status.argv(), authenticated_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(authenticated_cfg.sd.api_headers, R"({"Cookie":"access-token-unsecure=test-cookie"})");
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_startup_events)
{
    CommandLineArgs args{ "Hermit.exe", "sd-api", "gradio-startup-events", "--sd-api-gradio-path-prefix", "/webui/",
        "--sd-api-headers", R"({"Cookie":"access-token-unsecure=test-cookie"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.sd.api_action, "gradio-startup-events");
    EXPECT_EQ(cfg.sd.api_gradio_path_prefix, "/webui/");
    EXPECT_EQ(cfg.sd.api_headers, R"({"Cookie":"access-token-unsecure=test-cookie"})");

    CommandLineArgs invalid_options{ "Hermit.exe", "sd-api", "gradio-startup-events", "--sd-api-options", "{}" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_gradio_reset)
{
    CommandLineArgs args{ "Hermit.exe", "sd-api", "gradio-reset", "--sd-api-method", "POST", "--sd-api-options",
        R"({"session_hash":"shared-session","fn_index":3})", "--sd-api-gradio-path-prefix", "/webui" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi);
    EXPECT_EQ(cfg.sd.api_action, "gradio-reset");
    EXPECT_EQ(cfg.sd.api_gradio_path_prefix, "/webui");

    CommandLineArgs invalid_options{ "Hermit.exe", "sd-api", "gradio-reset", "--sd-api-options",
        R"({"session_hash":"shared-session","fn_index":-1})" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_options.argc(), invalid_options.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs invalid_method{ "Hermit.exe", "sd-api", "gradio-reset", "--sd-api-method", "PUT",
        "--sd-api-options", R"({"session_hash":"shared-session","fn_index":3})" };
    hermit::Config invalid_method_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method.argc(), invalid_method.argv(), invalid_method_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_stable_diffusion_response_header_output)
{
    CommandLineArgs request{ "Hermit.exe", "sd-api", "request", "--sd-api-path", "/login",
        "--sd-api-show-response-headers" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(request.argc(), request.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.sd.api_show_response_headers);

    CommandLineArgs invalid_action{ "Hermit.exe", "sd-api", "gradio-info", "--sd-api-show-response-headers" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_action.argc(), invalid_action.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_generic_llm_backend_api_request)
{
    CommandLineArgs lmstudio{ "Hermit.exe", "backend-api", "request", "--backend", "lmstudio",
        "--llm-api-method", "POST", "--llm-api-path", "/v1/responses", "--llm-api-options", R"({"input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio.argc(), lmstudio.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(cfg.llm.port, "1234");
    EXPECT_EQ(cfg.llm.api_path, "/v1/responses");
    CommandLineArgs style_bert_vits2{ "Hermit.exe", "backend-api", "request", "--backend", "sb",
        "--sb-host", "speech-host", "--sb-port", "5100", "--llm-api-path", "/openapi.json" };
    hermit::Config style_bert_vits2_cfg;
    EXPECT_EQ(hermit::command_line::Parse(style_bert_vits2.argc(), style_bert_vits2.argv(), style_bert_vits2_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(style_bert_vits2_cfg.llm.backend_name, "sb");
    EXPECT_EQ(style_bert_vits2_cfg.llm.host, "speech-host");
    EXPECT_EQ(style_bert_vits2_cfg.llm.port, "5100");
    EXPECT_EQ(style_bert_vits2_cfg.llm.api_path, "/openapi.json");
    CommandLineArgs style_bert_vits2_override{ "Hermit.exe", "backend-api", "request", "--backend", "sb",
        "--sb-host", "speech-host", "--sb-port", "5100", "--llm-host", "explicit-host", "--llm-port", "5200" };
    hermit::Config style_bert_vits2_override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(style_bert_vits2_override.argc(), style_bert_vits2_override.argv(), style_bert_vits2_override_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(style_bert_vits2_override_cfg.llm.host, "explicit-host");
    EXPECT_EQ(style_bert_vits2_override_cfg.llm.port, "5200");
    CommandLineArgs llama_cors_proxy{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp",
        "--llm-api-method", "GET", "--llm-api-path", "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp",
        "--llm-api-headers", R"({"X-Llama-Server-Proxy-Header-Authorization":"Bearer remote-token"})" };
    hermit::Config llama_cors_proxy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_cors_proxy.argc(), llama_cors_proxy.argv(), llama_cors_proxy_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cors_proxy_cfg.llm.api_path, "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp");
    EXPECT_EQ(llama_cors_proxy_cfg.llm.api_headers,
        R"({"X-Llama-Server-Proxy-Header-Authorization":"Bearer remote-token"})");
    CommandLineArgs llama_tool_events{ "Hermit.exe", "backend-api", "stream", "--backend", "llama-cpp",
        "--llm-api-method", "GET", "--llm-api-path", "/tools/tasks/events?conv_ids=chat-1" };
    hermit::Config llama_tool_events_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_tool_events.argc(), llama_tool_events.argv(), llama_tool_events_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_tool_events_cfg.command_mode, hermit::CommandMode::kStreamLlmApi);
    EXPECT_EQ(llama_tool_events_cfg.llm.api_method, "GET");
    EXPECT_EQ(llama_tool_events_cfg.llm.api_path, "/tools/tasks/events?conv_ids=chat-1");
    CommandLineArgs llama_server_tools{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp",
        "--llm-api-method", "GET", "--llm-api-path", "/tools" };
    hermit::Config llama_server_tools_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama_server_tools.argc(), llama_server_tools.argv(), llama_server_tools_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_server_tools_cfg.llm.port, "9931");
    EXPECT_EQ(llama_server_tools_cfg.llm.api_path, "/tools");
    CommandLineArgs llama{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp" };
    hermit::Config llama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama.argc(), llama.argv(), llama_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cfg.llm.port, "9931");
    CommandLineArgs unsupported{ "Hermit.exe", "backend-api", "request", "--backend", "sd" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs koboldcpp{ "Hermit.exe", "backend-api", "request", "--backend", "kc", "--llm-api-method", "POST",
        "--llm-api-path", "/api/extra/websearch", "--llm-api-options", R"({"q":"local inference"})" };
    hermit::Config koboldcpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp.argc(), koboldcpp.argv(), koboldcpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(koboldcpp_cfg.llm.backend_name, "kc");
    EXPECT_EQ(koboldcpp_cfg.llm.port, "5001");
    EXPECT_EQ(koboldcpp_cfg.llm.api_method, "POST");
    EXPECT_EQ(koboldcpp_cfg.llm.api_path, "/api/extra/websearch");

    CommandLineArgs ollama_codex_proxy{ "Hermit.exe", "backend-api", "request", "--backend", "ollama",
        "--llm-api-method", "POST", "--llm-api-path", "/api/codex/v1/responses",
        "--llm-api-options", R"({"model":"qwen3:8b","input":"hello"})" };
    hermit::Config ollama_codex_proxy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_codex_proxy.argc(), ollama_codex_proxy.argv(), ollama_codex_proxy_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_codex_proxy_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(ollama_codex_proxy_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_codex_proxy_cfg.llm.port, "11434");
    EXPECT_EQ(ollama_codex_proxy_cfg.llm.api_method, "POST");
    EXPECT_EQ(ollama_codex_proxy_cfg.llm.api_path, "/api/codex/v1/responses");

    CommandLineArgs ollama_pprof{ "Hermit.exe", "backend-api", "request", "--backend", "ollama",
        "--llm-api-method", "GET", "--llm-api-path", "/debug/pprof/goroutine?debug=1" };
    hermit::Config ollama_pprof_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ollama_pprof.argc(), ollama_pprof.argv(), ollama_pprof_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(ollama_pprof_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(ollama_pprof_cfg.llm.backend_name, "ollama");
    EXPECT_EQ(ollama_pprof_cfg.llm.api_method, "GET");
    EXPECT_EQ(ollama_pprof_cfg.llm.api_path, "/debug/pprof/goroutine?debug=1");

    CommandLineArgs koboldcpp_legacy{ "Hermit.exe", "backend-api", "request", "--backend", "kc",
        "--llm-api-method", "POST", "--llm-api-path", "/request", "--llm-api-options", R"({"text":"hello","max":32})" };
    hermit::Config koboldcpp_legacy_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_legacy.argc(), koboldcpp_legacy.argv(), koboldcpp_legacy_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_legacy_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(koboldcpp_legacy_cfg.llm.backend_name, "kc");
    EXPECT_EQ(koboldcpp_legacy_cfg.llm.api_method, "POST");
    EXPECT_EQ(koboldcpp_legacy_cfg.llm.api_path, "/request");
    EXPECT_EQ(nlohmann::json::parse(koboldcpp_legacy_cfg.llm.api_options),
        nlohmann::json({ { "text", "hello" }, { "max", 32 } }));

    CommandLineArgs tg_stream{ "Hermit.exe", "backend-api", "stream", "--backend", "tg", "--llm-api-method", "POST",
        "--llm-api-path", "/v1/chat/completions", "--llm-api-options", R"({"model":"loaded","messages":[{"role":"user","content":"hello"}],"stream":true})" };
    hermit::Config tg_stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_stream.argc(), tg_stream.argv(), tg_stream_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_stream_cfg.command_mode, hermit::CommandMode::kStreamLlmApi);
    EXPECT_EQ(tg_stream_cfg.llm.backend_name, "tg");
    EXPECT_EQ(tg_stream_cfg.llm.port, "5000");
}

TEST(ParseCommandLine, configures_koboldcpp_mcp)
{
    const std::string request_body{ R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})" };
    CommandLineArgs args{ "Hermit.exe", "backend-api", "mcp", "--backend", "kc", "--llm-api-options", request_body,
        "--llm-api-key", "server-password" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCallKcMcp);
    EXPECT_EQ(cfg.llm.backend_name, "kc");
    EXPECT_EQ(cfg.llm.port, "5001");
    EXPECT_EQ(cfg.llm.api_method, "POST");
    EXPECT_EQ(cfg.llm.api_path, "/mcp");
    EXPECT_EQ(cfg.llm.api_content_type, "application/json");
    EXPECT_EQ(cfg.llm.api_options, request_body);
    EXPECT_EQ(cfg.llm.api_key, "server-password");

    CommandLineArgs unsupported_backend{ "Hermit.exe", "backend-api", "mcp", "--backend", "vllm", "--llm-api-options", request_body };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_backend.argc(), unsupported_backend.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs overridden_path{ "Hermit.exe", "backend-api", "mcp", "--backend", "kc", "--llm-api-path", "/other",
        "--llm-api-options", request_body };
    hermit::Config overridden_path_cfg;
    EXPECT_EQ(hermit::command_line::Parse(overridden_path.argc(), overridden_path.argv(), overridden_path_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_body{ "Hermit.exe", "backend-api", "mcp", "--backend", "kc" };
    hermit::Config missing_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_body.argc(), missing_body.argv(), missing_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_backend_api_websocket_handshake)
{
    CommandLineArgs args{ "Hermit.exe", "backend-api", "handshake", "--backend", "kc", "--llm-api-path", "/ws" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kLlmApiWebSocketHandshake);
    EXPECT_EQ(cfg.llm.backend_name, "kc");
    EXPECT_EQ(cfg.llm.port, "5001");
    EXPECT_EQ(cfg.llm.api_method, "GET");
    EXPECT_EQ(cfg.llm.api_path, "/ws");

    CommandLineArgs post{ "Hermit.exe", "backend-api", "handshake", "--backend", "kc", "--llm-api-method", "POST" };
    hermit::Config post_cfg;
    EXPECT_EQ(hermit::command_line::Parse(post.argc(), post.argv(), post_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body{ "Hermit.exe", "backend-api", "handshake", "--backend", "kc", "--llm-api-options", "{}" };
    hermit::Config body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body.argc(), body.argv(), body_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_backend_api_websocket_messages)
{
    CommandLineArgs args{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm", "--llm-api-path", "/v1/realtime",
        "--llm-api-ws-receive-count", "3", "--llm-api-ws-send", R"({"type":"session.update","model":"asr"})",
        R"({"type":"input_audio_buffer.commit","final":true})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kLlmApiWebSocket);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.port, "8000");
    EXPECT_EQ(cfg.llm.api_websocket_receive_count, 3);
    ASSERT_EQ(cfg.llm.api_websocket_messages.size(), 2U);

    CommandLineArgs no_receive{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm", "--llm-api-ws-receive-count", "0" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(no_receive.argc(), no_receive.argv(), invalid_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs body{ "Hermit.exe", "backend-api", "websocket", "--backend", "vllm", "--llm-api-options", "{}" };
    hermit::Config body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body.argc(), body.argv(), body_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_queue_and_control_operations)
{
        for (const std::string& action : std::vector<std::string>{ "request", "queue", "queue-update", "history", "history-item", "history-update", "interrupt", "free", "events", "websocket", "object-info", "models", "models-folder", "embeddings", "extensions", "features", "upload-image", "upload-mask", "asset-upload", "view", "view-metadata", "system-stats", "default-workflow", "prompt-status", "workflow-templates", "i18n", "web-ui", "template-file", "users", "user-create", "userdata-list", "userdata-list-v2", "userdata-get", "userdata-put", "userdata-delete", "userdata-move", "jobs", "job", "job-cancel", "jobs-cancel" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "comfy", action };
        if (action == "request")
        {
            arguments.emplace_back("--cu-api-path");
            arguments.emplace_back("/api/assets");
        }
        else if (action == "websocket")
        {
            arguments.emplace_back("--cu-api-path");
            arguments.emplace_back("/api/agent/events");
            arguments.emplace_back("--cu-api-ws-receive-count");
            arguments.emplace_back("2");
            arguments.emplace_back("--cu-api-ws-token");
            arguments.emplace_back("agent-secret");
            arguments.emplace_back("--cu-api-ws-send");
            arguments.emplace_back(R"({"type":"ping"})");
        }
        else if (action == "queue-update")
        {
            arguments.emplace_back("--cu-api-options");
            arguments.emplace_back(R"({"clear":true})");
        }
        else if (action == "history")
        {
            arguments.emplace_back("--cu-api-options");
            arguments.emplace_back(R"({"max_items":5})");
        }
        else if (action == "history-item" || action == "job" || action == "job-cancel")
        {
            arguments.emplace_back("--cu-prompt-id");
            arguments.emplace_back("prompt-1");
        }
        else if (action == "history-update")
        {
            arguments.emplace_back("--cu-api-options");
            arguments.emplace_back(R"({"clear":true})");
        }
        else if (action == "jobs")
        {
            arguments.emplace_back("--cu-api-options");
            arguments.emplace_back(R"({"limit":5,"status":"pending"})");
        }
        else if (action == "jobs-cancel")
        {
            arguments.emplace_back("--cu-api-options");
            arguments.emplace_back(R"({"job_ids":["job-1"]})");
        }
        else if (action == "user-create")
        {
            arguments.emplace_back("--cu-api-options");
            arguments.emplace_back(R"({"username":"Test User"})");
        }
        else if (action == "userdata-list")
        {
            arguments.emplace_back("--cu-api-options");
            arguments.emplace_back(R"({"dir":"settings"})");
        }
        else if (action == "userdata-list-v2")
        {
            arguments.emplace_back("--cu-api-options");
            arguments.emplace_back(R"({"path":"settings"})");
        }
        else if (action == "userdata-get" || action == "userdata-delete" || action == "userdata-put" || action == "userdata-move")
        {
            arguments.emplace_back("--cu-userdata-path");
            arguments.emplace_back("settings/config.json");
            if (action == "userdata-put")
            {
                arguments.emplace_back("--cu-upload-file");
                arguments.emplace_back("config.json");
            }
            if (action == "userdata-move")
            {
                arguments.emplace_back("--cu-userdata-destination");
                arguments.emplace_back("settings/archive.json");
            }
        }
        else if (action == "events")
        {
            arguments.emplace_back("--cu-client-id");
            arguments.emplace_back("client-1");
            arguments.emplace_back("--cu-event-count");
            arguments.emplace_back("2");
        }
        else if (action == "object-info")
        {
            arguments.emplace_back("--cu-node-class");
            arguments.emplace_back("LoadImage");
        }
        else if (action == "models-folder")
        {
            arguments.emplace_back("--cu-model-folder");
            arguments.emplace_back("checkpoints");
        }
        else if (action == "template-file")
        {
            arguments.emplace_back("--cu-template-path");
            arguments.emplace_back("example-node/example_workflows/example.json");
        }
        else if (action == "view")
        {
            arguments.emplace_back("--cu-api-options");
            arguments.emplace_back(R"({"filename":"image one.png","type":"output"})");
        }
        else if (action == "view-metadata")
        {
            arguments.emplace_back("--cu-metadata-folder");
            arguments.emplace_back("checkpoints");
            arguments.emplace_back("--cu-api-options");
            arguments.emplace_back(R"({"filename":"model.safetensors"})");
        }
        else if (action == "upload-image" || action == "upload-mask" || action == "asset-upload")
        {
            arguments.emplace_back("--cu-upload-file");
            arguments.emplace_back("images/input.png");
            if (action == "upload-mask")
            {
                arguments.emplace_back("--cu-api-options");
                arguments.emplace_back(R"({"original_ref":{"filename":"input.png"}})");
            }
        }
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageComfyuiApi) << action;
        EXPECT_EQ(cfg.cu.api_action, action) << action;
        EXPECT_EQ(cfg.cu.host, "localhost");
        EXPECT_EQ(cfg.cu.port, "8188");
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
        if (action == "view-metadata") EXPECT_EQ(cfg.cu.api_metadata_folder, "checkpoints");
        if (action == "upload-image" || action == "upload-mask") EXPECT_EQ(cfg.cu.upload_file, "images/input.png");
    }

    CommandLineArgs hash_upload_args{ "Hermit.exe", "comfy", "asset-upload", "--cu-api-options",
        R"({"hash":"blake3:0000000000000000000000000000000000000000000000000000000000000000","tags":["output"]})" };
    hermit::Config hash_upload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(hash_upload_args.argc(), hash_upload_args.argv(), hash_upload_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(hash_upload_cfg.cu.api_action, "asset-upload");
    EXPECT_TRUE(hash_upload_cfg.cu.upload_file.empty());
    EXPECT_EQ(hash_upload_cfg.cu.api_options, R"({"hash":"blake3:0000000000000000000000000000000000000000000000000000000000000000","tags":["output"]})");

    CommandLineArgs missing_asset_hash_args{ "Hermit.exe", "comfy", "asset-upload", "--cu-api-options", "{}" };
    hermit::Config missing_asset_hash_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_asset_hash_args.argc(), missing_asset_hash_args.argv(), missing_asset_hash_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs missing_asset_input_args{ "Hermit.exe", "comfy", "asset-upload" };
    hermit::Config missing_asset_input_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_asset_input_args.argc(), missing_asset_input_args.argv(), missing_asset_input_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs api_prefix_args{ "Hermit.exe", "comfy", "system-stats", "--cu-api-prefix", "api" };
    hermit::Config api_prefix_cfg;
    EXPECT_EQ(hermit::command_line::Parse(api_prefix_args.argc(), api_prefix_args.argv(), api_prefix_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(api_prefix_cfg.cu.api_prefix, "api");

    EXPECT_EQ(api_prefix_cfg.cu.api_action, "system-stats");

    CommandLineArgs request_args{ "Hermit.exe", "comfy", "request", "--cu-api-method", "POST", "--cu-api-path",
        "/api/assets", "--cu-api-options", R"({"name":"example"})", "--cu-api-content-type", "application/json",
        "--cu-api-headers", R"({"X-Client":"test"})", "--cu-api-raw-response" };
    hermit::Config request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(request_args.argc(), request_args.argv(), request_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(request_cfg.cu.api_method, "POST");
    EXPECT_EQ(request_cfg.cu.api_path, "/api/assets");
    EXPECT_EQ(request_cfg.cu.api_options, R"({"name":"example"})");
    EXPECT_EQ(request_cfg.cu.api_headers, R"({"X-Client":"test"})");
    EXPECT_TRUE(request_cfg.cu.api_raw_response);

    CommandLineArgs invalid_request_args{ "Hermit.exe", "comfy", "request", "--cu-api-method", "TRACE", "--cu-api-path", "/api/assets" };
    hermit::Config invalid_request_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_request_args.argc(), invalid_request_args.argv(), invalid_request_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs ambiguous_body_args{ "Hermit.exe", "comfy", "request", "--cu-api-path", "/api/assets",
        "--cu-api-options", "{}", "--cu-api-body-file", "body.bin" };
    hermit::Config ambiguous_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ambiguous_body_args.argc(), ambiguous_body_args.argv(), ambiguous_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs websocket_missing_count{ "Hermit.exe", "comfy", "websocket", "--cu-api-path", "/api/agent/events" };
    hermit::Config websocket_missing_count_cfg;
    EXPECT_EQ(hermit::command_line::Parse(websocket_missing_count.argc(), websocket_missing_count.argv(), websocket_missing_count_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs websocket_body{ "Hermit.exe", "comfy", "websocket", "--cu-api-path", "/api/agent/events",
        "--cu-api-ws-receive-count", "1", "--cu-api-options", "{}" };
    hermit::Config websocket_body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(websocket_body.argc(), websocket_body.argv(), websocket_body_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs invalid_prefix_args{ "Hermit.exe", "comfy", "system-stats", "--cu-api-prefix", "v2" };
    hermit::Config invalid_prefix_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_prefix_args.argc(), invalid_prefix_args.argv(), invalid_prefix_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_embedding_routes_for_local_llm_backends)
{
    const std::vector<std::tuple<std::string, std::string, std::string>> backends
    {
        { "lmstudio", "1234", "/v1/embeddings" },
        { "llama-cpp", "9931", "/v1/embeddings" },
        { "vllm", "8000", "/v1/embeddings" },
        { "ollama", "11434", "/api/embed" }
    };

    for (const auto& [name, port, target] : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", name, "--llm-model", "embed-model", "--llm-prompt", "text" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << name;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateEmbeddings) << name;
        EXPECT_EQ(cfg.llm.backend_name, name) << name;
        EXPECT_EQ(cfg.llm.port, port) << name;
        EXPECT_EQ(cfg.llm.embedding_target, target) << name;
    }

    CommandLineArgs override_args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--llm-model", "embed-model", "--llm-embedding-target", "/custom/embed" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.llm.embedding_target, "/custom/embed");

    CommandLineArgs openai_ollama_args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--llm-model", "embed-model",
        "--llm-embedding-target", "/v1/embeddings" };
    hermit::Config openai_ollama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(openai_ollama_args.argc(), openai_ollama_args.argv(), openai_ollama_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(openai_ollama_cfg.llm.embedding_target, "/v1/embeddings");

    CommandLineArgs lmstudio_rest_v0_args{ "Hermit.exe", "embeddings", "create", "--backend", "lmstudio", "--llm-model", "embed-model",
        "--llm-prompt", "text", "--llm-embedding-target", "/api/v0/embeddings" };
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

    CommandLineArgs unsupported_backend{ "Hermit.exe", "embeddings", "create", "--backend", "sd", "--llm-model", "embed-model" };
    hermit::Config unsupported_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_backend.argc(), unsupported_backend.argv(), unsupported_backend_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, accepts_multiple_embedding_inputs_and_json_options)
{
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--llm-model", "embeddinggemma",
        "--llm-embedding-input", "first", "second", "--llm-embedding-options", R"({"truncate":false,"dimensions":256})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.llm.embedding_inputs, (std::vector<std::string>{ "first", "second" }));
    EXPECT_EQ(cfg.llm.embedding_options, R"({"truncate":false,"dimensions":256})");
}

TEST(ParseCommandLine, configures_llama_cpp_tokenize_and_detokenize)
{
    CommandLineArgs encode_args{ "Hermit.exe", "Tokenize", "encode", "--backend", "llama-cpp", "--llm-prompt", "hello",
        "--llm-tokenize-options", R"({"with_pieces":true})" };
    hermit::Config encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(encode_args.argc(), encode_args.argv(), encode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(encode_cfg.command_mode, hermit::CommandMode::kTokenize);
    EXPECT_EQ(encode_cfg.llm.port, "9931");
    EXPECT_EQ(encode_cfg.llm.tokenize_target, "/tokenize");

    CommandLineArgs decode_args{ "Hermit.exe", "Tokenize", "decode", "--backend", "llama-cpp", "--llm-token-ids", "5", "6" };
    hermit::Config decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(decode_args.argc(), decode_args.argv(), decode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(decode_cfg.command_mode, hermit::CommandMode::kDetokenize);
    EXPECT_EQ(decode_cfg.llm.detokenize_target, "/detokenize");
    EXPECT_EQ(decode_cfg.llm.token_ids, (std::vector<int>{ 5, 6 }));

    CommandLineArgs tg_encode_args{ "Hermit.exe", "Tokenize", "encode", "--backend", "tg", "--llm-prompt", "hello" };
    hermit::Config tg_encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_encode_args.argc(), tg_encode_args.argv(), tg_encode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_encode_cfg.llm.port, "5000");
    EXPECT_EQ(tg_encode_cfg.llm.backend_name, "tg");
    EXPECT_EQ(tg_encode_cfg.command_mode, hermit::CommandMode::kTokenize);

    CommandLineArgs tg_decode_args{ "Hermit.exe", "Tokenize", "decode", "--backend", "tg", "--llm-token-ids", "5", "6" };
    hermit::Config tg_decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_decode_args.argc(), tg_decode_args.argv(), tg_decode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_decode_cfg.llm.port, "5000");
    EXPECT_EQ(tg_decode_cfg.llm.backend_name, "tg");
    EXPECT_EQ(tg_decode_cfg.command_mode, hermit::CommandMode::kDetokenize);

    CommandLineArgs kc_encode_args{ "Hermit.exe", "Tokenize", "encode", "--backend", "kc", "--llm-prompt", "hello" };
    hermit::Config kc_encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_encode_args.argc(), kc_encode_args.argv(), kc_encode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(kc_encode_cfg.command_mode, hermit::CommandMode::kTokenize);
    EXPECT_EQ(kc_encode_cfg.llm.port, "5001");
    EXPECT_EQ(kc_encode_cfg.llm.tokenize_target, "/api/extra/Tokenize");

    CommandLineArgs kc_decode_args{ "Hermit.exe", "Tokenize", "decode", "--backend", "kc", "--llm-token-ids", "3", "4" };
    hermit::Config kc_decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_decode_args.argc(), kc_decode_args.argv(), kc_decode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(kc_decode_cfg.command_mode, hermit::CommandMode::kDetokenize);
    EXPECT_EQ(kc_decode_cfg.llm.detokenize_target, "/api/extra/Detokenize");

    CommandLineArgs vllm_encode_args{ "Hermit.exe", "Tokenize", "encode", "--backend", "vllm", "--llm-model", "served-model",
        "--llm-prompt", "hello", "--llm-tokenize-options", R"({"return_token_strs":true})" };
    hermit::Config vllm_encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_encode_args.argc(), vllm_encode_args.argv(), vllm_encode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_encode_cfg.command_mode, hermit::CommandMode::kTokenize);
    EXPECT_EQ(vllm_encode_cfg.llm.backend_name, "vllm");
    EXPECT_EQ(vllm_encode_cfg.llm.port, "8000");
    EXPECT_EQ(vllm_encode_cfg.llm.tokenize_target, "/tokenize");

    CommandLineArgs vllm_decode_args{ "Hermit.exe", "Tokenize", "decode", "--backend", "vllm", "--llm-model", "served-model",
        "--llm-token-ids", "5", "6" };
    hermit::Config vllm_decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_decode_args.argc(), vllm_decode_args.argv(), vllm_decode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_decode_cfg.command_mode, hermit::CommandMode::kDetokenize);
    EXPECT_EQ(vllm_decode_cfg.llm.detokenize_target, "/detokenize");
    EXPECT_EQ(vllm_decode_cfg.llm.token_ids, (std::vector<int>{ 5, 6 }));

    CommandLineArgs grammar_args{ "Hermit.exe", "grammar", "convert", "--backend", "kc", "--llm-json-to-grammar-options",
        R"({"schema":{"type":"object"}})" };
    hermit::Config grammar_cfg;
    EXPECT_EQ(hermit::command_line::Parse(grammar_args.argc(), grammar_args.argv(), grammar_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(grammar_cfg.command_mode, hermit::CommandMode::kConvertKcJsonToGrammar);
    EXPECT_EQ(grammar_cfg.llm.port, "5001");

    CommandLineArgs unsupported_args{ "Hermit.exe", "Tokenize", "encode", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, explicitly_enables_exec_macro_process_launch)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "tg", "--security-allow-process-exec" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.allow_process_exec);
}

TEST(ParseCommandLine, configures_sb_audio_file_retrieval_route)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "sb", "--sb-audio-path", "D:\\models\\generated.wav",
        "--sb-audio-target", "/tools/GetAudio", "--sb-output-file", "copy.wav" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSb);
    EXPECT_EQ(cfg.sb.audio_path, "D:\\models\\generated.wav");
    EXPECT_EQ(cfg.sb.audio_target, "/tools/GetAudio");
    EXPECT_EQ(cfg.sb.output_file, "copy.wav");
}

TEST(ParseCommandLine, configures_sb_voice_text_decoding_encoding)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "sb", "--sb-encoding", "utf-8" };
    hermit::Config cfg{};
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSb);
    EXPECT_EQ(cfg.sb.encoding, "utf-8");
}

TEST(ParseCommandLine, applies_backend_options)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "sd", "--sd-mode", "img2img", "--sd-steps", "40", "--sb-language", "JP", "--cu-port", "9000", "--kc-bypass-eos" };
    hermit::Config cfg;
    const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };

    EXPECT_EQ(result, hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kSd);
    EXPECT_EQ(cfg.sd.mode, hermit::SdMode::kImg2img);
    EXPECT_EQ(cfg.sd.common.steps, 40);
    EXPECT_EQ(cfg.sb.language, "JP");
    EXPECT_EQ(cfg.cu.port, "9000");
    EXPECT_TRUE(cfg.kc.common.bypass_eos);
    EXPECT_TRUE(cfg.kc.common.trim_stop);
}

TEST(ParseCommandLine, backend_option_names_use_kebab_case)
{
    CommandLineArgs kc_args{ "Hermit.exe", "generate", "--backend", "kc", "--kc-dynatemp-range", "0.5" };
    hermit::Config kc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_args.argc(), kc_args.argv(), kc_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.dynatemp_range, 0.5);

    CommandLineArgs old_kc_args{ "Hermit.exe", "generate", "--backend", "kc", "--kc-dynatemp_range", "0.5" };
    hermit::Config old_kc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(old_kc_args.argc(), old_kc_args.argv(), old_kc_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs sd_args{ "Hermit.exe", "generate", "--backend", "sd", "--sd-batch-size", "2" };
    hermit::Config sd_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sd_args.argc(), sd_args.argv(), sd_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sd_cfg.sd.common.batch_size, 2);

    CommandLineArgs old_sd_args{ "Hermit.exe", "generate", "--backend", "sd", "--sd-batch_size", "2" };
    hermit::Config old_sd_cfg;
    EXPECT_EQ(hermit::command_line::Parse(old_sd_args.argc(), old_sd_args.argv(), old_sd_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, separates_sd_common_and_img2img_seed_resize_options)
{
    CommandLineArgs args
    {
        "Hermit.exe", "generate", "--backend", "sd",
        "--sd-seed-resize-from-h", "512",
        "--sd-seed-resize-from-w", "768",
        "--sd-img2img-seed-resize-from-h", "640",
        "--sd-img2img-seed-resize-from-w", "896"
    };
    hermit::Config cfg;
    const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };

    EXPECT_EQ(result, hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.sd.common.seed_resize_from_h, 512);
    EXPECT_EQ(cfg.sd.common.seed_resize_from_w, 768);
    EXPECT_EQ(cfg.sd.img2img.seed_resize_from_h, 640);
    EXPECT_EQ(cfg.sd.img2img.seed_resize_from_w, 896);
}

TEST(ParseCommandLine, accepts_sd_generation_options)
{
    CommandLineArgs args
    {
        "Hermit.exe", "generate", "--backend", "sd",
        "--sd-generation-options", R"({"custom_extension_field":true})"
    };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.sd.generation_options, R"({"custom_extension_field":true})");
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
        CommandLineArgs args{ "Hermit.exe", "server", "start" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateProcess);
    }
    {
        CommandLineArgs args{ "Hermit.exe", "server", "stop" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTerminateProcess);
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
        std::vector<std::string>{ "Hermit.exe", "--mode", "tg" }
    })
    {
        CommandLineArgs args{ values };
        const ScopedOstreamRedirect cerr{ boost::nowide::cerr };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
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
    std::istringstream config_stream{ "backend=kc\nllm-mode=chat-completions\nllm-host=config.example\nllm-max-completion-iterations=7\n" };

    hermit::command_line::ParseConfigStream(options, config_stream, variables);
    boost::program_options::notify(variables);

    EXPECT_EQ(variables.at("backend").as<std::string>(), "kc");
    EXPECT_EQ(cfg.llm.mode, hermit::LlmMode::kChatCompletions);
    EXPECT_EQ(cfg.llm.host, "config.example");
    EXPECT_EQ(cfg.llm.max_completion_iterations, 7);
    EXPECT_EQ(variables.at("backend").as<std::string>(), "kc");
}

TEST(command_line, rejects_dotted_option_names)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "tg", "--llm.api-options", "{}" };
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
    CommandLineArgs arguments{ "Hermit.exe", "generate", "--backend=tg", "--llm-host=cli.example" };
    hermit::command_line::ParseCommandLine(options, arguments.argc(), arguments.argv(), variables);
    std::istringstream config_stream{ "backend=kc\nllm-host=config.example\n" };

    hermit::command_line::ParseConfigStream(options, config_stream, variables);
    boost::program_options::notify(variables);

    EXPECT_EQ(variables.at("backend").as<std::string>(), "tg");
    EXPECT_EQ(cfg.llm.host, "cli.example");
}

TEST(command_line, rejects_invalid_llm_mode_from_config_stream)
{
    hermit::Config cfg;
    const boost::program_options::options_description options{ hermit::command_line::MakeOptionsDescription(cfg) };
    boost::program_options::variables_map variables;
    std::istringstream config_stream{ "llm-mode=unknown\n" };
    hermit::command_line::ParseConfigStream(options, config_stream, variables);

    EXPECT_THROW(boost::program_options::notify(variables), hermit::CommandLineException);
}

TEST(command_mode, string_conversion)
{
    EXPECT_EQ(hermit::StringToCommandMode("tg"), hermit::CommandMode::kTg);
    EXPECT_EQ(hermit::StringToCommandMode("kc"), hermit::CommandMode::kKc);
    EXPECT_EQ(hermit::StringToCommandMode("cu"), hermit::CommandMode::kCu);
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
    cfg.sd.mode = hermit::SdMode::kImg2img;
    cfg.sd.host = "localhost";
    cfg.sd.port = "7860";
    cfg.sd.img2img.target = "/sdapi/v1/img2img";
    cfg.base_path = "runtime-images";
    cfg.sd.common.prompt = "runtime prompt";
    cfg.sd.common.negative_prompt = "runtime negative";
    cfg.sd.img2img.init_images = { "init.png" };
    cfg.sd.output_file = "result.png";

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
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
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
    cfg.sd.mode = hermit::SdMode::kTxt2img;
    cfg.sd.host = "localhost";
    cfg.sd.port = "7860";
    cfg.sd.txt2img.target = "/txt2img";
    cfg.sd.common.prompt = "runtime prompt";
    cfg.sd.common.negative_prompt = "runtime negative";
    cfg.sd.output_file = "result.png";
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
    cfg.llm.host = "127.0.0.1";
    cfg.llm.port = server.port();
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
    const nlohmann::json body{ nlohmann::json::parse(received_body) };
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
    cfg.sd.mode = hermit::SdMode::kTxt2img;
    cfg.sd.host = "127.0.0.1";
    cfg.sd.port = server.port();
    cfg.sd.txt2img.target = "/txt2img";
    cfg.sd.common.prompt = "loopback prompt";
    cfg.sd.common.negative_prompt = "loopback negative";
    cfg.sd.output_file = "result.png";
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
        response.body() = "speech-bytes";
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
    EXPECT_EQ(hermit::filesystem::ReadFileToString(base_path / "result.wav", std::ios::binary), "speech-bytes");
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
        return hermit::public_api::HttpResponseData{ 200, "audio-bytes" };
    } };

    hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{});

    EXPECT_EQ(written_path, std::filesystem::path{ "runtime-audio/speech.wav" });
    EXPECT_EQ(written_data, "audio-bytes");
    EXPECT_EQ(written_mode, std::ios::binary);
}

TEST(runtime, propagates_sb_binary_writer_failure)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kSb;
    cfg.base_path = "runtime-sb-writer-failure";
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
        return hermit::public_api::HttpResponseData{ 200, "audio-bytes" };
    } };

    EXPECT_THROW(hermit::GenerateAndOutput(cfg, writer, executor, hermit::filesystem::FileReader{}), std::runtime_error);
}

TEST(runtime, generate_and_output_injects_llm_http_and_file_boundaries)
{
    hermit::Config cfg;
    cfg.command_mode = hermit::CommandMode::kTg;
    cfg.llm.mode = hermit::LlmMode::kChatCompletions;
    cfg.llm.backend = &cfg.tg;
    cfg.llm.host = "localhost";
    cfg.llm.port = "8080";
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
        const nlohmann::json body{ nlohmann::json::parse(request.body) };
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
    cfg.llm.host = "localhost";
    cfg.llm.port = "8080";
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
    cfg.llm.host = "localhost";
    cfg.llm.port = "8080";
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
            const nlohmann::json body{ nlohmann::json::parse(request.body) };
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
    cfg.llm.host = "localhost";
    cfg.llm.port = "8080";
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
    cfg.llm.host = "localhost";
    cfg.llm.port = "8080";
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
    EXPECT_EQ(hermit::StringToSdMode("txt2img"), hermit::SdMode::kTxt2img);
    EXPECT_EQ(hermit::StringToSdMode("img2img"), hermit::SdMode::kImg2img);
    EXPECT_THROW(hermit::StringToLlmMode("invalid"), std::exception);
    EXPECT_THROW(hermit::StringToSdMode("invalid"), std::exception);
}

TEST(core, resolves_backend_request_targets)
{
    hermit::Config cfg;
    cfg.llm.completions_target = "/v1/completions";
    cfg.llm.chat_completions_target = "/v1/chat/completions";
    cfg.sd.txt2img.target = "/sdapi/v1/txt2img";
    cfg.sd.img2img.target = "/sdapi/v1/img2img";

    EXPECT_EQ(hermit::LlmModeToTarget(hermit::LlmMode::kCompletions, cfg), "/v1/completions");
    EXPECT_EQ(hermit::LlmModeToTarget(hermit::LlmMode::kChatCompletions, cfg), "/v1/chat/completions");
    EXPECT_EQ(hermit::SdModeToTarget(hermit::SdMode::kTxt2img, cfg), "/sdapi/v1/txt2img");
    EXPECT_EQ(hermit::SdModeToTarget(hermit::SdMode::kImg2img, cfg), "/sdapi/v1/img2img");
}


