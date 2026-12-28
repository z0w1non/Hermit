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
    const hermit::public_api::HttpExecutor enveloped{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"status":"SUCCESS","acks":[{"task_id":"sleep-0","status":"SUCCESS","stage_id":0,"rank":0,"freed_bytes":1024,"metadata":{}}]})",
            "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::ExecuteVllmServerAction(cfg, enveloped)).at("status"), "SUCCESS");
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
    const std::string wav{ "RIFF\0\0\0\0WAVE\x01\x02", 14 };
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
        const std::string bytes{ format == "mp3" ? "ID3audio" : format == "flac" ? "fLaC" + std::string(40, 'x') : "OggS....OpusHead" };
        return hermit::public_api::HttpResponseData{ 200, bytes, content_type, true };
    } };
    for (const auto& format : { "mp3", "flac", "opus" })
    {
        cfg.llm.api_options = nlohmann::json{ {"input", "Hello"}, {"response_format", format} }.dump();
        EXPECT_FALSE(hermit::llm::CreateVllmOmniSpeech(cfg, format_executor, {}).body.empty());
    }
    const hermit::public_api::HttpExecutor invalid_audio{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, "invalid audio", "audio/ogg", true }; } };
    EXPECT_THROW(hermit::llm::CreateVllmOmniSpeech(cfg, invalid_audio, {}), hermit::CommandLineException);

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

    for (const auto& changed : { std::string{ "\"sample_rate\":48000,\"channels\":1" },
        std::string{ "\"sample_rate\":24000,\"channels\":2" } })
    {
        std::string delta{ "event: speech.audio.delta\ndata: {\"type\":\"speech.audio.delta\",\"audio\":\"AQIDBA==\",\"response_format\":\"pcm\",\"sample_rate\":24000,\"channels\":1}\n\n" };
        std::string altered{ delta };
        const auto position{ altered.find("\"sample_rate\"") };
        const auto end{ altered.find('}', position) };
        altered.replace(position, end - position, changed);
        const std::string events{ delta + altered + "event: speech.audio.done\ndata: {\"type\":\"speech.audio.done\",\"usage\":{\"input_tokens\":1,\"output_tokens\":2,\"total_tokens\":3}}\n\n" };
        const hermit::public_api::HttpStreamExecutor inconsistent{ [&events](const auto&, const auto& handler)
        {
            handler(events);
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        EXPECT_THROW(hermit::llm::CreateVllmOmniSpeech(cfg, {}, inconsistent), hermit::CommandLineException);
    }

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
    const std::string audio{ "RIFF\0\0\0\0WAVE\x01\x02", 14 };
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
        const std::string bytes = format == "mp3" ? "ID3audio"
            : format == "flac" ? "fLaC" + std::string(40, 'x')
            : format == "opus" ? "OggS....OpusHead" : format == "pcm" ? "ab" : "RIFF....WAVE";
        return hermit::public_api::HttpResponseData{ 200, bytes, content_type, true };
    } };
    for (const auto& format : { "wav", "mp3", "flac", "pcm", "opus" })
    {
        cfg.llm.api_options = nlohmann::json{ {"input", "Ocean waves"}, {"response_format", format} }.dump();
        EXPECT_FALSE(hermit::llm::GenerateVllmOmniAudio(cfg, format_executor).body.empty());
        const hermit::public_api::HttpExecutor invalid_format{ [](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, "invalid audio", "audio/wav", true };
        } };
        EXPECT_THROW(hermit::llm::GenerateVllmOmniAudio(cfg, invalid_format), hermit::CommandLineException);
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

TEST(llm_backend_parameters, streams_vllm_audio_translation_sse)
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
    const std::string content_chunk{ "data: {\"id\":\"tr-1\",\"object\":\"translation.chunk\",\"created\":1,\"model\":\"whisper-model\",\"choices\":[{\"delta\":{\"content\":\"Hello\"},\"finish_reason\":null}]}\r\n\r\n" };
    const std::string finish_chunk{ "data: {\"id\":\"tr-1\",\"object\":\"translation.chunk\",\"created\":1,\"model\":\"whisper-model\",\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n" };
    const std::string usage_chunk{ "data: {\"id\":\"tr-1\",\"object\":\"translation.chunk\",\"created\":1,\"model\":\"whisper-model\",\"choices\":[],\"usage\":{\"prompt_tokens\":4,\"completion_tokens\":2,\"total_tokens\":6}}\n\n" };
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
        EXPECT_TRUE(handler({ R"({"type":"session.created","session":{"id":"session-1","capabilities":{"text":true,"audio":true,"optional_input_modalities":["text"],"supports_barge_in":true,"supports_audio_truncate":true}}})", false }));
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
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":1,"response":{"status":"completed"}})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("server_event_seq"), 1U);
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("response").at("instructions"), "follow-up");
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":2,"response":{"status":"cancelled"}})", false }));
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

TEST(llm_backend_parameters, waits_for_active_response_before_cancelling_duplex)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "duplex-host";
    cfg.llm.model = "model";
    cfg.llm.api_options = "{}";
    cfg.llm.api_websocket_messages = { R"({"type":"response.cancel"})" };
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{}; } };
    const hermit::public_api::HttpStreamHandler writer{ [](std::string_view) { return true; } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const auto&, const auto& source, const auto& handler)
    {
        std::string outgoing;
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        ASSERT_TRUE(handler({ R"({"type":"session.created","session":{"id":"s","capabilities":{}}})", false }));
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        ASSERT_TRUE(handler({ R"({"type":"response.created","server_event_seq":1})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.event_ack");
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "response.cancel");
        ASSERT_TRUE(handler({ R"({"type":"response.done","server_event_seq":2,"response":{"status":"cancelled"}})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing).at("type"), "session.close");
        EXPECT_FALSE(handler({ R"({"type":"session.closed","server_event_seq":3})", false }));
    } };
    hermit::llm::RunVllmOmniDuplexSession(cfg, executor, reader, writer);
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
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":1,"response":{"status":"completed"}})", false }));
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
        EXPECT_TRUE(handler({ R"({"type":"response.done","server_event_seq":42,"response":{"id":"response-1","status":"completed"}})", false }));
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
            const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
            ASSERT_NE(origin, nullptr);
            EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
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
        const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
        ASSERT_NE(origin, nullptr);
        EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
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
            R"({"model":"Qwen/Qwen3-0.6B","answers":[{"type":"predicate","name":"damaged","probability":0.9},{"type":"choice","name":"team","choice":"returns","probabilities":[{"value":"returns","probability":0.9},{"value":"billing","probability":0.1}],"confidence":0.9},{"type":"score","name":null,"score":0.8,"probabilities":[{"value":0,"label":"minor","probability":0.2},{"value":1,"label":"major","probability":0.8}],"confidence":0.8}],"usage":{"input_tokens":24,"output_tokens":3,"total_tokens":27,"input_tokens_details":{},"output_tokens_details":{}}})" };
    } };
    const std::string response{ hermit::llm::CreateVllmDecision(cfg, executor) };
    EXPECT_NE(response.find("\"answers\""), std::string::npos);
    for (const int fault : { 0, 1, 2 })
    {
        const hermit::public_api::HttpExecutor invalid{ [&executor, fault](const auto& request)
        {
            auto response = executor(request);
            auto body = nlohmann::json::parse(response.body);
            if (fault == 0) body["answers"][1]["choice"] = "unknown";
            if (fault == 1) body["answers"][1]["probabilities"].erase(1);
            if (fault == 2) body["answers"][2]["probabilities"][0]["label"] = "major";
            response.body = body.dump();
            return response;
        } };
        EXPECT_THROW(hermit::llm::CreateVllmDecision(cfg, invalid), hermit::CommandLineException);
    }

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid vLLM Decisions request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"answers":[]})" };
    } };
    for (const std::string salt : { std::string(129, 'x'), std::string("a/b"), std::string("a@b") })
    {
        auto options = nlohmann::json::parse(R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":"q"}]})");
        options["cache_salt"] = salt;
        cfg.llm.api_options = options.dump();
        EXPECT_THROW(hermit::llm::CreateVllmDecision(cfg, unused_executor), hermit::CommandLineException);
    }
    for (const auto& field : { "safety_identifier", "cache_salt" })
    {
        auto options = nlohmann::json::parse(R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":"q"}]})");
        if (field == std::string{ "cache_salt" }) options[field] = "";
        else options[field] = 42;
        cfg.llm.api_options = options.dump();
        EXPECT_THROW(hermit::llm::CreateVllmDecision(cfg, unused_executor), hermit::CommandLineException);
    }
    {
        auto options = nlohmann::json::parse(R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":"q"}]})");
        options["questions"] = nlohmann::json::array();
        for (int i = 0; i < 201; ++i) options["questions"].push_back({ { "type", "predicate" }, { "instructions", "q" } });
        cfg.llm.api_options = options.dump();
        EXPECT_THROW(hermit::llm::CreateVllmDecision(cfg, unused_executor), hermit::CommandLineException);
        options["questions"].erase(options["questions"].end() - 1);
        options["safety_identifier"] = nullptr;
        options["cache_salt"] = "salt";
        cfg.llm.api_options = options.dump();
        const hermit::public_api::HttpExecutor accepted{ [](const hermit::public_api::HttpRequestData& request)
        {
            const auto sent = nlohmann::json::parse(request.body);
            EXPECT_EQ(sent.at("questions").size(), 200U);
            EXPECT_EQ(sent.at("cache_salt"), "salt");
            auto answers = nlohmann::json::array();
            for (int i = 0; i < 200; ++i) answers.push_back({ { "type", "predicate" }, { "name", nullptr }, { "probability", 1 } });
            return hermit::public_api::HttpResponseData{ 200, nlohmann::json{ { "model", "m" }, { "answers", answers },
                { "usage", { { "input_tokens", 1 }, { "output_tokens", 0 }, { "total_tokens", 1 },
                    { "input_tokens_details", nlohmann::json::object() }, { "output_tokens_details", nlohmann::json::object() } } } }.dump() };
        } };
        EXPECT_FALSE(hermit::llm::CreateVllmDecision(cfg, accepted).empty());
    }
    for (const std::string options : {
        R"({"model":"m","input":4,"questions":[{"type":"predicate","instructions":"q"}]})",
        R"({"model":"m","input":"text","questions":[]})",
        R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":[{"type":"input_text","text":"q"}]}]})",
        R"({"model":"m","input":"text","questions":[{"type":"unknown","instructions":"q"}]})",
        R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":"q","name":null}]})",
        R"({"model":"m","input":"text","questions":[{"type":"choice","instructions":"q","choices":[{"value":"a"},{"value":"a"}]}]})",
        R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":"q","choices":[]}]})",
        R"({"model":"m","input":"text","questions":[{"type":"predicate","instructions":"q"}],"unknown":true})",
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

