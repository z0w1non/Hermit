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
#include "log.hpp"
#include "media_config.hpp"
#include "parser.hpp"
#include "runtime.hpp"
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "core/cli_test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ParseCommandLine, rejects_invalid_vllm_cache_salt_in_typed_text_operations)
{
    for (const auto& [command, body] : std::vector<std::pair<std::string, std::string>>{
        { "responses", R"({"model":"m","input":"hello","cache_salt":"bad/salt"})" },
        { "completions", R"({"model":"m","prompt":"hello","cache_salt":"bad@salt"})" },
        { "chat-completions", R"({"model":"m","messages":[{"role":"user","content":"hello"}],"cache_salt":""})" } })
    {
        CommandLineArgs args{ "hermit.exe", command.c_str(), "create", "--backend", "vllm", "--request-json", body.c_str() };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << command;
    }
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

    CommandLineArgs vllm_args{ "Hermit.exe", "responses", "create", "--backend", "vllm", "--request-json", R"({"model":"test-model","input":"hello"})" };
    hermit::Config vllm_cfg;
    EXPECT_EQ(hermit::command_line::Parse(vllm_args.argc(), vllm_args.argv(), vllm_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(vllm_cfg.command_mode, hermit::CommandMode::kCreateOpenAiResponse);
    EXPECT_EQ(vllm_cfg.backend_connection.port, "8000");

    for (const auto& [action, mode] : std::vector<std::pair<std::string, hermit::CommandMode>>{
        { "get", hermit::CommandMode::kGetVllmResponse }, { "cancel", hermit::CommandMode::kCancelVllmResponse } })
    {
        CommandLineArgs args{ "Hermit.exe", "responses", action, "--backend", "vllm",
            "--request-json", R"({"response_id":"resp_123"})" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.command_mode, mode);
        EXPECT_EQ(cfg.backend_connection.port, "8000");
    }

    CommandLineArgs wrong_backend{ "Hermit.exe", "responses", "create", "--backend", "text-generation-webui", "--request-json", "{}" };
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
    for (const std::string backend : { "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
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

    CommandLineArgs unsupported_backend_args{ "Hermit.exe", "responses", "create", "--backend", "text-generation-webui",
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
    EXPECT_EQ(cfg.backend_connection.port, "5000");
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
    EXPECT_EQ(cfg.backend_connection.port, "5000");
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
    EXPECT_EQ(synthesis_cfg.backend_connection.port, "5000");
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

    hermit::Config ini_cfg;
    const auto update_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "editor", "dictionary-update", "style-bert-vits2") };
    boost::program_options::variables_map update_values;
    std::istringstream update_ini{ "style-bert-vits2-editor-word-id=" + std::string{ word_id } + "\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(update_options, update_ini, update_values));
    boost::program_options::notify(update_values);
    EXPECT_EQ(ini_cfg.sb.editor_word_id, word_id);

    hermit::Config strict_list_cfg;
    const auto list_options{ hermit::command_line::MakeOptionsDescription(strict_list_cfg, "editor", "dictionary-list", "style-bert-vits2") };
    boost::program_options::variables_map list_values;
    std::istringstream unsupported_ini{ "style-bert-vits2-editor-word-id=" + std::string{ word_id } + "\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(list_options, unsupported_ini, list_values),
        boost::program_options::unknown_option);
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

TEST(ParseCommandLine, configures_koboldcpp_ollama_compatible_native_commands)
{
    CommandLineArgs chat_args{ "Hermit.exe", "native-chat", "create", "--backend", "koboldcpp",
        "--request-json", R"({"model":"model","messages":[{"role":"user","content":"hello"}]})" };
    hermit::Config chat_cfg;
    EXPECT_EQ(hermit::command_line::Parse(chat_args.argc(), chat_args.argv(), chat_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(chat_cfg.command_mode, hermit::CommandMode::kCreateOllamaChat);
    EXPECT_EQ(chat_cfg.backend_connection.port, "5001");

    CommandLineArgs generate_args{ "Hermit.exe", "native-generate", "create", "--backend", "koboldcpp",
        "--request-json", R"({"model":"model","prompt":"hello"})" };
    hermit::Config generate_cfg;
    EXPECT_EQ(hermit::command_line::Parse(generate_args.argc(), generate_args.argv(), generate_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(generate_cfg.command_mode, hermit::CommandMode::kCreateOllamaGenerate);
    EXPECT_EQ(generate_cfg.backend_connection.port, "5001");

    for (const auto* command : { "native-chat", "native-generate" })
    {
        CommandLineArgs unsupported_args{ "Hermit.exe", command, "create", "--backend", "koboldcpp",
            "--request-json", command == std::string_view{ "native-chat" }
                ? R"({"model":"model","messages":[{"role":"user","content":"hello"}]})"
                : R"({"model":"model","prompt":"hello"})",
            "--frequency-penalty", "0.2" };
        hermit::Config unsupported_cfg;
        EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << command;

        hermit::Config ini_cfg;
        const auto ini_options{ hermit::command_line::MakeOptionsDescription(ini_cfg, command, "create", "koboldcpp") };
        boost::program_options::variables_map ini_values;
        std::istringstream ini_stream{ "frequency-penalty=0.2\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(ini_options, ini_stream, ini_values),
            boost::program_options::unknown_option) << command;
    }

    for (const auto* backend : { "ollama", "koboldcpp" })
    {
        for (const auto* command : { "native-chat", "native-generate" })
        {
            const char* request_json{ command == std::string_view{ "native-chat" }
                ? R"({"model":"model","messages":[{"role":"user","content":"hello"}]})"
                : R"({"model":"model","prompt":"hello"})" };
            CommandLineArgs unsupported_seed_args{ "Hermit.exe", command, "create", "--backend", backend,
                "--request-json", request_json, "--seed", "42" };
            hermit::Config unsupported_seed_cfg;
            EXPECT_EQ(hermit::command_line::Parse(unsupported_seed_args.argc(), unsupported_seed_args.argv(), unsupported_seed_cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << backend << " " << command;

            hermit::Config seed_ini_cfg;
            const auto seed_ini_options{ hermit::command_line::MakeOptionsDescription(seed_ini_cfg, command, "create", backend) };
            boost::program_options::variables_map seed_ini_values;
            std::istringstream seed_ini_stream{ "seed=42\n" };
            EXPECT_THROW(hermit::command_line::ParseConfigStream(seed_ini_options, seed_ini_stream, seed_ini_values),
                boost::program_options::unknown_option) << backend << " " << command;
        }
    }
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
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--stop-sequence", R"(END\n)", "<DONE>" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        const auto& actual = backend == "koboldcpp" || backend == "ollama" ? cfg.kc.common.stop_sequence : cfg.tg.common.stop;
        EXPECT_EQ(actual, sequences) << backend;
    }
    CommandLineArgs tg_defaults{ "Hermit.exe", "generate", "--backend", "text-generation-webui" };
    hermit::Config tg_cfg;
    ASSERT_EQ(hermit::command_line::Parse(tg_defaults.argc(), tg_defaults.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(tg_cfg.tg.common.stop.empty());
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

TEST(ParseCommandLine, preserves_stop_sequence_escape_text_in_api_create)
{
    const std::string literal_sequence{ R"(END\n)" };
    const std::vector<std::pair<std::vector<std::string>, std::string>> cases{
        {
            { "Hermit.exe", "chat-completions", "create", "--backend", "vllm", "--request-json",
                R"({"model":"model-id","messages":[{"role":"user","content":"hello"}]})",
                "--stop-sequence", literal_sequence },
            "stop"
        },
        {
            { "Hermit.exe", "messages", "create", "--backend", "vllm", "--request-json",
                R"({"model":"model-id","max_tokens":16,"messages":[{"role":"user","content":"hello"}]})",
                "--stop-sequence", literal_sequence },
            "stop_sequences"
        },
        {
            { "Hermit.exe", "native-generate", "create", "--backend", "ollama", "--request-json",
                R"({"model":"qwen3","prompt":"hello"})", "--stop-sequence", literal_sequence },
            "options.stop"
        }
    };

    for (const auto& [arguments, field_path] : cases)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
        const nlohmann::json& value{ field_path == "options.stop" ? body.at("options").at("stop") : body.at(field_path) };
        ASSERT_TRUE(value.is_array()) << field_path;
        ASSERT_EQ(value.size(), 1U) << field_path;
        EXPECT_EQ(value.at(0).get<std::string>(), literal_sequence) << field_path;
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


