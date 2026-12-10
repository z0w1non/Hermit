#include <atomic>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iostream>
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
#include "core/cli_test_support.hpp"


#include "core/loopback_http_server.hpp"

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

    CommandLineArgs textgen_model{ "Hermit.exe", "embeddings", "create", "--backend", "text-generation-webui",
        "--model", "already-loaded-model" };
    hermit::Config textgen_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(textgen_model.argc(), textgen_model.argv(), textgen_model_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config textgen_ini_cfg;
    const auto textgen_ini_options{ hermit::command_line::MakeOptionsDescription(textgen_ini_cfg, "embeddings", "create", "text-generation-webui") };
    boost::program_options::variables_map textgen_ini_values;
    std::istringstream textgen_ini{ "model=already-loaded-model\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(textgen_ini_options, textgen_ini, textgen_ini_values),
        boost::program_options::unknown_option);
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

TEST(ParseCommandLine, maps_embedding_input_ini_for_supported_backends)
{
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "embeddings", "create", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "embedding-input=ini-input\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << backend;
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.llm.embedding_inputs, (std::vector<std::string>{ "ini-input" })) << backend;
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(
        unsupported_cfg, "embeddings", "create", "stable-diffusion-webui") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "embedding-input=first\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config, unsupported_values),
        boost::program_options::unknown_option);
}

TEST(ParseCommandLine, maps_embedding_options_ini_for_supported_backends)
{
    const std::string options_json{ R"({"dimensions":256,"user":"ini-user"})" };
    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        hermit::Config cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "embeddings", "create", backend) };
        boost::program_options::variables_map values;
        std::istringstream config{ "embedding-options=" + options_json + "\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values)) << backend;
        boost::program_options::notify(values);
        EXPECT_EQ(cfg.llm.embedding_options, options_json) << backend;
    }

    hermit::Config unsupported_cfg;
    const auto unsupported_options{ hermit::command_line::MakeOptionsDescription(
        unsupported_cfg, "embeddings", "create", "stable-diffusion-webui") };
    boost::program_options::variables_map unsupported_values;
    std::istringstream unsupported_config{ "embedding-options={}\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(unsupported_options, unsupported_config, unsupported_values),
        boost::program_options::unknown_option);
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
    EXPECT_EQ(encode_cfg.llm.tokenize_options, R"({"with_pieces":true})");
    EXPECT_EQ(encode_cfg.http_headers, R"({"X-Proxy-Token":"token"})");

    CommandLineArgs custom_target_args{ "Hermit.exe", "tokenize", "encode", "--backend", "llama-cpp", "--prompt", "hello",
        "--tokenize-target", "/custom-tokenize" };
    hermit::Config custom_target_cfg;
    EXPECT_EQ(hermit::command_line::Parse(custom_target_args.argc(), custom_target_args.argv(), custom_target_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(custom_target_cfg.llm.tokenize_target, "/custom-tokenize");

    {
        hermit::Config ini_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "tokenize", "encode", "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "tokenize-target=/custom-tokenize-ini\ntokenize-json={\"return_token_strs\":true}\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
        boost::program_options::notify(values);
        EXPECT_EQ(ini_cfg.llm.tokenize_target, "/custom-tokenize-ini");
        EXPECT_EQ(ini_cfg.llm.tokenize_options, R"({"return_token_strs":true})");
    }

    {
        hermit::Config unsupported_ini_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(
            unsupported_ini_cfg, "tokenize", "encode", "text-generation-webui") };
        boost::program_options::variables_map values;
        std::istringstream config{ "tokenize-target=/custom-tokenize\ntokenize-json={\"add_special_tokens\":false}\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values),
            boost::program_options::unknown_option);
    }

    CommandLineArgs decode_args{ "Hermit.exe", "tokenize", "decode", "--backend", "llama-cpp", "--token-ids", "5", "6",
        "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(decode_args.argc(), decode_args.argv(), decode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(decode_cfg.command_mode, hermit::CommandMode::kDetokenize);
    EXPECT_EQ(decode_cfg.llm.detokenize_target, "/detokenize");
    EXPECT_EQ(decode_cfg.llm.token_ids, (std::vector<int>{ 5, 6 }));

    for (const std::string& backend : { "text-generation-webui", "koboldcpp", "llama-cpp", "vllm" })
    {
        CommandLineArgs negative_token_id_args{ "Hermit.exe", "tokenize", "decode", "--backend", backend,
            "--token-ids=-1" };
        hermit::Config negative_token_id_cfg;
        EXPECT_EQ(hermit::command_line::Parse(negative_token_id_args.argc(), negative_token_id_args.argv(),
            negative_token_id_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << backend;
    }

    const std::filesystem::path config_root{ std::filesystem::current_path() / "runtime-token-ids-negative-config-test" };
    std::filesystem::remove_all(config_root);
    std::filesystem::create_directories(config_root);
    struct ConfigCleanup
    {
        std::filesystem::path path;
        ~ConfigCleanup() { std::filesystem::remove_all(path); }
    } config_cleanup{ config_root };
    {
        std::ofstream config_file{ config_root / "settings.ini" };
        ASSERT_TRUE(config_file.is_open());
        config_file << "token-ids=-1\n";
    }
    CommandLineArgs negative_token_id_ini_args{ "Hermit.exe", "tokenize", "decode", "--backend", "vllm",
        "--config", "settings.ini", "--path-base", config_root.string() };
    hermit::Config negative_token_id_ini_cfg;
    EXPECT_EQ(hermit::command_line::Parse(negative_token_id_ini_args.argc(), negative_token_id_ini_args.argv(),
        negative_token_id_ini_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs custom_detokenize_target_args{ "Hermit.exe", "tokenize", "decode", "--backend", "llama-cpp",
        "--token-ids", "5", "6", "--detokenize-target", "/custom-detokenize" };
    hermit::Config custom_detokenize_target_cfg;
    EXPECT_EQ(hermit::command_line::Parse(custom_detokenize_target_args.argc(), custom_detokenize_target_args.argv(),
        custom_detokenize_target_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(custom_detokenize_target_cfg.llm.detokenize_target, "/custom-detokenize");

    {
        hermit::Config ini_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "tokenize", "decode", "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "detokenize-target=/custom-detokenize-ini\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
        boost::program_options::notify(values);
        EXPECT_EQ(ini_cfg.llm.detokenize_target, "/custom-detokenize-ini");
    }

    {
        hermit::Config unsupported_ini_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(
            unsupported_ini_cfg, "tokenize", "decode", "text-generation-webui") };
        boost::program_options::variables_map values;
        std::istringstream config{ "detokenize-target=/custom-detokenize-ini\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values),
            boost::program_options::unknown_option);
    }

    CommandLineArgs tg_encode_args{ "Hermit.exe", "tokenize", "encode", "--backend", "text-generation-webui", "--prompt", "hello",
        "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config tg_encode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_encode_args.argc(), tg_encode_args.argv(), tg_encode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_encode_cfg.backend_connection.port, "5000");
    EXPECT_EQ(tg_encode_cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(tg_encode_cfg.command_mode, hermit::CommandMode::kTokenize);
    EXPECT_EQ(tg_encode_cfg.http_headers, R"({"X-Proxy-Token":"token"})");
    for (const auto& arguments : std::vector<std::vector<std::string>>{
        { "Hermit.exe", "tokenize", "encode", "--backend", "text-generation-webui", "--prompt", "hello",
            "--tokenize-target", "/custom-tokenize" },
        { "Hermit.exe", "tokenize", "encode", "--backend", "text-generation-webui", "--prompt", "hello",
            "--tokenize-json", R"({"add_special_tokens":false})" } })
    {
        CommandLineArgs unsupported_tg_encode{ arguments };
        hermit::Config unsupported_tg_encode_cfg;
        EXPECT_EQ(hermit::command_line::Parse(unsupported_tg_encode.argc(), unsupported_tg_encode.argv(), unsupported_tg_encode_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError);
    }

    CommandLineArgs tg_decode_args{ "Hermit.exe", "tokenize", "decode", "--backend", "text-generation-webui", "--token-ids", "5", "6",
        "--http-headers", R"({"X-Proxy-Token":"token"})" };
    hermit::Config tg_decode_cfg;
    EXPECT_EQ(hermit::command_line::Parse(tg_decode_args.argc(), tg_decode_args.argv(), tg_decode_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(tg_decode_cfg.backend_connection.port, "5000");
    EXPECT_EQ(tg_decode_cfg.llm.backend_name, "text-generation-webui");
    EXPECT_EQ(tg_decode_cfg.command_mode, hermit::CommandMode::kDetokenize);
    CommandLineArgs unsupported_tg_detokenize_target{ "Hermit.exe", "tokenize", "decode", "--backend", "text-generation-webui",
        "--token-ids", "5", "--detokenize-target", "/custom-detokenize" };
    hermit::Config unsupported_tg_detokenize_target_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_tg_detokenize_target.argc(), unsupported_tg_detokenize_target.argv(),
        unsupported_tg_detokenize_target_cfg), hermit::command_line::ParseResult::kProgramOptionsError);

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

    CommandLineArgs unsupported_args{ "Hermit.exe", "tokenize", "encode", "--backend", "ollama" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, configures_koboldcpp_json_to_grammar)
{
    CommandLineArgs args{ "Hermit.exe", "grammar", "convert", "--backend", "koboldcpp", "--koboldcpp-json-to-grammar",
        R"({"schema":{"type":"object"}})", "--http-headers", R"({"X-Proxy-Token":"grammar"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kConvertKcJsonToGrammar);
    EXPECT_EQ(cfg.backend_connection.port, "5001");
    EXPECT_EQ(cfg.kc.json_to_grammar_options, R"({"schema":{"type":"object"}})");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"grammar"})");
}

TEST(ParseCommandLine, explicitly_enables_exec_macro_process_launch)
{
    const auto verify_process_runner = [](hermit::Config& cfg)
    {
        hermit::Context ctx;
        const std::vector<hermit::Value> arguments{ std::string{ "tool" }, std::string{ "--flag" } };
        const hermit::builtin::MacroArgument macro_args{ arguments, cfg, ctx };
        bool runner_invoked{};
        EXPECT_EQ(hermit::ValueToString(hermit::builtin::Exec(macro_args,
            [&runner_invoked](std::string_view executable, const std::vector<std::string>& process_arguments)
            {
                runner_invoked = true;
                EXPECT_EQ(executable, "tool");
                EXPECT_EQ(process_arguments, (std::vector<std::string>{ "--flag" }));
                return std::pair<int, std::string>{ 7, "output" };
            })), "output");
        EXPECT_TRUE(runner_invoked);
        ASSERT_NE(ctx.get("exit_code"), nullptr);
        EXPECT_EQ(hermit::ValueToString(*ctx.get("exit_code")), "7");
    };

    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--security-allow-process-exec" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.allow_process_exec);
    verify_process_runner(cfg);

    const std::filesystem::path config_root{ std::filesystem::current_path()
        / ("security-allow-process-exec-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())) };
    std::filesystem::create_directories(config_root);
    const std::filesystem::path config_path{ config_root / "settings.ini" };
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ config_root };
    {
        std::ofstream config_file{ config_path };
        ASSERT_TRUE(config_file.is_open());
        config_file << "security-allow-process-exec=true\n";
    }
    CommandLineArgs ini_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--config",
        config_path.filename().string(), "--path-base", config_root.string() };
    hermit::Config ini_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ini_args.argc(), ini_args.argv(), ini_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(ini_cfg.allow_process_exec);
    verify_process_runner(ini_cfg);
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

TEST(ParseCommandLine, configures_sb_generation_connection_options_from_ini)
{
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", "style-bert-vits2") };
    boost::program_options::variables_map values;
    std::istringstream config{
        "style-bert-vits2-host=voice-host\nstyle-bert-vits2-port=5010\nstyle-bert-vits2-target=/voice/custom?mode=ini\n"
        "style-bert-vits2-audio-target=/tools/GetAudio?token=ini\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(cfg.sb.host, "voice-host");
    EXPECT_EQ(cfg.sb.port, "5010");
    EXPECT_EQ(cfg.sb.target, "/voice/custom?mode=ini");
    EXPECT_EQ(cfg.sb.audio_target, "/tools/GetAudio?token=ini");

    const auto strict_options{ hermit::command_line::MakeOptionsDescription(cfg, "generate", "", "style-bert-vits2") };
    boost::program_options::variables_map strict_values;
    std::istringstream unsupported_config{ "backend-host=unexpected-host\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(strict_options, unsupported_config, strict_values),
        boost::program_options::unknown_option);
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


