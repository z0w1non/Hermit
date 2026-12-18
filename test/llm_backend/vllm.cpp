#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <boost/exception/diagnostic_information.hpp>
#include <boost/url.hpp>
#include <gtest/gtest.h>

#include "config.hpp"
#include "backend_failure_internal.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "string_utils.hpp"
#include "tg_kc_config.hpp"
#include "test_support.hpp"

TEST(llm_backend_parameters, executes_vllm_omni_sleep_and_wakeup_with_ack_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"server"})";
    cfg.llm.model_action = "omni-sleep";
    cfg.llm.api_options = R"({"stage_ids":[0,1],"level":2})";
    const hermit::public_api::HttpExecutor sleep_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/omni/sleep");
        EXPECT_EQ(request.body, R"({"level":2,"stage_ids":[0,1]})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "server");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"task_id":"sleep-0","status":"SUCCESS","stage_id":0,"rank":0,"freed_bytes":1024,"metadata":{}},{"task_id":"sleep-1","status":"SUCCESS","stage_id":1,"rank":0,"freed_bytes":2048,"metadata":{"device":"cuda"}}])",
            "application/json" };
    } };
    const std::string sleep_response{ hermit::llm::ExecuteVllmServerAction(cfg, sleep_executor) };
    EXPECT_EQ(nlohmann::json::parse(sleep_response).size(), 2U);

    cfg.llm.model_action = "omni-wake-up";
    cfg.llm.api_options = R"({"stage_ids":[0]})";
    const hermit::public_api::HttpExecutor wake_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/omni/wakeup");
        EXPECT_EQ(request.body, R"({"stage_ids":[0]})");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "server");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"task_id":"wake-0","status":"SUCCESS","stage_id":0,"rank":1,"freed_bytes":0,"metadata":{}}])",
            "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::ExecuteVllmServerAction(cfg, wake_executor)).at(0).at("status"), "SUCCESS");

    cfg.llm.model_action = "omni-sleep";
    cfg.llm.api_options = R"({"stage_ids":[0],"level":1})";
    for (const std::string malformed_response : { "{}", "[]", R"([{}])",
        R"([{"task_id":"t","status":"ERROR","stage_id":0,"rank":0,"freed_bytes":1,"metadata":{}}])",
        R"([{"task_id":"t","status":"SUCCESS","stage_id":2,"rank":0,"freed_bytes":1,"metadata":{}}])",
        R"([{"task_id":"t","status":"SUCCESS","stage_id":0,"rank":-1,"freed_bytes":1,"metadata":{}}])",
        R"([{"task_id":"t","status":"SUCCESS","stage_id":0,"rank":0,"freed_bytes":-1,"metadata":{}}])",
        R"([{"task_id":"t","status":"SUCCESS","stage_id":0,"rank":0,"freed_bytes":1,"metadata":[]}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
    cfg.llm.api_options = R"({"stage_ids":[0,1],"level":1})";
    const hermit::public_api::HttpExecutor missing_stage{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"task_id":"a","status":"SUCCESS","stage_id":0,"rank":0,"freed_bytes":0,"metadata":{}},{"task_id":"b","status":"SUCCESS","stage_id":0,"rank":1,"freed_bytes":0,"metadata":{}}])",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, missing_stage), hermit::CommandLineException);

    for (const std::string invalid_request : { "[]", R"({"stage_ids":[]})", R"({"stage_ids":[-1],"level":1})",
        R"({"stage_ids":[2147483648],"level":1})", R"({"stage_ids":[0],"level":3})",
        R"({"stage_ids":[0],"level":1,"extra":true})" })
    {
        cfg.llm.api_options = invalid_request;
        const hermit::public_api::HttpExecutor unused_invalid_request_executor{ [](const hermit::public_api::HttpRequestData&)
        {
            ADD_FAILURE() << "Invalid request must fail before transport";
            return hermit::public_api::HttpResponseData{ 200, "[]" };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_invalid_request_executor), hermit::CommandLineException)
            << invalid_request;
    }
    cfg.llm.api_options = "not-json";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid request must fail before transport";
        return hermit::public_api::HttpResponseData{ 200, "[]" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_executor), nlohmann::json::exception);
}

TEST(llm_backend_parameters, lists_vllm_omni_builtin_and_uploaded_voices)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "secret";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-voice"})";
    const std::string json{ R"({"voices":["default"],"uploaded_voices":[{"name":"custom","consent":"yes","created_at":1738660000,"file_size":123,"mime_type":"audio/wav","ref_text":"hello"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&json](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "vllm-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/audio/voices");
        EXPECT_EQ(request.options.authorization, "Bearer secret");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-voice");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, json, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListVllmOmniVoices(cfg, executor), json);

    for (const std::string invalid_body : { R"({"voices":[]})", R"({"voices":[],"uploaded_voices":"custom"})",
        R"({"voices":[1],"uploaded_voices":[]})", R"({"voices":[],"uploaded_voices":[{}]})",
        R"({"voices":["first"],"voices":[],"uploaded_voices":[]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListVllmOmniVoices(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, uploads_vllm_omni_voice_with_upstream_overwrite_semantics)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "secret";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-voice"})";
    cfg.vllm_omni_voice.name = "custom_voice";
    cfg.vllm_omni_voice.consent_record_id = "consent-1";
    cfg.vllm_omni_voice.reference_text = "hello";
    cfg.vllm_omni_voice.description = "warm voice";
    cfg.llm.audio_file = "sample.wav";
    const std::string registry{ R"({"voices":["default"],"uploaded_voices":[{"name":"custom_voice","consent":"consent-1","created_at":1738660000,"file_size":5,"mime_type":"audio/wav"}]})" };
    int requests{};
    bool expect_reference_text{ true };
    bool expect_description{ true };
    const hermit::public_api::HttpExecutor executor{ [&requests, &registry, &expect_reference_text, &expect_description, &cfg](const hermit::public_api::HttpRequestData& request)
    {
        ++requests;
        EXPECT_EQ(request.options.authorization, "Bearer secret");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-voice");
        if (requests == 1)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/v1/audio/voices");
            return hermit::public_api::HttpResponseData{ 200, registry, "application/json" };
        }
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/voices");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"audio_sample\"; filename=\"sample.wav\""));
        EXPECT_THAT(request.body, testing::HasSubstr("Content-Type: audio/wav\r\n\r\nAUDIO\r\n"));
        EXPECT_THAT(request.body, testing::Not(testing::HasSubstr("name=\"replace-voice\"")));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"consent\"\r\n\r\nconsent-1\r\n"));
        const bool has_reference_text{ request.body.find("name=\"ref_text\"") != std::string::npos };
        EXPECT_EQ(has_reference_text, expect_reference_text);
        if (expect_reference_text) EXPECT_THAT(request.body, testing::HasSubstr("name=\"ref_text\"\r\n\r\nhello\r\n"));
        const bool has_description{ request.body.find("name=\"speaker_description\"") != std::string::npos };
        EXPECT_EQ(has_description, expect_description);
        if (expect_description) EXPECT_THAT(request.body, testing::HasSubstr("name=\"speaker_description\"\r\n\r\nwarm voice\r\n"));
        const nlohmann::json response{ { "success", true }, { "voice", {
            { "name", cfg.vllm_omni_voice.name }, { "consent", "consent-1" }, { "created_at", 1738660001 },
            { "file_size", 5 }, { "mime_type", "audio/wav" } } } };
        return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
    } };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    { return std::string{ "AUDIO" }; } };
    std::string upload_response;
    try
    {
        upload_response = hermit::llm::UploadVllmOmniVoice(cfg, executor, reader);
    }
    catch (const std::exception& exception)
    {
        ADD_FAILURE() << "voice upload with an existing uploaded name failed: " << exception.what();
    }
    EXPECT_THAT(upload_response, testing::HasSubstr("\"success\":true"));
    EXPECT_EQ(requests, 2);

    cfg.vllm_omni_voice.reference_text.clear();
    cfg.vllm_omni_voice.description.clear();
    expect_reference_text = false;
    expect_description = false;
    requests = 0;
    EXPECT_THAT(hermit::llm::UploadVllmOmniVoice(cfg, executor, reader), testing::HasSubstr("\"success\":true"));
    EXPECT_EQ(requests, 2);

    cfg.vllm_omni_voice.name = "new_voice";
    requests = 0;
    EXPECT_THAT(hermit::llm::UploadVllmOmniVoice(cfg, executor, reader), testing::HasSubstr("\"success\":true"));
    EXPECT_EQ(requests, 2);
    cfg.vllm_omni_voice.name = "custom_voice";

    cfg.vllm_omni_voice.name = "bad/name";
    requests = 0;
    EXPECT_THROW(hermit::llm::UploadVllmOmniVoice(cfg, executor, reader), std::invalid_argument);
    EXPECT_EQ(requests, 0);

    cfg.vllm_omni_voice.name = "default";
    requests = 0;
    EXPECT_THROW(hermit::llm::UploadVllmOmniVoice(cfg, executor, reader), std::invalid_argument);
    EXPECT_EQ(requests, 1);

    cfg.vllm_omni_voice.name = "custom_voice";
    cfg.vllm_omni_voice.consent_record_id.clear();
    requests = 0;
    EXPECT_THROW(hermit::llm::UploadVllmOmniVoice(cfg, executor, reader), std::invalid_argument);
    EXPECT_EQ(requests, 0);
}

TEST(llm_backend_parameters, deletes_only_existing_vllm_omni_uploaded_voice)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-voice"})";
    cfg.vllm_omni_voice.name = "custom_voice";
    const std::string registry{ R"({"voices":["default","custom_voice"],"uploaded_voices":[{"name":"custom_voice","consent":"yes","created_at":1738660000,"file_size":5,"mime_type":"audio/wav"}]})" };
    int requests{};
    const hermit::public_api::HttpExecutor executor{ [&requests, &registry](const hermit::public_api::HttpRequestData& request)
    {
        ++requests;
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-voice");
        if (requests == 1)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            return hermit::public_api::HttpResponseData{ 200, registry, "application/json" };
        }
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/v1/audio/voices/custom_voice");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true,"message":"Voice deleted"})", "application/json" };
    } };
    EXPECT_THAT(hermit::llm::DeleteVllmOmniVoice(cfg, executor), testing::HasSubstr("\"success\":true"));
    EXPECT_EQ(requests, 2);

    cfg.vllm_omni_voice.name = "default";
    requests = 0;
    EXPECT_THROW(hermit::llm::DeleteVllmOmniVoice(cfg, executor), std::invalid_argument);
    EXPECT_EQ(requests, 1);

    cfg.vllm_omni_voice.name = "..";
    requests = 0;
    EXPECT_THROW(hermit::llm::DeleteVllmOmniVoice(cfg, executor), std::invalid_argument);
    EXPECT_EQ(requests, 0);
}

TEST(llm_backend_parameters, creates_vllm_omni_speech_and_streams_raw_audio)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"tts"})";
    cfg.llm.model = "Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice";
    cfg.llm.api_options = R"({"input":"Hello there.","voice":"vivian","response_format":"wav","language":"English"})";
    const std::string wav{ "RIFF\0WAVE\x01\x02", 10 };
    const hermit::public_api::HttpExecutor executor{ [&wav](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.target, "/v1/audio/speech");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "tts");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice");
        EXPECT_EQ(body.at("input"), "Hello there.");
        EXPECT_EQ(body.at("voice"), "vivian");
        return hermit::public_api::HttpResponseData{ 200, wav, "audio/wav;rate=24000", true };
    } };
    const auto response{ hermit::llm::CreateVllmOmniSpeech(cfg, executor, {}) };
    EXPECT_EQ(response.body, wav);
    EXPECT_TRUE(response.is_binary);

    const hermit::public_api::HttpExecutor format_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const auto body = nlohmann::json::parse(request.body);
        const std::string& format{ body.at("response_format").get_ref<const std::string&>() };
        const std::string content_type{ format == "mp3" ? "audio/mpeg" : format == "flac" ? "audio/flac" : "audio/ogg" };
        return hermit::public_api::HttpResponseData{ 200, "audio", content_type, true };
    } };
    for (const auto& format : { "mp3", "flac", "opus" })
    {
        cfg.llm.api_options = nlohmann::json{ {"input", "Hello"}, {"response_format", format} }.dump();
        EXPECT_EQ(hermit::llm::CreateVllmOmniSpeech(cfg, format_executor, {}).body, "audio");
    }

    cfg.llm.api_options = R"({"input":"Hello","response_format":"pcm","stream_format":"audio"})";
    const std::string pcm{ "\x01\x02\x03\x04", 4 };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&pcm](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("stream_format"), "audio");
        EXPECT_TRUE(handler(std::string_view{ pcm.data(), pcm.size() }));
        return hermit::public_api::HttpStreamResponseData{ 200, "audio/pcm;rate=24000" };
    } };
    EXPECT_EQ(hermit::llm::CreateVllmOmniSpeech(cfg, {}, stream_executor).body, pcm);

    cfg.llm.api_options = R"({"input":"Hello","response_format":"pcm","stream":true})";
    const std::string sse{
        "event: speech.audio.delta\r\ndata: {\"type\":\"speech.audio.delta\",\"audio\":\"AQIDBA==\",\"response_format\":\"pcm\",\"sample_rate\":24000,\"channels\":1}\r\n\r\n"
        "event: speech.audio.done\r\ndata: {\"type\":\"speech.audio.done\",\"duration\":1.2,\"usage\":{\"input_tokens\":1,\"output_tokens\":2,\"total_tokens\":3}}\r\n\r\n" };
    const hermit::public_api::HttpStreamExecutor sse_executor{ [&sse](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_TRUE(body.at("stream").get<bool>());
        EXPECT_EQ(body.at("response_format"), "pcm");
        EXPECT_TRUE(handler(std::string_view{ sse.data(), 73U }));
        EXPECT_TRUE(handler(std::string_view{ sse.data() + 73U, sse.size() - 73U }));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const auto sse_response{ hermit::llm::CreateVllmOmniSpeech(cfg, {}, sse_executor) };
    EXPECT_EQ(sse_response.body, pcm);
    EXPECT_EQ(sse_response.content_type, "audio/pcm");
    EXPECT_TRUE(sse_response.is_binary);

    for (const auto& invalid_sse : {
        "event: speech.audio.delta\ndata: {\"type\":\"speech.audio.delta\",\"audio\":\"%%%\",\"response_format\":\"pcm\",\"sample_rate\":24000,\"channels\":1}\n\n",
        "event: speech.audio.error\ndata: {\"type\":\"speech.audio.error\",\"error\":{\"message\":\"failed\"}}\n\n",
        "event: speech.audio.delta\ndata: {\"type\":\"speech.audio.delta\",\"audio\":\"AQIDBA==\",\"response_format\":\"pcm\",\"sample_rate\":24000,\"channels\":1}\n\n" })
    {
        const hermit::public_api::HttpStreamExecutor invalid_sse_executor{ [&invalid_sse](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            EXPECT_TRUE(handler(invalid_sse));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmOmniSpeech(cfg, {}, invalid_sse_executor), hermit::CommandLineException);
    }

    const std::string error_sse{
        "event: speech.audio.error\ndata: {\"type\":\"speech.audio.error\",\"error\":{\"message\":\"speech-server-secret-sentinel\"}}\n\n" };
    const hermit::public_api::HttpStreamExecutor error_sse_executor{ [&error_sse](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_TRUE(handler(error_sse));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    try
    {
        (void)hermit::llm::CreateVllmOmniSpeech(cfg, {}, error_sse_executor);
        FAIL() << "vLLM-Omni speech error events should terminate the request";
    }
    catch (const hermit::CommandLineException& error)
    {
        const std::string* description{ boost::get_error_info<hermit::error_info::Description>(error) };
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(*description, "vLLM-Omni speech generation failed");
        EXPECT_EQ(description->find("speech-server-secret-sentinel"), std::string::npos);
    }

    for (const auto& request_body : { "{}", R"({"input":3})", R"({"input":"Hello","speed":5})",
        R"({"input":"Hello","response_format":"aac"})", R"({"input":"Hello","stream":true,"speed":1.5})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::CreateVllmOmniSpeech(cfg, executor, stream_executor), hermit::CommandLineException)
            << request_body;
    }
}

TEST(llm_backend_parameters, generates_vllm_omni_audio_and_validates_binary_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"audio"})";
    cfg.llm.model = "stabilityai/stable-audio-open-1.0";
    cfg.llm.api_options = R"({"input":"Ocean waves","audio_length":5,"seed":42,"extra_params":{"steps":12}})";
    const std::string audio{ "RIFF\0WAVE\x01\x02", 10 };
    const hermit::public_api::HttpExecutor executor{ [&audio](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.target, "/v1/audio/generate");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "audio");
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "stabilityai/stable-audio-open-1.0");
        EXPECT_EQ(body.at("input"), "Ocean waves");
        EXPECT_EQ(body.at("audio_length"), 5);
        EXPECT_EQ(body.at("seed"), 42);
        EXPECT_EQ(body.at("extra_params").at("steps"), 12);
        return hermit::public_api::HttpResponseData{ 200, audio, "audio/wav;rate=44100", true };
    } };
    const auto response{ hermit::llm::GenerateVllmOmniAudio(cfg, executor) };
    EXPECT_EQ(response.body, audio);
    EXPECT_TRUE(response.is_binary);

    const hermit::public_api::HttpExecutor format_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const auto body = nlohmann::json::parse(request.body);
        const std::string& format{ body.at("response_format").get_ref<const std::string&>() };
        const std::string content_type{ format == "mp3" ? "audio/mpeg" : format == "flac" ? "audio/flac"
            : format == "pcm" ? "audio/pcm" : format == "opus" ? "audio/opus" : "audio/wav" };
        return hermit::public_api::HttpResponseData{ 200, "audio", content_type, true };
    } };
    for (const auto& format : { "wav", "mp3", "flac", "pcm", "opus" })
    {
        cfg.llm.api_options = nlohmann::json{ {"input", "Ocean waves"}, {"response_format", format} }.dump();
        EXPECT_EQ(hermit::llm::GenerateVllmOmniAudio(cfg, format_executor).body, "audio");
    }

    for (const auto& request_body : { "{}", R"({"input":3})", R"({"input":"sound","speed":5})",
        R"({"input":"sound","response_format":"aac"})",
        R"({"input":"sound","seed":"42"})", R"({"input":"sound","num_inference_steps":1.5})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::GenerateVllmOmniAudio(cfg, executor), hermit::CommandLineException) << request_body;
    }

    cfg.llm.api_options = R"({"input":"sound","response_format":"mp3"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "", "audio/mpeg", true };
    } };
    EXPECT_THROW(hermit::llm::GenerateVllmOmniAudio(cfg, invalid_response), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::GenerateVllmOmniAudio(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, creates_vllm_omni_batch_speech_and_validates_results)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"batch"})";
    cfg.llm.model = "Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice";
    cfg.llm.api_options = R"({"items":[{"input":"Hello","voice":"vivian"},{"input":""}],"language":"English","response_format":"wav"})";
    const std::string response_body{
        R"({"id":"speech-batch-1","total":2,"succeeded":1,"failed":1,"results":[)"
        R"({"index":0,"status":"success","audio_data":"AQIDBA==","media_type":"audio/wav",)"
        R"("usage":{"input_tokens":3,"output_tokens":2,"total_tokens":5,"input_token_details":{"text_tokens":2,"audio_tokens":1}}},)"
        R"({"index":1,"status":"error","error":"Input text cannot be empty"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.target, "/v1/audio/speech/batch");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "batch");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice");
        EXPECT_EQ(body.at("items").size(), 2U);
        EXPECT_EQ(body.at("language"), "English");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json; charset=utf-8" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateVllmOmniSpeechBatch(cfg, executor));
    EXPECT_EQ(response.at("succeeded"), 1U);
    EXPECT_EQ(response.at("failed"), 1U);
    EXPECT_EQ(response.at("results").at(0).at("audio_data"), "AQIDBA==");

    // Validation must retain the original encoded payload for the caller to decode on save.
    auto large_response = nlohmann::json::parse(response_body);
    const std::string encoded_audio(4U * 1024U * 1024U, 'A');
    large_response["results"][0]["audio_data"] = encoded_audio;
    const auto large_body = large_response.dump();
    const hermit::public_api::HttpExecutor large_executor{ [&large_body](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, large_body, "application/json" };
    } };
    const auto large_result = nlohmann::json::parse(hermit::llm::CreateVllmOmniSpeechBatch(cfg, large_executor));
    EXPECT_EQ(large_result.at("results").at(0).at("audio_data").get_ref<const std::string&>(), encoded_audio);

    for (const std::string malformed_request : {
        "{}", R"({"items":[]})", R"({"items":[{}]})", R"({"items":[{"input":1}]})",
        R"({"items":[{"input":"hello","speed":5}]})",
        R"({"items":[{"input":"hello","response_format":"aac"}]})" })
    {
        cfg.llm.api_options = malformed_request;
        EXPECT_THROW(hermit::llm::CreateVllmOmniSpeechBatch(cfg, executor), hermit::CommandLineException)
            << malformed_request;
    }
    cfg.llm.api_options = R"({"items":[{"input":"hello"}]})";

    for (const std::string malformed_response : {
        "{}",
        R"({"id":"batch","total":1,"succeeded":1,"failed":0,"results":[{"index":0,"status":"success","audio_data":"%%%","media_type":"audio/wav","usage":{"input_tokens":0,"output_tokens":0,"total_tokens":0,"input_token_details":{"text_tokens":0,"audio_tokens":0}}}]})",
        R"({"id":"batch","total":1,"succeeded":1,"failed":0,"results":[{"index":0,"status":"success","audio_data":"AQIDBA==","media_type":"audio/aac","usage":{"input_tokens":0,"output_tokens":0,"total_tokens":0,"input_token_details":{"text_tokens":0,"audio_tokens":0}}}]})",
        R"({"id":"batch","total":1,"succeeded":1,"failed":0,"results":[{"index":0,"status":"success","audio_data":"AQIDBA==","media_type":"audio/wav","usage":{"input_tokens":4,"output_tokens":0,"total_tokens":4,"input_token_details":{"text_tokens":1,"audio_tokens":1}}}]})",
        R"({"id":"batch","total":1,"succeeded":1,"failed":0,"results":[{"index":0,"status":"success","audio_data":"AQIDBA==","media_type":"audio/wav","usage":{"input_tokens":0,"output_tokens":0,"total_tokens":0,"input_token_details":{"text_tokens":18446744073709551615,"audio_tokens":1}}}]})",
        R"({"id":"batch","total":1,"succeeded":1,"failed":0,"results":[{"index":0,"status":"success","audio_data":"AQIDBA==","media_type":"audio/wav","usage":{"input_tokens":18446744073709551615,"output_tokens":1,"total_tokens":0,"input_token_details":{"text_tokens":18446744073709551615,"audio_tokens":0}}}]})",
        R"({"id":"batch","total":1,"succeeded":0,"failed":1,"results":[{"index":1,"status":"error","error":"failed"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmOmniSpeechBatch(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
}

TEST(llm_backend_parameters, rejects_conflicting_audio_multipart_fields_before_transport)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "fixture";
    cfg.llm.audio_file = "speech.wav";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{ "audio" }; } };
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&calls](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{};
    } };
    for (const auto* options : {
        R"({"timestamp_granularities":["word"],"timestamp_granularities[]":"segment"})",
        R"({"file":"other"})", R"({"model":"other"})", R"({"bad\r\nname":"value"})",
        R"({"timestamp_granularities":["word",42]})" })
    {
        SCOPED_TRACE(options);
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, executor, reader), std::invalid_argument);
        EXPECT_EQ(calls, 0);
    }
}

TEST(llm_backend_parameters, rejects_duplicate_image_and_audio_response_fields)
{
    hermit::Config cfg;
    cfg.llm.model = "fixture";
    cfg.llm.audio_file = "speech.wav";
    cfg.llm.api_options = R"({"prompt":"sample"})";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{ "audio" }; } };
    int calls{};
    const hermit::public_api::HttpExecutor image{ [&calls](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{ 200, R"({"created":1,"data":[],"data":[]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, image), hermit::CommandLineException);
    cfg.llm.api_options.clear();
    const hermit::public_api::HttpExecutor audio{ [&calls](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"a","text":"b"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, audio, reader), hermit::CommandLineException);
    EXPECT_EQ(calls, 2);
}

TEST(llm_backend_parameters, builds_vllm_audio_transcription_and_translation_multipart)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "asr-model";
    cfg.llm.audio_file = "speech.wav";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Trace":"speech-1"})";
    cfg.llm.api_options = R"({"language":"ja","response_format":"verbose_json","temperature":0.2,"stream":false,"timestamp_granularities":["word","segment"]})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::string audio_data{ "RIFF\0WAVE\x01\x02", 12 };
    const hermit::filesystem::FileReader reader{ [&audio_data](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech.wav" });
        EXPECT_EQ(mode, std::ios::binary);
        return audio_data;
    } };
    const auto expect_request = [&audio_data](const hermit::public_api::HttpRequestData& request,
        std::string_view target)
    {
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, target);
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary=HermitBoundary"));
        const std::string_view boundary{ request.content_type.data() + std::string_view{ "multipart/form-data; boundary=" }.size(),
            request.content_type.size() - std::string_view{ "multipart/form-data; boundary=" }.size() };
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "speech-1");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_NE(request.body.find("name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n"), std::string::npos);
        EXPECT_NE(request.body.find(audio_data), std::string::npos);
        EXPECT_NE(request.body.find("name=\"model\"\r\n\r\nasr-model\r\n"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"language\"\r\n\r\nja\r\n"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"temperature\"\r\n\r\n0.2\r\n"), std::string::npos);

        EXPECT_NE(request.body.find("name=\"timestamp_granularities[]\"\r\n\r\nsegment\r\n"), std::string::npos);
        EXPECT_NE(request.body.find("--" + std::string{ boundary } + "--\r\n"), std::string::npos);
    };
    const hermit::public_api::HttpExecutor transcription_executor{ [&expect_request](const hermit::public_api::HttpRequestData& request)
    {
        expect_request(request, "/v1/audio/transcriptions");
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized words"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::TranscribeVllmAudio(cfg, transcription_executor, reader), R"({"text":"recognized words"})");
    const char* audio_response_data{};
    const hermit::public_api::HttpExecutor large_response{ [&audio_response_data](const auto&)
    {
        std::string body(1024U * 1024U, 'a');
        audio_response_data = body.data();
        return hermit::public_api::HttpResponseData{ 200, std::move(body), "text/plain" };
    } };
    const auto transcription = hermit::llm::TranscribeVllmAudio(cfg, large_response, reader);
    EXPECT_EQ(transcription.size(), 1024U * 1024U);
    EXPECT_EQ(transcription.data(), audio_response_data);

    const hermit::public_api::HttpExecutor translation_executor{ [&expect_request](const hermit::public_api::HttpRequestData& request)
    {
        expect_request(request, "/v1/audio/translations");
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"translated words"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::TranslateVllmAudio(cfg, translation_executor, reader), R"({"text":"translated words"})");

    cfg.llm.api_options = R"({"file":"other.wav"})";
    EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, transcription_executor, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, streams_vllm_audio_translation_as_chat_completion_sse)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "whisper-model";
    cfg.llm.audio_file = "speech.wav";
    cfg.backend_connection.api_key = "api-token";
    cfg.llm.api_options = R"({"language":"it","stream":true,"stream_include_usage":true})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech.wav" });
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "audio-bytes" };
    } };
    const std::string content_chunk{ "data: {\"id\":\"tr-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"whisper-model\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Hello\"},\"finish_reason\":null}]}\r\n\r\n" };
    const std::string finish_chunk{ "data: {\"id\":\"tr-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"whisper-model\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n" };
    const std::string usage_chunk{ "data: {\"id\":\"tr-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"whisper-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":4,\"completion_tokens\":2,\"total_tokens\":6}}\n\n" };
    const std::string done{ "data: [DONE]\n\n" };
    std::string received;
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming translation must use the stream executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/translations");
        EXPECT_EQ(request.options.authorization, "Bearer api-token");
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_NE(request.body.find("name=\"file\"; filename=\"speech.wav\""), std::string::npos);
        EXPECT_NE(request.body.find("name=\"model\"\r\n\r\nwhisper-model"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"language\"\r\n\r\nit"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"stream\"\r\n\r\ntrue"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"stream_include_usage\"\r\n\r\ntrue"), std::string::npos);
        EXPECT_TRUE(stream_handler(std::string_view{ content_chunk }.substr(0, 37)));
        EXPECT_TRUE(stream_handler(std::string_view{ content_chunk }.substr(37)));
        EXPECT_TRUE(stream_handler(finish_chunk));
        EXPECT_TRUE(stream_handler(usage_chunk));
        EXPECT_TRUE(stream_handler(done));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    EXPECT_TRUE(hermit::llm::TranslateVllmAudio(cfg, http_executor, stream_executor, reader, handler));
    EXPECT_EQ(received, content_chunk + finish_chunk + usage_chunk + done);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_audio_translation_streams)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "whisper-model";
    cfg.llm.audio_file = "speech.wav";
    cfg.llm.api_options = R"({"stream":true})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "audio-bytes" };
    } };
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming translation must use the stream executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    const std::string valid_chunk{ "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"}}]}\n\n" };

    const std::vector<std::pair<std::string, std::string>> responses{
        { "text/event-stream", valid_chunk },
        { "text/event-stream", "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":4}}]}\n\ndata: [DONE]\n\n" },
        { "application/json", valid_chunk + "data: [DONE]\n\n" }
    };
    for (const auto& [content_type, body] : responses)
    {
        SCOPED_TRACE(content_type + ": " + body);
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&content_type, &body](
            const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_TRUE(stream_handler(body));
            return hermit::public_api::HttpStreamResponseData{ 200, content_type };
        } };
        EXPECT_THROW(hermit::llm::TranslateVllmAudio(cfg, http_executor, stream_executor, reader, handler),
            hermit::CommandLineException);
    }

    cfg.llm.api_options = R"({"stream":"true"})";
    const hermit::public_api::HttpStreamExecutor unused_stream_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        ADD_FAILURE() << "invalid stream options must be rejected before sending the request";
        return hermit::public_api::HttpStreamResponseData{};
    } };
    EXPECT_THROW(hermit::llm::TranslateVllmAudio(cfg, http_executor, unused_stream_executor, reader, handler),
        std::invalid_argument);
}

TEST(llm_backend_parameters, transcribes_pcm_with_vllm_realtime_session)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "https://vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "realtime-asr";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Trace":"realtime-2"})";
    cfg.llm.audio_file = "speech.pcm";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech.pcm" });
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "\x01\x02\x03\x04", 4 };
    } };
    std::vector<nlohmann::json> sent_events;
    std::string transcript;
    const hermit::public_api::HttpStreamHandler writer{ [&transcript](std::string_view delta)
    {
        transcript.append(delta);
        return true;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [&sent_events](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/realtime");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "realtime-2");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        std::string outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"type":"session.created","id":"session-1"})", false }));
        auto result{ source(outgoing) };
        while (result == hermit::public_api::WebsocketMessageSourceResult::kMessage)
        {
            sent_events.push_back(nlohmann::json::parse(outgoing));
            result = source(outgoing);
        }
        EXPECT_EQ(result, hermit::public_api::WebsocketMessageSourceResult::kWait);
        ASSERT_EQ(sent_events.size(), 4U);
        EXPECT_EQ(sent_events[0], nlohmann::json({ { "type", "session.update" }, { "model", "realtime-asr" } }));
        EXPECT_EQ(sent_events[1], nlohmann::json({ { "type", "input_audio_buffer.commit" } }));
        EXPECT_EQ(sent_events[2], nlohmann::json({ { "type", "input_audio_buffer.append" }, { "audio", "AQIDBA==" } }));
        EXPECT_EQ(sent_events[3], nlohmann::json({ { "type", "input_audio_buffer.commit" }, { "final", true } }));
        EXPECT_TRUE(handler({ R"({"type":"transcription.delta","delta":"hello "})", false }));
        EXPECT_FALSE(handler({ R"({"type":"transcription.done","text":"hello world","usage":{"input_tokens":2}})", false }));
    } };
    hermit::llm::TranscribeVllmRealtime(cfg, executor, reader, writer);
    EXPECT_EQ(transcript, "hello ");

    const hermit::public_api::WebsocketSessionExecutor invalid_event_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        std::string outgoing;
        EXPECT_TRUE(handler({ R"({"type":"session.created"})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        ASSERT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.update");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        ASSERT_EQ(nlohmann::json::parse(outgoing).at("type"), "input_audio_buffer.commit");
        EXPECT_THROW(handler({ R"({"type":"transcription.delta","delta":4})", false }), std::runtime_error);
    } };
    EXPECT_THROW(hermit::llm::TranscribeVllmRealtime(cfg, invalid_event_executor, reader, writer), hermit::CommandLineException);

    const hermit::filesystem::FileReader odd_size_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "abc" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeVllmRealtime(cfg, executor, odd_size_reader, writer), hermit::CommandLineException);

    cfg.llm.model.clear();
    EXPECT_THROW(hermit::llm::TranscribeVllmRealtime(cfg, executor, reader, writer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_vllm_omni_speech_over_text_input_websocket)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_path = "/";
    cfg.backend_connection.host = "https://omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.llm.model = "tts-model";
    cfg.llm.prompt = std::string(4095U, 'a') + "音声";
    cfg.llm.api_options = R"({"voice":"vivian","response_format":"pcm","stream_audio":true})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "an inline prompt must not read a file";
        return std::string{};
    } };
    const std::string audio{ "\x01\x02\x03\x04", 4 };
    std::string sent_text;
    const hermit::public_api::WebsocketSessionExecutor executor{ [&sent_text, &audio](
        const hermit::public_api::HttpRequestData& request, const hermit::public_api::WebsocketMessageSource& source,
        const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/audio/speech/stream");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        sent_text.clear();
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const auto config = nlohmann::json::parse(outgoing);
        EXPECT_EQ(config.at("type"), "session.config");
        EXPECT_EQ(config.at("model"), "tts-model");
        EXPECT_EQ(config.at("response_format"), "pcm");
        EXPECT_TRUE(config.at("stream_audio").get<bool>());
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        auto text_event = nlohmann::json::parse(outgoing);
        EXPECT_EQ(text_event.at("type"), "input.text");
        sent_text += text_event.at("text").get<std::string>();
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        text_event = nlohmann::json::parse(outgoing);
        EXPECT_EQ(text_event.at("type"), "input.text");
        sent_text += text_event.at("text").get<std::string>();
        EXPECT_EQ(sent_text, std::string(4095U, 'a') + "音声");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "input.done");
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);

        EXPECT_TRUE(handler({ R"({"type":"audio.start","utterance_index":0,"sentence_index":0,"format":"pcm","sample_rate":24000,"channels":1})", false }));
        EXPECT_TRUE(handler({ audio, true }));
        EXPECT_TRUE(handler({ R"({"type":"audio.done","utterance_index":0,"sentence_index":0,"total_bytes":4,"error":false})", false }));
        EXPECT_FALSE(handler({ R"({"type":"session.done","utterance_index":0,"total_sentences":1})", false }));
    } };
    const std::vector<std::string> segments{ hermit::llm::CreateVllmOmniSpeechStream(cfg, executor, reader) };
    ASSERT_EQ(segments.size(), 1U);
    EXPECT_EQ(segments.front(), audio);

    cfg.llm.prompt.clear();
    cfg.llm.prompt_file = "speech-prompt";
    const std::string file_prompt{ std::string(4095U, 'a') + "音声" };
    const hermit::filesystem::FileReader prompt_reader{ [&file_prompt](const std::filesystem::path& path, std::ios_base::openmode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech-prompt.txt" });
        return file_prompt;
    } };
    const std::vector<std::string> file_prompt_segments{
        hermit::llm::CreateVllmOmniSpeechStream(cfg, executor, prompt_reader) };
    ASSERT_EQ(file_prompt_segments.size(), 1U);
    EXPECT_EQ(file_prompt_segments.front(), audio);

    cfg.llm.prompt = std::string(4095U, 'a') + "音声";
    cfg.llm.prompt_file.clear();
    cfg.llm.api_options = R"({"split_granularity":"sentence","response_format":"pcm","stream_audio":true})";
    const auto split_segments{ hermit::llm::CreateVllmOmniSpeechStream(cfg, executor, reader) };
    ASSERT_EQ(split_segments.size(), 1U);
    EXPECT_EQ(split_segments.front(), audio);
}

TEST(llm_backend_parameters, rejects_duplicate_omni_websocket_inputs_before_connecting)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "fixture";
    cfg.llm.api_options = R"({"modalities":["text"]})";
    cfg.llm.api_websocket_messages = { R"({"type":"response.create","ty\u0070e":"session.close"})" };
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{}; } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const auto&, const auto&, const auto&)
    {
        ADD_FAILURE() << "Duplicate client event must not connect";
    } };
    const hermit::public_api::HttpStreamHandler writer{ [](std::string_view) { return true; } };
    EXPECT_THROW(hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_websocket_messages = { R"({"type":"response.create"})" };
    cfg.llm.api_options = R"({"modalities":["text"],"modali\u0074ies":["audio"]})";
    EXPECT_THROW(hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_path = "/";
    cfg.llm.api_options = "{}";
    cfg.vllm_omni_video.stream_events_file = "events.json";
    const hermit::filesystem::FileReader duplicate_events{ [](const auto&, auto)
    {
        return std::string{ R"([{"type":"video.query","ty\u0070e":"video.done"}])" };
    } };
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideo(cfg, executor, duplicate_events, writer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_duplicate_transcription_options_before_reading_audio)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"stream":false,"str\u0065am":true})";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto)
    {
        ADD_FAILURE() << "Duplicate options must be rejected before reading audio";
        return std::string{};
    } };
    const hermit::public_api::HttpExecutor http{ [](const auto&)
    {
        ADD_FAILURE() << "Duplicate options must not reach transport";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto&)
    {
        ADD_FAILURE() << "Duplicate options must not reach streaming transport";
        return hermit::public_api::HttpStreamResponseData{};
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, http, stream, reader, handler), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::TranscribeOllamaAudio(cfg, http, stream, reader, handler), hermit::CommandLineException);
}

TEST(llm_backend_parameters, runs_vllm_omni_duplex_session_until_graceful_close)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "https://duplex-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "duplex-token";
    cfg.llm.model = "Qwen/Qwen3-Omni";
    cfg.llm.api_options = R"({"modalities":["text","audio"]})";
    cfg.llm.api_websocket_messages = {
        R"({"type":"response.create","response":{"instructions":"hello"}})",
        R"({"type":"input_audio_buffer.append","audio":"AQID"})",
        R"({"type":"input.text.append","text":"and tomorrow?"})",
        R"({"type":"barge_in"})",
        R"({"type":"playback.ack","played_ms":10,"committed_ms":10,"truncate":true})",
        R"({"type":"response.create","response":{"instructions":"follow-up"}})" };
    cfg.vllm_omni_duplex.response_count = 2;
    cfg.http_headers = R"({"X-Trace":"duplex"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    std::string output;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "duplex session configuration must not read a file";
        return std::string{};
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&output](std::string_view chunk)
    {
        output.append(chunk);
        return true;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "duplex-host");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/realtime?duplex=1");
        EXPECT_EQ(request.options.authorization, "Bearer duplex-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "duplex");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const nlohmann::json update = nlohmann::json::parse(outgoing);
        EXPECT_EQ(update.at("type"), "session.update");
        EXPECT_EQ(update.at("session").at("model"), "Qwen/Qwen3-Omni");
        EXPECT_EQ(update.at("session").at("modalities"), nlohmann::json::array({ "text", "audio" }));
        EXPECT_TRUE(handler({ R"({"type":"session.created","server_event_seq":0,"session":{"id":"session-1","capabilities":{"text":true,"audio":true,"optional_input_modalities":["text"],"supports_barge_in":true,"supports_audio_truncate":true}}})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("server_event_seq"), 0U);
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "response.create");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "input_audio_buffer.append");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "input.text.append");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "barge_in");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_TRUE(nlohmann::json::parse(outgoing).at("truncate").get<bool>());
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":1})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("server_event_seq"), 1U);
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("response").at("instructions"), "follow-up");
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":2})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("server_event_seq"), 2U);
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.close");
        EXPECT_FALSE(handler({ R"({"type":"session.closed","server_event_seq":3})", false }));
    } };

    hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer);
    EXPECT_EQ(std::count(output.begin(), output.end(), '\n'), 4);
    EXPECT_NE(output.find(R"("type":"session.created")"), std::string::npos);
    EXPECT_NE(output.find(R"("type":"session.closed")"), std::string::npos);
}

TEST(llm_backend_parameters, closes_vllm_omni_duplex_before_sending_events_after_response_limit)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "duplex-host";
    cfg.llm.model = "Qwen/Qwen3-Omni";
    cfg.llm.api_options = R"({"modalities":["text"]})";
    cfg.llm.api_websocket_messages = {
        R"({"type":"response.create","response":{"instructions":"first"}})",
        R"({"type":"response.create","response":{"instructions":"must not be sent"}})" };
    cfg.vllm_omni_duplex.response_count = 1;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "duplex session configuration must not read a file";
        return std::string{};
    } };
    const hermit::public_api::HttpStreamHandler writer{ [](std::string_view) { return true; } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.update");
        EXPECT_TRUE(handler({ R"({"type":"session.created","server_event_seq":0,"session":{"id":"session-1","capabilities":{"text":true}}})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("response").at("instructions"), "first");
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":1})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.close");
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_FALSE(handler({ R"({"type":"session.closed","server_event_seq":2})", false }));
    } };

    hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer);
}

TEST(llm_backend_parameters, resumes_vllm_omni_duplex_session_and_validates_replayed_events)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "duplex-host";
    cfg.backend_connection.port = "8000";
    cfg.vllm_omni_duplex.resume_mode = true;
    cfg.vllm_omni_duplex.resume_session_id = "duplex-session-1";
    cfg.vllm_omni_duplex.resume_token = "resume-secret";
    cfg.vllm_omni_duplex.last_received_server_event_seq = 40;
    cfg.vllm_omni_duplex.response_count = 1;
    std::string output;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "duplex resume must not read a session configuration file";
        return std::string{};
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&output](std::string_view chunk)
    {
        output.append(chunk);
        return true;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.target, "/v1/realtime?duplex=1&autostart=0");
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const nlohmann::json resume = nlohmann::json::parse(outgoing);
        EXPECT_EQ(resume.at("type"), "session.resume");
        EXPECT_EQ(resume.at("session_id"), "duplex-session-1");
        EXPECT_EQ(resume.at("resume_token"), "resume-secret");
        EXPECT_EQ(resume.at("last_received_server_event_seq"), 40U);
        EXPECT_TRUE(handler({ R"({"type":"session.resumed","server_event_seq":41,"session_id":"duplex-session-1","session":{"id":"duplex-session-1","state":"open"},"attachment_generation":2,"resume_token":"rotated-secret"})", false }));
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":42,"response":{"id":"response-1"}})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("server_event_seq"), 42U);
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.close");
        EXPECT_FALSE(handler({ R"({"type":"session.closed","server_event_seq":43})", false }));
    } };

    hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer);
    EXPECT_NE(output.find(R"("type":"session.resumed")"), std::string::npos);
    EXPECT_NE(output.find(R"("resume_token":"rotated-secret")"), std::string::npos);
    EXPECT_NE(output.find(R"("type":"response.done")"), std::string::npos);
    EXPECT_NE(output.find(R"("type":"session.closed")"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_vllm_omni_duplex_events_without_advertised_capabilities)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "duplex-host";
    cfg.llm.model = "Qwen/Qwen3-Omni";
    cfg.llm.api_options = R"({"modalities":["text"]})";
    cfg.vllm_omni_duplex.response_count = 1;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "duplex session configuration must not read a file";
        return std::string{};
    } };
    const hermit::public_api::HttpStreamHandler writer{ [](std::string_view) { return true; } };
    const std::vector<std::string> unsupported_events{
        R"({"type":"barge_in"})",
        R"({"type":"turn.signal","event":"barge_in"})",
        R"({"type":"input.text.append","text":"unsupported"})",
        R"({"type":"conversation.item.truncate","item_id":"item-1","audio_end_ms":10})",
        R"({"type":"playback.ack","played_ms":10,"committed_ms":10,"truncate":true})" };
    for (const std::string& client_event : unsupported_events)
    {
        cfg.llm.api_websocket_messages = { client_event };
        const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::WebsocketMessageSource& source,
            const hermit::public_api::WebsocketMessageHandler& handler)
        {
            std::string outgoing;
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
            EXPECT_TRUE(handler({ R"({"type":"session.created","server_event_seq":0,"session":{"id":"session-1","capabilities":{"supports_barge_in":false,"supports_audio_truncate":false}}})", false }));
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
            EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
            source(outgoing);
        } };
        EXPECT_THROW(hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer), hermit::CommandLineException)
            << client_event;
    }
    cfg.llm.api_options = R"({"modalities":["text"],"extra_body":{"auto_response":false}})";
    cfg.llm.api_websocket_messages = { R"({"type":"input.text.append","text":"not enabled"})" };
    const hermit::public_api::WebsocketSessionExecutor text_input_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketMessageSource& source,
        const hermit::public_api::WebsocketMessageHandler& handler)
    {
        std::string outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_TRUE(handler({ R"({"type":"session.created","server_event_seq":0,"session":{"id":"session-1","capabilities":{"optional_input_modalities":["text"]}}})", false }));
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        source(outgoing);
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniDuplexSession(cfg, text_input_executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_options = R"({"modalities":["text"],"extra_body":{"auto_response":true}})";
    cfg.llm.api_websocket_messages = { R"({"type":"input.text.append","text":""})" };
    EXPECT_THROW(hermit::llm::RunVllmOmniDuplexSession(cfg, text_input_executor, reader, writer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, runs_vllm_omni_openpi_binary_policy_session)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "openpi-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "openpi-token";
    cfg.llm.api_options = R"({"requests":[{"observation":{"image":{"__ndarray__":true,"dtype":"|u1","shape":[2],"data_base64":"AQI="}}},{"endpoint":"reset"}]})";
    cfg.http_headers = R"({"X-Trace":"openpi"})";
    cfg.timeout_connect = 4;
    cfg.timeout_request = 19;
    std::string output;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "inline OpenPI requests must not read files";
        return std::string{};
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&output](std::string_view chunk)
    {
        output.append(chunk);
        return true;
    } };
    const hermit::public_api::WebsocketFrameSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "openpi-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.target, "/v1/realtime/robot/openpi");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.options.authorization, "Api-Key openpi-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "openpi");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 4 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 19 });

        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object({
            { "action_space", "joint_position" }, { "action_horizon", 8 } })) };
        ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));

        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        ASSERT_TRUE(outgoing.binary);
        const nlohmann::json inference = nlohmann::json::from_msgpack(outgoing.data);
        EXPECT_EQ(inference.at("endpoint"), "infer");
        const nlohmann::json& image{ inference.at("observation").at("image") };
        EXPECT_TRUE(image.at("__ndarray__").get<bool>());
        EXPECT_EQ(image.at("dtype"), "|u1");
        EXPECT_EQ(image.at("shape"), nlohmann::json::array({ 2 }));
        ASSERT_TRUE(image.at("data").is_binary());
        EXPECT_EQ(image.at("data").get_binary(), (std::vector<std::uint8_t>{ 1U, 2U }));
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);

        std::vector<std::uint8_t> action_data(32U, 0U);
        action_data[2] = 0x80U;
        action_data[3] = 0x3fU;
        std::vector<std::uint8_t> action_bytes{ 0x84U,
            0xc4U, 0x0bU, 0x5fU, 0x5fU, 0x6eU, 0x64U, 0x61U, 0x72U, 0x72U, 0x61U, 0x79U, 0x5fU, 0x5fU, 0xc3U,
            0xc4U, 0x04U, 0x64U, 0x61U, 0x74U, 0x61U, 0xc4U, 0x20U };
        action_bytes.insert(action_bytes.end(), action_data.begin(), action_data.end());
        const std::vector<std::uint8_t> action_metadata{ 0xc4U, 0x05U, 0x64U, 0x74U, 0x79U, 0x70U, 0x65U,
            0xa3U, 0x3cU, 0x66U, 0x34U, 0xc4U, 0x05U, 0x73U, 0x68U, 0x61U, 0x70U, 0x65U, 0x92U, 0x08U, 0x01U };
        action_bytes.insert(action_bytes.end(), action_metadata.begin(), action_metadata.end());
        ASSERT_TRUE(handler({ std::string{ action_bytes.begin(), action_bytes.end() }, true }));

        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        ASSERT_TRUE(outgoing.binary);
        const nlohmann::json reset = nlohmann::json::from_msgpack(outgoing.data);
        EXPECT_EQ(reset.at("endpoint"), "reset");
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const std::vector<std::uint8_t> reset_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object({ { "status", "reset successful" } })) };
        EXPECT_FALSE(handler({ std::string{ reset_bytes.begin(), reset_bytes.end() }, true }));
    } };

    hermit::llm::RunVllmOmniOpenPiSession(cfg, executor, reader, writer);
    std::vector<nlohmann::json> events;
    std::size_t offset{};
    while (offset < output.size())
    {
        const std::size_t end{ output.find('\n', offset) };
        ASSERT_NE(end, std::string::npos);
        events.push_back(nlohmann::json::parse(std::string_view{ output }.substr(offset, end - offset)));
        offset = end + 1U;
    }
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(events[0].at("type"), "policy_server_config");
    EXPECT_EQ(events[0].at("config").at("action_horizon"), 8);
    EXPECT_EQ(events[1].at("endpoint"), "infer");
    EXPECT_EQ(events[1].at("result").at("shape"), nlohmann::json::array({ 8, 1 }));
    EXPECT_EQ(events[1].at("result").at("data_base64").get<std::string>().size(), 44U);
    EXPECT_EQ(events[2].at("endpoint"), "reset");

    const hermit::public_api::WebsocketFrameSessionExecutor unavailable_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const nlohmann::json unavailable{ nlohmann::json::object({
            { "type", "error" }, { "message", "openpi-server-secret-sentinel" } }) };
        const std::vector<std::uint8_t> error_bytes{ nlohmann::json::to_msgpack(unavailable) };
        try
        {
            handler({ std::string{ error_bytes.begin(), error_bytes.end() }, true });
            ADD_FAILURE() << "OpenPI server error should terminate the session";
        }
        catch (const hermit::CommandLineException& error)
        {
            const std::string* description{ boost::get_error_info<hermit::error_info::Description>(error) };
            ASSERT_NE(description, nullptr);
            EXPECT_EQ(*description, "OpenPI server MessagePack frame must contain an object");
            EXPECT_EQ(description->find("openpi-server-secret-sentinel"), std::string::npos);
        }
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, unavailable_executor, reader, writer), hermit::CommandLineException);

    const hermit::public_api::WebsocketFrameSessionExecutor text_error_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        handler({ "openpi-text-error-secret-sentinel", false });
    } };
    try
    {
        hermit::llm::RunVllmOmniOpenPiSession(cfg, text_error_executor, reader, writer);
        FAIL() << "OpenPI text error frame should terminate the session";
    }
    catch (const hermit::CommandLineException& error)
    {
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(*description, "OpenPI server returned a text error frame");
        EXPECT_EQ(description->find("openpi-text-error-secret-sentinel"), std::string::npos);
    }

    cfg.llm.api_options = R"({"requests":[{}]})";
    const hermit::public_api::WebsocketFrameSessionExecutor empty_array_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object()) };
        ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const nlohmann::json empty_array{ nlohmann::json::object({
            { "__ndarray__", true }, { "data", nlohmann::json::binary(std::vector<std::uint8_t>{}) },
            { "dtype", "|u1" }, { "shape", nlohmann::json::array({ 0 }) } }) };
        const std::vector<std::uint8_t> response_bytes{ nlohmann::json::to_msgpack(empty_array) };
        EXPECT_THROW(handler({ std::string{ response_bytes.begin(), response_bytes.end() }, true }), hermit::CommandLineException);
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, empty_array_executor, reader, writer), hermit::CommandLineException);

    const auto make_action_array = [](const std::vector<std::size_t>& shape)
    {
        std::size_t element_count{ 1U };
        for (const std::size_t dimension : shape) element_count *= dimension;
        nlohmann::json shape_value = nlohmann::json::array();
        for (const std::size_t dimension : shape) shape_value.push_back(dimension);
        return nlohmann::json::object({ { "__ndarray__", true },
            { "data", nlohmann::json::binary(std::vector<std::uint8_t>(element_count * sizeof(float))) },
            { "dtype", "<f4" }, { "shape", std::move(shape_value) } });
    };
    const auto expect_invalid_action = [&](const nlohmann::json& policy_config, const nlohmann::json& action)
    {
        const hermit::public_api::WebsocketFrameSessionExecutor invalid_action_executor{ [&](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
        {
            hermit::public_api::WebsocketMessage outgoing;
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
            const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(policy_config) };
            ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));
            ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
            const std::vector<std::uint8_t> action_bytes{ nlohmann::json::to_msgpack(action) };
            handler({ std::string{ action_bytes.begin(), action_bytes.end() }, true });
        } };
        EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, invalid_action_executor, reader, writer),
            hermit::CommandLineException);
    };

    cfg.llm.api_options = R"({"requests":[{}]})";
    expect_invalid_action(nlohmann::json::object({ { "action_horizon", 8 } }), make_action_array({ 7U, 2U }));
    expect_invalid_action(nlohmann::json::object({ { "max_action_horizon", 8 } }), make_action_array({ 9U, 1U }));
    expect_invalid_action(nlohmann::json::object({ { "action_dim", 2 } }), make_action_array({ 8U, 1U }));
    expect_invalid_action(nlohmann::json::object({ { "action_keys", nlohmann::json::array({ "left", "right" }) } }),
        nlohmann::json::object({ { "left", make_action_array({ 8U, 1U }) } }));
    expect_invalid_action(nlohmann::json::object({ { "action_keys", nlohmann::json::array({ "left", "right" }) } }),
        nlohmann::json::object({ { "left", make_action_array({ 8U, 1U }) }, { "right", make_action_array({ 2U, 8U, 1U }) } }));

    cfg.llm.api_options = R"({"requests":[{"observation":{"image":{"__ndarray__":true,"dtype":"|u1","shape":[3],"data_base64":"AQI="}}}]})";
    const hermit::public_api::WebsocketFrameSessionExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource&, const hermit::public_api::WebsocketMessageHandler&)
    {
        ADD_FAILURE() << "invalid OpenPI ndarray must be rejected before connecting";
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, unused_executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_options = R"({"requests":[{"image":{"__ndarray__":true,"dtype":"|u1","shape":[1],"data_base64":"AQI"}}]})";
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, unused_executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_options = R"({"requests":[{"image":{"__ndarray__":true,"dtype":"|u1","shape":[1],"data_base64":"AB=="}}]})";
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, unused_executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_options = R"({"requests":[{"image":{"__ndarray__":true,"dtype":"|f4","shape":[1],"data_base64":"AAAAAA=="}}]})";
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, unused_executor, reader, writer), hermit::CommandLineException);

    cfg.llm.api_options = R"({"requests":[{"endpoint":"reset"}]})";
    const hermit::public_api::WebsocketFrameSessionExecutor invalid_reset_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object()) };
        ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const std::vector<std::uint8_t> reset_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object({ { "status", "failed" } })) };
        handler({ std::string{ reset_bytes.begin(), reset_bytes.end() }, true });
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, invalid_reset_executor, reader, writer), hermit::CommandLineException);

    cfg.llm.api_options = R"({"requests":[{}]})";
    const hermit::public_api::WebsocketFrameSessionExecutor binary_key_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object()) };
        ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const std::vector<std::uint8_t> binary_key_message{ 0x81U, 0xc4U, 0x01U, 0x61U, 0xc0U };
        handler({ std::string{ binary_key_message.begin(), binary_key_message.end() }, true });
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, binary_key_executor, reader, writer), hermit::CommandLineException);

    const hermit::public_api::WebsocketFrameSessionExecutor deeply_nested_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        hermit::public_api::WebsocketMessage outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        std::vector<std::uint8_t> nested_message(257U, 0x91U);
        nested_message.push_back(0xc0U);
        handler({ std::string{ nested_message.begin(), nested_message.end() }, true });
    } };
    EXPECT_THROW(hermit::llm::RunVllmOmniOpenPiSession(cfg, deeply_nested_executor, reader, writer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_vllm_omni_openpi_requested_sample_count)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "openpi-host";
    cfg.llm.api_options = R"({"requests":[{"sampling_params":{"n":2},"observation":{"state":[1,2,3]}}]})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode) { return std::string{}; } };
    std::string output;
    const hermit::public_api::HttpStreamHandler writer{ [&output](std::string_view chunk)
    {
        output.append(chunk);
        return true;
    } };

    const auto run_with_shape = [&](const std::vector<std::size_t>& shape)
    {
        const hermit::public_api::WebsocketFrameSessionExecutor executor{ [&shape](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::WebsocketFrameSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
        {
            hermit::public_api::WebsocketMessage outgoing;
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
            const std::vector<std::uint8_t> config_bytes{ nlohmann::json::to_msgpack(nlohmann::json::object({ { "action_horizon", 4 } })) };
            ASSERT_TRUE(handler({ std::string{ config_bytes.begin(), config_bytes.end() }, true }));
            ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
            const nlohmann::json request = nlohmann::json::from_msgpack(outgoing.data);
            EXPECT_EQ(request.at("sampling_params").at("n"), 2);
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);

            nlohmann::json response_shape = nlohmann::json::array();
            for (const std::size_t dimension : shape) response_shape.push_back(dimension);
            const nlohmann::json action = nlohmann::json::object({
                { "__ndarray__", true }, { "data", nlohmann::json::binary(std::vector<std::uint8_t>(shape[0] * shape[1] * shape[2] * 4U, 0U)) },
                { "dtype", "<f4" }, { "shape", std::move(response_shape) } });
            const std::vector<std::uint8_t> response_bytes{ nlohmann::json::to_msgpack(action) };
            handler({ std::string{ response_bytes.begin(), response_bytes.end() }, true });
        } };
        hermit::llm::RunVllmOmniOpenPiSession(cfg, executor, reader, writer);
    };

    run_with_shape({ 2U, 4U, 1U });
    EXPECT_THROW(run_with_shape({ 1U, 4U, 1U }), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_vllm_omni_video_events_and_validates_session_lifecycle)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "Qwen/Qwen3-Omni";
    cfg.llm.api_path = "/";
    cfg.llm.api_options = R"({"modalities":["text"],"num_frames":4})";
    cfg.vllm_omni_video.stream_events_file = "video-events.json";
    cfg.backend_connection.host = "omni-video-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "omni-video-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-output-token"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 17;
    std::string input_events{ R"([{"type":"video.frame","data":"aGVsbG8=","frame_id":"frame-1","pts_ms":0},)"
        R"({"type":"audio.chunk","data":"AQIDBA=="},{"type":"video.query","text":"Describe this scene"}])" };
    const hermit::filesystem::FileReader reader{ [&input_events](const std::filesystem::path& path, std::ios_base::openmode)
    {
        EXPECT_EQ(path.filename(), "video-events.json");
        return input_events;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "omni-video-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/video/chat/stream");
        EXPECT_EQ(request.options.authorization, "Bearer omni-video-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-output-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 17 });
        std::vector<nlohmann::json> outgoing;
        std::string message;
        auto result{ source(message) };
        while (result == hermit::public_api::WebsocketMessageSourceResult::kMessage)
        {
            outgoing.push_back(nlohmann::json::parse(message));
            result = source(message);
        }
        ASSERT_EQ(result, hermit::public_api::WebsocketMessageSourceResult::kWait);
        ASSERT_EQ(outgoing.size(), 5U);
        EXPECT_EQ(outgoing[0].at("type"), "session.config");
        EXPECT_EQ(outgoing[0].at("model"), "Qwen/Qwen3-Omni");
        EXPECT_EQ(outgoing[0].at("modalities"), nlohmann::json::array({ "text" }));
        EXPECT_EQ(outgoing[1].at("type"), "video.frame");
        EXPECT_EQ(outgoing[1].at("data"), "aGVsbG8=");
        EXPECT_EQ(outgoing[2].at("type"), "audio.chunk");
        EXPECT_EQ(outgoing[3].at("type"), "video.query");
        EXPECT_EQ(outgoing[4].at("type"), "video.done");
        EXPECT_EQ(source(message), hermit::public_api::WebsocketMessageSourceResult::kWait);

        EXPECT_TRUE(handler({ R"({"type":"response.start"})", false }));
        EXPECT_TRUE(handler({ R"({"type":"response.text.delta","delta":"A person"})", false }));
        EXPECT_TRUE(handler({ R"({"type":"response.text.done","text":"A person walks."})", false }));
        EXPECT_TRUE(handler({ R"({"type":"response.output_audio.delta","data":"UklGRg==","format":"wav"})", false }));
        EXPECT_TRUE(handler({ R"({"type":"response.output_audio.done"})", false }));
        EXPECT_FALSE(handler({ R"({"type":"session.done"})", false }));
    } };
    std::vector<std::string> response_events;
    const hermit::public_api::HttpStreamHandler writer{ [&response_events](std::string_view event)
    {
        response_events.emplace_back(event);
        return true;
    } };
    try
    {
        hermit::llm::StreamVllmOmniVideo(cfg, executor, reader, writer);
    }
    catch (const hermit::Exception& exception)
    {
        FAIL() << boost::diagnostic_information(exception);
    }
    ASSERT_EQ(response_events.size(), 6U);
    EXPECT_EQ(nlohmann::json::parse(response_events[1]).at("delta"), "A person");
    EXPECT_EQ(nlohmann::json::parse(response_events[3]).at("data"), "UklGRg==");
    EXPECT_EQ(nlohmann::json::parse(response_events.back()).at("type"), "session.done");

    const hermit::public_api::WebsocketSessionExecutor unused_executor{
        [](const hermit::public_api::HttpRequestData&, const hermit::public_api::WebsocketMessageSource&,
            const hermit::public_api::WebsocketMessageHandler&)
        {
            ADD_FAILURE() << "invalid video stream events must be rejected before transport";
        } };
    const auto rejects_events = [&](const std::string& events)
    {
        input_events = events;
        EXPECT_THROW(hermit::llm::StreamVllmOmniVideo(cfg, unused_executor, reader, writer), hermit::CommandLineException)
            << events;
    };
    rejects_events("{}");
    rejects_events("[]");
    rejects_events(R"([{"type":"video.frame","data":"!!!!"},{"type":"video.query","text":"Describe this scene"}])");
    rejects_events(R"([{"type":"video.frame","data":"aGVsbG8="}])");
    rejects_events(R"([{"type":"video.query","text":"Describe this scene"},{"type":"video.frame","data":"aGVsbG8="}])");
    rejects_events(R"([{"type":"video.frame","data":"aGVsbG8="},{"type":"video.query","text":""}])");
    rejects_events(R"([{"type":"video.frame","data":"aGVsbG8="},{"type":"unknown"}])");
    input_events = "not-json";
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideo(cfg, unused_executor, reader, writer), nlohmann::json::exception);
    input_events = R"([{"type":"video.frame","data":"aGVsbG8="},{"type":"video.query","text":"Describe this scene"}])";

    cfg.llm.api_options = R"({"num_frames":0})";
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideo(cfg, executor, reader, writer), hermit::CommandLineException);
    cfg.llm.api_options = R"({"modalities":["text"],"num_frames":4})";

    const hermit::public_api::WebsocketSessionExecutor error_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        std::string outgoing;
        while (source(outgoing) == hermit::public_api::WebsocketMessageSourceResult::kMessage) {}
        EXPECT_TRUE(handler({ R"({"type":"error","message":"bad frame"})", false }));
        EXPECT_FALSE(handler({ R"({"type":"session.done"})", false }));
    } };
    std::vector<std::string> error_events;
    const hermit::public_api::HttpStreamHandler error_writer{ [&error_events](std::string_view event)
    {
        error_events.emplace_back(event);
        return true;
    } };
    hermit::llm::StreamVllmOmniVideo(cfg, error_executor, reader, error_writer);
    ASSERT_EQ(error_events.size(), 2U);
    EXPECT_EQ(nlohmann::json::parse(error_events.front()).at("message"), "bad frame");
}

TEST(llm_backend_parameters, streams_vllm_omni_video_output_to_fragmented_mp4)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "BestWishYsh/Helios-Distilled";
    cfg.llm.api_path = "/";
    cfg.llm.api_options = R"({"prompt":"A serene sunrise","width":640,"height":384,"fps":16,"num_frames":99,"streaming_pacing":{"enabled":true,"mode":"client_playhead"}})";
    cfg.llm.output_file = "generated.mp4";
    cfg.vllm_omni_video.output_controls_file = "video-controls.json";
    cfg.backend_connection.host = "omni-video-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-video-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-output-token"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 180;
    std::string controls_json{ R"([{"at":0,"event":{"type":"session.playback","position_seconds":0.5}},)"
        R"({"at":0,"event":{"type":"session.interaction","interaction":{"event_id":"sunlight","event":{"prompt":"Sunlight breaks through"}}}},)"
        R"({"at":0,"event":{"type":"session.ping"}},{"at":0,"event":{"type":"session.stop"}}])" };
    const hermit::filesystem::FileReader controls_reader{ [&controls_json](const std::filesystem::path& path, std::ios_base::openmode)
    {
        EXPECT_EQ(path.filename(), "video-controls.json");
        return controls_json;
    } };

    std::vector<std::pair<std::string, std::ios_base::openmode>> writes;
    std::string media;
    const char* binary_address{};
    const hermit::filesystem::FileWriter file_writer{ [&writes, &media, &binary_address](const std::filesystem::path& path,
        const char* data, std::size_t size, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename(), "generated.mp4");
        if (size) EXPECT_EQ(data, binary_address);
        writes.emplace_back(std::string{ data, size }, mode);
        if ((mode & std::ios_base::trunc) != 0) media.clear();
        media.append(data, size);
    } };
    std::vector<std::string> events;
    const hermit::public_api::HttpStreamHandler event_writer{ [&events](std::string_view event)
    {
        events.emplace_back(event);
        return true;
    } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [&binary_address](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "omni-video-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/realtime/video");
        EXPECT_EQ(request.options.authorization, "Bearer omni-video-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-output-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 180 });
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const nlohmann::json start = nlohmann::json::parse(outgoing);
        EXPECT_EQ(start.at("type"), "session.start");
        EXPECT_EQ(start.at("format"), "m4s");
        EXPECT_EQ(start.at("model"), "BestWishYsh/Helios-Distilled");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"type":"video.start","request_id":"req-1","format":"m4s"})", false }));
        std::vector<nlohmann::json> outgoing_controls;
        auto control_result{ source(outgoing) };
        while (control_result == hermit::public_api::WebsocketMessageSourceResult::kMessage)
        {
            outgoing_controls.push_back(nlohmann::json::parse(outgoing));
            control_result = source(outgoing);
        }
        ASSERT_EQ(outgoing_controls.size(), 4U);
        EXPECT_EQ(outgoing_controls.at(0).at("type"), "session.playback");
        EXPECT_EQ(outgoing_controls.at(0).at("position_seconds"), 0.5);
        EXPECT_EQ(outgoing_controls.at(1).at("type"), "session.interaction");
        EXPECT_EQ(outgoing_controls.at(2).at("type"), "session.ping");
        EXPECT_EQ(outgoing_controls.at(3).at("type"), "session.stop");
        EXPECT_EQ(control_result, hermit::public_api::WebsocketMessageSourceResult::kDone);
        EXPECT_TRUE(handler({ R"({"type":"video.chunk_metadata","request_id":"req-1","byte_length":3,"num_frames":1})", false }));
        const hermit::public_api::WebsocketMessage binary{ "abc", true };
        binary_address = binary.data.data();
        EXPECT_TRUE(handler(binary));
        EXPECT_TRUE(handler({ R"({"type":"video.chunk_metadata","request_id":"req-1","byte_length":0,"num_frames":0})", false }));
        EXPECT_TRUE(handler({ "", true }));
        EXPECT_FALSE(handler({ R"({"type":"session.done","request_id":"req-1","chunks":2,"stopped":true})", false }));
    } };

    hermit::llm::StreamVllmOmniVideoOutput(cfg, executor, controls_reader, file_writer, event_writer);
    EXPECT_EQ(media, "abc");
    ASSERT_EQ(writes.size(), 2U);
    EXPECT_EQ(writes.front().first, "abc");
    EXPECT_NE((writes.front().second & std::ios_base::trunc), std::ios_base::openmode{});
    EXPECT_NE((writes.at(1).second & std::ios_base::app), std::ios_base::openmode{});
    EXPECT_EQ(events.size(), 4U);
    EXPECT_EQ(nlohmann::json::parse(events.at(1)).at("byte_length"), 3);
    EXPECT_EQ(nlohmann::json::parse(events.at(2)).at("byte_length"), 0);
    EXPECT_EQ(nlohmann::json::parse(events.back()).at("type"), "session.done");

    int failed_writes{};
    const hermit::filesystem::FileWriter failing_writer{ [&failed_writes](const std::filesystem::path&,
        const char*, std::size_t, std::ios_base::openmode)
    {
        ++failed_writes;
        throw std::runtime_error{ "injected write failure" };
    } };
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideoOutput(
        cfg, executor, controls_reader, failing_writer, event_writer), std::runtime_error);
    EXPECT_EQ(failed_writes, 1);

    const hermit::public_api::WebsocketSessionExecutor invalid_count{
        [](const hermit::public_api::HttpRequestData&, const hermit::public_api::WebsocketMessageSource& source,
            const hermit::public_api::WebsocketMessageHandler& handler)
        {
            std::string outgoing;
            EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
            EXPECT_TRUE(handler({ R"({"type":"video.start","request_id":"req-1","format":"m4s"})", false }));
            handler({ R"({"type":"session.done","request_id":"req-1","chunks":18446744073709551615,"stopped":false})", false });
        } };
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideoOutput(
        cfg, invalid_count, controls_reader, file_writer, event_writer), std::runtime_error);

    cfg.llm.api_options = R"({"prompt":"test","streaming_pacing":{"enabled":true}})";
    cfg.vllm_omni_video.output_controls_file.clear();
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideoOutput(cfg, executor, controls_reader, file_writer, event_writer), hermit::CommandLineException);

    cfg.llm.api_options = R"({"prompt":"test"})";
    cfg.vllm_omni_video.output_controls_file = "video-controls.json";
    const hermit::public_api::WebsocketSessionExecutor unused_executor{
        [](const hermit::public_api::HttpRequestData&, const hermit::public_api::WebsocketMessageSource&,
            const hermit::public_api::WebsocketMessageHandler&)
        {
            ADD_FAILURE() << "invalid video output controls must be rejected before transport";
        } };
    const auto rejects_controls = [&](const std::string& schedule)
    {
        controls_json = schedule;
        EXPECT_THROW(hermit::llm::StreamVllmOmniVideoOutput(
            cfg, unused_executor, controls_reader, file_writer, event_writer), hermit::CommandLineException) << schedule;
    };
    rejects_controls("{}");
    rejects_controls(R"([{"at":-1,"event":{"type":"session.ping"}}])");
    rejects_controls(R"([{"at":2,"event":{"type":"session.ping"}},{"at":1,"event":{"type":"session.ping"}}])");
    rejects_controls(R"([{"at":0,"event":{"type":"unknown"}}])");
    rejects_controls(R"([{"at":0,"event":{"type":"session.playback","position_seconds":-1}}])");
    rejects_controls(R"([{"at":0,"event":{"type":"session.ping","unexpected":true}}])");
    rejects_controls(R"([{"at":0,"event":{"type":"session.stop"}},{"at":1,"event":{"type":"session.ping"}}])");

    controls_json = "not-json";
    EXPECT_THROW(hermit::llm::StreamVllmOmniVideoOutput(
        cfg, unused_executor, controls_reader, file_writer, event_writer), nlohmann::json::exception);
}

TEST(llm_backend_parameters, sends_vllm_decisions_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    cfg.http_headers = R"({"X-Proxy-Token":"decision"})";
    cfg.llm.api_options = R"({"model":"Qwen/Qwen3-0.6B","input":[{"role":"user","content":[{"type":"input_text","text":"The package arrived broken."}]}],"questions":[{"type":"predicate","name":"damaged","instructions":"Is the item damaged?"},{"type":"choice","name":"team","instructions":"Which team?","choices":[{"value":"returns"},{"value":"billing"}]},{"type":"score","instructions":"How severe?","levels":[{"label":"minor"},{"label":"major"}]}],"joint":false,"safety_identifier":"request-42"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/decisions");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_TRUE(request.headers.contains("X-Proxy-Token"));
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "decision");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("questions").size(), 3U);
        EXPECT_EQ(sent.at("input").at(0).at("content").at(0).at("text"), "The package arrived broken.");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"decision-1","object":"decision","created":1790000000,"model":"Qwen/Qwen3-0.6B","answers":[{"type":"predicate","name":"damaged","value":true},{"type":"choice","name":"team","value":"returns"},{"type":"score","value":0.8}],"usage":{"input_tokens":24,"output_tokens":3}})" };
    } };
    const std::string response{ hermit::llm::CreateVllmDecision(cfg, executor) };
    EXPECT_NE(response.find("\"answers\""), std::string::npos);

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid vLLM Decisions request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":[]})" };
    } };
    for (const std::string options : {
        R"({"model":"m","input":4,"questions":[{"type":"predicate","instructions":"q"}]})",
        R"({"model":"m","input":"text","questions":[]})",
        R"({"model":"m","input":"text","questions":[{"type":"unknown","instructions":"q"}]})",
        R"({"model":"m","input":"text","questions":[{"type":"choice","instructions":"q","choices":[{"value":"only one"}]}]})",
        R"({"model":"m","input":"text","questions":[{"type":"score","instructions":"q","levels":[{"label":"one"}]}]})",
        R"({"model":"m","input":[{"role":"assistant","content":"text"}],"questions":[{"type":"predicate","instructions":"q"}]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmDecision(cfg, unused_executor), hermit::CommandLineException) << options;
    }

    cfg.llm.api_options = R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":"q"}]})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":[]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmDecision(cfg, invalid_response_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor duplicate_response{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":[],"answers":[{}]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmDecision(cfg, duplicate_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_vllm_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.api_options = R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "test-model");
        EXPECT_EQ(sent.at("max_tokens"), 32);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_vllm_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"test-model","stop_reason":"end_turn"})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateAnthropicMessages(cfg, executor));
    EXPECT_EQ(response.at("id"), "msg_vllm_1");
}

TEST(llm_backend_parameters, explains_rust_frontend_501_for_vllm_messages_and_render)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"model":"m","max_tokens":16,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor rust_frontend{ [](const hermit::public_api::HttpRequestData& request)
    {
        const std::string message{ "POST " + request.target + " is not supported by the Rust frontend yet. "
            "Set VLLM_USE_RUST_FRONTEND=0 to use the Python frontend. rust-server-secret-sentinel" };
        return hermit::public_api::HttpResponseData{ 501,
            nlohmann::json{ { "error", { { "message", message }, { "type", "NotImplementedError" }, { "code", 501 } } } }.dump(),
            "application/json" };
    } };
    const auto expect_python_frontend_hint = [](auto&& operation)
    {
        try
        {
            operation();
            FAIL() << "Rust frontend 501 should produce an actionable error";
        }
        catch (const hermit::CommandLineException& error)
        {
            const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
            ASSERT_NE(description, nullptr);
            EXPECT_NE(description->find("VLLM_USE_RUST_FRONTEND=0"), std::string::npos);
            EXPECT_EQ(description->find("rust-server-secret-sentinel"), std::string::npos);
        }
    };
    expect_python_frontend_hint([&] { (void)hermit::llm::CreateAnthropicMessages(cfg, rust_frontend); });

    cfg.llm.api_path = "/v1/messages/render";
    expect_python_frontend_hint([&] { (void)hermit::llm::CreateVllmRender(cfg, rust_frontend); });

    const hermit::public_api::HttpExecutor ambiguous_frontend{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 501,
            R"({"error":{"message":"ordinary error","message":"Rust frontend"}})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, ambiguous_frontend), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, streams_vllm_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.api_options = R"({"model":"test-model","max_tokens":10,"messages":[{"role":"user","content":"hello"}],"stream":true})";
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const std::string chunk{ "event: message_start\ndata: {\"type\":\"message_start\"}\n\n" };
        EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_NE(received.find("message_start"), std::string::npos);
}

TEST(llm_backend_parameters, counts_anthropic_message_tokens_for_vllm_and_llama_cpp)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"messages-count"})";
    cfg.llm.api_options = R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/messages/count_tokens");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "messages-count");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"input_tokens":17,"context_management":{"original_input_tokens":17}})", "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CountAnthropicMessageTokens(cfg, executor));
    EXPECT_EQ(response.at("input_tokens"), 17);
    EXPECT_EQ(response.at("context_management").at("original_input_tokens"), 17);

    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"messages-count"})";
    const hermit::public_api::HttpExecutor llama_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/v1/messages/count_tokens");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "messages-count");
        return hermit::public_api::HttpResponseData{ 200, R"({"input_tokens":23})", "application/json" };
    } };
    const nlohmann::json llama_response = nlohmann::json::parse(hermit::llm::CountAnthropicMessageTokens(cfg, llama_executor));
    EXPECT_EQ(llama_response.at("input_tokens"), 23);
}

TEST(llm_backend_parameters, sends_vllm_systemone_request_and_validates_answers)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    cfg.http_headers = R"({"X-Proxy-Token":"systemone"})";
    cfg.llm.api_options = R"({"model":"Qwen/Qwen3-0.6B","state":{"ticket":"charged twice"},"questions":{"team":{"type":"choice","instructions":"Which team?","criteria":{"billing":"payments and refunds","shipping":"deliveries"}},"urgent":{"type":"noul","instructions":"Is a reply urgent?","criteria":{"true":"account locked"}},"tone":{"type":"score","instructions":"How upset?","criteria":["calm","annoyed","furious"]}},"joint":false,"cache_salt":"test-salt"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/systemone");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        EXPECT_TRUE(request.headers.contains("X-Proxy-Token"));
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "systemone");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("state").at("ticket"), "charged twice");
        EXPECT_EQ(sent.at("questions").size(), 3U);
        EXPECT_FALSE(sent.at("joint").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"answers":{"team":{"type":"choice","choice":"billing","probabilities":{"billing":0.97,"shipping":0.03},"confidence":0.90},"urgent":{"type":"noul","noul":0.02},"tone":{"type":"score","score":0.6,"legend":{"0":"calm","1":"annoyed","2":"furious"}}},"usage":{"input_tokens":24,"output_tokens":3}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmSystemOne(cfg, executor).find("urgent"), std::string::npos);

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid vLLM System One request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":{}})" };
    } };
    for (const std::string options : { R"({"model":"m","questions":{"q":{"type":"noul"}}})",
        R"({"model":"m","state":"x","questions":[]})",
        R"({"model":"m","state":"x","joint":"yes","questions":{"q":{"type":"noul"}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"choice","criteria":{}}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"score","criteria":["only"]}}})",
        R"({"model":"m","state":"x","questions":{"q":{"type":"noul","criteria":{"maybe":"bad"}}}})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmSystemOne(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","state":"x","questions":{"q":{"type":"noul"}}})";
    const hermit::public_api::HttpExecutor missing_answer_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":{}})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmSystemOne(cfg, missing_answer_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_vllm_batched_chat_and_checks_choice_count)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-batch-model";
    cfg.llm.api_options = R"({"model":"test-model","messages":[[{"role":"user","content":"one"}],[{"role":"user","content":"two"}]],"max_tokens":12})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions/batch");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "cli-batch-model");
        EXPECT_EQ(body.at("messages").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"choices":[{"index":0,"message":{"role":"assistant","content":"first"}},{"index":1,"message":{"role":"assistant","content":"second"}}]})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmBatchChat(cfg, executor).find("second"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_batch_chat_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid batch chat must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[]})" };
    } };
    for (const std::string options : { "[]", R"({"messages":[[{"role":"user","content":"x"}]]})",
        R"({"model":"m","messages":[]})", R"({"model":"m","messages":[[]]})",
        R"({"model":"m","messages":[[{"role":"user","content":2}]]})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"stream":true})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"tools":[]})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"use_beam_search":true})",
        R"({"model":"m","messages":[[{"role":"user","content":"x"}]],"n":2})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmBatchChat(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","messages":[[{"role":"user","content":"x"}],[{"role":"user","content":"y"}]]})";
    const hermit::public_api::HttpExecutor wrong_count{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0}]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmBatchChat(cfg, wrong_count), hermit::CommandLineException);
    for (const auto* body : {
        R"({"choices":[{"index":0,"message":{"role":"assistant"}},{"index":0,"message":{"role":"assistant"}}]})",
        R"({"choices":[{"index":0,"message":{"role":"assistant"}},{"index":2,"message":{"role":"assistant"}}]})",
        R"({"choices":[{"index":0,"message":{"role":"user"}},{"index":1,"message":{"role":"assistant"}}]})" })
    {
        const hermit::public_api::HttpExecutor invalid{ [body](const auto&)
            { return hermit::public_api::HttpResponseData{ 200, body }; } };
        EXPECT_THROW(hermit::llm::CreateVllmBatchChat(cfg, invalid), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, explains_how_to_enable_vllm_batch_chat_on_rust_frontend)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"m","messages":[[{"role":"user","content":"x"}]]})";
    const hermit::public_api::HttpExecutor rust_frontend{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 501,
            R"({"error":{"message":"POST /v1/chat/completions/batch is not supported by the Rust frontend yet. Set VLLM_USE_RUST_FRONTEND=0 to use the Python frontend.","type":"NotImplementedError","code":501}})",
            "application/json" };
    } };
    try
    {
        (void)hermit::llm::CreateVllmBatchChat(cfg, rust_frontend);
        FAIL() << "Rust frontend's unsupported route should produce an actionable error";
    }
    catch (const hermit::CommandLineException& error)
    {
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_NE(description->find("VLLM_USE_RUST_FRONTEND=0"), std::string::npos);
        EXPECT_NE(description->find("Python frontend"), std::string::npos);
    }
}

TEST(llm_backend_parameters, sends_vllm_rerank_request_and_validates_results)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-rerank-model";
    cfg.llm.api_options = R"({"model":"BAAI/bge-reranker-base","query":"capital of France","documents":["Brasilia is the capital of Brazil.","Paris is the capital of France."],"top_n":1,"return_documents":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_TRUE(request.target == "/rerank" || request.target == "/v1/rerank" || request.target == "/v2/rerank");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("query"), "capital of France");
        EXPECT_EQ(request_json.at("model"), "cli-rerank-model");
        EXPECT_EQ(request_json.at("documents").size(), 2U);
        EXPECT_EQ(request_json.at("top_n"), 1);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"rerank-1","model":"BAAI/bge-reranker-base","usage":{"total_tokens":20},"results":[{"index":1,"relevance_score":0.99}]})",
            "application/json" };
    } };
    for (const std::string& path : { "/rerank", "/v1/rerank", "/v2/rerank" })
    {
        cfg.llm.api_path = path;
        EXPECT_NE(hermit::llm::CreateVllmRerank(cfg, executor).find("relevance_score"), std::string::npos);
    }

    cfg.llm.model.clear();
    cfg.llm.api_options = R"({"query":"query","documents":["document"]})";
    cfg.llm.api_path.clear();
    const hermit::public_api::HttpExecutor with_document{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"results":[{"index":0,"document":{"text":"document"},"relevance_score":0.9}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmRerank(cfg, with_document));
}

TEST(llm_backend_parameters, rejects_invalid_vllm_rerank_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid rerank request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[]})" };
    } };
    for (const std::string options : { "[]", R"({"documents":["x"]})", R"({"query":"x"})",
        R"({"query":null,"documents":["x"]})", R"({"query":"x","documents":5})",
        R"({"query":"x","documents":["x"],"top_n":-1})",
        R"({"query":"x","documents":["x"],"return_documents":"false"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmRerank(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"query":"x","documents":["x"]})";
    cfg.llm.api_path = "/unsupported/rerank";
    EXPECT_THROW(hermit::llm::CreateVllmRerank(cfg, unused_executor), hermit::CommandLineException);
    cfg.llm.api_path.clear();
    for (const std::string body : { "[]", R"({"results":{}})",
        R"({"results":[{"index":-1,"relevance_score":0.2}]})",
        R"({"results":[{"index":1,"relevance_score":0.2}]})",
        R"({"results":[{"index":0,"relevance_score":0.2},{"index":0,"relevance_score":0.1}]})",
        R"({"results":[{"index":0,"relevance_score":"high"}]})",
        R"({"results":[{"index":0,"relevance_score":0.2,"relevance_score":0.5}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmRerank(cfg, invalid_response), hermit::CommandLineException) << body;
    }
}

TEST(llm_backend_parameters, sends_vllm_pooling_request_and_preserves_nested_output)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-pooling-model";
    cfg.llm.api_options = R"({"model":"intfloat/e5-small","input":["first text","second text"],"task":"token_embed"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/pooling");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "cli-pooling-model");
        EXPECT_EQ(request_json.at("task"), "token_embed");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"data":[{"index":0,"data":[[0.1,0.2],[0.3,0.4]]},{"index":1,"data":[[0.5,0.6]]}]})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmPooling(cfg, executor).find("[[0.1,0.2],[0.3,0.4]]"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_pooling_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid pooling request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"input":null})", R"({"input":[]})",
        R"({"input":"x","model":3})", R"({"input":"x","task":false})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmPooling(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"input":"x"})";
    for (const std::string response_body : { "[]", R"({"data":{}})",
        R"({"data":[{"index":0}]})", R"({"data":[{"index":-1,"data":[0.1]}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmPooling(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, sends_vllm_classification_request_and_validates_probabilities)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-classify-model";
    cfg.llm.api_options = R"({"model":"jason9693/Qwen2.5-1.5B-apeach","input":["loved it","hated it"],"user":"review-import","truncate_prompt_tokens":-1})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/classify");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "cli-classify-model");
        EXPECT_EQ(request_json.at("input").size(), 2U);
        EXPECT_EQ(request_json.at("user"), "review-import");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"classify-1","object":"list","model":"jason9693/Qwen2.5-1.5B-apeach","data":[{"index":0,"label":"Default","probs":[0.2,0.8],"num_classes":2},{"index":1,"label":"Spoiled","probs":[0.9,0.1],"num_classes":2}],"usage":{"total_tokens":12}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmClassify(cfg, executor).find("Spoiled"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_classification_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid classification request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"input":null})", R"({"input":[]})",
        R"({"input":5})", R"({"input":"x","model":false})", R"({"input":"x","user":3})",
        R"({"input":"x","truncate_prompt_tokens":-2})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmClassify(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"input":"x"})";
    for (const std::string response_body : { "[]", R"({"data":{}})",
        R"({"data":[{"index":0,"label":"a","probs":[0.5]}]})",
        R"({"data":[{"index":-1,"label":"a","probs":[0.5],"num_classes":1}]})",
        R"({"data":[{"index":1,"label":"a","probs":[0.5],"num_classes":1}]})",
        R"({"data":[]})",
        R"({"data":[{"index":0,"label":1,"probs":[0.5],"num_classes":1}]})",
        R"({"data":[{"index":0,"label":"a","probs":["high"],"num_classes":1}]})",
        R"({"data":[{"index":0,"label":"a","probs":[0.5],"num_classes":2}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmClassify(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
    cfg.llm.api_options = R"({"input":[1,2,3]})";
    const hermit::public_api::HttpExecutor token_input{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200,
            R"({"data":[{"index":0,"label":null,"probs":[1],"num_classes":1}]})" }; } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmClassify(cfg, token_input));
    cfg.llm.api_options = R"({"input":[[1,2],[3,4]]})";
    const hermit::public_api::HttpExecutor duplicate{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200,
            R"({"data":[{"index":0,"label":null,"probs":[1],"num_classes":1},{"index":0,"label":null,"probs":[1],"num_classes":1}]})" }; } };
    EXPECT_THROW(hermit::llm::CreateVllmClassify(cfg, duplicate), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_vllm_score_to_both_aliases_and_validates_scores)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-score-model";
    cfg.llm.api_options = R"({"model":"BAAI/bge-reranker-v2-m3","queries":"capital of France","documents":["Brasilia","Paris"],"max_tokens_per_doc":128})";
    for (const std::string target : { "/score", "/v1/score" })
    {
        cfg.llm.api_path = target;
        const hermit::public_api::HttpExecutor executor{ [target](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, target);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
            EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
            const nlohmann::json request_json = nlohmann::json::parse(request.body);
            EXPECT_EQ(request_json.at("model"), "cli-score-model");
            EXPECT_EQ(request_json.at("queries"), "capital of France");
            EXPECT_EQ(request_json.at("documents").size(), 2U);
            return hermit::public_api::HttpResponseData{ 200,
                R"({"id":"score-1","object":"list","model":"BAAI/bge-reranker-v2-m3","data":[{"index":0,"object":"score","score":0.1},{"index":1,"object":"score","score":0.9}],"usage":{}})",
                "application/json" };
        } };
        EXPECT_NE(hermit::llm::CreateVllmScore(cfg, executor).find("0.9"), std::string::npos);
    }
}

TEST(llm_backend_parameters, rejects_invalid_vllm_score_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid score request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"queries":null,"documents":"x"})",
        R"({"queries":"x","documents":[]})", R"({"queries":"x","documents":"d","truncate_prompt_tokens":-2})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmScore(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"queries":"x","documents":["d"]})";
    for (const std::string response_body : { "[]", R"({"data":{}})",
        R"({"data":[{"index":-1,"object":"score","score":0.5}]})",
        R"({"data":[{"index":1,"object":"score","score":0.5}]})",
        R"({"data":[{"index":0,"object":"other","score":0.5}]})",
        R"({"data":[{"index":0,"object":"score","score":"high"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmScore(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
    cfg.llm.api_options = R"({"queries":"q","documents":["a","b"]})";
    const hermit::public_api::HttpExecutor duplicate{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200,
            R"({"data":[{"index":0,"object":"score","score":0.5},{"index":0,"object":"score","score":0.2}]})" }; } };
    EXPECT_THROW(hermit::llm::CreateVllmScore(cfg, duplicate), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_vllm_generative_score_and_validates_results)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "cli-generative-score-model";
    cfg.llm.api_options = R"({"model":"Qwen/Qwen3-0.6B","query":"capital of France?","items":["Paris","London"],"label_token_ids":[9454,2753],"item_first":false,"apply_softmax":true})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/generative_scoring");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "cli-generative-score-model");
        EXPECT_EQ(request_json.at("label_token_ids").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"generative-scoring-1","object":"list","model":"Qwen/Qwen3-0.6B","data":[{"index":0,"object":"score","score":0.95},{"index":1,"object":"score","score":0.08}],"usage":{"total_tokens":8}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmGenerativeScore(cfg, executor).find("0.95"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_generative_score_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid generative score request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[]})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"query":"q","items":[],"label_token_ids":[1]})",
        R"({"query":"q","items":["x"],"label_token_ids":[]})",
        R"({"query":"q","items":["x"],"label_token_ids":[-1]})",
        R"({"query":"q","items":["x"],"label_token_ids":[1],"apply_softmax":"yes"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmGenerativeScore(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"query":"q","items":["x"],"label_token_ids":[1]})";
    for (const std::string response_body : { "[]", R"({"data":[]})", R"({"data":[{"index":-1,"object":"score","score":0.5}]})",
        R"({"data":[{"index":1,"object":"score","score":0.5}]})",
        R"({"data":[{"index":0,"object":"other","score":0.5}]})", R"({"data":[{"index":0,"object":"score","score":"high"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmGenerativeScore(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, renders_vllm_chat_and_completion_requests_with_token_ids)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-render";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "render-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "override-model";
    cfg.llm.api_path = "/v1/chat/completions/render";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"max_tokens":8})";
    const hermit::public_api::HttpExecutor chat_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/chat/completions/render");
        EXPECT_EQ(request.options.authorization, "Bearer render-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"token_ids":[1,2,3],"sampling_params":{"max_tokens":8},"features":{"mm_hashes":{},"kwargs_data":{}}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, chat_executor).find("features"), std::string::npos);

    cfg.llm.api_path = "/v1/messages/render";
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hello"}],"max_tokens":8})";
    const hermit::public_api::HttpExecutor messages_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/messages/render");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"token_ids":[7,8],"parse_context":{"messages":[]},"sampling_params":{"max_tokens":8}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, messages_executor).find("parse_context"), std::string::npos);

    cfg.llm.api_path = "/v1/completions/render";
    cfg.llm.api_options = R"({"model":"m","prompt":["one","two"]})";
    const hermit::public_api::HttpExecutor completion_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/completions/render");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"token_ids":[4]},{"token_ids":[5,6]}])" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, completion_executor).find("token_ids"), std::string::npos);

    cfg.llm.api_path = "/cohere/v2/chat/render";
    cfg.backend_connection.api_key = "cohere-render-token";
    cfg.llm.api_options = R"({"model":"command-a","messages":[{"role":"user","content":[{"type":"text","text":"hello"}]}]})";
    const hermit::public_api::HttpExecutor cohere_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/cohere/v2/chat/render");
        EXPECT_EQ(request.options.authorization, "Bearer cohere-render-token");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"token_ids":[12,13],"sampling_params":{},"features":{"kwargs_data":{}}})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmRender(cfg, cohere_executor).find("token_ids"), std::string::npos);
}

TEST(llm_backend_parameters, derenders_vllm_token_responses_and_validates_context)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vllm-render";
    cfg.backend_connection.port = "8000";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.api_path = "/v1/chat/completions/derender";
    cfg.llm.api_options = R"({"generate_response":{"outputs":[{"token_ids":[10,11],"finish_reason":"stop"}],"output_mode":"tokens"},"prompt_tokens":3,"prompt_token_ids":[1,2,3],"chat_request":{"messages":[{"role":"user","content":"hello"}]}})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/chat/completions/derender");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0,"message":{"role":"assistant","content":"hello"}}]})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmDerender(cfg, executor).find("assistant"), std::string::npos);

    cfg.llm.api_path = "/v1/completions/derender";
    cfg.llm.api_options = R"({"generate_responses":[{"outputs":[{"token_ids":[10]}],"output_mode":"tokens"}],"prompt_tokens":[1],"prompt_token_ids":[[1,2]],"completion_request":{"prompt":"hello"}})";
    const hermit::public_api::HttpExecutor completion_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/completions/derender");
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0,"text":"hello"}]})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmDerender(cfg, completion_executor));
}

TEST(llm_backend_parameters, rejects_invalid_vllm_render_or_derender_contracts)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid renderer request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"token_ids":[1]})" };
    } };
    cfg.llm.api_path = "/v1/chat/completions/render";
    for (const std::string options : { "[]", "{}", R"({"messages":[]})", R"({"messages":[{"role":"user"}],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_path = "/v1/messages/render";
    for (const std::string options : { "{}", R"({"messages":[]})", R"({"messages":[{"content":"missing role"}]})",
        R"({"messages":[{"role":"user"}],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"messages":[{"role":"user","content":"hi"}]})";
    for (const std::string response_body : { "[]", R"({"token_ids":[]})", R"({"token_ids":[-1]})",
        R"([{"token_ids":[1]},{}])", R"({"token_ids":[1],"token_ids":[2]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmRender(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }

    cfg.llm.api_path = "/v1/chat/completions/derender";
    for (const std::string options : { "{}", R"({"generate_response":{"outputs":[],"output_mode":"text"}})",
        R"({"generate_response":{"outputs":[{"token_ids":[-1]}]}})",
        R"({"generate_response":{"outputs":[{"token_ids":[1]}]},"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmDerender(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"generate_response":{"outputs":[{"token_ids":[1]}]}})";
    for (const std::string response_body : { R"({"choices":[]})", R"({"choices":[{"index":-1,"message":{"role":"assistant"}}]})",
        R"({"choices":[{"index":0,"message":null}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmDerender(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, sends_vllm_token_generation_and_validates_token_id_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.api_options = R"({"token_ids":[151644,872,198],"sampling_params":{"max_tokens":16,"temperature":0.2},"output_mode":"tokens"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/inference/v1/generate");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("token_ids"), (nlohmann::json{ 151644, 872, 198 }));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"request_id":"req-1","output_mode":"tokens","choices":[{"index":0,"token_ids":[42,43],"finish_reason":"length","stop_reason":null}],"usage":{"completion_tokens":2}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmTokenGeneration(cfg, executor).find("token_ids"), std::string::npos);

    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{"max_tokens":4},"output_mode":"text"})";
    const hermit::public_api::HttpExecutor text_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"output_mode":"text","choices":[{"index":0,"token_ids":[42],"text":"hello","finish_reason":"stop"}]})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, text_executor));

    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{"max_tokens":4},"output_mode":"derender","parse_context":{"tools":[]}})";
    const hermit::public_api::HttpExecutor derender_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("parse_context"), (nlohmann::json{ { "tools", nlohmann::json::array() } }));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"assistant","content":"hello","reasoning":"reasoned","tool_calls":[]},"finish_reason":"stop"}]})" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmTokenGeneration(cfg, derender_executor).find("reasoning"), std::string::npos);
    for (const std::string response_body : {
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42]}]})",
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"user","content":"hello"}}]})",
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"assistant","content":false}}]})",
        R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[42],"message":{"role":"assistant","reasoning":[]}}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"output_mode":"text"})";
    const hermit::public_api::HttpExecutor missing_text{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"token_ids":[2]}]})" };
    } };
    EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, missing_text), hermit::CommandLineException);
    for (const std::string options : { R"({"token_ids":[],"sampling_params":{}})",
        R"({"token_ids":[-1],"sampling_params":{}})", R"({"token_ids":[1],"sampling_params":[],"stream":true})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{}})";
    for (const std::string response_body : { R"({"choices":[]})",
        R"({"choices":[{"index":0,"token_ids":[-1]}]})",
        R"({"output_mode":"text","choices":[{"index":0,"token_ids":[]}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, streams_vllm_token_generation_sse_and_preserves_chunks)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.api_options = R"({"token_ids":[1,2],"sampling_params":{"max_tokens":2},"output_mode":"tokens","stream":true})";
    const std::string first{ "data: {\"output_mode\":\"tokens\",\"choices\":[{\"index\":0,\"token_ids\":[42],\"finish_reason\":null}]}\r\n\r\n" };
    const std::string usage{ "data: {\"output_mode\":\"tokens\",\"choices\":[],\"usage\":{\"completion_tokens\":2}}\r\n\r\n" };
    const std::string final{ "data: {\"output_mode\":\"tokens\",\"choices\":[{\"index\":0,\"token_ids\":[43],\"finish_reason\":\"length\"}]}\r\n\r\n" };
    const std::string done{ "data: [DONE]\r\n\r\n" };
    std::string received;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming token generation must use the streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& validator)
    {
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/inference/v1/generate");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        const std::string chunks{ first + usage + final + done };
        EXPECT_TRUE(validator(std::string_view{ chunks }.substr(0, 41)));
        EXPECT_TRUE(validator(std::string_view{ chunks }.substr(41)));
        return hermit::public_api::HttpStreamResponseData{ 200, "Text/Event-Stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler output_handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateVllmTokenGeneration(cfg, unused_executor, stream_executor, output_handler).empty());
    EXPECT_EQ(received, first + usage + final + done);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_token_generation_stream_contracts)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming token generation must not use the non-streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamHandler output_handler{ [](std::string_view) { return true; } };
    for (const std::pair<std::string, std::string> response : {
        std::pair{ std::string{ "text/event-stream" }, std::string{ "data: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"choices\":[{\"index\":0,\"token_ids\":[-1]}]}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "application/json" }, std::string{
            "data: {\"choices\":[{\"index\":0,\"token_ids\":[1]}]}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"choices\":[{\"index\":0,\"token_ids\":[1]}]}\n\n" } } })
    {
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&response](
            const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& validator)
        {
            EXPECT_TRUE(validator(response.second));
            return hermit::public_api::HttpStreamResponseData{ 200, response.first };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, unused_executor, stream_executor, output_handler),
            hermit::CommandLineException);
    }
    const hermit::public_api::HttpExecutor valid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"choices":[{"index":0,"token_ids":[2]}]})" };
    } };
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{}})";
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, valid_executor, {}, output_handler));
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"stream":false})";
    EXPECT_NO_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, valid_executor, {}, output_handler));
    cfg.llm.api_options = R"({"token_ids":[1],"sampling_params":{},"stream":"yes"})";
    EXPECT_THROW(hermit::llm::CreateVllmTokenGeneration(cfg, valid_executor, {}, output_handler),
        hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_vllm_token_generation_text_and_derender_modes)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming token generation must use the streaming executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::pair<std::string, std::string> mode : {
        std::pair{ std::string{ "text" }, std::string{
            R"({"output_mode":"text","choices":[{"index":0,"token_ids":[2],"text":"hi","finish_reason":"stop"}]})" } },
        std::pair{ std::string{ "derender" }, std::string{
            R"({"output_mode":"derender","choices":[{"index":0,"token_ids":[2],"delta":{"role":"assistant","content":"hi","reasoning":"think","tool_calls":[]},"finish_reason":null}]})" } } })
    {
        cfg.llm.api_options = "{\"token_ids\":[1],\"sampling_params\":{},\"output_mode\":\""
            + mode.first + "\",\"stream\":true}";
        const std::string stream{ "data: " + mode.second + "\n\ndata: [DONE]\n\n" };
        std::string received;
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&stream](
            const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& validator)
        {
            EXPECT_TRUE(validator(stream));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler output_handler{ [&received](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        EXPECT_TRUE(hermit::llm::CreateVllmTokenGeneration(cfg, unused_executor, stream_executor, output_handler).empty());
        EXPECT_EQ(received, stream);
    }
}

TEST(llm_backend_parameters, sends_vllm_cohere_embed_and_validates_each_embedding_type)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.model = "override-embed-model";
    cfg.llm.api_options = R"({"model":"Snowflake/snowflake-arctic-embed-m-v1.5","input_type":"query","texts":["hello","world"],"embedding_types":["float","binary"],"truncate":"END","output_dimension":2})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v2/embed");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "override-embed-model");
        EXPECT_EQ(request_json.at("input_type"), "query");
        EXPECT_EQ(request_json.at("embedding_types").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"embd-1","embeddings":{"float":[[0.1,0.2],[0.3,0.4]],"binary":[[42,-117],[7,2]]},"texts":["hello","world"],"meta":{"api_version":{"version":"2"},"billed_units":{"input_tokens":4}}})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateVllmCohereEmbed(cfg, executor).find("embd-1"), std::string::npos);

    cfg.llm.api_options = R"({"model":"multimodal-model","inputs":[{"content":[{"type":"text","text":"cat"},{"type":"image_url","image_url":{"url":"data:image/png;base64,AA=="}}]}],"embedding_types":["base64"]})";
    const hermit::public_api::HttpExecutor multimodal_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("model"), "override-embed-model");
        EXPECT_TRUE(request_json.at("inputs").at(0).contains("content"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"embd-2","embeddings":{"base64":["AAAAAA=="]},"meta":{}})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateVllmCohereEmbed(cfg, multimodal_executor));
}

TEST(llm_backend_parameters, sends_vllm_cohere_chat_and_validates_response_envelope)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 11;
    cfg.llm.model = "override-model";
    cfg.http_headers = R"({"x-client-name":"Hermit"})";
    cfg.llm.api_options = R"({"model":"command-a","messages":[{"role":"user","content":[{"type":"text","text":"hello"}]}],"documents":["reference"],"stream":false})";
    const std::string response_body{ R"({"id":"chat-1","finish_reason":"COMPLETE","message":{"role":"assistant","content":[{"type":"text","text":"hello"}]},"usage":{"billed_units":{"input_tokens":1,"output_tokens":1}},"logprobs":[]})" };
    std::string expected_model{ "override-model" };
    const hermit::public_api::HttpExecutor executor{ [&response_body, &expected_model](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vbackend-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/cohere/v2/chat");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.count("x-client-name"), 1U);
        EXPECT_EQ(request.headers.at("x-client-name"), "Hermit");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), expected_model);
        EXPECT_TRUE(sent.at("messages").is_array());
        EXPECT_EQ(sent.at("documents").size(), 1U);
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateVllmCohereChat(cfg, executor), response_body);
    cfg.llm.model.clear();
    expected_model = "command-a";
    EXPECT_EQ(hermit::llm::CreateVllmCohereChat(cfg, executor), response_body);

    for (const std::string options : { "[]", "{}", R"({"model":"m","messages":[]})",
        R"({"model":"m","messages":[{}],"stream":true})", R"({"model":"m","messages":[{}],"stream":"true"})",
        R"({"model":"m","messages":[{"role":"unknown"}]})",
        R"({"model":"m","messages":[{"role":"user"}],"max_tokens":-1})",
        R"({"model":"m","messages":[{"role":"user"}],"temperature":"warm"})",
        R"({"model":"m","messages":[{"role":"user"}],"stop_sequences":[1]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmCohereChat(cfg, executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","messages":[{"role":"user","content":"hi"}]})";
    for (const std::string response : { "[]", R"({"finish_reason":"COMPLETE","message":{}})",
        R"({"id":"chat-1","finish_reason":"COMPLETE","message":[],"usage":{}})",
        R"({"id":"chat-1","finish_reason":"COMPLETE","message":{},"logprobs":{}})",
        R"({"id":"chat-1","finish_reason":"COMPLETE","message":{"role":"user","role":"assistant"}})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmCohereChat(cfg, invalid_response), hermit::CommandLineException) << response;
    }
}

TEST(llm_backend_parameters, streams_vllm_cohere_chat_events_and_validates_lifecycle)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    cfg.llm.model = "override-model";
    cfg.http_headers = R"({"x-client-name":"Hermit"})";
    cfg.llm.api_options = R"({"model":"chat-model","messages":[{"role":"user","content":"hello"}],"stream":true})";
    const std::string body{
        "data: {\"type\":\"message-start\",\"id\":\"chat-1\"}\n\n"
        "data: {\"type\":\"content-start\",\"index\":0}\n\n"
        "data: {\"type\":\"content-delta\",\"index\":0,\"delta\":{\"message\":{\"content\":{\"text\":\"hello\"}}}}\n\n"
        "data: {\"type\":\"content-end\",\"index\":0}\n\n"
        "data: {\"type\":\"message-end\",\"delta\":{\"finish_reason\":\"COMPLETE\"}}\n\n" };
    std::string forwarded;
    const hermit::public_api::HttpStreamExecutor executor{ [&body, &forwarded](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/cohere/v2/chat");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.count("x-client-name"), 1U);
        EXPECT_EQ(request.headers.at("x-client-name"), "Hermit");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "override-model");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        for (std::size_t offset = 0; offset < body.size();)
        {
            const std::size_t size = std::min<std::size_t>(13, body.size() - offset);
            const std::string_view chunk{ body.data() + offset, size };
            EXPECT_TRUE(handler(chunk));
            forwarded.append(chunk);
            offset += size;
        }
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    EXPECT_TRUE(hermit::llm::StreamVllmCohereChat(cfg, executor, [](std::string_view) { return true; }).empty());
    EXPECT_EQ(forwarded, body);

    cfg.llm.api_options = "[]";
    const hermit::public_api::HttpStreamExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        ADD_FAILURE() << "non-object Cohere streaming request must fail before transport";
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamVllmCohereChat(cfg, unused_executor, [](std::string_view) { return true; }),
        hermit::CommandLineException);

    for (const std::string invalid_body : {
        "data: {\"type\":\"content-delta\"}\n\n",
        "data: {\"type\":\"message-start\",\"id\":\"chat-1\"}\n\n",
        "data: {\"type\":\"unknown\"}\n\n" })
    {
        const hermit::public_api::HttpStreamExecutor invalid_executor{ [invalid_body](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            handler(invalid_body);
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        EXPECT_THROW(hermit::llm::StreamVllmCohereChat(cfg, invalid_executor, [](std::string_view) { return true; }),
            hermit::CommandLineException) << invalid_body;
    }
    const hermit::public_api::HttpStreamExecutor wrong_media_type{ [&body](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        handler(body);
        return hermit::public_api::HttpStreamResponseData{ 200, "application/json" };
    } };
    EXPECT_THROW(hermit::llm::StreamVllmCohereChat(cfg, wrong_media_type, [](std::string_view) { return true; }),
        hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_cohere_embed_request_or_response)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid Cohere embed request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"x","embeddings":{},"meta":{}})" };
    } };
    for (const std::string options : { "[]", "{}", R"({"texts":["x"]})",
        R"({"model":"m","texts":[]})", R"({"model":"m","texts":["x"],"images":["data:image/png;base64,AA=="]})",
        R"({"model":"m","texts":[3]})", R"({"model":"m","texts":["x"],"embedding_types":["int8"]})",
        R"({"model":"m","inputs":["not-an-object"]})", R"({"model":"m","images":["data:image/png;base64,AA=="],"truncate":"middle"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateVllmCohereEmbed(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"model":"m","texts":["x"],"embedding_types":["float"]})";
    for (const std::string response_body : { "[]", R"({"embeddings":{},"meta":{}})",
        R"({"id":"x","embeddings":{"float":[]},"meta":{}})",
        R"({"id":"x","embeddings":{"float":[["bad"]]},"meta":{}})",
        R"({"id":"x","embeddings":{"float":[[0.1]]}})",
        R"({"id":"x","embeddings":{"float":[],"float":[[0.1]]},"meta":{},"texts":["x"]})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmCohereEmbed(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, lists_vllm_lora_models_with_api_key)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-lora-list"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-lora-list");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"id":"base-model"},{"id":"sql-adapter","parent":"base-model"}]})" };
    } };
    EXPECT_NE(hermit::llm::ListVllmLoras(cfg, executor).find("sql-adapter"), std::string::npos);

    const hermit::public_api::HttpExecutor invalid{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"list","data":[{"id":4}]})" };
    } };
    EXPECT_THROW(hermit::llm::ListVllmLoras(cfg, invalid), hermit::CommandLineException);
}

TEST(llm_backend_parameters, loads_and_unloads_vllm_lora_adapters)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-lora-manage"})";
    cfg.llm.model_action = "load";
    cfg.llm.model_action_options = R"({"lora_name":"sql-adapter","lora_path":"/models/sql","load_inplace":true,"is_3d_lora_weight":false})";
    const hermit::public_api::HttpExecutor load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/load_lora_adapter");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-lora-manage");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("lora_name"), "sql-adapter");
        EXPECT_TRUE(body.at("load_inplace").get<bool>());
        return hermit::public_api::HttpResponseData{ 200, "Success: LoRA adapter added" };
    } };
    EXPECT_EQ(hermit::llm::ManageVllmLora(cfg, load_executor), "Success: LoRA adapter added");

    cfg.llm.model_action = "unload";
    cfg.llm.model_action_options = R"({"lora_name":"sql-adapter"})";
    const hermit::public_api::HttpExecutor unload_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/unload_lora_adapter");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-lora-manage");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("lora_name"), "sql-adapter");
        return hermit::public_api::HttpResponseData{ 200, "Success: LoRA adapter removed" };
    } };
    EXPECT_EQ(hermit::llm::ManageVllmLora(cfg, unload_executor), "Success: LoRA adapter removed");

    cfg.llm.model_action = "load";
    for (const std::string options : { "{}", R"({"lora_name":"sql-adapter"})",
        R"({"lora_name":"sql-adapter","lora_path":"/models/sql","load_inplace":"yes"})" })
    {
        cfg.llm.model_action_options = options;
        EXPECT_THROW(hermit::llm::ManageVllmLora(cfg, load_executor), hermit::CommandLineException) << options;
    }
}

TEST(llm_backend_parameters, routes_vllm_sagemaker_lora_adapter_aliases)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-sagemaker-lora"})";
    cfg.llm.model_action = "sagemaker-load";
    cfg.llm.model_action_options = R"({"lora_name":"sql adapter","lora_path":"/models/sql","load_inplace":true,"is_3d_lora_weight":false})";
    const hermit::public_api::HttpExecutor load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/adapters");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-sagemaker-lora");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("name"), "sql adapter");
        EXPECT_EQ(body.at("src"), "/models/sql");
        EXPECT_TRUE(body.at("load_inplace").get<bool>());
        EXPECT_FALSE(body.at("is_3d_lora_weight").get<bool>());
        return hermit::public_api::HttpResponseData{ 200, "Success: adapter loaded" };
    } };
    EXPECT_EQ(hermit::llm::ManageVllmLora(cfg, load_executor), "Success: adapter loaded");
}

TEST(llm_backend_parameters, unloads_vllm_sagemaker_lora_adapter_by_encoded_path_segment)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"vllm-sagemaker-lora"})";
    cfg.llm.model_action = "sagemaker-unload";
    cfg.llm.model_action_options = R"({"lora_name":"adapter/name"})";
    const hermit::public_api::HttpExecutor unload_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/adapters/adapter%2Fname");
        EXPECT_TRUE(request.body.empty());
        EXPECT_TRUE(request.content_type.empty());
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vllm-sagemaker-lora");
        return hermit::public_api::HttpResponseData{ 200, "Success: adapter unloaded" };
    } };
    EXPECT_EQ(hermit::llm::ManageVllmLora(cfg, unload_executor), "Success: adapter unloaded");

    cfg.llm.model_action_options = R"({"name":"sql adapter"})";
    EXPECT_THROW(hermit::llm::ManageVllmLora(cfg, unload_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, checks_vllm_liveness_and_generation_readiness)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.model_action = "check";
    cfg.http_headers = R"({"X-Proxy-Token":"health"})";
    const hermit::public_api::HttpExecutor live_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/health");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.count("X-Proxy-Token"), 1U);
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::CheckVllmHealth(cfg, live_executor).empty());

    cfg.llm.model_action = "ready";
    const hermit::public_api::HttpExecutor ready_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/health_generate");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.count("X-Proxy-Token"), 1U);
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"ok"})" };
    } };
    EXPECT_EQ(hermit::llm::CheckVllmHealth(cfg, ready_executor), R"({"status":"ok"})");

    cfg.vllm.health_timeout_s = 0.25;
    const hermit::public_api::HttpExecutor ready_timeout_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/health_generate?timeout_s=0.25");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::CheckVllmHealth(cfg, ready_timeout_executor).empty());

    cfg.llm.model_action = "check";
    EXPECT_THROW(hermit::llm::CheckVllmHealth(cfg, ready_timeout_executor), hermit::CommandLineException);
    cfg.llm.model_action = "ready";
    cfg.vllm.health_timeout_s = std::numeric_limits<double>::infinity();
    EXPECT_THROW(hermit::llm::CheckVllmHealth(cfg, ready_timeout_executor), hermit::CommandLineException);
    cfg.vllm.health_timeout_s = 0.25;

    const hermit::public_api::HttpExecutor not_ready_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503,
            R"({"status":"not_ready","reason":"sleeping","message":"engine rank 1 is paused"})" };
    } };
    try
    {
        hermit::llm::CheckVllmHealth(cfg, not_ready_executor);
        FAIL() << "Readiness failure should preserve the HTTP status";
    }
    catch (const hermit::HttpStatusException& error)
    {
        const int* status = boost::get_error_info<hermit::error_info::http::response::Status>(error);
        ASSERT_NE(status, nullptr);
        EXPECT_EQ(*status, 503);
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(*description, "vLLM generation readiness probe returned HTTP 503");
    }

    const hermit::public_api::HttpExecutor scaling_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 503, R"({"error":"elastic scaling is active"})" };
    } };
    try
    {
        hermit::llm::CheckVllmHealth(cfg, scaling_executor);
        FAIL() << "Scaling failure should preserve the HTTP status";
    }
    catch (const hermit::HttpStatusException& error)
    {
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(*description, "vLLM generation readiness probe returned HTTP 503");
    }

    cfg.http_headers = R"({"Host":"attacker.example"})";
    bool invalid_headers_reached_executor{};
    const hermit::public_api::HttpExecutor invalid_headers_executor{ [&invalid_headers_reached_executor](
        const hermit::public_api::HttpRequestData&)
    {
        invalid_headers_reached_executor = true;
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_THROW(hermit::llm::CheckVllmHealth(cfg, invalid_headers_executor), hermit::CommandLineException);
    EXPECT_FALSE(invalid_headers_reached_executor);
}

TEST(llm_backend_parameters, gets_vllm_server_version_and_prometheus_metrics)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.model_action = "version";
    const hermit::public_api::HttpExecutor version_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/version");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"version":"0.12.0"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, version_executor), R"({"version":"0.12.0"})");
    const hermit::public_api::HttpExecutor invalid_version_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"version":4})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_version_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor duplicate_version{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"version":"old","version":"new"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, duplicate_version), hermit::CommandLineException);

    cfg.llm.model_action = "load";
    const hermit::public_api::HttpExecutor load_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/load");
        return hermit::public_api::HttpResponseData{ 200, R"({"server_load":17})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, load_executor), R"({"server_load":17})");
    for (const std::string response_body : { "{}", R"({"server_load":-1})", R"({"server_load":"17"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_load_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_load_executor), hermit::CommandLineException)
            << response_body;
    }

    cfg.llm.model_action = "metrics";
    const hermit::public_api::HttpExecutor metrics_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/metrics");
        return hermit::public_api::HttpResponseData{ 200,
            "# HELP vllm:num_requests_running Number of running requests.\n# TYPE vllm:num_requests_running gauge\nvllm:num_requests_running 0\n" };
    } };
    EXPECT_NE(hermit::llm::ExecuteVllmServerAction(cfg, metrics_executor).find("vllm:num_requests_running 0"), std::string::npos);
    const hermit::public_api::HttpExecutor invalid_metrics_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not prometheus metrics" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_metrics_executor), hermit::CommandLineException);

    cfg.llm.model_action = "tokenizer-info";
    const hermit::public_api::HttpExecutor tokenizer_info_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/tokenizer_info");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"tokenizer_class":"Qwen2Tokenizer","model_max_length":32768,"chat_template":"{{ messages }}"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, tokenizer_info_executor),
        R"({"tokenizer_class":"Qwen2Tokenizer","model_max_length":32768,"chat_template":"{{ messages }}"})");
    const hermit::public_api::HttpExecutor invalid_tokenizer_info_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "[]" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_tokenizer_info_executor), hermit::CommandLineException);

    cfg.llm.model_action = "info";
    const hermit::public_api::HttpExecutor server_info_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/server_info?config_format=json");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"vllm_config":{"model_config":{"model":"example/model"}},"vllm_env":{"VLLM_USE_V1":true},"system_env":{"platform":"Linux"}})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, server_info_executor),
        R"({"vllm_config":{"model_config":{"model":"example/model"}},"vllm_env":{"VLLM_USE_V1":true},"system_env":{"platform":"Linux"}})");
    for (const std::string response_body : { "[]", R"({"vllm_config":{},"vllm_env":[]})",
        R"({"vllm_config":{},"system_env":{}})" })
    {
        const hermit::public_api::HttpExecutor invalid_server_info_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_server_info_executor), hermit::CommandLineException)
            << response_body;
    }

    cfg.llm.model_action = "pause";
    for (const std::string mode : { "abort", "wait", "keep" })
    {
        cfg.vllm.pause_mode = mode;
        const hermit::public_api::HttpExecutor pause_executor{ [mode](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/pause?mode=" + mode);
            EXPECT_TRUE(request.body.empty());
            return hermit::public_api::HttpResponseData{ 200, R"({"status":"paused"})" };
        } };
        EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, pause_executor), R"({"status":"paused"})");
    }
    cfg.vllm.pause_mode = "abort";
    cfg.llm.model_action = "resume";
    const hermit::public_api::HttpExecutor resume_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/resume");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"resumed"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, resume_executor), R"({"status":"resumed"})");
    cfg.llm.model_action = "is-paused";
    for (const std::string response_body : { R"({"is_paused":true})", R"({"is_paused":false})" })
    {
        const hermit::public_api::HttpExecutor pause_status_executor{ [response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/is_paused");
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, pause_status_executor), response_body);
    }
    for (const std::string response_body : { "{}", R"({"is_paused":"true"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_pause_status_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_pause_status_executor), hermit::CommandLineException)
            << response_body;
    }
    cfg.llm.model_action = "weight-info";
    const hermit::public_api::HttpExecutor weight_info_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/weight_info");
        return hermit::public_api::HttpResponseData{ 200, R"({"weight_version":"step-42","future_metadata":{"rank":0}})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, weight_info_executor),
        R"({"weight_version":"step-42","future_metadata":{"rank":0}})");
    for (const std::string response_body : { "[]", "null", "\"step-42\"" })
    {
        const hermit::public_api::HttpExecutor invalid_weight_info_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_weight_info_executor), hermit::CommandLineException)
            << response_body;
    }
    cfg.llm.model_action = "world-size";
    cfg.vllm.world_size_include_dp = true;
    const hermit::public_api::HttpExecutor world_size_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/get_world_size?include_dp=true");
        return hermit::public_api::HttpResponseData{ 200, R"({"world_size":8})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, world_size_executor), R"({"world_size":8})");
    cfg.vllm.world_size_include_dp = false;
    const hermit::public_api::HttpExecutor world_size_without_dp_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/get_world_size?include_dp=false");
        return hermit::public_api::HttpResponseData{ 200, R"({"world_size":4})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, world_size_without_dp_executor), R"({"world_size":4})");
    for (const std::string response_body : { "{}", R"({"world_size":0})", R"({"world_size":-1})", R"({"world_size":"8"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_world_size_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_world_size_executor), hermit::CommandLineException)
            << response_body;
    }
    cfg.llm.model_action = "is-sleeping";
    for (const std::string response_body : { R"({"is_sleeping":true})", R"({"is_sleeping":false})" })
    {
        const hermit::public_api::HttpExecutor is_sleeping_executor{ [response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/is_sleeping");
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, is_sleeping_executor), response_body);
    }
    for (const std::string response_body : { "{}", R"({"is_sleeping":"true"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_is_sleeping_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_is_sleeping_executor), hermit::CommandLineException)
            << response_body;
    }
    cfg.llm.model_action = "sleep";
    cfg.vllm.sleep_level = 2;
    for (const std::string mode : { "abort", "wait", "keep" })
    {
        cfg.vllm.sleep_mode = mode;
        for (const bool reset_connector : { false, true })
        {
            cfg.vllm.sleep_reset_connector = reset_connector;
            const hermit::public_api::HttpExecutor sleep_executor{ [mode, reset_connector](const hermit::public_api::HttpRequestData& request)
            {
                EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
                EXPECT_EQ(request.target, "/sleep?level=2&mode=" + mode + "&reset_connector="
                    + (reset_connector ? "true" : "false"));
                EXPECT_TRUE(request.body.empty());
                return hermit::public_api::HttpResponseData{ 200, R"({"status":"sleeping","level":2})" };
            } };
            EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, sleep_executor), R"({"status":"sleeping","level":2})");
        }
    }
    for (const std::string response_body : { "{}", R"({"status":"awake","level":2})", R"({"status":"sleeping","level":"2"})" })
    {
        const hermit::public_api::HttpExecutor invalid_sleep_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_sleep_executor), hermit::CommandLineException) << response_body;
    }
    cfg.llm.model_action = "wake-up";
    cfg.vllm.wake_up_tags.clear();
    const hermit::public_api::HttpExecutor wake_all_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/wake_up");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"awake","tags":null})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, wake_all_executor), R"({"status":"awake","tags":null})");
    cfg.vllm.wake_up_tags = { "weights", "kv_cache" };
    const hermit::public_api::HttpExecutor wake_tags_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/wake_up?tags=weights&tags=kv_cache");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"sleeping","tags":["weights","kv_cache"]})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, wake_tags_executor),
        R"({"status":"sleeping","tags":["weights","kv_cache"]})");
    for (const std::string response_body : { "{}", R"({"status":"warming","tags":null})", R"({"status":"awake","tags":[1]})" })
    {
        const hermit::public_api::HttpExecutor invalid_wake_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_wake_executor), hermit::CommandLineException) << response_body;
    }
    cfg.llm.model_action = "release-kv-cache";
    for (const bool reset_connector : { false, true })
    {
        cfg.vllm.sleep_reset_connector = reset_connector;
        const hermit::public_api::HttpExecutor release_cache_executor{ [reset_connector](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, std::string{ "/release_kv_cache_memory?reset_connector=" }
                + (reset_connector ? "true" : "false"));
            return hermit::public_api::HttpResponseData{ 200, R"({"status":"kv_cache_released"})" };
        } };
        EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, release_cache_executor), R"({"status":"kv_cache_released"})");
    }
    for (const std::string response_body : { "{}", R"({"status":"failed"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_release_cache_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_release_cache_executor), hermit::CommandLineException) << response_body;
    }
    cfg.llm.model_action = "reset-prefix-cache";
    for (const bool reset_running_requests : { false, true })
    {
        for (const bool reset_external_cache : { false, true })
        {
            cfg.vllm.reset_running_requests = reset_running_requests;
            cfg.vllm.reset_external_cache = reset_external_cache;
            const hermit::public_api::HttpExecutor reset_prefix_cache_executor{
                [reset_running_requests, reset_external_cache](const hermit::public_api::HttpRequestData& request)
            {
                EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
                EXPECT_EQ(request.target, std::string{ "/reset_prefix_cache?reset_running_requests=" }
                    + (reset_running_requests ? "true" : "false") + "&reset_external="
                    + (reset_external_cache ? "true" : "false"));
                EXPECT_TRUE(request.body.empty());
                return hermit::public_api::HttpResponseData{ 200, R"({"success":true})" };
            } };
            EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, reset_prefix_cache_executor), R"({"success":true})");
        }
    }
    for (const std::string response_body : { "{}", R"({"success":false})", R"({"success":"true"})", "[]" })
    {
        const hermit::public_api::HttpExecutor invalid_reset_prefix_cache_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_reset_prefix_cache_executor), hermit::CommandLineException)
            << response_body;
    }
    cfg.llm.model_action = "reset-mm-cache";
    const hermit::public_api::HttpExecutor reset_mm_cache_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/reset_mm_cache");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, reset_mm_cache_executor).empty());

    cfg.llm.model_action = "reset-encoder-cache";
    const hermit::public_api::HttpExecutor reset_encoder_cache_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/reset_encoder_cache");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, reset_encoder_cache_executor).empty());

    cfg.llm.model_action = "checkpoint-prepare";
    cfg.vllm.checkpoint_mode = "abort";
    const hermit::public_api::HttpExecutor checkpoint_prepare_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/checkpoint/prepare?mode=abort");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"state":"PREPARING"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, checkpoint_prepare_executor), R"({"state":"PREPARING"})");
    cfg.vllm.checkpoint_mode = "invalid";
    const hermit::public_api::HttpExecutor invalid_checkpoint_mode_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid checkpoint mode must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"state":"PREPARING"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_checkpoint_mode_executor), hermit::CommandLineException);
    cfg.vllm.checkpoint_mode = "abort";

    cfg.llm.model_action = "checkpoint-status";
    const hermit::public_api::HttpExecutor checkpoint_status_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/checkpoint/status");
        return hermit::public_api::HttpResponseData{ 503, R"({"state":"PREPARING"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, checkpoint_status_executor), R"({"state":"PREPARING"})");
    const hermit::public_api::HttpExecutor failed_checkpoint_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 500, R"({"state":"FAILED","error":"checkpoint failed"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, failed_checkpoint_status_executor),
        R"({"state":"FAILED","error":"checkpoint failed"})");
    const hermit::public_api::HttpExecutor malformed_checkpoint_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, R"({"state":3})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, malformed_checkpoint_status_executor), hermit::CommandLineException);

    cfg.llm.model_action = "checkpoint-restore";
    const hermit::public_api::HttpExecutor checkpoint_restore_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/checkpoint/restore");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"state":"RESTORING"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, checkpoint_restore_executor), R"({"state":"RESTORING"})");

    cfg.llm.model_action = "start-profile";
    cfg.vllm.profile_options = R"({"profiler_kwargs":{"with_stack":true}})";
    const hermit::public_api::HttpExecutor start_profile_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/start_profile");
        EXPECT_EQ(request.body, R"({"profiler_kwargs":{"with_stack":true}})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, start_profile_executor).empty());
    cfg.vllm.profile_options = "[]";
    const hermit::public_api::HttpExecutor unused_profile_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid profile options must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_profile_executor), hermit::CommandLineException);
    cfg.llm.model_action = "stop-profile";
    const hermit::public_api::HttpExecutor stop_profile_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/stop_profile");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, stop_profile_executor).empty());
    cfg.llm.model_action = "init-weight-transfer";
    cfg.vllm.weight_transfer_options = R"({"init_info":{"backend":"ipc","packed":false}})";
    const hermit::public_api::HttpExecutor init_weight_transfer_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/init_weight_transfer_engine");
        EXPECT_EQ(request.body, R"({"init_info":{"backend":"ipc","packed":false}})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Weight transfer initialized"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, init_weight_transfer_executor), R"({"message":"Weight transfer initialized"})");
    cfg.llm.model_action = "start-weight-update";
    cfg.vllm.weight_transfer_options.clear();
    const hermit::public_api::HttpExecutor start_weight_update_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/start_weight_update");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Weight update started"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, start_weight_update_executor), R"({"message":"Weight update started"})");
    cfg.llm.model_action = "start-draft-weight-update";
    const hermit::public_api::HttpExecutor start_draft_weight_update_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/start_draft_weight_update");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Draft weight update started"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, start_draft_weight_update_executor),
        R"({"message":"Draft weight update started"})");
    cfg.llm.model_action = "update-weights";
    cfg.vllm.weight_transfer_options = R"({"update_info":{}})";
    const hermit::public_api::HttpExecutor update_weights_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/update_weights");
        EXPECT_EQ(request.body, R"({"update_info":{}})");
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Weights updated"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, update_weights_executor), R"({"message":"Weights updated"})");
    cfg.vllm.weight_transfer_options = R"({"not_update_info":{}})";
    const hermit::public_api::HttpExecutor invalid_update_weights_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "An update without update_info must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_update_weights_executor), hermit::CommandLineException);
    cfg.llm.model_action = "finish-weight-update";
    cfg.vllm.weight_transfer_options = R"({"weight_version":"policy-42"})";
    const hermit::public_api::HttpExecutor finish_weight_update_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/finish_weight_update");
        EXPECT_EQ(request.body, R"({"weight_version":"policy-42"})");
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Weight update finished"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, finish_weight_update_executor), R"({"message":"Weight update finished"})");
    cfg.llm.model_action = "set-weight-version";
    cfg.vllm.weight_transfer_options = R"({"new_version":"policy-42"})";
    const hermit::public_api::HttpExecutor set_weight_version_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/update_weight_version");
        EXPECT_EQ(request.body, R"({"new_version":"policy-42"})");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true,"new_version":"policy-42"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, set_weight_version_executor),
        R"({"success":true,"new_version":"policy-42"})");
    cfg.llm.model_action = "shutdown-weight-transfer";
    cfg.vllm.weight_transfer_options.clear();
    const hermit::public_api::HttpExecutor shutdown_weight_transfer_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/shutdown_weight_transfer_engine");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Weight transfer shut down"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, shutdown_weight_transfer_executor), R"({"message":"Weight transfer shut down"})");
    cfg.llm.model_action = "abort-requests";
    cfg.vllm.abort_request_ids = { "generate-tokens-42", "generate-tokens-43" };
    const hermit::public_api::HttpExecutor abort_selected_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/abort_requests");
        EXPECT_EQ(request.body, R"({"request_ids":["generate-tokens-42","generate-tokens-43"]})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, abort_selected_executor).empty());
    cfg.vllm.abort_request_ids.clear();
    const hermit::public_api::HttpExecutor abort_all_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.body, "{}");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, abort_all_executor).empty());
    cfg.llm.model_action = "abort-token-requests";
    cfg.vllm.abort_request_ids = { "generate-tokens-42" };
    cfg.backend_connection.api_key = "test-token";
    const hermit::public_api::HttpExecutor abort_token_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/inference/v1/abort_requests");
        EXPECT_EQ(request.body, R"({"request_ids":["generate-tokens-42"]})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer test-token");
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, abort_token_executor).empty());
    cfg.llm.api_path = "/abort_requests";
    const hermit::public_api::HttpExecutor abort_token_alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/abort_requests");
        EXPECT_EQ(request.body, R"({"request_ids":["generate-tokens-42"]})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_FALSE(request.headers.contains("Authorization"));
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, abort_token_alias_executor).empty());
    cfg.llm.model_action = "collective-rpc";
    cfg.vllm.collective_rpc_options = R"({"method":"get_cache_block_count","args":[7,true,null,{"name":"x"}],"kwargs":{"count":3,"enabled":true,"nested":{"ready":true}},"timeout":5})";
    const hermit::public_api::HttpExecutor collective_rpc_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/collective_rpc");
        EXPECT_EQ(request.body,
            R"({"args":[7,true,null,{"name":"x"}],"kwargs":{"count":3,"enabled":true,"nested":{"ready":true}},"method":"get_cache_block_count","timeout":5})");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[12,12]})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, collective_rpc_executor), R"({"results":[12,12]})");
    cfg.vllm.collective_rpc_options = R"({"method":"get_cache_block_count","timeout":null})";
    const hermit::public_api::HttpExecutor indefinite_collective_rpc_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.body, R"({"method":"get_cache_block_count","timeout":null})");
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[12]})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, indefinite_collective_rpc_executor), R"({"results":[12]})");
    for (const std::string invalid_options : { "", "[]", R"({"method":""})", R"({"method":1})",
        R"({"method":"custom_method","args":{}})", R"({"method":"custom_method","kwargs":[]})",
        R"({"method":"custom_method","timeout":-1})", R"({"method":"custom_method","timeout":"5"})" })
    {
        cfg.vllm.collective_rpc_options = invalid_options;
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, collective_rpc_executor), hermit::CommandLineException)
            << invalid_options;
    }
}

TEST(llm_backend_parameters, forwards_vllm_fastapi_documentation_routes_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.api_method = "GET";
    cfg.llm.api_options.clear();
    const std::vector<std::pair<std::string, std::string>> routes
    {
        { "/openapi.json", "application/json" },
        { "/docs", "text/html; charset=utf-8" },
        { "/redoc", "text/html; charset=utf-8" }
    };

    for (const auto& [path, content_type] : routes)
    {
        cfg.llm.api_path = path;
        const std::string body{ "documentation response for " + path };
        const hermit::public_api::HttpExecutor executor{ [&path, &content_type, &body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.host, "vbackend-host");
            EXPECT_EQ(request.port, "8000");
            EXPECT_EQ(request.target, path);
            EXPECT_TRUE(request.body.empty());
            EXPECT_FALSE(request.options.authorization.has_value());
            return hermit::public_api::HttpResponseData{ 200, body, content_type };
        } };

        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << path;
        EXPECT_EQ(response.content_type, content_type) << path;
        EXPECT_EQ(response.body, body) << path;
    }
}

TEST(llm_backend_parameters, forwards_vllm_endpoint_plugin_routes_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/plugins/example/admin/status";
    cfg.llm.api_options = R"({"refresh":true})";
    cfg.llm.api_content_type = "application/json";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "vllm-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/plugins/example/admin/status");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"refresh":true})"));
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"enabled":true})", "application/json" };
    } };

    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(response.status_code, 200);
    EXPECT_EQ(response.body, R"({"enabled":true})");
    EXPECT_EQ(response.content_type, "application/json");
}
TEST(llm_backend_parameters, forwards_vllm_audio_transcription_and_translation_multipart)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_body_file = "audio-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=vllm-boundary";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 9;
    const std::string multipart_body{
        "--vllm-boundary\r\nContent-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\naudio-bytes\r\n--vllm-boundary\r\n"
        "Content-Disposition: form-data; name=\"model\"\r\n\r\nwhisper-model\r\n--vllm-boundary--\r\n" };
    const hermit::filesystem::FileReader reader{ [&multipart_body](const std::filesystem::path&, std::ios_base::openmode)
    {
        return multipart_body;
    } };

    for (const std::string& path : { "/v1/audio/transcriptions", "/v1/audio/translations" })
    {
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor executor{ [&multipart_body, &path](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            EXPECT_EQ(request.content_type, "multipart/form-data; boundary=vllm-boundary");
            EXPECT_EQ(request.body, multipart_body);
            return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized speech"})", "application/json" };
        } };
        const auto response{ hermit::llm::MakeApiRequest(cfg, executor, reader) };
        EXPECT_EQ(nlohmann::json::parse(response.body).at("text"), "recognized speech");
    }

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid vLLM audio request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
    } };
    cfg.llm.api_path = "/v1/audio/transcriptions";
    cfg.llm.api_method = "GET";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_executor, reader), std::invalid_argument);
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_executor, reader), std::invalid_argument);
    cfg.llm.api_content_type = "multipart/form-data";
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_executor, reader), std::invalid_argument);
    cfg.llm.api_content_type = "multipart/form-data; boundary=vllm-boundary";
    cfg.llm.api_body_file.clear();
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, unused_executor, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, validates_vllm_audio_json_response_shapes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_body_file = "audio-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=audio";
    cfg.llm.api_path = "/v1/audio/transcriptions";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "--audio--" };
    } };
    const hermit::public_api::HttpExecutor response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"task":"transcribe","duration":2.5,"text":"hello","segments":[{"id":"seg_0","start":0.0,"end":2.5,"text":"hello","speaker":"S01"}],"usage":{"type":"tokens"}})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::MakeApiRequest(cfg, response_executor, reader));

    cfg.llm.api_path = "/v1/audio/translations";
    const hermit::public_api::HttpExecutor translation_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"text":"Hello","language":"ja","duration":2.5,"segments":[{"id":0,"start":0.0,"end":2.5,"text":"Hello"}],"words":[{"word":"Hello","start":0.0,"end":2.5}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::MakeApiRequest(cfg, translation_executor, reader));

    for (const std::string& body : { "{}", R"({"text":4})", R"({"text":"hello","segments":{}})",
        R"({"text":"hello","segments":[{"start":0,"end":"late","text":"hello"}]})",
        R"({"text":"hello","language":7})",
        R"({"text":"hello","segments":[{"id":{},"start":0,"end":1,"text":"hello"}]})",
        R"({"text":"hello","words":[{"word":"hello","start":2,"end":1}]})",
        R"({"text":"hello","words":[{"word":4,"start":0,"end":1}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body, "application/json; charset=utf-8" };
        } };
        EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, invalid_executor, reader), hermit::CommandLineException) << body;
    }
    const hermit::public_api::HttpExecutor text_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "hello", "text/plain" };
    } };
    EXPECT_NO_THROW(hermit::llm::MakeApiRequest(cfg, text_executor, reader));
}

TEST(llm_backend_parameters, validates_vllm_diarized_transcription_sse_events_and_preserves_chunks)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/audio/transcriptions";
    cfg.llm.api_body_file = "audio-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=audio";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "--audio--" };
    } };
    const std::vector<std::string> chunks{
        "event: transcript.text.delta\ndata: {\"type\":\"transcript.text.delta\",",
        "\"delta\":\"Hello.\",\"segment_id\":\"seg_0\"}\n\n",
        "event: transcript.text.segment\ndata: {\"type\":\"transcript.text.segment\",\"id\":\"seg_0\",\"start\":0,\"end\":1,\"text\":\"Hello.\",\"speaker\":\"S01\"}\n\n",
        "event: transcript.text.done\ndata: {\"type\":\"transcript.text.done\",\"text\":\"Hello.\",\"usage\":{}}\n\n",
        "data: [DONE]\n\n" };
    std::string received;
    const hermit::public_api::HttpStreamExecutor executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_NO_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler, reader));
    std::string expected;
    for (const std::string& chunk : chunks) expected += chunk;
    EXPECT_EQ(received, expected);

    const hermit::public_api::HttpStreamExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"type\":\"transcript.text.delta\",\"delta\":\"missing id\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_executor, handler, reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, accepts_cancelled_vllm_transcription_stream)
{
    hermit::Config cfg;
    cfg.llm.audio_file = "audio.wav";
    cfg.llm.model = "asr-model";
    cfg.llm.api_options = R"({"stream":true})";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return "audio"; } };
    const hermit::public_api::HttpExecutor executor{ [](const auto&) { return hermit::public_api::HttpResponseData{}; } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const auto&, const auto& handler)
    {
        EXPECT_FALSE(handler("data: {\"id\":\"a\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"m\",\"choices\":[]}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream", true };
    } };
    EXPECT_TRUE(hermit::llm::TranscribeVllmAudio(cfg, executor, stream_executor, reader, [](auto) { return false; }));
}

TEST(llm_backend_parameters, builds_multipart_and_streams_vllm_diarized_transcription)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "asr-model";
    cfg.llm.audio_file = "meeting.wav";
    cfg.llm.api_options = R"({"language":"ja","response_format":"diarized_json","stream":true})";
    cfg.backend_connection.api_key = "api-token";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "\x01\x00audio-bytes", 13 };
    } };
    const std::vector<std::string> chunks{
        "event: transcript.text.delta\ndata: {\"type\":\"transcript.text.delta\",\"delta\":\"こんにちは\",\"segment_id\":\"seg_0\"}\n\n",
        "event: transcript.text.segment\ndata: {\"type\":\"transcript.text.segment\",\"id\":\"seg_0\",\"start\":0,\"end\":1,\"text\":\"こんにちは\",\"speaker\":\"S01\"}\n\n",
        "event: transcript.text.done\ndata: {\"type\":\"transcript.text.done\",\"text\":\"こんにちは\",\"usage\":{}}\n\n",
        "data: [DONE]\n\n" };
    std::string received;
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming transcription must use the stream executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        EXPECT_EQ(request.options.authorization, "Bearer api-token");
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_NE(request.body.find("name=\"file\"; filename=\"meeting.wav\""), std::string::npos);
        EXPECT_NE(request.body.find("Content-Type: audio/wav"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"model\"\r\n\r\nasr-model"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"response_format\"\r\n\r\ndiarized_json"), std::string::npos);
        for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    EXPECT_TRUE(hermit::llm::TranscribeVllmAudio(cfg, http_executor, stream_executor, reader, handler));
    std::string expected;
    for (const std::string& chunk : chunks) expected += chunk;
    EXPECT_EQ(received, expected);

    cfg.llm.api_options = R"({"stream":true,"response_format":"verbose_json"})";
    EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, http_executor, stream_executor, reader, handler),
        std::invalid_argument);

    cfg.llm.api_options = R"({"stream":true,"response_format":"diarized_json"})";
    const hermit::public_api::HttpStreamExecutor incomplete_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"type\":\"transcript.text.done\",\"text\":\"done\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, http_executor, incomplete_executor, reader, handler),
        hermit::CommandLineException);

    const hermit::public_api::HttpStreamExecutor error_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"error\":{\"message\":\"invalid audio\"}}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, http_executor, error_executor, reader, handler),
        hermit::CommandLineException);
}

TEST(llm_backend_parameters, builds_multipart_and_streams_vllm_json_transcription_chunks)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "asr-model";
    cfg.llm.audio_file = "meeting.wav";
    cfg.llm.api_options = R"({"language":"ja","stream":true,"stream_include_usage":true})";
    cfg.backend_connection.api_key = "api-token";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "\x01\x00audio-bytes", 13 };
    } };
    const std::string text_chunk{ "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[{\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\r\n\r\n" };
    const std::string usage_chunk{ "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":3,\"completion_tokens\":2,\"total_tokens\":5}}\n\n" };
    const std::string done{ "data: [DONE]\n\n" };
    std::string received;
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming transcription must use the stream executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        EXPECT_EQ(request.options.authorization, "Bearer api-token");
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary=HermitBoundary"));
        EXPECT_NE(request.body.find("name=\"stream\"\r\n\r\ntrue"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"stream_include_usage\"\r\n\r\ntrue"), std::string::npos);
        EXPECT_TRUE(stream_handler(std::string_view{ text_chunk }.substr(0, 23)));
        EXPECT_TRUE(stream_handler(std::string_view{ text_chunk }.substr(23)));
        EXPECT_TRUE(stream_handler(usage_chunk));
        EXPECT_TRUE(stream_handler(done));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    EXPECT_TRUE(hermit::llm::TranscribeVllmAudio(cfg, http_executor, stream_executor, reader, handler));
    EXPECT_EQ(received, text_chunk + usage_chunk + done);
}

TEST(llm_backend_parameters, rejects_invalid_vllm_json_transcription_stream_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "asr-model";
    cfg.llm.audio_file = "meeting.wav";
    cfg.llm.api_options = R"({"stream":true,"response_format":"json"})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "audio-bytes" };
    } };
    const std::string valid_chunk{ "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[{\"delta\":{\"content\":\"hello\"}}]}\n\n" };
    for (const std::pair<std::string, std::string> response : {
        std::pair{ std::string{ "text/event-stream" }, valid_chunk },
        std::pair{ std::string{ "text/event-stream" }, std::string{ "data: {\"object\":\"transcription.chunk\"}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"id\":\"a\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"m\",\"choices\":[],\"choi\\u0063es\":[{\"delta\":{\"content\":\"x\"}}]}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, valid_chunk + "data: [DONE]\n\ndata: [DONE]\n\n" },
        std::pair{ std::string{ "application/json" }, valid_chunk + "data: [DONE]\n\n" },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":9223372036854775807,\"completion_tokens\":1,\"total_tokens\":9223372036854775807}}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":18446744073709551615,\"completion_tokens\":1,\"total_tokens\":0}}\n\ndata: [DONE]\n\n" } },
        std::pair{ std::string{ "text/event-stream" }, std::string{
            "data: {\"id\":\"trsc-1\",\"object\":\"transcription.chunk\",\"created\":1,\"model\":\"asr-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":3,\"completion_tokens\":2,\"total_tokens\":8}}\n\ndata: [DONE]\n\n" } } })
    {
        const hermit::public_api::HttpStreamExecutor stream_executor{ [&response](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_TRUE(stream_handler(response.second));
            return hermit::public_api::HttpStreamResponseData{ 200, response.first };
        } };
        const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
        {
            ADD_FAILURE() << "streaming transcription must use the stream executor";
            return hermit::public_api::HttpResponseData{};
        } };
        const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
        EXPECT_THROW(hermit::llm::TranscribeVllmAudio(cfg, http_executor, stream_executor, reader, handler),
            hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, generates_vllm_omni_images_and_validates_json_and_file_responses)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"image-token"})";
    cfg.llm.model = "Qwen/Qwen-Image";
    cfg.llm.api_options = R"({"prompt":"blue square","n":2,"size":"512x512","negative_prompt":"text","num_inference_steps":12,"guidance_scale":4.5,"true_cfg_scale":2,"seed":42})";
    const std::string png{ "\x89PNG\r\n\x1a\n", 8 };
    const hermit::public_api::HttpExecutor json_executor{ [&png](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/generations");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "image-token");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "Qwen/Qwen-Image");
        EXPECT_EQ(body.at("n"), 2);
        EXPECT_EQ(body.at("seed"), 42);
        EXPECT_EQ(body.at("negative_prompt"), "text");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1701234567,"data":[{"b64_json":"iVBORw0KGgo="},{"b64_json":"iVBORw0KGgo="}]})",
            "application/json" };
    } };
    const std::vector<hermit::public_api::HttpResponseData> images{ hermit::llm::CreateVllmOmniImageGeneration(cfg, json_executor) };
    ASSERT_EQ(images.size(), 2U);
    for (const auto& image : images)
    {
        EXPECT_EQ(image.body, png);
        EXPECT_EQ(image.content_type, "image/png");
        EXPECT_TRUE(image.is_binary);
    }

    cfg.llm.api_options = R"({"prompt":"blue square","response_format":"file"})";
    const char* image_data{};
    const hermit::public_api::HttpExecutor file_executor{ [&image_data](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("response_format"), "file");
        std::string bytes(1024U * 1024U, 'x');
        bytes.replace(0, 8, std::string{ "\x89PNG\r\n\x1a\n", 8 });
        image_data = bytes.data();
        return hermit::public_api::HttpResponseData{ 200, std::move(bytes), "IMAGE/PNG; charset=binary", true };
    } };
    const auto file_image{ hermit::llm::CreateVllmOmniImageGeneration(cfg, file_executor) };
    ASSERT_EQ(file_image.size(), 1U);
    EXPECT_EQ(file_image.front().body.size(), 1024U * 1024U);
    EXPECT_EQ(file_image.front().body.data(), image_data);

    cfg.llm.api_options = R"({"prompt":"blue square","n":2,"response_format":"file"})";
    // ZIP produced independently with two PNG entries.
    const std::string zip = []
    {
        constexpr std::string_view hex{ "504B03041400000008004D46925DA409077A0A0000000800000005000000302E706E67EB0CF073E7E592E20200504B03041400000008004D46925DA409077A0A0000000800000005000000312E706E67EB0CF073E7E592E20200504B010214001400000008004D46925DA409077A0A00000008000000050000000000000000000000000000000000302E706E67504B010214001400000008004D46925DA409077A0A0000000800000005000000000000000000000000002D000000312E706E67504B05060000000002000200660000005A0000000000" };
        std::string result;
        const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'A' + 10; };
        for (std::size_t i{}; i < hex.size(); i += 2) result.push_back(static_cast<char>(digit(hex[i]) * 16 + digit(hex[i + 1])));
        return result;
    }();
    const hermit::public_api::HttpExecutor zip_executor{ [&zip](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, zip, "application/zip", true };
    } };
    const auto zip_image{ hermit::llm::CreateVllmOmniImageGeneration(cfg, zip_executor) };
    ASSERT_EQ(zip_image.size(), 1U);
    EXPECT_EQ(zip_image.front().body, zip);
    cfg.llm.api_options = R"({"prompt":"blue square","n":3,"response_format":"file"})";
    EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, zip_executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"prompt":"blue square","n":2,"output_format":"jpeg","response_format":"file"})";
    EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, zip_executor), hermit::CommandLineException);

    const std::string jpeg{ "\xff\xd8\xff\xe0", 4 };
    const std::string webp{ "RIFFxxxxWEBP", 12 };
    for (const auto& [format, bytes, media_type, base64] : {
        std::tuple<std::string_view, std::string_view, std::string_view, std::string_view>{
            "jpeg", jpeg, "image/jpeg", "/9j/4A==" },
        { "webp", webp, "image/webp", "UklGRnh4eHhXRUJQ" } })
    {
        cfg.llm.api_options = "{\"prompt\":\"image\",\"output_format\":\"" + std::string{ format }
            + "\",\"output_compression\":80}";
        const hermit::public_api::HttpExecutor formatted_executor{ [&, base64](const hermit::public_api::HttpRequestData& request)
        {
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at("output_format"), format);
            EXPECT_EQ(body.at("output_compression"), 80);
            const std::string response_body{ "{\"created\":1,\"data\":[{\"b64_json\":\"" + std::string{ base64 } + "\"}]}" };
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        const auto formatted_images{ hermit::llm::CreateVllmOmniImageGeneration(cfg, formatted_executor) };
        ASSERT_EQ(formatted_images.size(), 1U);
        EXPECT_EQ(formatted_images.front().body, bytes);
        EXPECT_EQ(formatted_images.front().content_type, media_type);

        cfg.llm.api_options = "{\"prompt\":\"image\",\"output_format\":\"" + std::string{ format }
            + "\",\"response_format\":\"file\"}";
        const hermit::public_api::HttpExecutor file_format_executor{ [&, bytes, media_type](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, std::string{ bytes }, std::string{ media_type }, true };
        } };
        const auto formatted_file{ hermit::llm::CreateVllmOmniImageGeneration(cfg, file_format_executor) };
        ASSERT_EQ(formatted_file.size(), 1U);
        EXPECT_EQ(formatted_file.front().content_type, media_type);
    }

    for (const std::string& request_body : { "{}", R"({"prompt":3})", R"({"prompt":"image","n":0})",
        R"({"prompt":"image","n":11})", R"({"prompt":"image","n":1.5})",
        R"({"prompt":"image","response_format":"url"})", R"({"prompt":"image","seed":"42"})",
        R"({"prompt":"image","guidance_scale":"high"})", R"({"prompt":"image","output_format":"gif"})",
        R"({"prompt":"image","output_compression":101})", R"({"prompt":"image","output_compression":1.5})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, json_executor), hermit::CommandLineException) << request_body;
    }
    cfg.llm.api_options = R"({"prompt":"image"})";
    for (const auto& invalid_response : {
        hermit::public_api::HttpResponseData{ 200, R"({"created":1,"data":[]})", "application/json" },
        hermit::public_api::HttpResponseData{ 200, R"({"created":1,"data":[{"b64_json":"aW1hZ2U="}]})", "application/json" },
        hermit::public_api::HttpResponseData{ 200, png, "application/json", true } })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return invalid_response;
        } };
        EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, invalid_executor), hermit::CommandLineException);
    }
    const hermit::public_api::HttpExecutor invalid_file_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not an image", "image/png", true };
    } };
    cfg.llm.api_options = R"({"prompt":"image","response_format":"file"})";
    EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, invalid_file_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, segments_vllm_omni_images_with_png_and_rle_contracts)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"segmentation-token"})";
    cfg.llm.model = "facebook/sam3";
    cfg.llm.image_file = "input.png";
    cfg.llm.api_options = R"({"prompt":"yellow taxi","score_threshold":0.6,"mask_format":"png"})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename(), "input.png");
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "input-image" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/segmentations");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "segmentation-token");
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompt\"\r\n\r\nyellow taxi"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\nfacebook/sam3"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1793201902,"model":"facebook/sam3","width":1280,"height":720,"mask_format":"png","data":[{"score":0.93,"box":[118.2,335,412.7,561.9],"mask":"iVBORw0KGgo="}]})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::SegmentVllmOmniImage(cfg, executor, reader));
    EXPECT_EQ(response.at("width"), 1280);
    ASSERT_EQ(response.at("data").size(), 1U);
    EXPECT_EQ(response.at("data").front().at("score"), 0.93);

    auto large_mask = nlohmann::json::parse(
        R"({"created":1,"width":10,"height":8,"mask_format":"png","data":[{"score":0.5,"box":[1,2,3,4],"mask":"iVBORw0KGgo="}]})");
    std::string mask_bytes{ "\x89PNG\r\n\x1a\n", 8 };
    mask_bytes.append(3U * 1024U * 1024U, 'x');
    const std::string mask_encoded{ hermit::string_utils::Base64Encode(mask_bytes) };
    large_mask["data"][0]["mask"] = mask_encoded;
    const hermit::public_api::HttpExecutor large_mask_executor{ [&large_mask](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, large_mask.dump(), "application/json" };
    } };
    const auto large_result = nlohmann::json::parse(hermit::llm::SegmentVllmOmniImage(cfg, large_mask_executor, reader));
    EXPECT_EQ(large_result.at("data").at(0).at("mask").get_ref<const std::string&>(), mask_encoded);
    large_mask["data"][0]["mask"] = mask_encoded + "!!!!";
    EXPECT_THROW(hermit::llm::SegmentVllmOmniImage(cfg, large_mask_executor, reader), hermit::CommandLineException);

    cfg.llm.api_options = R"({"boxes":[[1,2,9,10]],"box_labels":[0],"mask_format":"rle"})";
    const hermit::public_api::HttpExecutor rle_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"boxes\"\r\n\r\n[[1,2,9,10]]"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"width":10,"height":8,"mask_format":"rle","data":[{"score":0.5,"box":[1,2,9,7],"mask":{"size":[8,10],"counts":[4,76]}}]})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::SegmentVllmOmniImage(cfg, rle_executor, reader));

    for (const std::string& options : { R"({})", R"({"prompt":"","boxes":[]})",
        R"({"prompt":"taxi","score_threshold":1.1})", R"({"boxes":[[1,2,3]],"box_labels":[1]})",
        R"({"boxes":[[1,2,3,4]],"box_labels":[2]})", R"({"prompt":"taxi","mask_format":"gif"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::SegmentVllmOmniImage(cfg, executor, reader), hermit::CommandLineException) << options;
    }
    for (const auto* options : { R"({"prompt":"taxi","image":"other"})", R"({"prompt":"taxi","image[]":["other"]})" })
    {
        cfg.llm.api_options = options;
        int reads{};
        int sends{};
        const hermit::filesystem::FileReader counting_reader{ [&reads](const auto&, auto)
        {
            ++reads;
            return std::string{ "image" };
        } };
        const hermit::public_api::HttpExecutor counting_executor{ [&sends](const auto&)
        {
            ++sends;
            return hermit::public_api::HttpResponseData{};
        } };
        EXPECT_THROW(hermit::llm::SegmentVllmOmniImage(cfg, counting_executor, counting_reader), hermit::CommandLineException);
        EXPECT_EQ(reads, 0);
        EXPECT_EQ(sends, 0);
    }
    cfg.llm.api_options = R"({"prompt":"taxi"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"width":10,"height":8,"mask_format":"png","data":[{"score":0.5,"box":[1,2,3,4],"mask":"aW1hZ2U="}]})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SegmentVllmOmniImage(cfg, invalid_response, reader), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor duplicate_response{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"width":0,"width":10,"height":8,"mask_format":"png","data":[]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SegmentVllmOmniImage(cfg, duplicate_response, reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::SegmentVllmOmniImage(cfg, {}, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, edits_vllm_omni_images_with_multipart_and_sse_contracts)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"proxy-token"})";
    cfg.llm.image_file = "input.png";
    cfg.llm.image_mask_file = "mask.png";
    cfg.llm.api_options = R"({"prompt":"make it blue","output_format":"png","stream":true})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        return path.filename() == "input.png" ? "input-image" : "mask-data";
    } };
    std::string streamed_text;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "stream=true must use the streaming executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const std::string png_base64{ "iVBORw0KGgo=" };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/edits");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "proxy-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"mask_image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompt\"\r\n\r\nmake it blue"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"stream\"\r\n\r\ntrue"));
        const std::string events{ "data: {\"object\":\"image.edit.chunk\",\"type\":\"ar_delta\",\"delta\":\"edited text\"}\n\n"
            "data: {\"object\":\"image.edit.chunk\",\"type\":\"image\",\"data\":[{\"b64_json\":\"" + png_base64
            + "\"}]}\n\n"
            "data: [DONE]\n\n" };
        EXPECT_FALSE(handler(events));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler text_handler{ [&streamed_text](std::string_view chunk)
    {
        streamed_text.append(chunk);
        return true;
    } };
    const std::vector<hermit::public_api::HttpResponseData> images{
        hermit::llm::EditVllmOmniImage(cfg, executor, stream_executor, reader, text_handler) };
    ASSERT_EQ(images.size(), 1U);
    EXPECT_EQ(images.front().content_type, "image/png");
    const std::string png_signature{ "\x89PNG\r\n\x1a\n", 8 };
    EXPECT_EQ(images.front().body, png_signature);
    EXPECT_EQ(streamed_text, "edited text");

    cfg.llm.image_mask_file.clear();
    cfg.llm.api_options = R"({"prompt":"make it blue","n":1})";
    const hermit::public_api::HttpExecutor json_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/images/edits");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "proxy-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    const std::vector<hermit::public_api::HttpResponseData> json_images{
        hermit::llm::EditVllmOmniImage(cfg, json_executor, stream_executor, reader, {}) };
    ASSERT_EQ(json_images.size(), 1U);
    EXPECT_EQ(json_images.front().body, png_signature);

    cfg.llm.image_file.clear();
    cfg.llm.api_options = R"({"prompt":"edit","url":"https://example.invalid/image","image":"other"})";
    EXPECT_THROW(hermit::llm::EditVllmOmniImage(cfg, json_executor, stream_executor, reader, text_handler),
        hermit::CommandLineException);
    cfg.llm.api_options = R"({"prompt":"edit","url":"https://example.invalid/image","image[]":["other"]})";
    EXPECT_THROW(hermit::llm::EditVllmOmniImage(cfg, json_executor, stream_executor, reader, text_handler),
        hermit::CommandLineException);

    cfg.llm.api_options = R"({"prompt":"edit","n":0})";
    EXPECT_THROW(hermit::llm::EditVllmOmniImage(cfg, json_executor, stream_executor, reader, text_handler),
        hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::EditVllmOmniImage(cfg, {}, stream_executor, reader, text_handler), std::invalid_argument);
}

TEST(llm_backend_parameters, bounds_multiline_vllm_omni_image_edit_events)
{
    hermit::Config cfg;
    cfg.llm.image_file = "input.png";
    cfg.llm.api_options = R"({"prompt":"edit","stream":true})";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return "image"; } };
    const hermit::public_api::HttpExecutor executor{ [](const auto&)
    {
        ADD_FAILURE() << "Streaming edit must use the stream executor";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const auto&, const auto& handler)
    {
        const std::string line{ "data: " + std::string(1024 * 1024, 'x') + "\n" };
        for (int index{}; index < 17; ++index) handler(line);
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::EditVllmOmniImage(cfg, executor, stream_executor, reader, [](auto) { return true; }),
        std::length_error);
}

TEST(llm_backend_parameters, manages_vllm_omni_video_jobs_and_content)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-token"})";
    cfg.llm.model = "Wan-AI/video-model";
    cfg.llm.api_options = R"({"prompt":"cinematic lake","num_frames":80,"extra_params":{"seed":42}})";
    cfg.vllm_omni_video.upload_files = { "input_reference=still.png", "guide_files=guide.mp4" };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        return path.filename() == "still.png" ? "still-image" : "guide-video";
    } };
    const hermit::public_api::HttpExecutor create_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/videos");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompt\"\r\n\r\ncinematic lake"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\nWan-AI/video-model"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"extra_params\"\r\n\r\n{\"seed\":42}"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"input_reference\"; filename=\"still.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"guide_files\"; filename=\"guide.mp4\""));
        return hermit::public_api::HttpResponseData{ 202,
            R"({"id":"video-123","object":"video","status":"queued","created_at":1793201902})", "application/json" };
    } };
    const nlohmann::json created = nlohmann::json::parse(hermit::llm::CreateVllmOmniVideo(cfg, create_executor, reader));
    EXPECT_EQ(created.at("id"), "video-123");
    EXPECT_EQ(created.at("status"), "queued");

    const char* sync_data{};
    const hermit::public_api::HttpExecutor sync_executor{ [&sync_data](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/videos/sync");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        std::string bytes(1024U * 1024U, 'x');
        bytes.replace(4U, 4U, "ftyp");
        sync_data = bytes.data();
        return hermit::public_api::HttpResponseData{ 200, std::move(bytes), "video/mp4", true };
    } };
    const auto sync_response = hermit::llm::CreateSyncVllmOmniVideo(cfg, sync_executor, reader);
    EXPECT_EQ(sync_response.body.size(), 1024U * 1024U);
    EXPECT_EQ(sync_response.body.data(), sync_data);

    const hermit::public_api::HttpExecutor list_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/videos");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"id":"video-123","status":"completed","created_at":1}]})", "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::ListVllmOmniVideos(cfg, list_executor)).at("data").size(), 1U);

    cfg.vllm_omni_video.video_id = "video/123";
    const hermit::public_api::HttpExecutor get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/videos/video%2F123");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"video/123","status":"in_progress"})", "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::GetVllmOmniVideo(cfg, get_executor)).at("status"), "in_progress");

    const char* content_data{};
    const hermit::public_api::HttpExecutor content_executor{ [&content_data](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/videos/video%2F123/content");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        std::string bytes(1024U * 1024U, 'x');
        bytes.replace(4U, 4U, "ftyp");
        content_data = bytes.data();
        return hermit::public_api::HttpResponseData{ 200, std::move(bytes), "video/mp4", true };
    } };
    cfg.vllm_omni_video.content_variant = "video";
    const auto content_response = hermit::llm::DownloadVllmOmniVideo(cfg, content_executor);
    EXPECT_EQ(content_response.body.size(), 1024U * 1024U);
    EXPECT_EQ(content_response.body.data(), content_data);
    cfg.vllm_omni_video.content_variant = "lidar";
    const hermit::public_api::HttpExecutor lidar_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/videos/video%2F123/content?variant=lidar");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        return hermit::public_api::HttpResponseData{ 200, "PK\x03\x04lidar", "application/octet-stream", true };
    } };
    EXPECT_NO_THROW(hermit::llm::DownloadVllmOmniVideo(cfg, lidar_executor));

    const hermit::public_api::HttpExecutor delete_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/v1/videos/video%2F123");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        return hermit::public_api::HttpResponseData{ 204, {}, {}, false };
    } };
    EXPECT_TRUE(hermit::llm::DeleteVllmOmniVideo(cfg, delete_executor).empty());

    cfg.llm.api_options = R"({"prompt":""})";
    EXPECT_THROW(hermit::llm::CreateVllmOmniVideo(cfg, create_executor, reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateVllmOmniVideo(cfg, {}, reader), std::invalid_argument);

    cfg.llm.api_options = R"({"prompt":"cinematic lake"})";
    const hermit::public_api::HttpExecutor unused_upload_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid video upload specifications must be rejected before transport";
        return hermit::public_api::HttpResponseData{};
    } };
    for (const std::string& upload : { "input_reference", "=still.png", "input_reference=", "unsupported=still.png" })
    {
        cfg.vllm_omni_video.upload_files = { upload };
        EXPECT_THROW(hermit::llm::CreateVllmOmniVideo(cfg, unused_upload_executor, reader), hermit::CommandLineException) << upload;
    }
    cfg.llm.api_options = R"({"prompt":"cinematic lake","input_reference":"must-use-video-upload"})";
    cfg.vllm_omni_video.upload_files = { "input_reference=still.png" };
    EXPECT_THROW(hermit::llm::CreateVllmOmniVideo(cfg, unused_upload_executor, reader), hermit::CommandLineException);

    cfg.llm.api_options = R"({"prompt":"cinematic lake"})";
    const hermit::filesystem::FileReader empty_file_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{};
    } };
    EXPECT_THROW(hermit::llm::CreateVllmOmniVideo(cfg, unused_upload_executor, empty_file_reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, segments_vllm_omni_video_with_tracking_and_rle_contracts)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-token"})";
    cfg.llm.video_file = "walk.mp4";
    cfg.llm.model = "facebook/sam3";
    cfg.llm.api_options = R"({"prompt":"person","prompts":["bicycle","car"],"mask_video":true})";
    std::string mask_mp4(12U, 'x');
    mask_mp4.replace(4U, 4U, "ftyp");
    const std::string mask_video_base64{ hermit::string_utils::Base64Encode(mask_mp4) };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename(), "walk.mp4");
        EXPECT_EQ(mode, std::ios::binary);
        return std::string(16U, 'v');
    } };
    const std::string result_json{ R"({"created":1793201902,"model":"facebook/sam3","width":10,"height":8,"num_frames":2,"fps":24.0,"objects":[{"id":3,"prompt":"person","mask_video":")"
        + mask_video_base64 + R"("}],"frames":[{"frame_index":0,"instances":[{"id":3,"score":0.93,"box":[1,1,5,7],"mask":{"size":[8,10],"counts":[20,60]}}]},{"frame_index":1,"instances":[]}]})" };
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/videos/segmentations");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"video\"; filename=\"walk.mp4\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompt\"\r\n\r\nperson"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompts\"\r\n\r\n[\"bicycle\",\"car\"]"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"mask_video\"\r\n\r\ntrue"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\nfacebook/sam3"));
        return hermit::public_api::HttpResponseData{ 200, result_json, "application/json" };
    } };
    const nlohmann::json result = nlohmann::json::parse(hermit::llm::SegmentVllmOmniVideo(cfg, executor, reader));
    EXPECT_EQ(result.at("objects").size(), 1U);
    EXPECT_EQ(result.at("frames").size(), 2U);

    auto large_id_result = result;
    const std::uint64_t large_id{ std::numeric_limits<std::uint64_t>::max() };
    large_id_result["objects"][0]["id"] = large_id;
    large_id_result["frames"][0]["instances"][0]["id"] = large_id;
    const hermit::public_api::HttpExecutor large_id_executor{ [&](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, large_id_result.dump(), "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::SegmentVllmOmniVideo(cfg, large_id_executor, reader));
    large_id_result["frames"][0]["instances"][0]["id"] = large_id - 1U;
    EXPECT_THROW(hermit::llm::SegmentVllmOmniVideo(cfg, large_id_executor, reader), hermit::CommandLineException);

    for (const std::string& options : { R"({})", R"({"prompt":"","prompts":[]})",
        R"({"prompt":"person","unknown":true})", R"({"prompt":"person","mask_video":"true"})",
        R"({"prompts":["p0","p1","p2","p3","p4","p5","p6","p7","p8","p9","p10","p11","p12","p13","p14","p15","p16"]})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::SegmentVllmOmniVideo(cfg, executor, reader), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"prompt":"person"})";
    auto large_mask_video = nlohmann::json::parse(result_json);
    std::string large_video(3U * 1024U * 1024U, 'v');
    large_video.replace(4U, 4U, "ftyp");
    const std::string encoded_video{ hermit::string_utils::Base64Encode(large_video) };
    large_mask_video["objects"][0]["mask_video"] = encoded_video;
    const hermit::public_api::HttpExecutor large_video_executor{ [&large_mask_video](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, large_mask_video.dump(), "application/json" };
    } };
    const auto large_result = nlohmann::json::parse(hermit::llm::SegmentVllmOmniVideo(cfg, large_video_executor, reader));
    EXPECT_EQ(large_result.at("objects").at(0).at("mask_video").get_ref<const std::string&>(), encoded_video);
    large_mask_video["objects"][0]["mask_video"] = encoded_video + "!!!!";
    EXPECT_THROW(hermit::llm::SegmentVllmOmniVideo(cfg, large_video_executor, reader), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"model":"sam3","width":10,"height":8,"num_frames":1,"fps":24,"objects":[{"id":2,"prompt":"person","mask_video":null}],"frames":[{"frame_index":0,"instances":[{"id":2,"score":0.7,"box":[0,0,5,7],"mask":{"size":[8,10],"counts":[79]}}]}]})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SegmentVllmOmniVideo(cfg, invalid_response, reader), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor duplicate_response{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"model":"fixture","width":0,"width":10,"height":8,"num_frames":1,"fps":1,"objects":[],"frames":[]})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SegmentVllmOmniVideo(cfg, duplicate_response, reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::SegmentVllmOmniVideo(cfg, {}, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, estimates_vllm_omni_video_depth_and_decodes_media)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-token"})";
    cfg.llm.video_file = "walk.mp4";
    cfg.llm.model = "depth-anything/DA3-LARGE-1.1";
    cfg.llm.api_options = R"({"input_size":518,"max_res":-1,"frame_stride":2,"colormap":"inferno","return_depth":true})";
    std::string video(12U, 'v');
    video.replace(4U, 4U, "ftyp");
    const std::string depth{ "PK\003\004npz" };
    const std::string video_base64{ hermit::string_utils::Base64Encode(video) };
    const std::string depth_base64{ hermit::string_utils::Base64Encode(depth) };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename(), "walk.mp4");
        EXPECT_EQ(mode, std::ios::binary);
        return std::string(16U, 'i');
    } };
    const std::string response_body{ R"({"created":1,"model":"depth-anything/DA3-LARGE-1.1","width":8,"height":6,"num_frames":2,"fps":12.0,"frame_indices":[0,2],"metric":false,"inverse":false,"depth_min":0.1,"depth_max":2.0,"video":")"
        + video_base64 + R"(","depth":")" + depth_base64
        + R"(","cameras":{"convention":"opencv_world_to_camera","intrinsics":[[[1,0,4],[0,1,3],[0,0,1]],[[1,0,4],[0,1,3],[0,0,1]]],"extrinsics":[[[1,0,0,0],[0,1,0,0],[0,0,1,0]],[[1,0,0,0],[0,1,0,0],[0,0,1,0]]]}})" };
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/videos/depth");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"video\"; filename=\"walk.mp4\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"input_size\"\r\n\r\n518"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"max_res\"\r\n\r\n-1"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"frame_stride\"\r\n\r\n2"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"colormap\"\r\n\r\ninferno"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"return_depth\"\r\n\r\ntrue"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\ndepth-anything/DA3-LARGE-1.1"));
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    const hermit::llm::VllmOmniVideoDepthResult result{ hermit::llm::EstimateVllmOmniVideoDepth(cfg, executor, reader) };
    EXPECT_EQ(result.video_data, video);
    EXPECT_EQ(result.depth_data, depth);
    EXPECT_EQ(result.metadata.at("frame_indices"), nlohmann::json::array({ 0, 2 }));
    EXPECT_FALSE(result.metadata.contains("video"));
    EXPECT_FALSE(result.metadata.contains("depth"));

    nlohmann::json no_depth_response = nlohmann::json::parse(response_body);
    no_depth_response["fps"] = nullptr;
    no_depth_response["depth"] = nullptr;
    no_depth_response["cameras"] = nullptr;
    cfg.llm.api_options = "{}";
    const hermit::public_api::HttpExecutor no_depth_executor{ [&](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, no_depth_response.dump(), "application/json" };
    } };
    const hermit::llm::VllmOmniVideoDepthResult no_depth_result{
        hermit::llm::EstimateVllmOmniVideoDepth(cfg, no_depth_executor, reader) };
    EXPECT_TRUE(no_depth_result.depth_data.empty());
    EXPECT_TRUE(no_depth_result.metadata.at("fps").is_null());
    EXPECT_TRUE(no_depth_result.metadata.at("cameras").is_null());

    for (const std::string& options : { R"({"input_size":15})", R"({"max_res":0})",
        R"({"frame_stride":0})", R"({"colormap":"viridis"})", R"({"return_depth":"true"})",
        R"({"unknown":true})", R"([])" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoDepth(cfg, executor, reader), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"return_depth":true})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1,"model":"da3","width":8,"height":6,"num_frames":1,"fps":24,"frame_indices":[0],"metric":false,"inverse":false,"depth_min":0,"depth_max":1,"video":"bm90LW1wNA==","depth":null,"cameras":null})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoDepth(cfg, invalid_response, reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoDepth(cfg, {}, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, estimates_vllm_omni_video_bodies_and_decodes_vertices)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "omni-host";
    cfg.backend_connection.port = "8091";
    cfg.backend_connection.api_key = "omni-token";
    cfg.http_headers = R"({"X-Proxy-Token":"video-token"})";
    cfg.llm.video_file = "walk.mp4";
    cfg.llm.output_file = "body-result";
    cfg.llm.model = "facebook/sam-3d-body-dinov3";
    cfg.vllm_omni_video.frames_file = "frames.json";
    cfg.vllm_omni_video.intrinsics_file = "intrinsics.json";
    cfg.llm.api_options = R"({"return_vertices":true,"use_masks":false})";

    const std::string frames_json{ R"([{"frame_index":0,"instances":[{"id":7,"box":[1,2,8,9]}]}])" };
    const std::string intrinsics_json{ R"([[ [1000,0,320],[0,1000,240],[0,0,1] ]])" };
    const hermit::filesystem::FileReader reader{ [&](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        if (path.filename() == "walk.mp4")
        {
            std::string video(12U, 'v');
            video.replace(4U, 4U, "ftyp");
            return video;
        }
        if (path.filename() == "frames.json") return frames_json;
        if (path.filename() == "intrinsics.json") return intrinsics_json;
        ADD_FAILURE() << "Unexpected input file: " << path.string();
        return std::string{};
    } };

    const auto values = [](std::size_t size)
    {
        nlohmann::json result = nlohmann::json::array();
        for (std::size_t index{}; index < size; ++index) result.push_back(0.0);
        return result;
    };
    nlohmann::json names = nlohmann::json::array();
    for (std::size_t index{}; index < 70U; ++index) names.push_back("keypoint_" + std::to_string(index));
    nlohmann::json keypoints_3d = nlohmann::json::array();
    nlohmann::json keypoints_2d = nlohmann::json::array();
    for (std::size_t index{}; index < 70U; ++index)
    {
        keypoints_3d.push_back(values(3U));
        keypoints_2d.push_back(values(2U));
    }
    const std::string vertices{ "PK\003\004npz" };
    nlohmann::json response = nlohmann::json::object({
        { "created", 1 }, { "model", "facebook/sam-3d-body-dinov3" }, { "width", 640 }, { "height", 480 },
        { "num_frames", 1 }, { "fps", 24.0 }, { "keypoint_names", std::move(names) },
        { "skeleton", nlohmann::json::array({ nlohmann::json::array({ 0, 1 }) }) }, { "convention", "opencv" },
        { "frames", nlohmann::json::array({ nlohmann::json::object({ { "frame_index", 0 },
            { "bodies", nlohmann::json::array({ nlohmann::json::object({
                { "id", 7 }, { "box", nlohmann::json::array({ 1, 2, 8, 9 }) }, { "focal_length", 1000.0 },
                { "camera_translation", values(3U) }, { "keypoints_3d", std::move(keypoints_3d) },
                { "keypoints_2d", std::move(keypoints_2d) }, { "global_rotation", values(3U) },
                { "body_pose", values(133U) }, { "hand_pose", values(108U) },
                { "shape", values(45U) }, { "scale", values(28U) } }) }) } }) }) },
        { "vertices", hermit::string_utils::Base64Encode(vertices) } });
    const std::string response_body{ response.dump() };
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/videos/bodies");
        EXPECT_EQ(request.host, "omni-host");
        EXPECT_EQ(request.port, "8091");
        EXPECT_EQ(request.options.authorization, "Bearer omni-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "video-token");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"frames\"; filename=\"frames.json\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"intrinsics\"; filename=\"intrinsics.json\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"use_masks\"\r\n\r\nfalse"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"return_vertices\"\r\n\r\ntrue"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\nfacebook/sam-3d-body-dinov3"));
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    const hermit::llm::VllmOmniVideoBodiesResult result{
        hermit::llm::EstimateVllmOmniVideoBodies(cfg, executor, reader) };
    EXPECT_EQ(result.vertices_data, vertices);
    EXPECT_EQ(result.metadata.at("frames").at(0).at("bodies").at(0).at("id"), 7);
    EXPECT_FALSE(result.metadata.contains("vertices"));

    cfg.llm.api_options = R"({"return_vertices":true,"use_masks":false})";
    cfg.vllm_omni_video.intrinsics_file.clear();
    const hermit::public_api::HttpExecutor unused_invalid_frames_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid video frames input must be rejected before transport";
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::filesystem::FileReader empty_frames_reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        return path.filename() == "walk.mp4" ? std::string{ "video-bytes" } : std::string{};
    } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(cfg, unused_invalid_frames_executor, empty_frames_reader),
        hermit::CommandLineException);

    const hermit::filesystem::FileReader malformed_frames_reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        return path.filename() == "walk.mp4" ? std::string{ "video-bytes" } : std::string{ "not-json" };
    } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(cfg, unused_invalid_frames_executor, malformed_frames_reader),
        nlohmann::json::exception);
    const hermit::filesystem::FileReader duplicate_frames_reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        if (path.filename() == "walk.mp4") return std::string{ "video-bytes" };
        return std::string{ R"([{"frame_index":0,"frame_index":1,"instances":[]}])" };
    } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(cfg, unused_invalid_frames_executor, duplicate_frames_reader),
        hermit::CommandLineException);

    cfg.llm.api_options = R"({"frames":[],"return_vertices":true,"use_masks":false})";
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(cfg, unused_invalid_frames_executor, malformed_frames_reader),
        hermit::CommandLineException);

    hermit::Config invalid_intrinsics_cfg;
    invalid_intrinsics_cfg.backend_connection.host = "omni-host";
    invalid_intrinsics_cfg.backend_connection.port = "8091";
    invalid_intrinsics_cfg.llm.video_file = "walk.mp4";
    invalid_intrinsics_cfg.vllm_omni_video.frames_file = "frames.json";
    invalid_intrinsics_cfg.vllm_omni_video.intrinsics_file = "intrinsics.json";
    invalid_intrinsics_cfg.llm.api_options = R"({"return_vertices":false})";
    const hermit::filesystem::FileReader asymmetric_intrinsics_reader{
        [](const std::filesystem::path& path, std::ios_base::openmode)
        {
            if (path.filename() == "walk.mp4") return std::string{ "video-bytes" };
            if (path.filename() == "frames.json")
                return std::string{ R"([{"frame_index":0,"instances":[]}])" };
            if (path.filename() == "intrinsics.json")
                return std::string{ R"([[1000,0,320],[0,900,240],[0,0,1]])" };
            return std::string{};
        } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(
        invalid_intrinsics_cfg, unused_invalid_frames_executor, asymmetric_intrinsics_reader), hermit::CommandLineException);

    const hermit::filesystem::FileReader empty_intrinsics_reader{
        [](const std::filesystem::path& path, std::ios_base::openmode)
        {
            if (path.filename() == "walk.mp4") return std::string{ "video-bytes" };
            if (path.filename() == "frames.json") return std::string{ R"([{"frame_index":0,"instances":[]}])" };
            return std::string{};
        } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(
        invalid_intrinsics_cfg, unused_invalid_frames_executor, empty_intrinsics_reader), hermit::CommandLineException);

    const hermit::filesystem::FileReader malformed_intrinsics_reader{
        [](const std::filesystem::path& path, std::ios_base::openmode)
        {
            if (path.filename() == "walk.mp4") return std::string{ "video-bytes" };
            if (path.filename() == "frames.json") return std::string{ R"([{"frame_index":0,"instances":[]}])" };
            return std::string{ "not-json" };
        } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(
        invalid_intrinsics_cfg, unused_invalid_frames_executor, malformed_intrinsics_reader), nlohmann::json::exception);
    const hermit::filesystem::FileReader duplicate_intrinsics_reader{
        [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        if (path.filename() == "walk.mp4") return std::string{ "video-bytes" };
        if (path.filename() == "frames.json") return std::string{ R"([{"frame_index":0,"instances":[]}])" };
        return std::string{ R"({"matrix":0,"matrix":1})" };
    } };
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(
        invalid_intrinsics_cfg, unused_invalid_frames_executor, duplicate_intrinsics_reader), hermit::CommandLineException);

    invalid_intrinsics_cfg.llm.api_options = R"({"intrinsics":[[1000,0,320],[0,1000,240],[0,0,1]]})";
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoBodies(
        invalid_intrinsics_cfg, unused_invalid_frames_executor, asymmetric_intrinsics_reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, lists_vllm_models_and_validates_openai_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vllm-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.models_target = "/v1/models";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"models"})";
    const std::string body{ R"({"object":"list","data":[{"id":"model-a","object":"model","owned_by":"vllm"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "vllm-host");
        EXPECT_EQ(request.port, "8000");
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "models");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), body);

    cfg.llm.models_target = "/v1/models?filter=ready";
    const hermit::public_api::HttpExecutor query_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/models?filter=ready");
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, query_executor), body);

    for (const std::string& invalid_body : std::vector<std::string>{ "{}", R"({"object":"model","data":[]})",
        R"({"object":"list","data":{}})", R"({"object":"list","data":[{}]})",
        R"({"object":"list","data":[{"id":42}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException) << invalid_body;
    }

    cfg.llm.models_target = "/custom/models";
    const std::string custom_body{ "backend-specific response" };
    const hermit::public_api::HttpExecutor custom_executor{ [&custom_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/custom/models");
        return hermit::public_api::HttpResponseData{ 200, custom_body, "text/plain", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, custom_executor), custom_body);
}

TEST(llm_backend_parameters, validates_vllm_openai_completion_and_chat_sse_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    struct StreamCase
    {
        std::string path;
        std::string request_body;
        std::vector<std::string> chunks;
    };
    const std::vector<StreamCase> routes{
        { "/v1/completions",
            R"({"model":"m","prompt":"hello","stream":true,"stream_options":{"include_usage":true,"continuous_usage_stats":true}})",
            { "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1,\"total_tokens\":3}}\r",
                "\n\r\ndata: {\"choices\":[{\"index\":0,\"text\":\"!\",\"finish_reason\":\"stop\"}],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":2,\"total_tokens\":4}}\n\ndata: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":2,\"total_tokens\":4}}\n\ndata: [DONE]\n\n" } },
        { "/v1/chat/completions",
            R"({"model":"m","messages":[{"role":"user","content":"hello"}],"stream":true,"stream_options":{"include_usage":true}})",
            { "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"world\"},\"finish_reason\":null}]}\n\ndata: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\ndata: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1,\"total_tokens\":3}}\n\ndata: [DONE]\n\n" } }
    };
    for (const StreamCase& route : routes)
    {
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        std::string received;
        const hermit::public_api::HttpStreamExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            for (const std::string& chunk : route.chunks) EXPECT_TRUE(stream_handler(chunk));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
        std::string expected;
        for (const std::string& chunk : route.chunks) expected += chunk;
        EXPECT_EQ(response.content_type, "text/event-stream; charset=utf-8");
        EXPECT_EQ(received, expected);
    }

    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_options = R"({"prompt":"hello","stream":true,"stream_options":{"include_usage":true}})";
    const hermit::public_api::HttpStreamHandler unused_handler{ [](std::string_view) { return true; } };
    const auto expect_invalid_stream = [&cfg, &unused_handler](const std::vector<std::string>& chunks,
        std::string_view content_type = "text/event-stream")
    {
        const hermit::public_api::HttpStreamExecutor executor{ [&chunks, content_type](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
            return hermit::public_api::HttpStreamResponseData{ 200, std::string{ content_type } };
        } };
        EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, unused_handler), hermit::CommandLineException);
    };
    expect_invalid_stream({ "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
        "data: [DONE]\n\n" });
    expect_invalid_stream({ "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":null}]}\n\n",
        "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":2,\"completion_tokens\":1,\"total_tokens\":4}}\n\n",
        "data: [DONE]\n\n" });
    expect_invalid_stream({ "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
        "data: [DONE]\n\n" }, "application/json");
    cfg.llm.api_options = R"({"prompt":"hello","stream":false})";
    bool executor_called{};
    const hermit::public_api::HttpStreamExecutor invalid_request_executor{ [&executor_called](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        executor_called = true;
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_request_executor, unused_handler), hermit::CommandLineException);
    EXPECT_FALSE(executor_called);
}

TEST(llm_backend_parameters, tokenizes_and_detokenizes_with_vllm_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "served-model";
    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"add_special_tokens":false,"return_token_strs":true})";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"token-proxy"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor tokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tokenize");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "served-model");
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_FALSE(body.at("add_special_tokens").get<bool>());
        EXPECT_TRUE(body.at("return_token_strs").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"count":2,"max_model_len":4096,"tokens":[1,2],"token_strs":["hello"," world"]})", "application/json" };
    } };
    EXPECT_NE(hermit::llm::Tokenize(cfg, tokenize_executor).find("token_strs"), std::string::npos);

    cfg.llm.prompt.clear();
    cfg.llm.tokenize_options = R"({"messages":[{"role":"system","content":"Be concise."},{"role":"user","content":[{"type":"text","text":"Hello"}]}],"add_generation_prompt":false,"chat_template_kwargs":{"enable_thinking":false},"return_token_strs":true})";
    const hermit::public_api::HttpExecutor chat_tokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "served-model");
        EXPECT_FALSE(body.contains("prompt"));
        EXPECT_EQ(body.at("messages").size(), 2);
        EXPECT_EQ(body.at("messages").at(1).at("content").at(0).at("text"), "Hello");
        EXPECT_FALSE(body.at("add_generation_prompt").get<bool>());
        EXPECT_FALSE(body.at("chat_template_kwargs").at("enable_thinking").get<bool>());
        EXPECT_TRUE(body.at("return_token_strs").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"count":2,"max_model_len":4096,"tokens":[1,2],"token_strs":["Hello"," world"]})", "application/json" };
    } };
    EXPECT_NE(hermit::llm::Tokenize(cfg, chat_tokenize_executor).find("token_strs"), std::string::npos);

    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"add_special_tokens":false,"return_token_strs":true})";

    for (const std::string& response_body : std::vector<std::string>{
        R"({"count":3,"max_model_len":4096,"tokens":[1,2]})",
        R"({"count":2,"max_model_len":4096,"tokens":[1,-2]})",
        R"({"count":-1,"max_model_len":4096,"tokens":[]})",
        R"({"count":18446744073709551615,"max_model_len":4096,"tokens":[]})",
        R"({"count":0,"max_model_len":-1,"tokens":[]})",
        R"({"count":2,"max_model_len":4096,"tokens":[1,2],"token_strs":["one",3]})",
        R"({"count":1,"count":2,"max_model_len":4096,"tokens":[1,2]})",
        R"({"count":2,"max_model_len":0,"tokens":[1,2]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::Tokenize(cfg, invalid_executor), hermit::CommandLineException) << response_body;
    }
    cfg.llm.tokenize_options = R"({"return_token_strs":"yes"})";
    EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
    cfg.llm.tokenize_options = R"({"prompt":"override"})";
    EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
    cfg.llm.prompt.clear();
    for (const std::string& invalid_messages : std::vector<std::string>{ R"({"messages":[]})", R"({"messages":[{"content":"missing role"}]})" })
    {
        cfg.llm.tokenize_options = invalid_messages;
        EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
    }
    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"add_special_tokens":true,"return_token_strs":true})";

    cfg.llm.token_ids = { 1, 2 };
    const hermit::public_api::HttpExecutor detokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/detokenize");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "served-model");
        EXPECT_EQ(body.at("tokens"), nlohmann::json({ 1, 2 }));
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":"hello world"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Detokenize(cfg, detokenize_executor), R"({"prompt":"hello world"})");

    const hermit::public_api::HttpExecutor malformed_detokenize_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"hello world"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::Detokenize(cfg, malformed_detokenize_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor duplicate_detokenize_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":"discarded","prompt":"hello world"})" };
    } };
    EXPECT_THROW(hermit::llm::Detokenize(cfg, duplicate_detokenize_executor), hermit::CommandLineException);

    cfg.llm.token_ids = { -1 };
    EXPECT_THROW(hermit::llm::Detokenize(cfg, detokenize_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, routes_vllm_sagemaker_and_elastic_ep_operations)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "configured-but-not-used-by-these-routes";
    cfg.llm.api_method = "GET";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;

    cfg.llm.model_action = "ping";
    const hermit::public_api::HttpExecutor ping_get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/ping");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, ping_get_executor).empty());
    cfg.llm.api_method = "POST";
    const hermit::public_api::HttpExecutor ping_post_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/ping");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_TRUE(hermit::llm::ExecuteVllmServerAction(cfg, ping_post_executor).empty());

    cfg.llm.model_action = "invocations";
    cfg.llm.api_options = R"({"prompt":"hello","max_tokens":12})";
    cfg.http_headers = R"({"X-Amzn-SageMaker-Custom-Attributes":"session-id=session-1"})";
    const hermit::public_api::HttpExecutor invocations_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/invocations");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Amzn-SageMaker-Custom-Attributes"), "session-id=session-1");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json({ { "prompt", "hello" }, { "max_tokens", 12 } }));
        return hermit::public_api::HttpResponseData{ 200, R"({"generated_text":"hello world"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, invocations_executor), R"({"generated_text":"hello world"})");
    cfg.llm.model_action = "run";
    cfg.llm.api_options = R"({"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1})";
    cfg.http_headers = R"({"X-Request-ID":"stage-0"})";
    cfg.backend_connection.api_key = "run-key";
    const hermit::public_api::HttpExecutor run_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/run");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Request-ID"), "stage-0");
        EXPECT_EQ(request.options.authorization.value_or(""), "Bearer run-key");
        EXPECT_EQ(request.body, R"({"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1})");
        return hermit::public_api::HttpResponseData{ 200, R"({"stage_input":{"hidden_states":[0.1,0.2]}})" };
    } };
    const std::string run_response{ hermit::llm::ExecuteVllmServerAction(cfg, run_executor) };
    EXPECT_EQ(run_response, R"({"stage_input":{"hidden_states":[0.1,0.2]}})");
    const hermit::public_api::HttpExecutor malformed_run_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not-json" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, malformed_run_response_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor unused_run_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid /v1/run payloads must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    cfg.llm.api_options = R"({"stage_input":[]})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"stage_input":{},"replica_id":-1})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"stage_input":{},"replica_id":1.5})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), hermit::CommandLineException);
    cfg.llm.api_options.clear();
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_run_executor), nlohmann::json::exception);
    cfg.backend_connection.api_key.clear();
    cfg.http_headers.clear();
    cfg.llm.model_action = "invocations";
    cfg.llm.api_options = "[]";
    const hermit::public_api::HttpExecutor unused_invocations_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Non-object invocation bodies must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_invocations_executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"prompt":"hello"})";
    cfg.http_headers = R"({"Content-Type":"text/plain"})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_invocations_executor), hermit::CommandLineException);
    cfg.http_headers.clear();

    cfg.llm.model_action = "scale-elastic-ep";
    cfg.vllm.elastic_ep_options = R"({"new_data_parallel_size":4,"drain_timeout":90})";
    const hermit::public_api::HttpExecutor scale_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/scale_elastic_ep");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("new_data_parallel_size"), 4);
        EXPECT_EQ(body.at("drain_timeout"), 90);
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"Scaled to 4 data parallel engines"})" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, scale_executor), R"({"message":"Scaled to 4 data parallel engines"})");
    cfg.vllm.elastic_ep_options = R"({"new_data_parallel_size":4,"drain_timeout":0})";
    const hermit::public_api::HttpExecutor unused_scale_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid elastic EP options must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"ok"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, unused_scale_executor), hermit::CommandLineException);

    cfg.llm.model_action = "is-scaling-elastic-ep";
    const hermit::public_api::HttpExecutor scaling_status_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/is_scaling_elastic_ep");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"is_scaling_elastic_ep":true,"phase":"PREPARING","epoch":3,"error":null,"requested_data_parallel_size":4})" };
    } };
    EXPECT_NE(hermit::llm::ExecuteVllmServerAction(cfg, scaling_status_executor).find("PREPARING"), std::string::npos);
    const hermit::public_api::HttpExecutor invalid_scaling_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"is_scaling_elastic_ep":"true"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_scaling_status_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, explains_how_to_enable_vllm_elastic_ep_on_rust_frontend)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model_action = "scale-elastic-ep";
    cfg.vllm.elastic_ep_options = R"({"new_data_parallel_size":4})";
    const hermit::public_api::HttpExecutor rust_frontend{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 501,
            R"({"error":{"message":"POST /scale_elastic_ep is not supported by the Rust frontend yet. Set VLLM_USE_RUST_FRONTEND=0 to use the Python frontend.","type":"NotImplementedError","code":501}})",
            "application/json" };
    } };
    try
    {
        (void)hermit::llm::ExecuteVllmServerAction(cfg, rust_frontend);
        FAIL() << "Rust frontend's unsupported route should produce an actionable error";
    }
    catch (const hermit::CommandLineException& error)
    {
        const std::string* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_NE(description->find("VLLM_USE_RUST_FRONTEND=0"), std::string::npos);
        EXPECT_NE(description->find("Python frontend"), std::string::npos);
    }
}

TEST(llm_backend_parameters, routes_vllm_weight_checker_actions)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.llm.model_action = "weight-checker";
    const std::string digest(64, 'a');
    const hermit::public_api::HttpExecutor checksum_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/weight_checker");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(nlohmann::json::parse(request.body), (nlohmann::json{ { "action", "checksum" } }));
        return hermit::public_api::HttpResponseData{ 200, nlohmann::json{ { "checksums", { { "tensor", digest } } } }.dump() };
    } };
    cfg.vllm.weight_checker_options = R"({"action":"checksum"})";
    EXPECT_NE(hermit::llm::ExecuteVllmServerAction(cfg, checksum_executor).find(digest), std::string::npos);

    const hermit::public_api::HttpExecutor reset_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/weight_checker");
        EXPECT_EQ(nlohmann::json::parse(request.body), (nlohmann::json{ { "action", "reset" } }));
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"reset"})" };
    } };
    cfg.vllm.weight_checker_options = R"({"action":"reset"})";
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, reset_executor), R"({"status":"reset"})");

    const hermit::public_api::HttpExecutor compare_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("baseline").at("tensor"), digest);
        return hermit::public_api::HttpResponseData{ 200, R"({"match":true,"mismatches":[]})" };
    } };
    cfg.vllm.weight_checker_options = nlohmann::json{ { "action", "compare" },
        { "baseline", { { "tensor", digest } } } }.dump();
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, compare_executor), R"({"match":true,"mismatches":[]})");

    cfg.vllm.weight_checker_options = R"({"action":"compare","baseline":{"tensor":"not-a-sha256"}})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, compare_executor), hermit::CommandLineException);
    cfg.vllm.weight_checker_options = R"({"action":"reset"})";
    const hermit::public_api::HttpExecutor invalid_reset_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"awake"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_reset_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_vllm_kv_event_sources)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model_action = "kv-event-sources";
    const nlohmann::json sources{ { "0", { { "endpoint", "tcp://*:5557" }, { "topic", "events" } } },
        { "1", { { "endpoint", "tcp://*:5558" }, { "topic", "events" } } } };
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/kv_event_sources");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, sources.dump() };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::ExecuteVllmServerAction(cfg, executor)), sources);

    const hermit::public_api::HttpExecutor empty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, empty_executor), "{}");

    for (const std::string response_body : { "[]", R"({"0":"tcp://*:5557"})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, applies_and_gets_vllm_fault_tolerance_status)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.backend_connection.api_key = "vllm-token";
    cfg.http_headers = R"({"X-Proxy-Token":"server"})";
    cfg.llm.model_action = "fault-tolerance-apply";
    cfg.llm.api_options = R"({"instruction":"scale_down","params":{"removed_dp_ranks":[2],"abort":true},"request_id":"recovery-1"})";
    const hermit::public_api::HttpExecutor apply_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/fault_tolerance/apply");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_EQ(request.headers.at("Content-Type"), "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "server");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(
            R"({"instruction":"scale_down","params":{"removed_dp_ranks":[2],"abort":true},"request_id":"recovery-1"})"));
        return hermit::public_api::HttpResponseData{ 202,
            R"({"message":"Request accepted; poll status.","request_id":"recovery-1"})" };
    } };
    EXPECT_NO_THROW(hermit::llm::ExecuteVllmServerAction(cfg, apply_executor));

    cfg.llm.api_options = R"({"instruction":"retry","request_id":"recovery-1"})";
    const hermit::public_api::HttpExecutor mismatched_id_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 202, R"({"message":"accepted","request_id":"other"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, mismatched_id_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor invalid_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"message":"accepted","request_id":"recovery-1"})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_status_executor), hermit::CommandLineException);
    for (const std::string request_body : { "[]", R"({"instruction":"resume","request_id":"r1"})",
        R"({"instruction":"retry","request_id":"","params":{}})", R"({"instruction":"retry","request_id":"r1","params":{"abort":"true"}})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, apply_executor), hermit::CommandLineException);
    }

    cfg.llm.model_action = "fault-tolerance-status";
    const std::string status_body{ R"({"schema_version":1,"total_engines":2,"engines":[{"id":0,"status":"healthy"},{"id":1,"status":"unhealthy","ft_state":"failed","last_ft_request_id":"recovery-1","ft_error":"worker unavailable"}]})" };
    const hermit::public_api::HttpExecutor status_executor{ [&status_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/fault_tolerance/status");
        EXPECT_EQ(request.options.authorization, "Bearer vllm-token");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, status_body };
    } };
    EXPECT_EQ(hermit::llm::ExecuteVllmServerAction(cfg, status_executor), status_body);
    const hermit::public_api::HttpExecutor invalid_status_body_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"schema_version":1,"total_engines":1,"engines":[{"id":0,"status":true}]})" };
    } };
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, invalid_status_body_executor), hermit::CommandLineException);
}

