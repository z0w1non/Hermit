#include <algorithm>
#include <chrono>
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

TEST(llm_backend_parameters, sends_llama_cpp_router_model_load_and_unload)
{
    for (const std::string& action : std::vector<std::string>{ "load", "unload" })
    {
        hermit::Config cfg;
        cfg.llm.model_action = action;
        cfg.llm.model = "ggml-org/model:Q4_K_M";
        cfg.backend_connection.host = "llama-host";
        cfg.backend_connection.port = "8080";
        cfg.backend_connection.api_key = "llama-token";
        cfg.http_headers = R"({"X-Proxy-Token":"llama-model"})";
        cfg.timeout_connect = 2;
        cfg.timeout_request = 9;
        const hermit::public_api::HttpExecutor executor{ [&action](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, action == "load" ? "/models/load" : "/models/unload");
            EXPECT_EQ(request.body, R"({"model":"ggml-org/model:Q4_K_M"})");
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer llama-token");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-model");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            return hermit::public_api::HttpResponseData{ 200, R"({"success":true})" };
        } };
        EXPECT_EQ(hermit::llm::ManageLlamaCppModel(cfg, executor), R"({"success":true})");
    }
    hermit::Config cfg;
    cfg.llm.model_action = "load";
    cfg.llm.model = "model";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"success":false})" };
    } };
    EXPECT_THROW(hermit::llm::ManageLlamaCppModel(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, downloads_and_deletes_llama_cpp_router_models)
{
    hermit::Config cfg;
    cfg.llm.model_action = "download";
    cfg.llm.model_action_options = R"({"model":"ggml-org/model:Q4_K_M","sidecars":["mmproj","mtp"]})";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-model"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor download_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/models");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"model":"ggml-org/model:Q4_K_M","sidecars":["mmproj","mtp"]})"));
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-model");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::DownloadLlamaCppModel(cfg, download_executor), R"({"success":true})");
    cfg.llm.model_action_options = R"({"model":"catalog/model","sidecars":["unsupported"]})";
    EXPECT_THROW(hermit::llm::DownloadLlamaCppModel(cfg, download_executor), hermit::CommandLineException);
    cfg.llm.model_action_options = R"({"model":"catalog/model"})";
    const hermit::public_api::HttpExecutor unsuccessful_download{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"success":false})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::DownloadLlamaCppModel(cfg, unsuccessful_download), hermit::CommandLineException);

    cfg.llm.model_action = "delete";
    cfg.llm.model = "org/model:Q4&K_M";
    cfg.llm.model_action_options = R"({"sidecar":"mmproj"})";
    const hermit::public_api::HttpExecutor delete_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/models?model=org/model:Q4%26K_M&sidecar=mmproj");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-model");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::DeleteLlamaCppModel(cfg, delete_executor), R"({"success":true})");

    cfg.llm.model_action_options = R"({"sidecar":"unknown"})";
    EXPECT_THROW(hermit::llm::DeleteLlamaCppModel(cfg, delete_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_llama_cpp_slots_and_validates_slot_state)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-api"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 5;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/slots");
        EXPECT_EQ(request.body, "");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-api");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 5 });
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"id":0,"is_processing":false,"n_ctx":8192,"params":{}},{"id":1,"is_processing":true,"n_ctx":8192,"params":{}}])" };
    } };
    EXPECT_NE(hermit::llm::GetLlamaCppSlots(cfg, executor).find("is_processing"), std::string::npos);
    for (const std::string response_body : { "{}", R"([{"id":-1,"is_processing":false}])",
        R"([{"id":0,"is_processing":"false"}])", R"([{"id":1,"id":0,"is_processing":false}])" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body };
        } };
        EXPECT_THROW(hermit::llm::GetLlamaCppSlots(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, requests_llama_cpp_slots_with_fail_on_no_slot)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llama_cpp.fail_on_no_slot = true;
    const hermit::public_api::HttpExecutor available_slots{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/slots?fail_on_no_slot=1");
        return hermit::public_api::HttpResponseData{ 200, R"([{"id":0,"is_processing":false}])" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::GetLlamaCppSlots(cfg, available_slots)).at(0).at("id"), 0);

    const hermit::public_api::HttpExecutor no_available_slots{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/slots?fail_on_no_slot=1");
        return hermit::public_api::HttpResponseData{ 503, R"({"error":{"code":503,"message":"no slot available"}})" };
    } };
    EXPECT_THROW(hermit::llm::GetLlamaCppSlots(cfg, no_available_slots), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, saves_restores_and_erases_llama_cpp_slot_prompt_cache)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-api"})";
    cfg.llm.model = "router-model";
    cfg.llama_cpp.slot_id = 2;
    cfg.llama_cpp.slot_cache_file = "prompt-cache.bin";

    for (const std::string& action : { "save", "restore", "erase" })
    {
        cfg.llm.model_action = action;
        const std::string response_body{ action == "save"
            ? R"({"id_slot":2,"filename":"prompt-cache.bin","n_saved":20,"n_written":1024,"timings":{"save_ms":2.5}})"
            : action == "restore"
                ? R"({"id_slot":2,"filename":"prompt-cache.bin","n_restored":20,"n_read":1024,"timings":{"restore_ms":3.0}})"
                : R"({"id_slot":2,"n_erased":20})" };
        const hermit::public_api::HttpExecutor executor{ [&cfg, &action, &response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/slots/2?action=" + action);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer llama-token");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-api");
            const nlohmann::json sent = nlohmann::json::parse(request.body);
            EXPECT_EQ(sent.at("model"), "router-model");
            if (action == "save" || action == "restore") EXPECT_EQ(sent.at("filename"), "prompt-cache.bin");
            else EXPECT_FALSE(sent.contains("filename"));
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::ManageLlamaCppSlot(cfg, executor), response_body) << action;
    }

    cfg.llm.model_action = "save";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id_slot":4,"filename":"other.bin","n_saved":-1,"n_written":0})" };
    } };
    EXPECT_THROW(hermit::llm::ManageLlamaCppSlot(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_llama_cpp_speech_and_preserves_binary_audio)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.llm.model = "tts-model";
    cfg.llm.api_options = R"({"input":"Hello there.","voice":{"id":"speaker-a"},"response_format":"wav","stream_format":"audio","speed":1.1,"instructions":"ignored by llama.cpp"})";
    cfg.http_headers = R"({"X-Proxy-Token":"tts"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::string audio_data{ "RIFF\0\0\0\0WAVE\x01\x02", 14 };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&audio_data](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/speech");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "tts");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "tts-model");
        EXPECT_EQ(body.at("input"), "Hello there.");
        EXPECT_EQ(body.at("voice").at("id"), "speaker-a");
        EXPECT_EQ(body.at("response_format"), "wav");
        EXPECT_EQ(body.at("stream_format"), "audio");
        EXPECT_DOUBLE_EQ(body.at("speed").get<double>(), 1.1);
        EXPECT_TRUE(handler(std::string_view{ audio_data.data(), 5U }));
        EXPECT_TRUE(handler(std::string_view{ audio_data.data() + 5U, audio_data.size() - 5U }));
        return hermit::public_api::HttpStreamResponseData{ 200, "audio/wav;rate=24000" };
    } };
    const hermit::public_api::HttpResponseData response{ hermit::llm::CreateLlamaCppSpeech(cfg, {}, stream_executor) };
    EXPECT_EQ(response.body, audio_data);
    EXPECT_TRUE(response.is_binary);
    EXPECT_EQ(response.content_type, "audio/wav;rate=24000");

    cfg.llm.model.clear();
    cfg.llm.api_options = R"({"input":"Hello","voice":"female","response_format":"pcm"})";
    const std::string pcm_data{ "\x01\x02\0\x03", 4 };
    const hermit::public_api::HttpExecutor pcm_executor{ [&pcm_data](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_FALSE(body.contains("model"));
        EXPECT_EQ(body.at("response_format"), "pcm");
        return hermit::public_api::HttpResponseData{ 200, pcm_data, "audio/pcm;rate=24000", true };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppSpeech(cfg, pcm_executor, {}).body, pcm_data);

    cfg.llm.api_path = "/audio/speech";
    const hermit::public_api::HttpExecutor alias_executor{ [&pcm_data](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/audio/speech");
        return hermit::public_api::HttpResponseData{ 200, pcm_data, "audio/pcm", true };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppSpeech(cfg, alias_executor, {}).body, pcm_data);
    cfg.llm.api_path.clear();

    for (const std::string& request_body : { "{}", R"({"input":2})", R"({"input":"Hello","voice":{}})",
        R"({"input":"Hello","response_format":"mp3"})", R"({"input":"Hello","stream_format":"sse"})" })
    {
        cfg.llm.api_options = request_body;
        EXPECT_THROW(hermit::llm::CreateLlamaCppSpeech(cfg, pcm_executor, stream_executor), hermit::CommandLineException) << request_body;
    }
    cfg.llm.api_options = R"({"input":"Hello","response_format":"wav"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not audio", "application/json", false };
    } };
    try { hermit::llm::CreateLlamaCppSpeech(cfg, invalid_response, {}); FAIL(); }
    catch (const hermit::CommandLineException& e)
    {
        const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(e) };
        ASSERT_NE(origin, nullptr);
        EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
    }
    for (const auto& bytes : { std::string{ "not audio" }, std::string{ "RIFFxxxxWAV" } })
    {
        const hermit::public_api::HttpExecutor malformed{ [&bytes](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, bytes, "audio/wav", true };
        } };
        EXPECT_THROW(hermit::llm::CreateLlamaCppSpeech(cfg, malformed, {}), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"input":"Hello","response_format":"pcm"})";
    const hermit::public_api::HttpExecutor odd_pcm{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "abc", "audio/pcm", true };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppSpeech(cfg, odd_pcm, {}), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_native_llama_cpp_tts_from_json_or_multipart)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.api_path = "/tts";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-tts"})";
    cfg.llm.model = "tts-model";
    cfg.llm.api_options = R"({"prompt":"Hello","lang":"en","raw_prompt":false,"speaker_ref_b64":"base64","speaker_ref_text":"Hello","top_k":4,"top_p":0.9,"temperature":0.7,"repeat_penalty":1.05,"seed":42,"speed":1.1,"loudness":-14.0,"cfg_scale":1.0,"flow_steps":12,"n_predict":128,"response_format":"pcm16"})";
    const std::string pcm16_data{ "\x01\x02\x03\x04", 4 };
    const hermit::public_api::HttpExecutor executor{ [&pcm16_data](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tts");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-tts");
        const nlohmann::json options = nlohmann::json::parse(request.body);
        EXPECT_EQ(options.at("prompt"), "Hello");
        EXPECT_EQ(options.at("model"), "tts-model");
        EXPECT_EQ(options.at("response_format"), "pcm16");
        EXPECT_EQ(options.at("flow_steps"), 12);
        return hermit::public_api::HttpResponseData{ 200, pcm16_data, "audio/pcm;rate=24000;encoding=signed-int;bits=16", true };
    } };
    const hermit::filesystem::FileReader unused_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        ADD_FAILURE() << "JSON TTS must not read a request body file";
        return std::string{};
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppTts(cfg, executor, {}, unused_reader).body, pcm16_data);

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid native TTS options must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "", "audio/wav", true };
    } };
    for (const std::string& options : { R"({"input":"Hello","response_format":"mp3"})",
        R"({"input":"Hello","flow_steps":1025})", R"({"input":"Hello","speed":0})",
        R"({"input":2})", R"({"prompt":"Hello","raw_prompt":"false"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLlamaCppTts(cfg, unused_executor, {}, unused_reader), hermit::CommandLineException) << options;
    }

    cfg.llm.api_options = R"({"input":"Hello","stream":true,"response_format":"wav"})";
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/tts");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-tts");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        EXPECT_TRUE(handler("RIFFxxxxWAVEdata"));
        return hermit::public_api::HttpStreamResponseData{ 200, "audio/wav" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppTts(cfg, unused_executor, stream_executor, unused_reader).body, "RIFFxxxxWAVEdata");

    cfg.llm.api_options = R"({"input":"Hello"})";
    for (const auto& [content_type, bytes, binary] : {
        std::tuple{ "audio/wavjunk", "RIFFxxxxWAVEdata", true },
        std::tuple{ "audio/wav", "not a wave", true },
        std::tuple{ "audio/wav", "RIFFxxxxWAVEdata", false },
        std::tuple{ "audio/pcm", "abcd", true } })
    {
        const hermit::public_api::HttpExecutor invalid{ [=](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, bytes, content_type, binary };
        } };
        EXPECT_ANY_THROW(hermit::llm::CreateLlamaCppTts(cfg, invalid, {}, unused_reader));
    }
    cfg.llm.api_options = R"({"input":"Hello","response_format":"pcm"})";
    const hermit::public_api::HttpExecutor odd_pcm{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "abc", "audio/pcm", true };
    } };
    EXPECT_ANY_THROW(hermit::llm::CreateLlamaCppTts(cfg, odd_pcm, {}, unused_reader));

    cfg.llm.api_options.clear();
    cfg.llm.api_body_file = "speaker-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=HermitBoundary";
    const std::string multipart_body{ "--HermitBoundary\r\nContent-Disposition: form-data; name=\"input\"\r\n\r\nHello\r\n--HermitBoundary\r\nContent-Disposition: form-data; name=\"speaker_ref\"; filename=\"voice.wav\"\r\n\r\nAUDIO\r\n--HermitBoundary--\r\n" };
    const hermit::filesystem::FileReader reader{ [&multipart_body](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speaker-form.bin" });
        EXPECT_EQ(mode, std::ios::binary);
        return multipart_body;
    } };
    const hermit::public_api::HttpExecutor multipart_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/tts");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-tts");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=HermitBoundary");
        EXPECT_TRUE(request.body.find("name=\"speaker_ref\"") != std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, "RIFFxxxxWAVEdata", "Audio/Wav; charset=binary", true };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppTts(cfg, multipart_executor, {}, reader), hermit::CommandLineException);
    cfg.llm.model.clear();
    EXPECT_EQ(hermit::llm::CreateLlamaCppTts(cfg, multipart_executor, {}, reader).content_type, "Audio/Wav; charset=binary");
}

TEST(llm_backend_parameters, transcribes_audio_with_llama_cpp_multipart_contract)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.llm.api_body_file = "audio-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=HermitBoundary";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    std::string multipart_body{ "--HermitBoundary\r\nContent-Disposition: form-data; name=\"file\"; filename=\"audio.wav\"\r\n\r\nAUDIO" };
    multipart_body.push_back('\0');
    multipart_body += "BYTES\r\n--HermitBoundary--\r\n";
    const hermit::filesystem::FileReader reader{ [&multipart_body](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "audio-form.bin" });
        EXPECT_EQ(mode, std::ios::binary);
        return multipart_body;
    } };
    const hermit::public_api::HttpExecutor executor{ [&multipart_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/transcriptions");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=HermitBoundary");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_EQ(request.body, multipart_body);
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized words"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppTranscription(cfg, executor, reader), R"({"text":"recognized words"})");

    cfg.llm.api_path = "/audio/transcriptions";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/audio/transcriptions");
        return hermit::public_api::HttpResponseData{ 200, "recognized words", "text/plain" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppTranscription(cfg, alias_executor, reader), "recognized words");

    cfg.llm.api_path = "/";
    cfg.llm.api_content_type = "multipart/form-data";
    EXPECT_THROW(hermit::llm::CreateLlamaCppTranscription(cfg, executor, reader), hermit::CommandLineException);
    cfg.llm.api_content_type = "multipart/form-data; boundary=HermitBoundary";
    const hermit::public_api::HttpExecutor invalid_json{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"text":3})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppTranscription(cfg, invalid_json, reader), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor invalid_problem_json{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"text":3})", "Application/Problem+JSON; charset=utf-8" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppTranscription(cfg, invalid_problem_json, reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, realtime_transcription_rejects_duplicate_event_types)
{
    hermit::Config cfg{};
    cfg.llm.audio_file = "audio.pcm";
    cfg.llm.backend_name = "llama-cpp";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{ "ab" }; } };
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const auto&, const auto&, const auto& handler)
    {
        handler({ R"({"type":"session.updated","ty\u0070e":"session.created"})", false });
    } };
    const hermit::public_api::HttpStreamHandler writer{ [](std::string_view) { ADD_FAILURE(); return true; } };
    cfg.llama_cpp.realtime_sample_rate = 8000;
    EXPECT_THROW(hermit::llm::TranscribeLlamaCppRealtime(cfg, executor, reader, writer), hermit::CommandLineException);
    cfg.llm.model = "fixture";
    EXPECT_THROW(hermit::llm::TranscribeVllmRealtime(cfg, executor, reader, writer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, transcribes_pcm_with_llama_cpp_realtime_session)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "https://llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.model = "router model";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Trace":"realtime-1"})";
    cfg.llm.audio_file = "speech.pcm";
    cfg.llama_cpp.realtime_sample_rate = 8000;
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
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/v1/realtime?intent=transcription&model=router+model");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "realtime-1");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        std::string outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"type":"session.created"})", false }));
        ASSERT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        sent_events.push_back(nlohmann::json::parse(outgoing));
        EXPECT_EQ(sent_events.back().at("type"), "session.update");
        EXPECT_EQ(sent_events.back().at("session").at("audio").at("input").at("format").at("rate"), 8000);
        EXPECT_TRUE(handler({ R"({"type":"session.updated","session":{"audio":{"input":{"format":{"rate":8000}}}}})", false }));
        while (source(outgoing) == hermit::public_api::WebsocketMessageSourceResult::kMessage)
            sent_events.push_back(nlohmann::json::parse(outgoing));
        EXPECT_EQ(sent_events.size(), 3U);
        EXPECT_EQ(sent_events[1].at("type"), "input_audio_buffer.append");
        EXPECT_EQ(sent_events[1].at("audio"), "AQIDBA==");
        EXPECT_EQ(sent_events[2], nlohmann::json({ { "type", "input_audio_buffer.commit" }, { "final", true } }));
        EXPECT_TRUE(handler({ R"({"type":"conversation.item.input_audio_transcription.delta","delta":"hello "})", false }));
        EXPECT_FALSE(handler({ R"({"type":"conversation.item.input_audio_transcription.completed","transcript":"hello world"})", false }));
    } };
    hermit::llm::TranscribeLlamaCppRealtime(cfg, executor, reader, writer);
    EXPECT_EQ(transcript, "hello ");

    cfg.llama_cpp.realtime_sample_rate = 7999;
    EXPECT_THROW(hermit::llm::TranscribeLlamaCppRealtime(cfg, executor, reader, writer), hermit::CommandLineException);
}

TEST(llm_backend_parameters, controls_llama_cpp_chat_reasoning)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-generation"})";
    cfg.llm.model = "router-model";
    cfg.llm.api_options = R"({"id":"chatcmpl-123","action":"reasoning_end"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::string response_body{ R"({"success":false,"message":"completion is no longer active"})" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/chat/completions/control");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        const nlohmann::json request_body = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_body.at("id"), "chatcmpl-123");
        EXPECT_EQ(request_body.at("action"), "reasoning_end");
        EXPECT_EQ(request_body.at("model"), "router-model");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ControlLlamaCppChatCompletion(cfg, executor), response_body);

    cfg.llm.api_options = R"({"id":"chatcmpl-123","action":"stop"})";
    EXPECT_THROW(hermit::llm::ControlLlamaCppChatCompletion(cfg, executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"id":3,"action":"reasoning_end"})";
    EXPECT_THROW(hermit::llm::ControlLlamaCppChatCompletion(cfg, executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"id":"chatcmpl-123","action":"reasoning_end"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"success":"yes"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ControlLlamaCppChatCompletion(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, sends_llama_cpp_responses_request_with_extra_params)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.api_key = "local-key";
    cfg.llm.api_options = R"({"model":"local-model","instructions":"Be concise.","input":"hello","extra_params":{"seed":42,"min_p":0.05}})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer local-key");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("extra_params").at("min_p"), 0.05);
        EXPECT_EQ(sent.at("input"), "hello");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"resp-llama-1","object":"response","status":"completed","output":[{"type":"message","role":"assistant","content":[{"type":"output_text","text":"hello"}]}]})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateOpenAiResponse(cfg, executor).find("resp-llama-1"), std::string::npos);
}

TEST(llm_backend_parameters, counts_llama_cpp_openai_response_input_tokens)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.api_key = "local-key";
    cfg.http_headers = R"({"X-Proxy-Token":"response-count"})";
    cfg.llm.api_options = R"({"model":"local-model","input":[{"role":"user","content":[{"type":"input_text","text":"hello"}]}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "9931");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/responses/input_tokens");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer local-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "response-count");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "local-model");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"response.input_tokens","input_tokens":11})", "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CountOpenAiResponseInputTokens(cfg, executor));
    EXPECT_EQ(response.at("input_tokens"), 11);
}

TEST(llm_backend_parameters, counts_llama_cpp_chat_completion_input_tokens)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.llm.backend_name = "llama-cpp";
    cfg.http_headers = R"({"X-Proxy-Token":"chat-count"})";
    cfg.llm.api_options = R"({"model":"local-model","messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/chat/completions/input_tokens");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "chat-count");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "local-model");
        EXPECT_EQ(sent.at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"response.input_tokens","input_tokens":7})", "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CountOpenAiChatCompletionInputTokens(cfg, executor));
    EXPECT_EQ(response.at("input_tokens"), 7);

    cfg.llm.api_path = "/chat/completions/input_tokens";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/chat/completions/input_tokens");
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"response.input_tokens","input_tokens":7})" };
    } };
    EXPECT_NO_THROW(hermit::llm::CountOpenAiChatCompletionInputTokens(cfg, alias_executor));
}

TEST(llm_backend_parameters, uses_llama_cpp_openai_responses_unversioned_alias)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_path = "/responses";
    cfg.llm.api_options = R"({"model":"local-model","input":"hello"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/responses");
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"resp-alias","output":[]})" };
    } };
    EXPECT_NE(hermit::llm::CreateOpenAiResponse(cfg, executor).find("resp-alias"), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_llama_cpp_openai_response_input_token_count)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_options = R"({"model":"local-model","input":"hello"})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"wrong","input_tokens":-1})" };
    } };
    EXPECT_THROW(hermit::llm::CountOpenAiResponseInputTokens(cfg, invalid_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, uses_llama_cpp_responses_route_aliases)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_path = "/responses/input_tokens";
    cfg.llm.api_options = R"({"model":"local-model","input":"hello"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/responses/input_tokens");
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"response.input_tokens","input_tokens":5})" };
    } };
    EXPECT_NE(hermit::llm::CountOpenAiResponseInputTokens(cfg, executor).find("\"input_tokens\":5"), std::string::npos);
}

TEST(llm_backend_parameters, sends_llama_cpp_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.llm.api_options = R"({"model":"m","max_tokens":64,"messages":[{"role":"user","content":"hello"}],"stream":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "m");
        EXPECT_EQ(sent.at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"m","stop_reason":"end_turn"})",
            "application/json" };
    } };
    EXPECT_NE(hermit::llm::CreateAnthropicMessages(cfg, executor).find("msg_1"), std::string::npos);
}

TEST(llm_backend_parameters, streams_llama_cpp_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.api_key = "llama-token";
    cfg.llm.api_options = R"({"model":"m","max_tokens":10,"messages":[{"role":"user","content":"x"}],"stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    std::string received;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        const std::string chunk{
            "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"model\":\"m\",\"content\":[],\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":1,\"output_tokens\":0}}}\n\n"
            "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"x\"}}\n\n"
            "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":0}\n\n"
            "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\",\"stop_sequence\":null},\"usage\":{\"output_tokens\":1}}\n\n"
            "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n" };
        EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "Text/Event-Stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_NE(received.find("message_start"), std::string::npos);
}

TEST(llm_backend_parameters, predicts_llama_cpp_vertex_ai_instances_and_validates_envelope)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/custom-predict";
    cfg.backend_connection.api_key = "vertex-token";
    cfg.http_headers = R"({"X-Proxy-Token":"vertex-ai"})";
    cfg.llm.api_content_type = "application/json; charset=utf-8";
    cfg.llm.api_options = R"({"instances":[{"@requestFormat":"chatCompletions","messages":[{"role":"user","content":"first"}]},{"@requestFormat":"chatCompletions","messages":[{"role":"user","content":"second"}]}],"parameters":{"temperature":0.2}})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "llama-host");
        EXPECT_EQ(request.port, "8080");
        EXPECT_EQ(request.target, "/custom-predict");
        EXPECT_EQ(request.content_type, "application/json; charset=utf-8");
        EXPECT_EQ(request.options.authorization, "Bearer vertex-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vertex-ai");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("instances").size(), 2);
        EXPECT_EQ(body.at("parameters").at("temperature"), 0.2);
        return hermit::public_api::HttpResponseData{ 200, R"({"predictions":[{"choices":[]},{"choices":[]}]})", "application/json" };
    } };
    const std::string response{ hermit::llm::PredictLlamaCppVertexAi(cfg, executor, {}, {}) };
    const nlohmann::json response_json = nlohmann::json::parse(response);
    EXPECT_EQ(response_json.at("predictions").size(), 2);
    cfg.llm.api_content_type = "text/plain";
    const hermit::public_api::HttpExecutor reject_invalid_content_type{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Vertex AI predict must reject a non-JSON Content-Type before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::PredictLlamaCppVertexAi(cfg, reject_invalid_content_type, {}, {}), hermit::CommandLineException);
    cfg.llm.api_content_type = "application/json; charset=utf-8";
    const hermit::public_api::HttpExecutor invalid_envelope_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"predictions":[{}]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::PredictLlamaCppVertexAi(cfg, invalid_envelope_executor, {}, {}), hermit::CommandLineException);

    nlohmann::json maximum = { { "instances", nlohmann::json::array() } };
    for (int index = 0; index < 128; ++index)
        maximum["instances"].push_back({ { "@requestFormat", "chatCompletions" }, { "stream", false } });
    cfg.llm.api_options = maximum.dump();
    const hermit::public_api::HttpExecutor maximum_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("instances").size(), 128);
        return hermit::public_api::HttpResponseData{ 200,
            nlohmann::json{ { "predictions", std::vector<int>(128, 1) } }.dump(), "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::PredictLlamaCppVertexAi(cfg, maximum_executor, {}, {}))
        .at("predictions").size(), 128);

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid prediction must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::string& body : std::vector<std::string>{
        R"({"model":"chat-model","messages":[]})", R"({"instances":[]})", R"({"instances":[{}]})",
        R"({"instances":[{"@requestFormat":""}]})", R"({"instances":[{"@requestFormat":"responses","stream":true}]})",
        R"({"instances":[{"@requestFormat":"responses","stream":"false"}]})" })
    {
        cfg.llm.api_options = body;
        EXPECT_THROW(hermit::llm::PredictLlamaCppVertexAi(cfg, unused_executor, {}, {}), hermit::CommandLineException);
    }
    nlohmann::json oversized = { { "instances", nlohmann::json::array() } };
    for (int index = 0; index < 129; ++index) oversized["instances"].push_back({ { "@requestFormat", "responses" } });
    cfg.llm.api_options = oversized.dump();
    EXPECT_THROW(hermit::llm::PredictLlamaCppVertexAi(cfg, unused_executor, {}, {}), hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_llama_cpp_vertex_ai_streaming_before_transport)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/predict";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"instances":[{"@requestFormat":"responses","input":"hello","stream":true}]})";
    cfg.http_headers = R"({"X-Proxy-Token":"vertex-ai"})";
    std::string streamed;
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming prediction must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&streamed](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/predict");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "vertex-ai");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("instances").at(0).at("@requestFormat"), "responses");
        handler("data: {\"type\":\"response.completed\"}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&streamed](std::string_view chunk)
    {
        streamed.append(chunk);
        return true;
    } };
    EXPECT_THROW(hermit::llm::PredictLlamaCppVertexAi(cfg, unused_executor, stream_executor, handler), hermit::CommandLineException);
    EXPECT_TRUE(streamed.empty());
}

TEST(llm_backend_parameters, sends_llama_cpp_rerank_requests_and_accepts_tei_and_jina_responses)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"task-api"})";
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "router-token";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    cfg.llm.model = "cli-llama-rerank-model";
    const std::vector<std::string> paths{ "/reranking", "/rerank", "/v1/rerank", "/v1/reranking" };
    for (const std::string& path : paths)
    {
        cfg.llm.api_path = path;
        cfg.llm.api_options = R"({"model":"reranker","query":{"text":"what is AI?","image":"data:image/png;base64,abc"},"documents":["first",{"text":"second","image":"https://example.test/image.png"}],"top_n":2})";
        const hermit::public_api::HttpExecutor jina_executor{ [&path](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "task-api");
            EXPECT_EQ(request.options.authorization, "Bearer router-token");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at("model"), "cli-llama-rerank-model");
            EXPECT_EQ(body.at("documents").size(), 2U);
            EXPECT_EQ(body.at("query").at("image"), "data:image/png;base64,abc");
            return hermit::public_api::HttpResponseData{ 200,
                R"({"model":"reranker","results":[{"index":1,"relevance_score":0.99,"document":{"text":"second"}}]})",
                "application/json" };
        } };
        EXPECT_NE(hermit::llm::CreateLlamaCppRerank(cfg, jina_executor).find("relevance_score"), std::string::npos);
    }

    cfg.llm.api_options = R"({"query":"query","texts":["first","second"],"return_text":true})";
    const hermit::public_api::HttpExecutor tei_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/reranking");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("texts").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200, R"([{"index":1,"score":0.9,"text":"second"}])", "application/json" };
    } };
    cfg.llm.api_path = "/v1/reranking";
    EXPECT_NE(hermit::llm::CreateLlamaCppRerank(cfg, tei_executor).find("\"score\""), std::string::npos);
}

TEST(llm_backend_parameters, rejects_invalid_llama_cpp_rerank_request_or_response)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_path = "/reranking";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid llama.cpp rerank request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"([])" };
    } };
    for (const std::string& options : { "[]", R"({"documents":["x"]})", R"({"query":"x"})",
        R"({"query":"x","documents":[]})", R"({"query":"x","documents":[["nested"]]})",
        R"({"query":["nested"],"documents":["x"]})", R"({"query":"x","texts":["x"],"documents":["y"]})",
        R"({"query":"x","texts":["x"],"top_n":-1})", R"({"query":"x","texts":["x"],"return_text":"yes"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLlamaCppRerank(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = R"({"query":"x","texts":["x"]})";
    for (const std::string& body : { "{}", R"({"results":{}})", R"([{"index":-1,"score":0.2}])",
        R"([{"index":0,"score":"high"}])",
        R"({"results":[{"index":0,"score":0.5}]})", R"([{"index":0,"score":0.2,"score":0.5}])" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [&body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body };
        } };
        EXPECT_THROW(hermit::llm::CreateLlamaCppRerank(cfg, invalid_response), hermit::CommandLineException) << body;
    }
    const hermit::public_api::HttpExecutor raw_score_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"([{"index":0,"score":5.6285}])" };
    } };
    EXPECT_NE(hermit::llm::CreateLlamaCppRerank(cfg, raw_score_response).find("5.6285"), std::string::npos);
}

TEST(llm_backend_parameters, lists_and_sets_llama_cpp_lora_adapters)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-lora"})";
    cfg.llm.model = "catalog/model with space";
    const std::string adapters_body{
        R"([{"id":0,"path":"adapters/math.gguf","scale":0.0,"task_name":"math","prompt_prefix":"solve:",)"
        R"("alora_invocation_string":"<|math|>","alora_invocation_tokens":[123,456]}])" };
    const hermit::public_api::HttpExecutor list_executor{ [&adapters_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/lora-adapters?model=catalog/model+with+space");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-lora");
        return hermit::public_api::HttpResponseData{ 200, adapters_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListLlamaCppLoras(cfg, list_executor), adapters_body);

    cfg.llm.api_options = R"([{"id":0,"scale":0.35},{"id":1,"scale":0}])";
    const hermit::public_api::HttpExecutor set_executor{ [&cfg](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/lora-adapters");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-lora");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(cfg.llm.api_options));
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SetLlamaCppLoras(cfg, set_executor), R"({"success":true})");

    cfg.llm.api_options = "[]";
    const hermit::public_api::HttpExecutor clear_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-lora");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::array());
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})" };
    } };
    EXPECT_EQ(hermit::llm::SetLlamaCppLoras(cfg, clear_executor), R"({"success":true})");
}

TEST(llm_backend_parameters, rejects_invalid_llama_cpp_lora_request_or_response)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"([{"id":0,"scale":0.2}])";
    const hermit::public_api::HttpExecutor invalid_list{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"([{"id":-1,"path":"adapter.gguf","scale":1}])" };
    } };
    EXPECT_THROW(hermit::llm::ListLlamaCppLoras(cfg, invalid_list), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid LoRA settings must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})" };
    } };
    for (const std::string options : { "{}", R"([{"id":-1,"scale":1}])", R"([{"id":0,"scale":"high"}])",
        R"([{"scale":1}])" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::SetLlamaCppLoras(cfg, unused_executor), hermit::CommandLineException) << options;
    }
    cfg.llm.api_options = "[]";
    for (const std::string response : { R"({"success":false})", R"({})", R"([])" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [&response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response };
        } };
        EXPECT_THROW(hermit::llm::SetLlamaCppLoras(cfg, invalid_response), hermit::CommandLineException) << response;
    }
}

TEST(llm_backend_parameters, checks_llama_cpp_health_without_authentication)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"health"})";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "configured-but-not-sent";
    const hermit::public_api::HttpExecutor health_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/health");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"ok"})" };
    } };
    EXPECT_EQ(hermit::llm::CheckLlamaCppHealth(cfg, health_executor), R"({"status":"ok"})");

    cfg.llm.api_path = "/v1/health";
    const hermit::public_api::HttpExecutor versioned_health_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/health");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"ok"})" };
    } };
    EXPECT_EQ(hermit::llm::CheckLlamaCppHealth(cfg, versioned_health_executor), R"({"status":"ok"})");

    const hermit::public_api::HttpExecutor loading_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503,
            R"({"error":{"code":503,"message":"Loading model","type":"unavailable_error"}})" };
    } };
    EXPECT_THROW(hermit::llm::CheckLlamaCppHealth(cfg, loading_executor), hermit::HttpStatusException);

    const hermit::public_api::HttpExecutor malformed_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"loading"})" };
    } };
    EXPECT_THROW(hermit::llm::CheckLlamaCppHealth(cfg, malformed_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor duplicate_executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"loading","status":"ok"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CheckLlamaCppHealth(cfg, duplicate_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_llama_cpp_prometheus_metrics)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.model = "catalog/model + test";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-api"})";
    const std::string metrics_body{
        "# HELP llamacpp:prompt_tokens_total Number of prompt tokens processed.\n"
        "# TYPE llamacpp:prompt_tokens_total counter\n"
        "llamacpp:prompt_tokens_total 12\n"
        "# HELP llamacpp:requests_processing Number of requests processing.\n"
        "# TYPE llamacpp:requests_processing gauge\n"
        "llamacpp:requests_processing 0\n" };
    const hermit::public_api::HttpExecutor metrics_executor{ [&cfg, &metrics_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        boost::urls::url expected_url{ "/metrics" };
        expected_url.params().set("model", cfg.llm.model);
        EXPECT_EQ(request.target, expected_url.encoded_target());
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-api");
        return hermit::public_api::HttpResponseData{ 200, metrics_body, "text/plain; version=0.0.4" };
    } };
    EXPECT_EQ(hermit::llm::GetLlamaCppMetrics(cfg, metrics_executor), metrics_body);

    cfg.llm.model.clear();
    const hermit::public_api::HttpExecutor single_model_executor{ [&metrics_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/metrics");
        return hermit::public_api::HttpResponseData{ 200, metrics_body, "text/plain" };
    } };
    EXPECT_EQ(hermit::llm::GetLlamaCppMetrics(cfg, single_model_executor), metrics_body);

    const hermit::public_api::HttpExecutor disabled_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 501,
            R"({"error":{"code":501,"message":"This server does not support metrics endpoint.","type":"not_supported_error"}})" };
    } };
    EXPECT_THROW(hermit::llm::GetLlamaCppMetrics(cfg, disabled_executor), hermit::HttpStatusException);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "# TYPE unrelated_metric gauge\nunrelated_metric 1\n" };
    } };
    EXPECT_THROW(hermit::llm::GetLlamaCppMetrics(cfg, invalid_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, gets_llama_cpp_server_properties)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.model = "catalog/model + test";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-api"})";
    const std::string properties_body{
        R"({"default_generation_settings":{"params":{"temperature":0.7}},"total_slots":2,)"
        R"("model_path":"models/model.gguf","chat_template":"template",)"
        R"("modalities":{"vision":true,"audio":false},"is_sleeping":false,"build_info":"revision"})" };
    const hermit::public_api::HttpExecutor executor{ [&cfg, &properties_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        boost::urls::url expected_url{ "/props" };
        expected_url.params().set("model", cfg.llm.model);
        EXPECT_EQ(request.target, expected_url.encoded_target());
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-api");
        return hermit::public_api::HttpResponseData{ 200, properties_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetLlamaCppProperties(cfg, executor), properties_body);

    cfg.llm.model.clear();
    const hermit::public_api::HttpExecutor single_model_executor{ [&properties_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/props");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        return hermit::public_api::HttpResponseData{ 200, properties_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetLlamaCppProperties(cfg, single_model_executor), properties_body);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"default_generation_settings":{},"total_slots":0})" };
    } };
    EXPECT_THROW(hermit::llm::GetLlamaCppProperties(cfg, invalid_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, rejects_duplicate_llama_cpp_generation_response_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_options = R"({"prompt":"sample"})";
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&calls](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"a","content":"b"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppCompletion(cfg, executor, {}, {}), hermit::CommandLineException);
    EXPECT_EQ(calls, 1);
}

TEST(llm_backend_parameters, creates_llama_cpp_native_completion_and_streams_sse)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-generation"})";
    cfg.llm.api_options = R"({"prompt":["first",[12,34]],"n_predict":8,"return_tokens":true})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/completion");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        const nlohmann::json request_json = nlohmann::json::parse(request.body);
        EXPECT_EQ(request_json.at("prompt").size(), 2);
        EXPECT_EQ(request_json.at("n_predict"), 8);
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"content":"one","tokens":[1],"stop":true},{"content":"two"}])", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppCompletion(cfg, executor, {}, {}),
        R"([{"content":"one","tokens":[1],"stop":true},{"content":"two"}])");

    cfg.llm.api_path = "/completions";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/completions");
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"alias"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppCompletion(cfg, alias_executor, {}, {}), R"({"content":"alias"})");

    cfg.llm.api_options = R"({"prompt":"stream this","stream":true,"n_predict":3})";
    cfg.llm.api_path = "/completions";
    cfg.llama_cpp.conversation_id = "conversation-1";
    std::string streamed;
    const hermit::public_api::HttpStreamHandler handler{ [&streamed](std::string_view chunk)
    {
        streamed.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.target, "/completions");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_EQ(request.headers.at("X-Conversation-Id"), "conversation-1");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        EXPECT_TRUE(stream_handler("data: {\"content\":\"hello\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    EXPECT_TRUE(hermit::llm::CreateLlamaCppCompletion(cfg, executor, stream_executor, handler).empty());
    EXPECT_EQ(streamed, "data: {\"content\":\"hello\"}\n\n");
}

TEST(llm_backend_parameters, rejects_non_streaming_llama_cpp_completion_conversation_id)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"prompt":"one shot"})";
    cfg.llama_cpp.conversation_id = "conversation-1";
    const hermit::public_api::HttpExecutor unexpected_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "non-streaming completion with a conversation ID must be rejected before transport";
        return hermit::public_api::HttpResponseData{};
    } };

    EXPECT_THROW(hermit::llm::CreateLlamaCppCompletion(cfg, unexpected_executor, {}, {}), hermit::CommandLineException);
}

TEST(llm_backend_parameters, completes_llama_cpp_code_infill_and_streams_sse)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-generation"})";
    cfg.llm.api_options = R"({"model":"code-model","input_prefix":"int add(int a, int b) { return ",)"
        R"("input_suffix":"; }","input_extra":[{"filename":"math.h","text":"int clamp(int);"}],)"
        R"("prompt":"complete the expression","n_predict":24})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/infill");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "code-model");
        EXPECT_EQ(sent.at("input_prefix"), "int add(int a, int b) { return ");
        EXPECT_EQ(sent.at("input_suffix"), "; }");
        EXPECT_EQ(sent.at("input_extra").at(0).at("filename"), "math.h");
        EXPECT_EQ(sent.at("input_extra").at(0).at("text"), "int clamp(int);");
        EXPECT_EQ(sent.at("n_predict"), 24);
        return hermit::public_api::HttpResponseData{ 200, R"({"content":"a + b","stop":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppInfill(cfg, executor, {}, {}), R"({"content":"a + b","stop":true})");

    cfg.llm.api_options = R"({"input_prefix":"let value = ","input_suffix":";","stream":true})";
    std::string streamed;
    const hermit::public_api::HttpStreamHandler handler{ [&streamed](std::string_view chunk)
    {
        streamed.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.target, "/infill");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_TRUE(nlohmann::json::parse(request.body).at("stream").get<bool>());
        EXPECT_TRUE(stream_handler("data: {\"content\":\"42\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    EXPECT_TRUE(hermit::llm::CreateLlamaCppInfill(cfg, executor, stream_executor, handler).empty());
    EXPECT_EQ(streamed, "data: {\"content\":\"42\"}\n\n");

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid infill request must not reach the HTTP executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::string options : { "[]", R"({})", R"({"input_prefix":4,"input_suffix":"x"})",
        R"({"input_prefix":"x"})", R"({"input_prefix":"x","input_suffix":"y","input_extra":{}})",
        R"({"input_prefix":"x","input_suffix":"y","input_extra":[{"text":4}]})",
        R"({"input_prefix":"x","input_suffix":"y","stream":"yes"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLlamaCppInfill(cfg, unused_executor, {}, {}), hermit::CommandLineException) << options;
    }
}

TEST(llm_backend_parameters, applies_llama_cpp_chat_template_without_generation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-api"})";
    cfg.llm.api_options = R"({"model":"test-model","messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/apply-template");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-api");
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("model"), "test-model");
        EXPECT_EQ(sent.at("messages").at(0).at("content"), "hello");
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":"<|user|>hello<|assistant|>"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateLlamaCppApplyTemplate(cfg, executor), R"({"prompt":"<|user|>hello<|assistant|>"})");

    for (const std::string options : { "[]", R"({})", R"({"messages":{}})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateLlamaCppApplyTemplate(cfg, executor), hermit::CommandLineException) << options;
    }

    cfg.llm.api_options = R"({"messages":[]})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":12})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppApplyTemplate(cfg, invalid_response), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor duplicate_response{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt":"first","prompt":"second"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppApplyTemplate(cfg, duplicate_response), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_llama_cpp_native_completion_contract)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"prompt":{"prompt_string":"hello","multimodal_data":["aW1hZ2U="]}})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"content":4})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppCompletion(cfg, invalid_response_executor, {}, {}), hermit::CommandLineException);

    cfg.llm.api_options = R"({"prompt":5})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid prompt must not reach the HTTP executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppCompletion(cfg, unused_executor, {}, {}), hermit::CommandLineException);
}

TEST(llm_backend_parameters, manages_llama_cpp_resumable_stream_sessions)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.backend_connection.api_key = "llama-token";
    cfg.http_headers = R"({"X-Proxy-Token":"llama-generation"})";
    cfg.llama_cpp.conversation_id = "session 1";
    cfg.llama_cpp.stream_offset = 17;
    cfg.llm.api_options = R"({"prompt":"hello","stream":true})";
    const hermit::public_api::HttpStreamExecutor completion_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.headers.at("X-Conversation-Id"), "session 1");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_EQ(request.target, "/completion");
        EXPECT_TRUE(handler("data: hello\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
    EXPECT_TRUE(hermit::llm::CreateLlamaCppCompletion(cfg, {}, completion_executor, handler).empty());

    const hermit::public_api::HttpStreamExecutor resume_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/stream?conv_id=session+1&from=17");
        EXPECT_EQ(request.options.authorization, "Bearer llama-token");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_TRUE(stream_handler("data: resumed\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    EXPECT_EQ(hermit::llm::ResumeLlamaCppStream(cfg, resume_executor, handler).status_code, 200);

    cfg.llm.api_options = R"({"conversation_ids":["session 1"]})";
    cfg.llama_cpp.conversation_id.clear();
    const hermit::public_api::HttpExecutor lookup_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/streams/lookup");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        EXPECT_EQ(request.body, R"({"conversation_ids":["session 1"]})");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"conversation_id":"session 1","is_done":true,"total_bytes":20,"started_at":1,"completed_at":2}])" };
    } };
    EXPECT_FALSE(hermit::llm::LookupLlamaCppStreams(cfg, lookup_executor).empty());
    const hermit::public_api::HttpExecutor variant{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200,
            R"([{"conversation_id":"session 1::model","is_done":false,"total_bytes":0,"started_at":1,"completed_at":0}])" }; } };
    EXPECT_FALSE(hermit::llm::LookupLlamaCppStreams(cfg, variant).empty());
    const hermit::public_api::HttpExecutor foreign{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200,
            R"([{"conversation_id":"session 10","is_done":true,"total_bytes":1,"started_at":1,"completed_at":2}])" }; } };
    EXPECT_THROW(hermit::llm::LookupLlamaCppStreams(cfg, foreign), hermit::CommandLineException);
    cfg.llm.api_options = R"({"conversation_ids":["session 1"],"extra":true})";
    EXPECT_THROW(hermit::llm::LookupLlamaCppStreams(cfg, lookup_executor), hermit::CommandLineException);

    cfg.llm.api_options.clear();
    cfg.llama_cpp.conversation_id = "session 1";
    const hermit::public_api::HttpExecutor cancel_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/v1/stream?conv_id=session+1");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "llama-generation");
        return hermit::public_api::HttpResponseData{ 204, "" };
    } };
    EXPECT_NO_THROW(hermit::llm::CancelLlamaCppStream(cfg, cancel_executor));
}

TEST(llm_backend_parameters, forwards_llama_cpp_props_noop_with_empty_post)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.backend_connection.api_key = "server-token";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/props";

    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/props");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(response.body, R"({"success":true})");
}

TEST(llm_backend_parameters, forwards_llama_cpp_mcp_cors_proxy_requests_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.backend_connection.api_key = "server-token";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp";
    cfg.http_headers = R"({"X-Llama-Server-Proxy-Header-Authorization":"Bearer remote-token"})";
    const hermit::public_api::HttpExecutor get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        EXPECT_EQ(request.headers.at("X-Llama-Server-Proxy-Header-Authorization"), "Bearer remote-token");
        return hermit::public_api::HttpResponseData{ 200, R"({"jsonrpc":"2.0","result":{}})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, get_executor).body, R"({"jsonrpc":"2.0","result":{}})");

    cfg.llm.api_method = "POST";
    cfg.llm.api_options = R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})";
    cfg.llm.api_content_type = "application/json";
    const hermit::public_api::HttpExecutor post_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/cors-proxy?url=https%3A%2F%2Fmcp.example%2Fmcp");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("method"), "tools/list");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Llama-Server-Proxy-Header-Authorization"), "Bearer remote-token");
        return hermit::public_api::HttpResponseData{ 200, R"({"jsonrpc":"2.0","id":1,"result":{}})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, post_executor).status_code, 200);
}

TEST(llm_backend_parameters, calls_llama_cpp_tool)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"tool":"get_info","params":{}})";
    cfg.llama_cpp.conversation_id = "chat";
    const hermit::public_api::HttpExecutor executor{ [](const auto& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tools");
        EXPECT_EQ(request.headers.at("X-Conversation-Id"), "chat");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("tool"), "get_info");
        return hermit::public_api::HttpResponseData{ 200, R"({"plain_text_response":"info"})" };
    } };
    EXPECT_FALSE(hermit::llm::CallLlamaCppTool(cfg, executor).empty());
    const hermit::public_api::HttpExecutor invalid{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, "[]" }; } };
    EXPECT_THROW(hermit::llm::CallLlamaCppTool(cfg, invalid), hermit::CommandLineException);
    cfg.llama_cpp.conversation_id = "chat\nother";
    EXPECT_THROW(hermit::llm::CallLlamaCppTool(cfg, executor), hermit::CommandLineException);
    cfg.llama_cpp.conversation_id.clear();
    cfg.llm.api_options = R"({"tool":"get_info","params":{"cwd":"ignored"}})";
    EXPECT_THROW(hermit::llm::CallLlamaCppTool(cfg, executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"tool":"get_info","params":[],"stream":true})";
    EXPECT_THROW(hermit::llm::CallLlamaCppTool(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, lists_llama_cpp_tools)
{
    hermit::Config cfg;
    cfg.backend_connection.api_key = "tools-key";
    const hermit::public_api::HttpExecutor executor{ [](const auto& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/tools");
        EXPECT_EQ(request.options.authorization, "Bearer tools-key");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"tool":"get_info","display_name":"Info","type":"builtin","permissions":{"write":false},"definition":{}}])" };
    } };
    EXPECT_FALSE(hermit::llm::ListLlamaCppTools(cfg, executor).empty());
    const hermit::public_api::HttpExecutor invalid{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, R"([{"tool":"get_info"}])" }; } };
    EXPECT_THROW(hermit::llm::ListLlamaCppTools(cfg, invalid), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor invalid_permission{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200,
            R"([{"tool":"get_info","display_name":"Info","type":"builtin","permissions":{"write":1},"definition":{}}])" }; } };
    EXPECT_THROW(hermit::llm::ListLlamaCppTools(cfg, invalid_permission), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor duplicate{ [](const auto&)
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"tool":"a","display_name":"A","type":"server","permissions":{"write":false},"definition":{}},{"tool":"a","display_name":"A","type":"server","permissions":{"write":false},"definition":{}}])" };
        } };
    EXPECT_THROW(hermit::llm::ListLlamaCppTools(cfg, duplicate), hermit::CommandLineException);
}

TEST(llm_backend_parameters, streams_llama_cpp_task_events)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"conversation_ids":["chat a","chat-b"]})";
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return false; } };
    const hermit::public_api::HttpStreamExecutor executor{ [](const auto& request, const auto& callback)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/tools/tasks/events?conv_ids=chat+a,chat-b");
        EXPECT_FALSE(callback("data: {\"event\":\"snapshot\",\"tasks\":[]}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream", true };
    } };
    EXPECT_TRUE(hermit::llm::StreamLlamaCppTaskEvents(cfg, executor, handler).stopped_by_handler);
    const hermit::public_api::HttpStreamExecutor malformed{ [](const auto&, const auto& callback)
    {
        callback("data: {\"event\":\"task_output\",\"id\":0}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamLlamaCppTaskEvents(cfg, malformed, handler), hermit::CommandLineException);
    const hermit::public_api::HttpStreamExecutor foreign{ [](const auto&, const auto& callback)
    {
        callback("data: {\"event\":\"task_output\",\"conv_id\":\"other\",\"id\":7,\"offset\":0}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamLlamaCppTaskEvents(cfg, foreign, handler), hermit::CommandLineException);
    cfg.llm.api_options = R"({"conversation_ids":["chat,a"]})";
    EXPECT_THROW(hermit::llm::StreamLlamaCppTaskEvents(cfg, executor, handler), hermit::CommandLineException);
    cfg.llm.api_options = R"({"conversation_ids":["chat"]})";
    const hermit::public_api::HttpStreamExecutor invalid{ [](const auto&, const auto&)
        { return hermit::public_api::HttpStreamResponseData{ 200, "application/json" }; } };
    EXPECT_THROW(hermit::llm::StreamLlamaCppTaskEvents(cfg, invalid, handler), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_llama_cpp_task)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"conv_id":"chat::model","from_exec_id":7})";
    cfg.backend_connection.api_key = "task-key";
    const hermit::public_api::HttpExecutor executor{ [](const auto& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tools/tasks");
        EXPECT_EQ(request.options.authorization, "Bearer task-key");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("from_exec_id"), 7);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":7,"conv_id":"chat","status":"running","offset":0})" };
    } };
    EXPECT_FALSE(hermit::llm::CreateLlamaCppTask(cfg, executor).empty());
    const hermit::public_api::HttpExecutor invalid{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, R"({"id":7,"conv_id":"other","status":"running","offset":0})" }; } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppTask(cfg, invalid), hermit::CommandLineException);
    cfg.llm.api_options = R"({"conv_id":"chat","from_exec_id":0})";
    EXPECT_THROW(hermit::llm::CreateLlamaCppTask(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, reads_llama_cpp_task_output)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"conv_id":"chat::model","id":7,"from":2})";
    const hermit::public_api::HttpExecutor executor{ [](const auto& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/tools/tasks/output?conv_id=chat::model&id=7&from=2");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":7,"conv_id":"chat","status":"running","output":"abc","next":5,"skipped":0})" };
    } };
    try { EXPECT_FALSE(hermit::llm::GetLlamaCppTaskOutput(cfg, executor).empty()); }
    catch (const boost::exception& error) { FAIL() << boost::diagnostic_information(error); }
    const hermit::public_api::HttpExecutor invalid{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, R"({"id":8,"conv_id":"chat"})" }; } };
    EXPECT_THROW(hermit::llm::GetLlamaCppTaskOutput(cfg, invalid), hermit::CommandLineException);
    cfg.llm.api_options = R"({"conv_id":"chat","id":0})";
    EXPECT_THROW(hermit::llm::GetLlamaCppTaskOutput(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, stops_llama_cpp_task)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"conv_id":"chat","id":7})";
    const hermit::public_api::HttpExecutor executor{ [](const auto& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/tools/tasks?conv_id=chat&id=7");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, R"({"id":7,"conv_id":"chat","status":"stopped"})" };
    } };
    EXPECT_FALSE(hermit::llm::StopLlamaCppTask(cfg, executor).empty());
    const hermit::public_api::HttpExecutor invalid{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, R"({"id":7,"conv_id":"chat","status":"running"})" }; } };
    EXPECT_THROW(hermit::llm::StopLlamaCppTask(cfg, invalid), hermit::CommandLineException);
    cfg.llm.api_options = R"({"conv_id":"chat","id":7,"from":0})";
    EXPECT_THROW(hermit::llm::StopLlamaCppTask(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, manages_llama_cpp_storage_settings)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.backend_connection.api_key = "settings-key";
    for (const bool write : { false, true })
    {
        cfg.llm.model_action = write ? "set" : "get";
        cfg.llm.api_options = write ? R"({"theme":"dark"})" : "";
        const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, write ? hermit::public_api::HttpMethod::kPost : hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/storage/settings");
            EXPECT_EQ(request.body, cfg.llm.api_options);
            EXPECT_EQ(request.options.authorization, "Bearer settings-key");
            return hermit::public_api::HttpResponseData{ 200, R"({"writable":true,"path":"ui.json","settings":null})" };
        } };
        try { EXPECT_FALSE(hermit::llm::LlamaCppStorageSettings(cfg, executor).empty()); }
        catch (const boost::exception& error) { FAIL() << boost::diagnostic_information(error); }
    }
    cfg.llm.api_options = "[]";
    const hermit::public_api::HttpExecutor unused{ [](const auto&) -> hermit::public_api::HttpResponseData
        { throw std::runtime_error{ "unexpected request" }; } };
    EXPECT_THROW(hermit::llm::LlamaCppStorageSettings(cfg, unused), std::invalid_argument);
    cfg.llm.model_action = "get";
    cfg.llm.api_options.clear();
    const hermit::public_api::HttpExecutor invalid{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, R"({"writable":true})" }; } };
    EXPECT_THROW(hermit::llm::LlamaCppStorageSettings(cfg, invalid), hermit::CommandLineException);
}

TEST(llm_backend_parameters, forwards_llama_cpp_storage_settings_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.backend_connection.api_key = "settings-key";
    cfg.llm.api_path = "/storage/settings";
    for (const bool write : { false, true })
    {
        cfg.llm.api_method = write ? "POST" : "GET";
        cfg.llm.api_options = write ? R"({"theme":"dark"})" : "";
        cfg.llm.api_content_type = write ? "application/json" : "";
        const std::string reply{ write ? "{}" : R"({"writable":false})" };
        const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, write ? hermit::public_api::HttpMethod::kPost : hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/storage/settings");
            EXPECT_EQ(request.body, cfg.llm.api_options);
            EXPECT_EQ(request.content_type, cfg.llm.api_content_type);
            EXPECT_EQ(request.options.authorization, "Bearer settings-key");
            return hermit::public_api::HttpResponseData{ 200, reply, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, executor).body, reply);
    }
}

TEST(llm_backend_parameters, forwards_llama_cpp_background_tool_task_routes_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.backend_connection.api_key = "server-token";
    struct ToolTaskRequest
    {
        hermit::public_api::HttpMethod method;
        std::string path;
        std::string body;
        std::string response;
    };
    const std::vector<ToolTaskRequest> requests{
        { hermit::public_api::HttpMethod::kPost, "/tools/tasks", R"({"conv_id":"chat-1","from_exec_id":3})", "{}" },
        { hermit::public_api::HttpMethod::kGet, "/tools/tasks/output?conv_id=chat-1&id=3&from=0", "",
            R"({"id":3,"output":"hello","next":5,"skipped":false})" },
        { hermit::public_api::HttpMethod::kDelete, "/tools/tasks?conv_id=chat-1&id=3", "", "{}" }
    };
    for (const ToolTaskRequest& route : requests)
    {
        cfg.llm.api_method = route.method == hermit::public_api::HttpMethod::kPost ? "POST"
            : route.method == hermit::public_api::HttpMethod::kDelete ? "DELETE" : "GET";
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.body;
        cfg.llm.api_content_type = route.body.empty() ? "" : "application/json";
        const hermit::public_api::HttpExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, route.method);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(request.body, route.body);
            EXPECT_EQ(request.content_type, route.body.empty() ? "" : "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-token");
            return hermit::public_api::HttpResponseData{ 200, route.response, "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.body, route.response) << route.path;
    }

    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/tools/tasks/events?conv_ids=chat-1,chat-2";
    cfg.llm.api_options.clear();
    cfg.llm.api_content_type.clear();
    std::string streamed_events;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&streamed_events](
        const hermit::public_api::HttpRequestData& request, const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/tools/tasks/events?conv_ids=chat-1,chat-2");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        EXPECT_TRUE(handler("event: task_output\ndata: {\"id\":3,\"offset\":0,\"output\":\"hello\\n\"}\n\n"));
        EXPECT_TRUE(handler("event: task_exited\ndata: {\"id\":3,\"exit_code\":0}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&streamed_events](std::string_view chunk)
    {
        streamed_events.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamResponseData stream_response{ hermit::llm::StreamApiRequest(cfg, stream_executor, writer) };
    EXPECT_EQ(stream_response.status_code, 200);
    EXPECT_EQ(stream_response.content_type, "text/event-stream");
    EXPECT_NE(streamed_events.find("event: task_output"), std::string::npos);
    EXPECT_NE(streamed_events.find("event: task_exited"), std::string::npos);
}

TEST(llm_backend_parameters, forwards_llama_cpp_internal_server_tool_routes_generically)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.backend_connection.api_key = "server-token";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/tools";
    const hermit::public_api::HttpExecutor list_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/tools");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"tool":"sh_echo","display_name":"Echo","type":"mcp","permissions":{},"definition":{"type":"function"}}])",
            "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, list_executor).body,
        R"([{"tool":"sh_echo","display_name":"Echo","type":"mcp","permissions":{},"definition":{"type":"function"}}])");

    cfg.llm.api_method = "POST";
    cfg.llm.api_options = R"({"tool":"sh_echo","params":{"text":"hello"}})";
    cfg.llm.api_content_type = "application/json";
    const hermit::public_api::HttpExecutor invoke_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tools");
        EXPECT_EQ(nlohmann::json::parse(request.body),
            (nlohmann::json{ { "tool", "sh_echo" }, { "params", { { "text", "hello" } } } }));
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        return hermit::public_api::HttpResponseData{ 200, R"({"plain_text_response":"hello"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, invoke_executor).body, R"({"plain_text_response":"hello"})");

    cfg.llm.api_options = R"({"tool":"sh_echo","params":{"text":"hello"},"stream":true})";
    std::string streamed_result;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&streamed_result](
        const hermit::public_api::HttpRequestData& request, const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tools");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("stream"), true);
        EXPECT_EQ(request.options.authorization, "Bearer server-token");
        EXPECT_TRUE(handler("data: {\"chunk\":\"hello\\n\"}\n\n"));
        EXPECT_TRUE(handler("data: {\"done\":true}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&streamed_result](std::string_view chunk)
    {
        streamed_result.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamResponseData stream_response{ hermit::llm::StreamApiRequest(cfg, stream_executor, writer) };
    EXPECT_EQ(stream_response.status_code, 200);
    EXPECT_EQ(stream_response.content_type, "text/event-stream");
    EXPECT_NE(streamed_result.find("hello"), std::string::npos);
    EXPECT_NE(streamed_result.find("\"done\":true"), std::string::npos);

    cfg.llm.api_options = R"({"tool":"exec_shell_command","params":{"command":"false"},"stream":true})";
    const hermit::public_api::HttpStreamExecutor error_stream_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_TRUE(handler("data: {\"done\":true,\"error\":\"exit status 1\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_NO_THROW(hermit::llm::StreamApiRequest(cfg, error_stream_executor, writer));

}

TEST(llm_backend_parameters, lists_llama_cpp_router_models_and_validates_model_ids)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.models_target = "/models?reload=1";
    cfg.backend_connection.api_key = "router-token";
    const std::string body{ R"({"data":[{"id":"model-a","status":{"value":"loaded"}},{"id":"model-b"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/models?reload=1");
        EXPECT_EQ(request.options.authorization, "Bearer router-token");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), body);

    for (const std::string& invalid_body : std::vector<std::string>{ R"({})", R"({"data":{}})",
        R"({"data":[{}]})", R"({"data":[{"id":42}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, lists_llama_cpp_openai_models_and_validates_model_ids)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.llm.models_target = "/v1/models";
    cfg.backend_connection.api_key = "model-token";
    const std::string body{ R"({"object":"list","data":[{"id":"model-a","object":"model","meta":null}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.options.authorization, "Bearer model-token");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, executor), body);

    cfg.llm.models_target = "/v1/models?model=selected";
    const hermit::public_api::HttpExecutor query_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/models?model=selected");
        return hermit::public_api::HttpResponseData{ 200, body, "application/json", false };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, query_executor), body);

    for (const std::string& invalid_body : std::vector<std::string>{ R"({})", R"({"object":"list","data":{}})",
        R"({"object":"list","data":[{}]})", R"({"object":"list","data":[{"id":42}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json", false };
        } };
        EXPECT_THROW(hermit::llm::ListModels(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, validates_llama_cpp_router_model_sse_envelopes_and_preserves_chunks)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "router-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/models/sse";
    cfg.backend_connection.api_key = "router-token";
    const std::vector<std::string> chunks{
        "data: {\"model\":\"model-a\",\"event\":\"model_status\",\"data\":{\"status\":\"loading\"}}\r",
        "\n\r\ndata: {\"model\":\"model-a\",\"event\":\"download_progress\",\"data\":{\"https://host/model.gguf\":{\"done\":10,\"total\":20}}}\n\n",
        "data: {\"model\":\"*\",\"event\":\"models_reload\"}\n\n"
    };
    std::string received;
    const hermit::public_api::HttpStreamExecutor executor{ [&chunks](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/models/sse");
        EXPECT_EQ(request.options.authorization, "Bearer router-token");
        for (const std::string& chunk : chunks) EXPECT_TRUE(stream_handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };

    const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
    std::string expected;
    for (const std::string& chunk : chunks) expected += chunk;
    EXPECT_EQ(response.content_type, "text/event-stream; charset=utf-8");
    EXPECT_EQ(received, expected);

    const hermit::public_api::HttpStreamExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler("data: {\"model\":42,\"event\":\"model_status\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_executor, handler), hermit::CommandLineException);
    const hermit::public_api::HttpStreamExecutor duplicate_executor{ [](const auto&, const auto& stream_handler)
    {
        stream_handler("data: {\"model\":\"a\",\"m\\u006fdel\":\"b\",\"event\":\"model_status\"}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, duplicate_executor, handler), hermit::CommandLineException);

    const hermit::public_api::HttpStreamExecutor invalid_content_type_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler&)
    {
        return hermit::public_api::HttpStreamResponseData{ 200, "application/json" };
    } };
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, invalid_content_type_executor, handler), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_llama_cpp_unversioned_openai_sse_aliases)
{
    hermit::Config cfg{};
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "llama-host";
    cfg.backend_connection.port = "9931";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    struct StreamCase
    {
        std::string path;
        std::string request_body;
        std::vector<std::string> chunks;
    };
    const std::vector<StreamCase> routes{
        { "/completions?model=small", R"({"prompt":"hello","stream":true})",
            { "data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"text\":\"!\",\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n" } },
        { "/chat/completions?model=small", R"({"messages":[{"role":"user","content":"hello"}],"stream":true})",
            { "data: {\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n",
                "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n" } }
    };
    for (const StreamCase& route : routes)
    {
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        std::string received{};
        const hermit::public_api::HttpStreamExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            for (const std::string& chunk : route.chunks) EXPECT_TRUE(stream_handler(chunk));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
        std::string expected{};
        for (const std::string& chunk : route.chunks) expected += chunk;
        EXPECT_EQ(response.content_type, "text/event-stream; charset=utf-8");
        EXPECT_EQ(received, expected);
    }
}

TEST(llm_backend_parameters, creates_llama_cpp_multimodal_openai_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.host = "embedding-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.model = "vision-embed-model";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.embedding_options = R"({"input":[{"content":[{"type":"image_url","image_url":{"url":"data:image/png;base64,AA=="}},{"type":"text","text":"describe this image"},{"type":"input_audio","input_audio":{"data":"AQID"}},{"type":"input_video","input_video":{"url":"data:video/mp4;base64,BAUG"}}]}]})";
    cfg.backend_connection.api_key = "router-token";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/embeddings");
        EXPECT_EQ(request.options.authorization, "Bearer router-token");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "vision-embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_EQ(body.at("input").size(), 1);
        EXPECT_EQ(body.at("input").at(0).at("content").at(0).at("type"), "image_url");
        EXPECT_EQ(body.at("input").at(0).at("content").at(1).at("text"), "describe this image");
        EXPECT_EQ(body.at("input").at(0).at("content").at(2).at("input_audio").at("data"), "AQID");
        EXPECT_EQ(body.at("input").at(0).at("content").at(3).at("input_video").at("url"), "data:video/mp4;base64,BAUG");
        return hermit::public_api::HttpResponseData{ 200, R"({"object":"list","model":"vision-embed-model","usage":{"prompt_tokens":1,"total_tokens":1},"data":[{"object":"embedding","index":0,"embedding":[0.1]}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), R"({"object":"list","model":"vision-embed-model","usage":{"prompt_tokens":1,"total_tokens":1},"data":[{"object":"embedding","index":0,"embedding":[0.1]}]})");

    cfg.llm.embedding_options = R"({"input":[{"content":[]}]})";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_llama_cpp_native_and_token_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.backend_connection.port = "8080";
    cfg.llm.model = "embed-model";
    cfg.llm.prompt = "text to embed";
    cfg.llm.embedding_target = "/embedding";
    cfg.llm.embedding_options = R"({"embd_normalize":2})";
    const hermit::public_api::HttpExecutor native_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/embedding");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("content"), "text to embed");
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("embd_normalize"), 2);
        EXPECT_FALSE(body.contains("input"));
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200, R"({"embedding":[0.1,0.2]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, native_executor), R"({"embedding":[0.1,0.2]})");

    cfg.llm.prompt.clear();
    cfg.llm.embedding_options = R"({"content":{"prompt_string":"<__media__> Describe this image","multimodal_data":["AA=="]},"embd_normalize":2})";
    const hermit::public_api::HttpExecutor native_multimodal_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("content").at("prompt_string"), "<__media__> Describe this image");
        EXPECT_EQ(body.at("content").at("multimodal_data"), nlohmann::json::array({ "AA==" }));
        EXPECT_EQ(body.at("embd_normalize"), 2);
        EXPECT_FALSE(body.contains("input"));
        return hermit::public_api::HttpResponseData{ 200, R"({"embedding":[0.3]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, native_multimodal_executor), R"({"embedding":[0.3]})");

    cfg.llm.prompt.clear();
    cfg.llm.embedding_options.clear();
    cfg.llm.embedding_inputs = { "first", "second" };
    cfg.llm.embedding_target = "/embeddings";
    const hermit::public_api::HttpExecutor token_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json({ "first", "second" }));
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        return hermit::public_api::HttpResponseData{ 200, R"([{"index":0,"embedding":[[0.1],[0.2]]}])", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, token_executor), R"([{"index":0,"embedding":[[0.1],[0.2]]}])");
}

TEST(llm_backend_parameters, tokenizes_with_llama_cpp_options_auth_and_timeouts)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "token-host";
    cfg.backend_connection.port = "8080";
    cfg.llm.tokenize_target = "/tokenize";
    cfg.llm.prompt = "hello";
    cfg.backend_connection.api_key = "token-key";
    cfg.http_headers = R"({"X-Proxy-Token":"token-proxy"})";
    cfg.llm.tokenize_options = R"({"add_special":true,"parse_special":false,"with_pieces":true})";
    cfg.timeout_connect = 4;
    cfg.timeout_request = 12;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/tokenize");
        EXPECT_EQ(request.options.authorization, "Bearer token-key");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 4 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 12 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("content"), "hello");
        EXPECT_TRUE(body.at("add_special"));
        EXPECT_FALSE(body.at("parse_special"));
        EXPECT_TRUE(body.at("with_pieces"));
        return hermit::public_api::HttpResponseData{ 200, R"({"tokens":[1,2]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Tokenize(cfg, executor), R"({"tokens":[1,2]})");
}

