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
        using handler_type = std::function<Response(const Request&)>;

        explicit LoopbackHttpServer(handler_type handler)
            : acceptor_{ context_, boost::asio::ip::tcp::endpoint{ boost::asio::ip::address_v4::loopback(), 0 } },
              port_{ acceptor_.local_endpoint().port() }, handler_{ std::move(handler) }
        {
            acceptor_.non_blocking(true);
            thread_ = std::thread{ [this] { serve(); } };
        }

        ~LoopbackHttpServer()
        {
            stop_requested_ = true;
            if (thread_.joinable()) thread_.join();
        }

        LoopbackHttpServer(const LoopbackHttpServer&) = delete;
        LoopbackHttpServer& operator=(const LoopbackHttpServer&) = delete;

        std::string port() const { return std::to_string(port_); }

        void finish()
        {
            stop_requested_ = true;
            if (thread_.joinable()) thread_.join();
            if (error_) std::rethrow_exception(error_);
        }

    private:
        void serve() noexcept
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
        handler_type handler_;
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
    commandline_args args{ "Hermit.exe", "--logging-console" };
    hermit::Config cfg;
    boost::program_options::options_description od{ hermit::command_line::MakeOptionsDescription(cfg) };
    boost::program_options::variables_map vm;
    hermit::command_line::ParseCommandLine(od, args.argc(), args.argv(), vm);
    boost::program_options::notify(vm);
    EXPECT_EQ(cfg.verbose, true);
}

TEST(ParseCommandLine, applies_common_defaults_and_values)
{
    commandline_args args{ "Hermit.exe", "generate", "--backend", "kc", "--iteration-count", "3", "--network-connect-timeout", "5", "--path-base", "data" };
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

TEST(ParseCommandLine, configures_new_local_llm_backends)
{
    const std::vector<std::pair<std::string, std::string>> backends
    {
        { "lmstudio", "1234" },
        { "llama-cpp", "8080" },
        { "vllm", "8000" }
    };

    for (const auto& [name, port] : backends)
    {
        commandline_args args{ "Hermit.exe", "generate", "--backend", name, "--llm-model", "served-model" };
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

    commandline_args lmstudio_rest_v0_args{ "Hermit.exe", "generate", "--backend", "lmstudio", "--llm-model", "served-model",
        "--llm-mode", "chat-completions", "--llm-chat-completions-target", "/api/v0/chat/completions" };
    hermit::Config lmstudio_rest_v0_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_rest_v0_args.argc(), lmstudio_rest_v0_args.argv(), lmstudio_rest_v0_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lmstudio_rest_v0_cfg.llm.chat_completions_target, "/api/v0/chat/completions");

    commandline_args lmstudio_rest_v0_completions_args{ "Hermit.exe", "generate", "--backend", "lmstudio", "--llm-model", "served-model",
        "--llm-mode", "completions", "--llm-completions-target", "/api/v0/completions" };
    hermit::Config lmstudio_rest_v0_completions_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_rest_v0_completions_args.argc(), lmstudio_rest_v0_completions_args.argv(), lmstudio_rest_v0_completions_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lmstudio_rest_v0_completions_cfg.llm.completions_target, "/api/v0/completions");

    commandline_args ollama_args{ "Hermit.exe", "generate", "--backend", "ollama", "--llm-model", "llama3.2" };
    hermit::Config ollama;
    EXPECT_EQ(hermit::command_line::Parse(ollama_args.argc(), ollama_args.argv(), ollama), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(ollama.kc.ollama_compatible);
    EXPECT_EQ(ollama.llm.backend, &ollama.kc);
    EXPECT_EQ(ollama.llm.port, "11434");
    EXPECT_EQ(ollama.kc.model, "llama3.2");
    EXPECT_EQ(ollama.llm.completions_target, "/api/generate");
    EXPECT_EQ(ollama.llm.chat_completions_target, "/api/chat");
    EXPECT_EQ(ollama.llm.token_count_target, "/api/generate");
}

TEST(ParseCommandLine, configures_tg_internal_token_count_endpoint)
{
    commandline_args args{ "Hermit.exe", "generate", "--backend", "tg" };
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
        { "llama-cpp", "8080", "/v1/models" },
        { "vllm", "8000", "/v1/models" },
        { "ollama", "11434", "/api/tags" },
        { "tg", "5000", "/v1/internal/model/list" }
    };

    for (const auto& [name, port, target] : backends)
    {
        commandline_args args{ "Hermit.exe", "models", "list", "--backend", name };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << name;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListModels) << name;
        EXPECT_EQ(cfg.llm.backend_name, name) << name;
        EXPECT_EQ(cfg.llm.port, port) << name;
        EXPECT_EQ(cfg.llm.models_target, target) << name;
    }

    commandline_args override_args{ "Hermit.exe", "models", "list", "--backend", "ollama", "--llm-port", "12000", "--llm-models-target", "/custom/tags" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.llm.port, "12000");
    EXPECT_EQ(override_cfg.llm.models_target, "/custom/tags");

    commandline_args tg_args{ "Hermit.exe", "models", "list", "--backend", "tg", "--llm-admin-key", "admin-token" };
    hermit::Config tg_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_args.argc(), tg_args.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_cfg.llm.admin_api_key, "admin-token");
}

TEST(ParseCommandLine, configures_lmstudio_legacy_rest_v0_model_info)
{
    commandline_args args{ "Hermit.exe", "models", "show", "--backend", "lmstudio", "--llm-model", "publisher/model" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kShowModel);
    EXPECT_EQ(cfg.llm.backend_name, "lmstudio");
    EXPECT_EQ(cfg.llm.model, "publisher/model");
    EXPECT_EQ(cfg.llm.port, "1234");

    commandline_args missing_model{ "Hermit.exe", "models", "show", "--backend", "lmstudio" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_textgen_openai_model_list)
{
    commandline_args args{ "Hermit.exe", "models", "openai-list", "--backend", "tg", "--llm-api-key", "api-token" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.llm.port, "5000");
    EXPECT_EQ(cfg.llm.api_key, "api-token");
}

TEST(ParseCommandLine, configures_lmstudio_openai_model_list)
{
    commandline_args args{ "Hermit.exe", "models", "openai-list", "--backend", "lmstudio", "--llm-api-key", "api-token" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kListOpenAiModels);
    EXPECT_EQ(cfg.llm.backend_name, "lmstudio");
    EXPECT_EQ(cfg.llm.port, "1234");
    EXPECT_EQ(cfg.llm.api_key, "api-token");
}

TEST(ParseCommandLine, configures_textgen_embeddings)
{
    commandline_args args{ "Hermit.exe", "embeddings", "create", "--backend", "tg" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateEmbeddings);
    EXPECT_EQ(cfg.llm.port, "5000");
    EXPECT_EQ(cfg.llm.embedding_target, "/v1/embeddings");
}

TEST(ParseCommandLine, configures_ollama_model_details_and_running_models)
{
    commandline_args show_args{ "Hermit.exe", "models", "show", "--backend", "ollama", "--llm-model", "gemma4",
        "--llm-model-info-options", R"({"verbose":true})" };
    hermit::Config show_cfg;
    EXPECT_EQ(hermit::command_line::Parse(show_args.argc(), show_args.argv(), show_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(show_cfg.command_mode, hermit::CommandMode::kShowModel);
    EXPECT_EQ(show_cfg.llm.port, "11434");
    EXPECT_EQ(show_cfg.llm.model_info_target, "/api/show");

    commandline_args running_args{ "Hermit.exe", "models", "running", "--backend", "ollama" };
    hermit::Config running_cfg;
    EXPECT_EQ(hermit::command_line::Parse(running_args.argc(), running_args.argv(), running_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(running_cfg.command_mode, hermit::CommandMode::kListRunningModels);
    EXPECT_EQ(running_cfg.llm.running_models_target, "/api/ps");

    commandline_args version_args{ "Hermit.exe", "models", "version", "--backend", "ollama" };
    hermit::Config version_cfg;
    EXPECT_EQ(hermit::command_line::Parse(version_args.argc(), version_args.argv(), version_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(version_cfg.command_mode, hermit::CommandMode::kGetOllamaVersion);
    EXPECT_EQ(version_cfg.llm.port, "11434");
}

TEST(ParseCommandLine, configures_ollama_model_lifecycle_commands)
{
    for (const std::string& action : std::vector<std::string>{ "create", "copy", "delete", "pull", "push" })
    {
        commandline_args args{ "Hermit.exe", "models", action, "--backend", "ollama", "--llm-model-action-options", "{}" };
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
        commandline_args args{ "Hermit.exe", "models", action, "--backend", "lmstudio", "--llm-model-action-options", "{}" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageLmStudioModel) << action;
        EXPECT_EQ(cfg.llm.model_action, action) << action;
        EXPECT_EQ(cfg.llm.port, "1234") << action;
    }
    commandline_args override_args{ "Hermit.exe", "models", "load", "--backend", "lmstudio", "--llm-port", "4321",
        "--llm-model-action-options", R"({"model":"catalog/model"})" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.llm.port, "4321");
}

TEST(ParseCommandLine, configures_lmstudio_responses_create)
{
    commandline_args args{ "Hermit.exe", "responses", "create", "--backend", "lmstudio",
        "--llm-api-options", R"({"model":"test-model","input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioResponse);
    EXPECT_EQ(cfg.llm.backend_name, "lmstudio");
    EXPECT_EQ(cfg.llm.port, "1234");
    EXPECT_EQ(cfg.llm.api_options, R"({"model":"test-model","input":"hello"})");

    commandline_args missing_options{ "Hermit.exe", "responses", "create", "--backend", "lmstudio" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    commandline_args wrong_backend{ "Hermit.exe", "responses", "create", "--backend", "vllm", "--llm-api-options", "{}" };
    hermit::Config wrong_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend.argc(), wrong_backend.argv(), wrong_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_native_chat_create)
{
    commandline_args args{ "Hermit.exe", "lmstudio-chat", "create", "--backend", "lmstudio",
        "--llm-api-options", R"({"model":"test-model","input":"hello","previous_response_id":"resp-old"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioChat);
    EXPECT_EQ(cfg.llm.backend_name, "lmstudio");
    EXPECT_EQ(cfg.llm.port, "1234");
    commandline_args wrong_backend{ "Hermit.exe", "lmstudio-chat", "create", "--backend", "ollama", "--llm-api-options", "{}" };
    hermit::Config wrong_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend.argc(), wrong_backend.argv(), wrong_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_decisions_create)
{
    commandline_args args{ "Hermit.exe", "decisions", "create", "--backend", "lmstudio",
        "--llm-api-options", R"({"model":"decision-model","input":"hello","questions":[{"type":"predicate","name":"greeting","instructions":"Is this a greeting?"}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioDecision);
    EXPECT_EQ(cfg.llm.port, "1234");
    commandline_args unsupported{ "Hermit.exe", "decisions", "create", "--backend", "ollama", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_lmstudio_anthropic_messages_create)
{
    commandline_args args{ "Hermit.exe", "messages", "create", "--backend", "lmstudio",
        "--llm-api-options", R"({"max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioMessages);
    EXPECT_EQ(cfg.llm.backend_name, "lmstudio");
    EXPECT_EQ(cfg.llm.port, "1234");
    commandline_args unsupported{ "Hermit.exe", "messages", "create", "--backend", "ollama", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    commandline_args tg_args{ "Hermit.exe", "messages", "create", "--backend", "tg", "--llm-api-key", "anthropic-token",
        "--llm-api-options", R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config tg_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_args.argc(), tg_args.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_cfg.command_mode, hermit::CommandMode::kCreateLmStudioMessages);
    EXPECT_EQ(tg_cfg.llm.backend_name, "tg");
    EXPECT_EQ(tg_cfg.llm.port, "5000");
}

TEST(ParseCommandLine, configures_lmstudio_systemone_create)
{
    commandline_args args{ "Hermit.exe", "systemone", "create", "--backend", "lmstudio",
        "--llm-api-options", R"({"model":"decision-model","state":"hello","questions":{"greeting":{"type":"noul","instructions":"Is this a greeting?"}}})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateLmStudioSystemone);
    EXPECT_EQ(cfg.llm.port, "1234");
    commandline_args unsupported{ "Hermit.exe", "systemone", "create", "--backend", "ollama", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_vllm_batch_chat_create)
{
    commandline_args args{ "Hermit.exe", "batch-chat", "create", "--backend", "vllm",
        "--llm-api-options", R"({"model":"m","messages":[[{"role":"user","content":"a"}]]})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmBatchChat);
    EXPECT_EQ(cfg.llm.port, "8000");
    commandline_args unsupported{ "Hermit.exe", "batch-chat", "create", "--backend", "lmstudio", "--llm-api-options", "{}" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_moderations_create)
{
    commandline_args args{ "Hermit.exe", "moderations", "create", "--backend", "tg",
        "--llm-api-options", R"({"input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateTgModerations);
    EXPECT_EQ(cfg.llm.backend_name, "tg");
    EXPECT_EQ(cfg.llm.port, "5000");
    commandline_args unsupported{ "Hermit.exe", "moderations", "create", "--backend", "vllm",
        "--llm-api-options", R"({"input":"hello"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_image_generation)
{
    commandline_args args{ "Hermit.exe", "images", "generate", "--backend", "tg",
        "--llm-api-options", R"({"prompt":"blue square"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateTgImageGeneration);
    EXPECT_EQ(cfg.llm.backend_name, "tg");
    EXPECT_EQ(cfg.llm.port, "5000");
    commandline_args unsupported{ "Hermit.exe", "images", "generate", "--backend", "vllm",
        "--llm-api-options", R"({"prompt":"blue square"})" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_health_check)
{
    commandline_args args{ "Hermit.exe", "health", "check", "--backend", "tg" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCheckTgHealth);
    EXPECT_EQ(cfg.llm.backend_name, "tg");
    EXPECT_EQ(cfg.llm.port, "5000");
    commandline_args unsupported{ "Hermit.exe", "health", "check", "--backend", "ollama" };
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
        commandline_args args{ arguments };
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
        commandline_args args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, configures_tg_model_info)
{
    commandline_args args{ "Hermit.exe", "models", "info", "--backend", "tg" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGetTgModelInfo);
    EXPECT_EQ(cfg.llm.backend_name, "tg");
    EXPECT_EQ(cfg.llm.port, "5000");
    commandline_args unsupported{ "Hermit.exe", "models", "info", "--backend", "ollama" };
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
        commandline_args args{ "Hermit.exe", "models", action, "--backend", "kc" };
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
    commandline_args stream{ stream_args };
    hermit::Config stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(stream.argc(), stream.argv(), stream_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stream_cfg.command_mode, hermit::CommandMode::kStreamKcGeneration);
    EXPECT_EQ(stream_cfg.llm.port, "5001");

    for (const std::string action : { "check", "abort", "logprobs" })
    {
        commandline_args args{ "Hermit.exe", "generation", action, "--backend", "kc", "--llm-api-options", R"({"genkey":"request-1"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, action == "check" ? hermit::CommandMode::kCheckKcGeneration
            : action == "abort" ? hermit::CommandMode::kAbortKcGeneration : hermit::CommandMode::kGetKcLogprobs);
        EXPECT_EQ(cfg.llm.port, "5001");
    }
}

TEST(ParseCommandLine, configures_tg_model_load_and_unload)
{
    commandline_args load_args{ "Hermit.exe", "models", "load", "--backend", "tg", "--llm-admin-key", "admin-token",
        "--llm-model-action-options", R"({"model_name":"ExampleModel"})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageTgModel);
    EXPECT_EQ(load_cfg.llm.model_action, "load");
    EXPECT_EQ(load_cfg.llm.port, "5000");
    EXPECT_EQ(load_cfg.llm.admin_api_key, "admin-token");

    commandline_args unload_args{ "Hermit.exe", "models", "unload", "--backend", "tg" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.command_mode, hermit::CommandMode::kManageTgModel);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");

    commandline_args missing_load_options{ "Hermit.exe", "models", "load", "--backend", "tg" };
    hermit::Config missing_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_load_options.argc(), missing_load_options.argv(), missing_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_tg_lora_list_load_and_unload)
{
    commandline_args list_args{ "Hermit.exe", "loras", "list", "--backend", "tg", "--llm-admin-key", "admin-key" };
    hermit::Config list_cfg;
    EXPECT_EQ(hermit::command_line::Parse(list_args.argc(), list_args.argv(), list_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(list_cfg.command_mode, hermit::CommandMode::kListTgLoras);
    EXPECT_EQ(list_cfg.llm.port, "5000");
    commandline_args load_args{ "Hermit.exe", "loras", "load", "--backend", "tg",
        "--llm-model-action-options", R"({"lora_names":["style-a"]})" };
    hermit::Config load_cfg;
    EXPECT_EQ(hermit::command_line::Parse(load_args.argc(), load_args.argv(), load_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(load_cfg.command_mode, hermit::CommandMode::kManageTgLoras);
    EXPECT_EQ(load_cfg.llm.model_action, "load");
    commandline_args unload_args{ "Hermit.exe", "loras", "unload", "--backend", "tg" };
    hermit::Config unload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unload_args.argc(), unload_args.argv(), unload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(unload_cfg.llm.model_action, "unload");
}

TEST(ParseCommandLine, rejects_model_list_for_unsupported_backends)
{
    commandline_args args{ "Hermit.exe", "models", "list", "--backend", "sd" };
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
        commandline_args args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << action;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kManageSdApi) << action;
        EXPECT_EQ(cfg.sd.api_action, action) << action;
    }
    commandline_args missing_options{ "Hermit.exe", "sd-api", "interrogate" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_options.argc(), missing_options.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_request)
{
    for (const std::string method : {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"})
    {
        commandline_args args{ "Hermit.exe", "sd-api", "request", "--sd-api-method", method, "--sd-api-path", "/extension/custom", "--sd-api-options", R"({"value":1})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestSdApi);
        EXPECT_EQ(cfg.sd.api_method, method);
        EXPECT_EQ(cfg.sd.api_path, "/extension/custom");
    }
    commandline_args invalid_method{ "Hermit.exe", "sd-api", "request", "--sd-api-method", "TRACE" };
    hermit::Config invalid_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_method.argc(), invalid_method.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    commandline_args routes{ "Hermit.exe", "sd-api", "routes" };
    hermit::Config routes_cfg;
    EXPECT_EQ(hermit::command_line::Parse(routes.argc(), routes.argv(), routes_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(routes_cfg.sd.api_action, "routes");
    commandline_args invalid_server_action{ "Hermit.exe", "server", "request" };
    hermit::Config server_cfg;
    EXPECT_EQ(hermit::command_line::Parse(invalid_server_action.argc(), invalid_server_action.argv(), server_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    commandline_args multipart{ "Hermit.exe", "sd-api", "request", "--sd-api-method", "POST", "--sd-api-path", "/upload", "--sd-api-body-file", "payload.bin", "--sd-api-content-type", "multipart/form-data; boundary=test", "--sd-api-headers", R"({"X-Trace":"trace-1"})" };
    hermit::Config multipart_cfg;
    EXPECT_EQ(hermit::command_line::Parse(multipart.argc(), multipart.argv(), multipart_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(multipart_cfg.sd.api_body_file, "payload.bin");
    EXPECT_EQ(multipart_cfg.sd.api_content_type, "multipart/form-data; boundary=test");
    EXPECT_EQ(multipart_cfg.sd.api_headers, R"({"X-Trace":"trace-1"})");
    commandline_args conflicting_body{ "Hermit.exe", "sd-api", "request", "--sd-api-body-file", "payload.bin", "--sd-api-options", "{}" };
    hermit::Config conflicting_cfg;
    EXPECT_EQ(hermit::command_line::Parse(conflicting_body.argc(), conflicting_body.argv(), conflicting_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_generic_stable_diffusion_api_stream)
{
    commandline_args args{ "Hermit.exe", "sd-api", "stream", "--sd-api-method", "POST", "--sd-api-path", "/events", "--sd-api-options", R"({"stream":true})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kStreamSdApi);
    EXPECT_EQ(cfg.sd.api_method, "POST");
    EXPECT_EQ(cfg.sd.api_path, "/events");
    EXPECT_EQ(cfg.sd.api_options, R"({"stream":true})");
}

TEST(ParseCommandLine, configures_generic_llm_backend_api_request)
{
    commandline_args lmstudio{ "Hermit.exe", "backend-api", "request", "--backend", "lmstudio",
        "--llm-api-method", "POST", "--llm-api-path", "/v1/responses", "--llm-api-options", R"({"input":"hello"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio.argc(), lmstudio.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(cfg.llm.port, "1234");
    EXPECT_EQ(cfg.llm.api_path, "/v1/responses");
    commandline_args llama{ "Hermit.exe", "backend-api", "request", "--backend", "llama-cpp" };
    hermit::Config llama_cfg;
    EXPECT_EQ(hermit::command_line::Parse(llama.argc(), llama.argv(), llama_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(llama_cfg.llm.port, "8080");
    commandline_args unsupported{ "Hermit.exe", "backend-api", "request", "--backend", "sd" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported.argc(), unsupported.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    commandline_args koboldcpp{ "Hermit.exe", "backend-api", "request", "--backend", "kc", "--llm-api-method", "POST",
        "--llm-api-path", "/api/extra/websearch", "--llm-api-options", R"({"q":"local inference"})" };
    hermit::Config koboldcpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp.argc(), koboldcpp.argv(), koboldcpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(koboldcpp_cfg.command_mode, hermit::CommandMode::kRequestLlmApi);
    EXPECT_EQ(koboldcpp_cfg.llm.backend_name, "kc");
    EXPECT_EQ(koboldcpp_cfg.llm.port, "5001");
    EXPECT_EQ(koboldcpp_cfg.llm.api_method, "POST");
    EXPECT_EQ(koboldcpp_cfg.llm.api_path, "/api/extra/websearch");

    commandline_args koboldcpp_legacy{ "Hermit.exe", "backend-api", "request", "--backend", "kc",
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

    commandline_args tg_stream{ "Hermit.exe", "backend-api", "stream", "--backend", "tg", "--llm-api-method", "POST",
        "--llm-api-path", "/v1/chat/completions", "--llm-api-options", R"({"model":"loaded","messages":[{"role":"user","content":"hello"}],"stream":true})" };
    hermit::Config tg_stream_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_stream.argc(), tg_stream.argv(), tg_stream_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_stream_cfg.command_mode, hermit::CommandMode::kStreamLlmApi);
    EXPECT_EQ(tg_stream_cfg.llm.backend_name, "tg");
    EXPECT_EQ(tg_stream_cfg.llm.port, "5000");
}

TEST(ParseCommandLine, configures_backend_api_websocket_handshake)
{
    commandline_args args{ "Hermit.exe", "backend-api", "handshake", "--backend", "kc", "--llm-api-path", "/ws" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kLlmApiWebSocketHandshake);
    EXPECT_EQ(cfg.llm.backend_name, "kc");
    EXPECT_EQ(cfg.llm.port, "5001");
    EXPECT_EQ(cfg.llm.api_method, "GET");
    EXPECT_EQ(cfg.llm.api_path, "/ws");

    commandline_args post{ "Hermit.exe", "backend-api", "handshake", "--backend", "kc", "--llm-api-method", "POST" };
    hermit::Config post_cfg;
    EXPECT_EQ(hermit::command_line::Parse(post.argc(), post.argv(), post_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    commandline_args body{ "Hermit.exe", "backend-api", "handshake", "--backend", "kc", "--llm-api-options", "{}" };
    hermit::Config body_cfg;
    EXPECT_EQ(hermit::command_line::Parse(body.argc(), body.argv(), body_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_comfyui_queue_and_control_operations)
{
        for (const std::string& action : std::vector<std::string>{ "queue", "queue-update", "history", "history-item", "history-update", "interrupt", "free", "events", "object-info", "models", "models-folder", "embeddings", "extensions", "features", "upload-image", "upload-mask", "view", "view-metadata", "system-stats", "default-workflow", "prompt-status", "workflow-templates", "i18n", "web-ui", "template-file", "users", "user-create", "userdata-list", "userdata-list-v2", "userdata-get", "userdata-put", "userdata-delete", "userdata-move", "jobs", "job", "job-cancel", "jobs-cancel" })
    {
        std::vector<std::string> arguments{ "Hermit.exe", "comfy", action };
        if (action == "queue-update")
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
        else if (action == "upload-image" || action == "upload-mask")
        {
            arguments.emplace_back("--cu-upload-file");
            arguments.emplace_back("images/input.png");
            if (action == "upload-mask")
            {
                arguments.emplace_back("--cu-api-options");
                arguments.emplace_back(R"({"original_ref":{"filename":"input.png"}})");
            }
        }
        commandline_args args{ arguments };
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
        if (action == "object-info") EXPECT_EQ(cfg.cu.api_node_class, "LoadImage");
        if (action == "models-folder") EXPECT_EQ(cfg.cu.api_model_folder, "checkpoints");
        if (action == "view-metadata") EXPECT_EQ(cfg.cu.api_metadata_folder, "checkpoints");
        if (action == "upload-image" || action == "upload-mask") EXPECT_EQ(cfg.cu.UploadFile, "images/input.png");
    }
}

TEST(ParseCommandLine, configures_embedding_routes_for_local_llm_backends)
{
    const std::vector<std::tuple<std::string, std::string, std::string>> backends
    {
        { "lmstudio", "1234", "/v1/embeddings" },
        { "llama-cpp", "8080", "/v1/embeddings" },
        { "vllm", "8000", "/v1/embeddings" },
        { "ollama", "11434", "/api/embed" }
    };

    for (const auto& [name, port, target] : backends)
    {
        commandline_args args{ "Hermit.exe", "embeddings", "create", "--backend", name, "--llm-model", "embed-model", "--llm-prompt", "text" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << name;
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateEmbeddings) << name;
        EXPECT_EQ(cfg.llm.backend_name, name) << name;
        EXPECT_EQ(cfg.llm.port, port) << name;
        EXPECT_EQ(cfg.llm.embedding_target, target) << name;
    }

    commandline_args override_args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--llm-model", "embed-model", "--llm-embedding-target", "/custom/embed" };
    hermit::Config override_cfg;
    EXPECT_EQ(hermit::command_line::Parse(override_args.argc(), override_args.argv(), override_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(override_cfg.llm.embedding_target, "/custom/embed");

    commandline_args lmstudio_rest_v0_args{ "Hermit.exe", "embeddings", "create", "--backend", "lmstudio", "--llm-model", "embed-model",
        "--llm-prompt", "text", "--llm-embedding-target", "/api/v0/embeddings" };
    hermit::Config lmstudio_rest_v0_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_rest_v0_args.argc(), lmstudio_rest_v0_args.argv(), lmstudio_rest_v0_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lmstudio_rest_v0_cfg.llm.embedding_target, "/api/v0/embeddings");
}

TEST(ParseCommandLine, requires_model_and_rejects_unsupported_embedding_backends)
{
    commandline_args missing_model{ "Hermit.exe", "embeddings", "create", "--backend", "ollama" };
    hermit::Config missing_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(missing_model.argc(), missing_model.argv(), missing_model_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    commandline_args unsupported_backend{ "Hermit.exe", "embeddings", "create", "--backend", "sd", "--llm-model", "embed-model" };
    hermit::Config unsupported_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_backend.argc(), unsupported_backend.argv(), unsupported_backend_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, accepts_multiple_embedding_inputs_and_json_options)
{
    commandline_args args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--llm-model", "embeddinggemma",
        "--llm-embedding-input", "first", "second", "--llm-embedding-options", R"({"truncate":false,"dimensions":256})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.llm.embedding_inputs, (std::vector<std::string>{ "first", "second" }));
    EXPECT_EQ(cfg.llm.embedding_options, R"({"truncate":false,"dimensions":256})");
}

TEST(ParseCommandLine, configures_llama_cpp_tokenize_and_detokenize)
{
    commandline_args encode_args{ "Hermit.exe", "Tokenize", "encode", "--backend", "llama-cpp", "--llm-prompt", "hello",
        "--llm-tokenize-options", R"({"with_pieces":true})" };
    hermit::Config encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(encode_args.argc(), encode_args.argv(), encode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(encode_cfg.command_mode, hermit::CommandMode::kTokenize);
    EXPECT_EQ(encode_cfg.llm.port, "8080");
    EXPECT_EQ(encode_cfg.llm.tokenize_target, "/Tokenize");

    commandline_args decode_args{ "Hermit.exe", "Tokenize", "decode", "--backend", "llama-cpp", "--llm-token-ids", "5", "6" };
    hermit::Config decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(decode_args.argc(), decode_args.argv(), decode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(decode_cfg.command_mode, hermit::CommandMode::kDetokenize);
    EXPECT_EQ(decode_cfg.llm.detokenize_target, "/Detokenize");
    EXPECT_EQ(decode_cfg.llm.token_ids, (std::vector<int>{ 5, 6 }));

    commandline_args tg_encode_args{ "Hermit.exe", "Tokenize", "encode", "--backend", "tg", "--llm-prompt", "hello" };
    hermit::Config tg_encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_encode_args.argc(), tg_encode_args.argv(), tg_encode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_encode_cfg.llm.port, "5000");
    EXPECT_EQ(tg_encode_cfg.llm.backend_name, "tg");
    EXPECT_EQ(tg_encode_cfg.command_mode, hermit::CommandMode::kTokenize);

    commandline_args tg_decode_args{ "Hermit.exe", "Tokenize", "decode", "--backend", "tg", "--llm-token-ids", "5", "6" };
    hermit::Config tg_decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_decode_args.argc(), tg_decode_args.argv(), tg_decode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_decode_cfg.llm.port, "5000");
    EXPECT_EQ(tg_decode_cfg.llm.backend_name, "tg");
    EXPECT_EQ(tg_decode_cfg.command_mode, hermit::CommandMode::kDetokenize);

    commandline_args kc_encode_args{ "Hermit.exe", "Tokenize", "encode", "--backend", "kc", "--llm-prompt", "hello" };
    hermit::Config kc_encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_encode_args.argc(), kc_encode_args.argv(), kc_encode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(kc_encode_cfg.command_mode, hermit::CommandMode::kTokenize);
    EXPECT_EQ(kc_encode_cfg.llm.port, "5001");
    EXPECT_EQ(kc_encode_cfg.llm.tokenize_target, "/api/extra/Tokenize");

    commandline_args kc_decode_args{ "Hermit.exe", "Tokenize", "decode", "--backend", "kc", "--llm-token-ids", "3", "4" };
    hermit::Config kc_decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_decode_args.argc(), kc_decode_args.argv(), kc_decode_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(kc_decode_cfg.command_mode, hermit::CommandMode::kDetokenize);
    EXPECT_EQ(kc_decode_cfg.llm.detokenize_target, "/api/extra/Detokenize");

    commandline_args grammar_args{ "Hermit.exe", "grammar", "convert", "--backend", "kc", "--llm-json-to-grammar-options",
        R"({"schema":{"type":"object"}})" };
    hermit::Config grammar_cfg;
    EXPECT_EQ(hermit::command_line::Parse(grammar_args.argc(), grammar_args.argv(), grammar_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(grammar_cfg.command_mode, hermit::CommandMode::kConvertKcJsonToGrammar);
    EXPECT_EQ(grammar_cfg.llm.port, "5001");

    commandline_args unsupported_args{ "Hermit.exe", "Tokenize", "encode", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, explicitly_enables_exec_macro_process_launch)
{
    commandline_args args{ "Hermit.exe", "generate", "--backend", "tg", "--security-allow-process-exec" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.allow_process_exec);
}

TEST(ParseCommandLine, applies_backend_options)
{
    commandline_args args{ "Hermit.exe", "generate", "--backend", "sd", "--sd-mode", "img2img", "--sd-steps", "40", "--sb-language", "JP", "--cu-port", "9000", "--kc-bypass-eos" };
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

TEST(ParseCommandLine, separates_sd_common_and_img2img_seed_resize_options)
{
    commandline_args args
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
    commandline_args args
    {
        "Hermit.exe", "generate", "--backend", "sd",
        "--sd-generation-options", R"({"custom_extension_field":true})"
    };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.sd.generation_options, R"({"custom_extension_field":true})");
}

struct help_option_test : testing::TestWithParam<const char*> {};

TEST_P(help_option_test, help)
{
    const char* option{ GetParam() };
    commandline_args args{ "Hermit.exe", option };
    const scoped_ostream_redirect cout{ boost::nowide::cout };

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
    help_option_test,
    testing::Values("--help", "-h")
);

TEST(parse, unrecognised_options)
{
    commandline_args args{ "Hermit.exe", "--unrecognised-option" };
    const scoped_ostream_redirect cerr{ boost::nowide::cerr };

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
    commandline_args args{ "Hermit.exe", "generate", "--backend", "create-process" };
    const scoped_ostream_redirect cerr{ boost::nowide::cerr };
    hermit::Config cfg;

    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(parse, routes_server_and_png_commands)
{
    {
        commandline_args args{ "Hermit.exe", "server", "start" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateProcess);
    }
    {
        commandline_args args{ "Hermit.exe", "server", "stop" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kTerminateProcess);
    }
    {
        commandline_args args{ "Hermit.exe", "png", "extract" };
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
        commandline_args args{ values };
        const scoped_ostream_redirect cerr{ boost::nowide::cerr };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(test_exception_safe_main, unrecognised_option)
{
    commandline_args args{ "Hermit.exe", "--unrecognised-option" };
    const scoped_ostream_redirect cerr{ boost::nowide::cerr };

    int result{};
    EXPECT_NO_THROW({
        result = hermit::ExceptionSafeMain(args.argc(), args.argv());
        });
    EXPECT_NE(result, 0);
}

TEST(ExceptionSafeMain, help)
{
    commandline_args args{ "Hermit.exe", "--help" };
    const scoped_ostream_redirect cout{ boost::nowide::cout };

    int result{};
    EXPECT_NO_THROW({
        result = hermit::ExceptionSafeMain(args.argc(), args.argv());
        });
    EXPECT_EQ(result, 0);
}

TEST(ExceptionSafeMain, help_short)
{
    commandline_args args{ "Hermit.exe", "-h" };
    const scoped_ostream_redirect cout{ boost::nowide::cout };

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
    EXPECT_EQ(&hermit::get_or_throw<int>(*inherited), boost::get<int>(base.get("count")));
    EXPECT_EQ(hermit::GetOptional<int>(*inherited), std::optional<int>{ 42 });
    EXPECT_FALSE(hermit::GetOptional<std::string>(*inherited).has_value());
    EXPECT_THROW(hermit::get_or_throw<std::string>(*inherited), hermit::MacroException);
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
    commandline_args args{ "Hermit.exe", "generate", "--backend", "tg", "--llm.api-options", "{}" };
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
    commandline_args arguments{ "Hermit.exe", "generate", "--backend=tg", "--llm-host=cli.example" };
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
    using config_overload = void(*)(const hermit::Config&);
    using writer_overload = void(*)(const hermit::Config&, const hermit::filesystem::FileWriter&);
    const config_overload generate{ static_cast<config_overload>(&hermit::GenerateAndOutput) };
    const writer_overload generate_with_writer{ static_cast<writer_overload>(&hermit::GenerateAndOutput) };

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
    try { server.finish(); }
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
    try { server.finish(); }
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
    try { server.finish(); }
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
    try { server.finish(); }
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
    EXPECT_EQ(hermit::tEXt::ExtractParameters(with_metadata, "parameters"), "prompt");
    EXPECT_THROW(hermit::tEXt::ExtractParameters(with_metadata, "missing"), hermit::PngException);

    std::string invalid_signature{ image };
    invalid_signature[7] = '\0';
    EXPECT_THROW(hermit::tEXt::ExtractParameters(invalid_signature, "parameters"), std::exception);

    std::string oversized_chunk{ "\x89PNG\r\n\x1A\n", 8 };
    oversized_chunk.append("\xFF\xFF\xFF\xFFtEXt", 8);
    oversized_chunk.append(4, '\0');
    EXPECT_THROW(hermit::tEXt::ExtractParameters(oversized_chunk, "parameters"), std::exception);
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


