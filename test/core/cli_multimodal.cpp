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
#include "runtime.hpp"
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "core/cli_test_support.hpp"


#include "core/loopback_http_server.hpp"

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

TEST(ParseCommandLine, configures_vllm_readiness_timeout_from_ini)
{
    hermit::Config cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(cfg, "health", "ready", "vllm") };
    boost::program_options::variables_map values;
    std::istringstream config{ "vllm-server-health-timeout-seconds=12.5\n" };
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    ASSERT_TRUE(cfg.vllm.health_timeout_s.has_value());
    EXPECT_DOUBLE_EQ(*cfg.vllm.health_timeout_s, 12.5);

    hermit::Config defaults_cfg;
    const auto defaults_options{ hermit::command_line::MakeOptionsDescription(defaults_cfg, "health", "ready", "vllm") };
    boost::program_options::variables_map defaults_values;
    std::istringstream empty_config;
    ASSERT_NO_THROW(hermit::command_line::ParseConfigStream(defaults_options, empty_config, defaults_values));
    boost::program_options::notify(defaults_values);
    EXPECT_FALSE(defaults_cfg.vllm.health_timeout_s.has_value());

    hermit::Config wrong_scope_cfg;
    const auto wrong_scope_options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "health", "check", "vllm") };
    boost::program_options::variables_map wrong_scope_values;
    std::istringstream wrong_scope_config{ "vllm-server-health-timeout-seconds=12.5\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_scope_options, wrong_scope_config, wrong_scope_values),
        boost::program_options::unknown_option);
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
    CommandLineArgs without_id{ "Hermit.exe", "completion", "create", "--backend", "llama-cpp",
        "--request-json", R"({"prompt":"hello","stream":true})" };
    hermit::Config without_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(without_id.argc(), without_id.argv(), without_id_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(without_id_cfg.llama_cpp.conversation_id.empty());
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

    CommandLineArgs unsupported_typed_option{ "Hermit.exe", "infill", "complete", "--backend", "llama-cpp",
        "--request-json", R"({"input_prefix":"return ","input_suffix":";"})", "--temperature", "0.2" };
    hermit::Config unsupported_typed_option_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_typed_option.argc(), unsupported_typed_option.argv(), unsupported_typed_option_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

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

TEST(ExceptionSafeMain, maps_llama_cpp_infill_options_to_cli_requests)
{
    struct TestCase
    {
        std::string request_body;
        std::string response_body;
        std::string response_content_type;
        bool streaming{};
    };
    const std::vector<TestCase> cases{
        { R"({"model":"code-model","input_prefix":"int add(int a, int b) { return ","input_suffix":"; }","input_extra":[{"filename":"math.h","text":"int clamp(int);"}],"prompt":"complete the expression","n_predict":24,"temperature":0.2,"stream":false,"vendor_extension":{"keep":true}})",
            R"({"content":"a + b","stop":true})", "application/json", false },
        { R"({"input_prefix":"let value = ","input_suffix":";","input_extra":[{"text":"const int seed = 42;"}],"n_predict":8,"temperature":0.4,"stream":true,"vendor_extension":{"keep":true}})",
            "data: {\"content\":\"42\"}\n\n", "text/event-stream; charset=utf-8", true }
    };
    for (const TestCase& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/infill");
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-infill-key");
            EXPECT_EQ(request["X-Proxy-Token"], "llama-infill");
            EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.request_body));
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, test_case.response_content_type);
            response.body() = test_case.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "infill", "complete", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--request-json", test_case.request_body, "--api-key", "llama-infill-key",
            "--http-headers", R"({"X-Proxy-Token":"llama-infill"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + (test_case.streaming ? "" : "\n"));
    }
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
        "--request-json", R"({"input":"Ocean waves","audio_length":5})", "--api-key", "audio-generation-key", "--output-file", "waves",
        "--http-headers", R"({"X-Proxy-Token":"audio"})" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kGenerateVllmOmniAudio);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "stable-audio");
    EXPECT_EQ(cfg.backend_connection.api_key, "audio-generation-key");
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
        "--request-json", R"({"items":[{"input":"first"},{"input":"second"}]})", "--api-key", "batch-audio-key",
        "--output-file", "batch" };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.command_mode, hermit::CommandMode::kCreateVllmOmniSpeechBatch);
    EXPECT_EQ(cfg.llm.backend_name, "vllm");
    EXPECT_EQ(cfg.llm.model, "tts-model");
    EXPECT_EQ(cfg.backend_connection.api_key, "batch-audio-key");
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

TEST(ParseCommandLine, unescapes_prompt_text_for_cli_and_ini)
{
    constexpr std::string_view escaped_prompt{ R"(first line\nsecond line)" };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama", "--prompt", std::string{ escaped_prompt } };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.llm.prompt, "first line\nsecond line");

    hermit::Config ini_cfg;
    const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "generate", "", "ollama") };
    boost::program_options::variables_map values;
    std::istringstream config{ "prompt=" + std::string{ escaped_prompt } + "\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
    boost::program_options::notify(values);
    EXPECT_EQ(ini_cfg.llm.prompt, "first line\nsecond line");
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
        "--voice-description", "warm voice", "--http-headers", R"({"X-Proxy-Token":"vllm-voice"})" };
    hermit::Config upload_cfg;
    EXPECT_EQ(hermit::command_line::Parse(upload.argc(), upload.argv(), upload_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(upload_cfg.command_mode, hermit::CommandMode::kUploadVllmOmniVoice);
    EXPECT_EQ(upload_cfg.vllm_omni_voice.reference_text, "hello");
    EXPECT_EQ(upload_cfg.vllm_omni_voice.description, "warm voice");
    EXPECT_EQ(upload_cfg.http_headers, R"({"X-Proxy-Token":"vllm-voice"})");

    hermit::Config ini_upload_cfg;
    const auto ini_upload_options{
        hermit::command_line::MakeOptionsDescription(ini_upload_cfg, "voices", "upload", "vllm") };
    boost::program_options::variables_map ini_upload_values;
    std::istringstream ini_upload_stream{ "voice-name=custom.voice-1\nconsent-record-id=consent-ini-1\nvoice-reference-text=INI transcript\nvoice-description=Studio narrator\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(ini_upload_options, ini_upload_stream, ini_upload_values));
    boost::program_options::notify(ini_upload_values);
    EXPECT_EQ(ini_upload_cfg.vllm_omni_voice.name, "custom.voice-1");
    EXPECT_EQ(ini_upload_cfg.vllm_omni_voice.consent_record_id, "consent-ini-1");
    EXPECT_EQ(ini_upload_cfg.vllm_omni_voice.reference_text, "INI transcript");
    EXPECT_EQ(ini_upload_cfg.vllm_omni_voice.description, "Studio narrator");

    CommandLineArgs deletion{ "Hermit.exe", "voices", "delete", "--backend", "vllm", "--voice-name", "custom_voice",
        "--http-headers", R"({"X-Proxy-Token":"vllm-voice"})" };
    hermit::Config delete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(deletion.argc(), deletion.argv(), delete_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(delete_cfg.command_mode, hermit::CommandMode::kDeleteVllmOmniVoice);
    EXPECT_EQ(delete_cfg.http_headers, R"({"X-Proxy-Token":"vllm-voice"})");

    hermit::Config ini_delete_cfg;
    const auto ini_delete_options{
        hermit::command_line::MakeOptionsDescription(ini_delete_cfg, "voices", "delete", "vllm") };
    boost::program_options::variables_map ini_delete_values;
    std::istringstream ini_delete_stream{ "voice-name=custom.voice-1\n" };
    EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(ini_delete_options, ini_delete_stream, ini_delete_values));
    boost::program_options::notify(ini_delete_values);
    EXPECT_EQ(ini_delete_cfg.vllm_omni_voice.name, "custom.voice-1");

    hermit::Config wrong_ini_scope_cfg;
    const auto wrong_ini_scope_options{
        hermit::command_line::MakeOptionsDescription(wrong_ini_scope_cfg, "voices", "list", "vllm") };
    boost::program_options::variables_map wrong_ini_scope_values;
    std::istringstream wrong_ini_scope_stream{ "voice-name=custom_voice\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ini_scope_options, wrong_ini_scope_stream,
        wrong_ini_scope_values), boost::program_options::unknown_option);

    hermit::Config wrong_ini_consent_scope_cfg;
    const auto wrong_ini_consent_scope_options{
        hermit::command_line::MakeOptionsDescription(wrong_ini_consent_scope_cfg, "voices", "delete", "vllm") };
    boost::program_options::variables_map wrong_ini_consent_scope_values;
    std::istringstream wrong_ini_consent_scope_stream{ "consent-record-id=consent-ini-1\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ini_consent_scope_options,
        wrong_ini_consent_scope_stream, wrong_ini_consent_scope_values), boost::program_options::unknown_option);

    hermit::Config wrong_ini_reference_scope_cfg;
    const auto wrong_ini_reference_scope_options{
        hermit::command_line::MakeOptionsDescription(wrong_ini_reference_scope_cfg, "voices", "delete", "vllm") };
    boost::program_options::variables_map wrong_ini_reference_scope_values;
    std::istringstream wrong_ini_reference_scope_stream{ "voice-reference-text=should-not-apply\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ini_reference_scope_options,
        wrong_ini_reference_scope_stream, wrong_ini_reference_scope_values), boost::program_options::unknown_option);

    hermit::Config wrong_ini_description_scope_cfg;
    const auto wrong_ini_description_scope_options{
        hermit::command_line::MakeOptionsDescription(wrong_ini_description_scope_cfg, "voices", "list", "vllm") };
    boost::program_options::variables_map wrong_ini_description_scope_values;
    std::istringstream wrong_ini_description_scope_stream{ "voice-description=should-not-apply\n" };
    EXPECT_THROW(hermit::command_line::ParseConfigStream(wrong_ini_description_scope_options,
        wrong_ini_description_scope_stream, wrong_ini_description_scope_values), boost::program_options::unknown_option);

    CommandLineArgs upload_without_name{ "Hermit.exe", "voices", "upload", "--backend", "vllm",
        "--input-audio", "sample.wav", "--consent-record-id", "consent-1" };
    hermit::Config upload_without_name_cfg;
    EXPECT_EQ(hermit::command_line::Parse(upload_without_name.argc(), upload_without_name.argv(), upload_without_name_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs upload_without_consent{ "Hermit.exe", "voices", "upload", "--backend", "vllm",
        "--input-audio", "sample.wav", "--voice-name", "custom_voice" };
    hermit::Config upload_without_consent_cfg;
    EXPECT_EQ(hermit::command_line::Parse(upload_without_consent.argc(), upload_without_consent.argv(), upload_without_consent_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs upload_without_reference{ "Hermit.exe", "voices", "upload", "--backend", "vllm",
        "--input-audio", "sample.wav", "--voice-name", "custom_voice", "--consent-record-id", "consent-1" };
    hermit::Config upload_without_reference_cfg;
    EXPECT_EQ(hermit::command_line::Parse(upload_without_reference.argc(), upload_without_reference.argv(), upload_without_reference_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(upload_without_reference_cfg.vllm_omni_voice.reference_text.empty());
    EXPECT_TRUE(upload_without_reference_cfg.vllm_omni_voice.description.empty());

    CommandLineArgs delete_without_name{ "Hermit.exe", "voices", "delete", "--backend", "vllm" };
    hermit::Config delete_without_name_cfg;
    EXPECT_EQ(hermit::command_line::Parse(delete_without_name.argc(), delete_without_name.argv(), delete_without_name_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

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

    CommandLineArgs selected_router_model{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "llama-cpp",
        "--input-audio", "speech.pcm", "--llama-cpp-realtime-sample-rate", "16000", "--model", "router-model" };
    hermit::Config selected_router_model_cfg;
    EXPECT_EQ(hermit::command_line::Parse(selected_router_model.argc(), selected_router_model.argv(), selected_router_model_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(selected_router_model_cfg.llm.model, "router-model");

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

    for (const std::string rate : { "8000", "192000" })
    {
        CommandLineArgs boundary_rate{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "llama-cpp",
            "--input-audio", "speech.pcm", "--llama-cpp-realtime-sample-rate", rate };
        hermit::Config boundary_rate_cfg;
        EXPECT_EQ(hermit::command_line::Parse(boundary_rate.argc(), boundary_rate.argv(), boundary_rate_cfg),
            hermit::command_line::ParseResult::kSuccess) << rate;
    }

    CommandLineArgs over_maximum_rate{ "Hermit.exe", "speech", "realtime-transcribe", "--backend", "llama-cpp",
        "--input-audio", "speech.pcm", "--llama-cpp-realtime-sample-rate", "192001" };
    hermit::Config over_maximum_rate_cfg;
    EXPECT_EQ(hermit::command_line::Parse(over_maximum_rate.argc(), over_maximum_rate.argv(), over_maximum_rate_cfg),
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
        hermit::command_line::ParseResult::kProgramOptionsError);

    {
        hermit::Config ini_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg,
            "speech", "realtime-transcribe", "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "llama-cpp-realtime-sample-rate=16000\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
    }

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
    CommandLineArgs default_args{ "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
        "--request-json", R"({"modalities":["audio","text"]})", "--websocket-send", R"({"type":"response.create"})" };
    hermit::Config default_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(default_cfg.vllm_omni_duplex.response_count, 1);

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

    {
        hermit::Config ini_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "speech", "duplex", "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "websocket-send={\"type\":\"response.create\"}\n"
            "vllm-omni-duplex-response-count=3\n"
            "vllm-omni-duplex-session-id=duplex-session-1\n"
            "vllm-omni-duplex-resume-token=resume-secret\n"
            "vllm-omni-duplex-last-server-event-seq=40\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
        boost::program_options::notify(values);
        ASSERT_EQ(ini_cfg.llm.api_websocket_messages.size(), 1U);
        EXPECT_EQ(nlohmann::json::parse(ini_cfg.llm.api_websocket_messages.front()).at("type"), "response.create");
        EXPECT_EQ(ini_cfg.vllm_omni_duplex.response_count, 3);
        EXPECT_EQ(ini_cfg.vllm_omni_duplex.last_received_server_event_seq, 40U);
    }

    {
        hermit::Config wrong_scope_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(wrong_scope_cfg, "generate", "", "vllm") };
        boost::program_options::variables_map values;
        std::istringstream config{ "vllm-omni-duplex-response-count=3\n" };
        EXPECT_THROW(hermit::command_line::ParseConfigStream(options, config, values), boost::program_options::unknown_option);
    }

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
            "--request-json", "{}", "--websocket-send", R"({"type":"response.create"})", "--websocket-send-binary-file", "audio.pcm" },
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

TEST(ParseCommandLine, honors_explicit_request_timeout_for_vllm_omni_sessions)
{
    const std::vector<std::pair<std::vector<std::string>, unsigned int>> cases{
        {
            { "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
                "--request-json", R"({"modalities":["audio","text"]})",
                "--websocket-send", R"({"type":"response.create"})", "--network-request-timeout", "1" },
            1U
        },
        {
            { "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
                "--request-json", R"({"modalities":["audio","text"]})",
                "--websocket-send", R"({"type":"response.create"})", "--network-request-timeout", "37" },
            37U
        },
        {
            { "Hermit.exe", "robot-policy", "session", "--backend", "vllm",
                "--request-json", R"({"requests":[{"observation":{"prompt":"inspect"}}]})",
                "--network-request-timeout", "1" },
            1U
        },
        {
            { "Hermit.exe", "robot-policy", "session", "--backend", "vllm",
                "--request-json", R"({"requests":[{"observation":{"prompt":"inspect"}}]})",
                "--network-request-timeout", "37" },
            37U
        }
    };

    for (const auto& [arguments, expected_timeout] : cases)
    {
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.timeout_request, expected_timeout);
    }

    const std::vector<std::vector<std::string>> ini_commands{
        { "Hermit.exe", "speech", "duplex", "--backend", "vllm", "--model", "minicpm-o",
            "--request-json", R"({"modalities":["audio","text"]})",
            "--websocket-send", R"({"type":"response.create"})" },
        { "Hermit.exe", "robot-policy", "session", "--backend", "vllm",
            "--request-json", R"({"requests":[{"observation":{"prompt":"inspect"}}]})" }
    };
    const std::filesystem::path config_path{ std::filesystem::current_path() / "vllm_omni_timeout_scope_test.ini" };
    const std::filesystem::path relative_config_path{ config_path.filename() };
    for (const auto& command : ini_commands)
    {
        for (const std::string& timeout : { "1", "37" })
        {
            {
                std::ofstream config_file{ config_path };
                ASSERT_TRUE(config_file.is_open());
                config_file << "network-request-timeout=" << timeout << '\n';
            }
            std::vector<std::string> arguments{ command };
            arguments.emplace_back("--config");
            arguments.push_back(relative_config_path.string());
            arguments.emplace_back("--path-base");
            arguments.push_back(std::filesystem::current_path().string());
            CommandLineArgs args{ arguments };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
            EXPECT_EQ(cfg.timeout_request, static_cast<unsigned int>(std::stoul(timeout)));
            std::filesystem::remove(config_path);
        }

        {
            std::ofstream config_file{ config_path };
            ASSERT_TRUE(config_file.is_open());
            config_file << "network-request-timeout=0\n";
        }
        std::vector<std::string> arguments{ command };
        arguments.emplace_back("--config");
        arguments.push_back(relative_config_path.string());
        arguments.emplace_back("--path-base");
        arguments.push_back(std::filesystem::current_path().string());
        CommandLineArgs args{ arguments };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
        std::filesystem::remove(config_path);
    }
}

TEST(ParseCommandLine, configures_llama_cpp_stream_sessions)
{
    CommandLineArgs default_offset{ "Hermit.exe", "stream-session", "resume", "--backend", "llama-cpp",
        "--llama-cpp-conversation-id", "session-1" };
    hermit::Config default_offset_cfg;
    EXPECT_EQ(hermit::command_line::Parse(default_offset.argc(), default_offset.argv(), default_offset_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(default_offset_cfg.llama_cpp.stream_offset, 0);

    CommandLineArgs resume{ "Hermit.exe", "stream-session", "resume", "--backend", "llama-cpp",
        "--llama-cpp-conversation-id", "session-1", "--llama-cpp-stream-offset", "12" };
    hermit::Config resume_cfg;
    EXPECT_EQ(hermit::command_line::Parse(resume.argc(), resume.argv(), resume_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(resume_cfg.command_mode, hermit::CommandMode::kResumeLlamaCppStream);
    EXPECT_EQ(resume_cfg.llama_cpp.conversation_id, "session-1");
    EXPECT_EQ(resume_cfg.llama_cpp.stream_offset, 12);

    CommandLineArgs explicit_plus_offset{ "Hermit.exe", "stream-session", "resume", "--backend", "llama-cpp",
        "--llama-cpp-conversation-id", "session-1", "--llama-cpp-stream-offset", "+8" };
    hermit::Config explicit_plus_offset_cfg;
    EXPECT_EQ(hermit::command_line::Parse(explicit_plus_offset.argc(), explicit_plus_offset.argv(), explicit_plus_offset_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(explicit_plus_offset_cfg.llama_cpp.stream_offset, 8);

    CommandLineArgs negative_offset{ "Hermit.exe", "stream-session", "resume", "--backend", "llama-cpp",
        "--llama-cpp-conversation-id", "session-1", "--llama-cpp-stream-offset", "-1" };
    hermit::Config negative_offset_cfg;
    EXPECT_EQ(hermit::command_line::Parse(negative_offset.argc(), negative_offset.argv(), negative_offset_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs oversized_offset{ "Hermit.exe", "stream-session", "resume", "--backend", "llama-cpp",
        "--llama-cpp-conversation-id", "session-1", "--llama-cpp-stream-offset", "18446744073709551616" };
    hermit::Config oversized_offset_cfg;
    EXPECT_EQ(hermit::command_line::Parse(oversized_offset.argc(), oversized_offset.argv(), oversized_offset_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    {
        hermit::Config ini_cfg;
        const auto options{ hermit::command_line::MakeOptionsDescription(ini_cfg, "stream-session", "resume", "llama-cpp") };
        boost::program_options::variables_map values;
        std::istringstream config{ "llama-cpp-conversation-id=session-ini\nllama-cpp-stream-offset=19\n" };
        EXPECT_NO_THROW(hermit::command_line::ParseConfigStream(options, config, values));
        boost::program_options::notify(values);
        EXPECT_EQ(ini_cfg.llama_cpp.stream_offset, 19);
    }

    CommandLineArgs lookup{ "Hermit.exe", "stream-session", "lookup", "--backend", "llama-cpp",
        "--request-json", R"({"conversation_ids":["session-1"]})" };
    hermit::Config lookup_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lookup.argc(), lookup.argv(), lookup_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(lookup_cfg.command_mode, hermit::CommandMode::kLookupLlamaCppStreams);

    CommandLineArgs lookup_with_id{ "Hermit.exe", "stream-session", "lookup", "--backend", "llama-cpp",
        "--request-json", R"({"conversation_ids":["session-1"]})", "--llama-cpp-conversation-id", "session-1" };
    hermit::Config lookup_with_id_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lookup_with_id.argc(), lookup_with_id.argv(), lookup_with_id_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs lookup_with_offset{ "Hermit.exe", "stream-session", "lookup", "--backend", "llama-cpp",
        "--request-json", R"({"conversation_ids":["session-1"]})", "--llama-cpp-stream-offset", "1" };
    hermit::Config lookup_with_offset_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lookup_with_offset.argc(), lookup_with_offset.argv(), lookup_with_offset_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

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

TEST(ParseCommandLine, rejects_unsupported_media_even_with_supported_inputs)
{
    for (const std::string backend : { "koboldcpp", "ollama", "text-generation-webui", "lm-studio" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--generation-mode", "chat-completions",
            "--input-image", "image.png", "--input-audio", "audio.wav", "--input-video", "video.mp4" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << backend;
    }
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


