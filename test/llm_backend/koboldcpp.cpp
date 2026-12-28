#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <ios>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <thread>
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

TEST(llm_backend_parameters, lists_koboldcpp_native_and_openai_compatible_speakers)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"speakers"})";

    for (const std::pair<std::string, std::string> route_response : {
        std::pair{ std::string{ "/api/extra/speakers_list" }, std::string{ R"(["kobo","cheery"])" } },
        std::pair{ std::string{ "/v1/audio/voices" }, std::string{ R"({"status":"ok","voices":["kobo","cheery"]})" } },
        std::pair{ std::string{ "/audio/voices" }, std::string{ R"({"status":"ok","voices":[]})" } },
        std::pair{ std::string{ "/speakers_list" }, std::string{ R"(["speaker.wav","custom.mp3"])" } },
        std::pair{ std::string{ "/speakers" }, std::string{ R"([{"name":"kobo","voice_id":"kobo"}])" } } })
    {
        cfg.llm.api_path = route_response.first;
        const hermit::public_api::HttpExecutor executor{ [&route_response](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, route_response.first);
            EXPECT_TRUE(request.body.empty());
            EXPECT_FALSE(request.options.authorization.has_value());
            EXPECT_EQ(request.headers.count("X-Proxy-Token"), 1U);
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "speakers");
            return hermit::public_api::HttpResponseData{ 200, route_response.second, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::ListKcSpeakers(cfg, executor), route_response.second);
    }

    cfg.llm.api_path = "/v1/audio/voices";
    for (const std::string invalid_body : { R"({"status":"ok","voices":"kobo"})",
        R"({"status":"error","voices":[]})", R"({"voices":[]})", R"({"status":"ok","voices":[1]})",
        R"({"status":"error","status":"ok","voices":[]})" })
    {
        const hermit::public_api::HttpExecutor executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcSpeakers(cfg, executor), hermit::CommandLineException);
    }

    cfg.llm.api_path = "/speakers";
    for (const std::string invalid_body : { R"({})", R"(["kobo"])" })
    {
        const hermit::public_api::HttpExecutor executor{ [&invalid_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcSpeakers(cfg, executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, creates_koboldcpp_native_tts_with_schema_and_binary_response_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.api_path = "/api/extra/tts";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "configured-password";
    cfg.http_headers = R"({"X-Proxy-Token":"native-tts"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const std::string expected_audio{ "audio\0bytes", 11 };

    for (const std::pair<std::string, std::string> format_body : {
        std::pair{ std::string{ "wav" }, std::string{ R"({"input":"Hello","voice":"default","speaker_wav":"speaker.wav","speaker_json":"{\"speaker\":\"custom\"}","instructions":"Speak warmly","language":"en","reference_text":"Hello there","seed":42})" } },
        std::pair{ std::string{ "mp3" }, std::string{ R"({"input":"Hello","voice":"default","language":"en","use_mp3":true})" } } })
    {
        cfg.llm.api_options = format_body.second;
        const hermit::public_api::HttpExecutor executor{ [&format_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, "/api/extra/tts");
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer configured-password");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "native-tts");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(format_body.second));
            const bool is_mp3{ format_body.first == "mp3" };
            const std::string content_type{ is_mp3 ? "Audio/MPEG; codec=mp3" : "Audio/Wav; codec=pcm" };
            return hermit::public_api::HttpResponseData{ 200, std::string{ "audio\0bytes", 11 }, content_type, true };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::CreateKcTts(cfg, executor) };
        EXPECT_EQ(response.body, expected_audio);
        EXPECT_TRUE(response.is_binary);
    }

    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid KoboldCpp native TTS request reached the HTTP executor";
        return hermit::public_api::HttpResponseData{ 200, "audio", "audio/wav", true };
    } };
    for (const std::string invalid_body : {
             R"({})", R"({"input":""})", R"({"input":42})",
             R"({"input":"Hello","voice":42})", R"({"input":"Hello","use_mp3":"true"})",
             R"({"input":"Hello","seed":1.5})", R"({"input":"Hello","reference_text":42})" })
    {
        cfg.llm.api_options = invalid_body;
        EXPECT_THROW(hermit::llm::CreateKcTts(cfg, unused_executor), hermit::CommandLineException) << invalid_body;
    }

    cfg.llm.api_options = R"({"input":"Hello","response_format":"wav"})";
    for (const hermit::public_api::HttpResponseData invalid_response : {
        hermit::public_api::HttpResponseData{ 200, "audio", "audio/mpeg", true },
        hermit::public_api::HttpResponseData{ 200, "", "audio/wav", true },
        hermit::public_api::HttpResponseData{ 200, "audio", "audio/wav", false } })
    {
        const hermit::public_api::HttpExecutor executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return invalid_response;
        } };
        EXPECT_THROW(hermit::llm::CreateKcTts(cfg, executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, creates_koboldcpp_xtts_audio_with_public_route_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_path = "/tts_to_audio";
    cfg.backend_connection.api_key = "configured-password";
    cfg.http_headers = R"({"X-Proxy-Token":"tts"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;

    for (const std::pair<std::string, std::string> format_body : {
        std::pair{ std::string{ "wav" }, std::string{ R"({"text":"Hello","speaker_wav":"kobo","language":"en"})" } },
        std::pair{ std::string{ "mp3" }, std::string{ R"({"text":"Hello","speaker_wav":"kobo","language":"en","response_format":"mp3"})" } } })
    {
        cfg.llm.api_options = format_body.second;
        const hermit::public_api::HttpExecutor executor{ [&format_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, "/tts_to_audio");
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "tts");
            EXPECT_EQ(nlohmann::json::parse(request.body).at("text"), "Hello");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_FALSE(request.options.authorization.has_value());
            const std::string content_type{ format_body.first == "mp3" ? "audio/mpeg" : "audio/wav" };
            return hermit::public_api::HttpResponseData{ 200, "audio-data", content_type, true };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::CreateKcTts(cfg, executor) };
        EXPECT_EQ(response.body, "audio-data");
        EXPECT_TRUE(response.is_binary);
    }

    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "WAVE", "audio/wav", true };
    } };
    for (const std::string invalid_body : { R"({"input":"Hello"})", R"({"text":""})",
        R"({"text":"Hello","speaker_wav":1})", R"({"text":"Hello","response_format":"pcm"})",
        R"({"text":"Hello","speaker_json":"{}"})" })
    {
        cfg.llm.api_options = invalid_body;
        EXPECT_THROW(hermit::llm::CreateKcTts(cfg, executor), hermit::CommandLineException) << invalid_body;
    }

    cfg.llm.api_options = R"({"text":"Hello","response_format":"mp3"})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "audio-data", "audio/wav", true };
    } };
    EXPECT_THROW(hermit::llm::CreateKcTts(cfg, invalid_response_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, creates_koboldcpp_legacy_vits_audio_with_encoded_text)
{
    hermit::Config cfg;
    cfg.llm.api_path = "/voice/vits";
    cfg.llm.api_options = R"({"text":"Hello & world"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        const boost::urls::url_view target{ request.target };
        EXPECT_EQ(target.path(), "/voice/vits");
        const auto value{ target.params().find("text") };
        EXPECT_NE(value, target.params().end());
        if (value != target.params().end()) EXPECT_EQ((*value).value, "Hello & world");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, "RIFFaudioWAVE", "audio/wav", true };
    } };
    EXPECT_EQ(hermit::llm::CreateKcTts(cfg, executor).body, "RIFFaudioWAVE");
    for (const std::string invalid : { R"({})", R"({"text":""})", R"({"text":1})", R"({"text":"hi","voice":"a"})" })
    {
        cfg.llm.api_options = invalid;
        EXPECT_THROW(hermit::llm::CreateKcTts(cfg, executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, creates_koboldcpp_openai_compatible_speech)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "kobold-password";
    cfg.http_headers = R"({"X-Proxy-Token":"tts"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;

    for (const auto& [path, response_format] : std::vector<std::pair<std::string, std::string>>{
        { "/v1/audio/speech", "wav" }, { "/audio/speech", "mp3" } })
    {
        cfg.llm.api_path = path;
        cfg.llm.api_options = R"({"input":"Hello","voice":"alloy","response_format":"wav"})";
        if (response_format == "mp3") cfg.llm.api_options = R"({"input":"Hello","voice":"alloy","response_format":"mp3"})";
        const hermit::public_api::HttpExecutor executor{ [&path, &response_format](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "tts");
            EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at("input"), "Hello");
            EXPECT_EQ(body.at("voice"), "alloy");
            EXPECT_EQ(body.at("response_format"), response_format);
            return hermit::public_api::HttpResponseData{ 200, "audio-data",
                response_format == "mp3" ? "audio/mpeg" : "audio/wav", true };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::CreateKcTts(cfg, executor) };
        EXPECT_EQ(response.body, "audio-data");
        EXPECT_TRUE(response.is_binary);
    }

    cfg.llm.api_path = "/v1/audio/speech";
    cfg.llm.api_options = R"({"input":"Hello","response_format":"opus"})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid speech options must not execute an HTTP request";
        return hermit::public_api::HttpResponseData{};
    } };
    EXPECT_THROW(hermit::llm::CreateKcTts(cfg, unused_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, transcribes_koboldcpp_audio_with_typed_route_aliases)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "kobold-password";
    cfg.llm.audio_file = "speech.wav";
    cfg.llm.api_options = R"({"language":"ja","prompt":"names"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const std::string audio_data{ "RIFF\0WAVE\x01\x02", 12 };
    const hermit::filesystem::FileReader reader{ [&audio_data](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "speech.wav" });
        EXPECT_EQ(mode, std::ios::binary);
        return audio_data;
    } };

    for (const std::string& path : std::vector<std::string>{
        "/api/extra/transcribe", "/v1/audio/transcriptions", "/audio/transcriptions" })
    {
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor executor{ [&audio_data, &path](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, path);
            EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary="));
            EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            EXPECT_NE(request.body.find("name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n"), std::string::npos);
            EXPECT_NE(request.body.find(audio_data), std::string::npos);
            EXPECT_NE(request.body.find("name=\"language\"\r\n\r\nja\r\n"), std::string::npos);
            EXPECT_NE(request.body.find("name=\"prompt\"\r\n\r\nnames\r\n"), std::string::npos);
            return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized","words":[]})", "application/json" };
        } };
        EXPECT_EQ(hermit::llm::TranscribeKcAudio(cfg, executor, reader), R"({"text":"recognized","words":[]})");
    }

    cfg.llm.api_path = "/api/extra/transcribe";
    cfg.llm.audio_file.clear();
    cfg.llm.api_options = R"({"audio_data":"data:audio/wav;base64,UklGRg==","language":"ja","langcode":"ja","prompt":"names","suppress_non_speech":true})";
    const hermit::public_api::HttpExecutor json_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/transcribe");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("audio_data"), "data:audio/wav;base64,UklGRg==");
        EXPECT_EQ(body.at("language"), "ja");
        EXPECT_EQ(body.at("langcode"), "ja");
        EXPECT_TRUE(body.at("suppress_non_speech").get<bool>());
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"recognized from JSON"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::TranscribeKcAudio(cfg, json_executor, reader), R"({"text":"recognized from JSON"})");

    cfg.llm.audio_file = "speech.wav";
    cfg.llm.api_options = R"({"audio_data":"UklGRg=="})";
    EXPECT_THROW(hermit::llm::TranscribeKcAudio(cfg, json_executor, reader), hermit::CommandLineException);
    cfg.llm.api_options = R"({"language":"ja","prompt":"names"})";

    cfg.llm.api_path = "/v1/audio/transcriptions";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"text":false})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::TranscribeKcAudio(cfg, invalid_response_executor, reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, covers_koboldcpp_music_prepare_generate_and_transcribe)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "kobold-password";
    cfg.http_headers = R"({"X-Proxy-Token":"music-api"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;

    cfg.llm.api_options = R"({"caption":"calm piano","duration":30})";
    const hermit::public_api::HttpExecutor prepare_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/extra/music/prepare");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "music-api");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("caption"), "calm piano");
        return hermit::public_api::HttpResponseData{ 200, R"({"plan":"generated-plan"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::PrepareKcMusic(cfg, prepare_executor), R"({"plan":"generated-plan"})");
    const hermit::public_api::HttpExecutor invalid_plan{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"seed":"wrong"})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::PrepareKcMusic(cfg, invalid_plan), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor unused{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Duplicate music fields must be rejected before transport";
        return hermit::public_api::HttpResponseData{};
    } };
    for (const std::string& options : {
        R"({"bpm":"120"})", R"({"seed":1.5})", R"({"semantic_prefix":[1,"2"]})",
        R"({"musicfamily":"other"})", R"({"cot":"other"})", R"({"rewrite_caption":1})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::PrepareKcMusic(cfg, unused), hermit::CommandLineException);
        EXPECT_THROW(hermit::llm::GenerateKcMusic(cfg, unused, {}), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"inference_steps":1.5})";
    EXPECT_THROW(hermit::llm::PrepareKcMusic(cfg, unused), hermit::CommandLineException);
    cfg.llm.api_options = R"({"plan":"first","p\u006can":"second"})";
    EXPECT_THROW(hermit::llm::GenerateKcMusic(cfg, unused, {}), hermit::CommandLineException);
    const hermit::filesystem::FileReader duplicate_file{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ R"({"plan":"first","plan":"second"})" };
    } };
    cfg.llm.api_options.clear();
    cfg.llm.api_body_file = "plan.json";
    EXPECT_THROW(hermit::llm::GenerateKcMusic(cfg, unused, duplicate_file), hermit::CommandLineException);
    cfg.llm.api_body_file.clear();

    for (const std::pair<std::string, std::string> format_body : {
        std::pair{ std::string{ "wav" }, std::string{ R"({"plan":"generated-plan"})" } },
        std::pair{ std::string{ "mp3" }, std::string{ R"({"plan":"generated-plan","response_format":"mp3"})" } } })
    {
        cfg.llm.api_options = format_body.second;
        const hermit::public_api::HttpExecutor generate_executor{ [&format_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/api/extra/music/generate");
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "music-api");
            EXPECT_EQ(nlohmann::json::parse(request.body).at("plan"), "generated-plan");
            const std::string content_type{ format_body.first == "mp3" ? "audio/mpeg" : "audio/wav" };
            return hermit::public_api::HttpResponseData{ 200,
                format_body.first == "mp3" ? "ID3audio-data" : "RIFFxxxxWAVEaudio-data", content_type, true };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::GenerateKcMusic(cfg, generate_executor, {}) };
        EXPECT_EQ(response.body, format_body.first == "mp3" ? "ID3audio-data" : "RIFFxxxxWAVEaudio-data");
        EXPECT_TRUE(response.is_binary);
    }

    for (const auto& invalid : {
        hermit::public_api::HttpResponseData{ 200, "not audio", "audio/wav", true },
        hermit::public_api::HttpResponseData{ 200, "RIFFxxxxWAVEdata", "audio/mpeg", true },
        hermit::public_api::HttpResponseData{ 200, "RIFFxxxxWAVEdata", "audio/wav", false } })
    {
        cfg.llm.api_options = R"({"plan":"generated-plan"})";
        const hermit::public_api::HttpExecutor executor{ [&invalid](const auto&) { return invalid; } };
        EXPECT_THROW(hermit::llm::GenerateKcMusic(cfg, executor, {}), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"plan":"generated-plan","response_format":"mp3"})";
    const hermit::public_api::HttpExecutor invalid_mp3{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, "not audio", "audio/mpeg", true }; } };
    EXPECT_THROW(hermit::llm::GenerateKcMusic(cfg, invalid_mp3, {}), hermit::CommandLineException);

    cfg.llm.audio_file = "track.wav";
    cfg.llm.api_options = R"({"language":"en","prompt":"recognize notes"})";
    const std::string audio_data{ "wav-data" };
    const hermit::filesystem::FileReader reader{ [&audio_data](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path, std::filesystem::path{ "track.wav" });
        EXPECT_EQ(mode, std::ios::binary);
        return audio_data;
    } };
    const hermit::public_api::HttpExecutor transcribe_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/music/transcribe");
        EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary="));
        EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "music-api");
        EXPECT_NE(request.body.find("name=\"file\"; filename=\"track.wav\""), std::string::npos);
        EXPECT_NE(request.body.find("name=\"language\"\r\n\r\nen\r\n"), std::string::npos);
        EXPECT_NE(request.body.find("name=\"prompt\"\r\n\r\nrecognize notes\r\n"), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"text":"recognized","abc":"C D E"})", "application/json" };
    } };
    const nlohmann::json transcription = nlohmann::json::parse(
        hermit::llm::TranscribeKcMusic(cfg, transcribe_executor, reader));
    EXPECT_EQ(transcription.at("text"), "recognized");
    EXPECT_EQ(transcription.at("abc"), "C D E");

    cfg.llm.audio_file.clear();
    cfg.llm.api_options = R"({"audio_data":"data:audio/wav;base64,d2F2LWRhdGE=","langcode":"en","suppress_non_speech":false})";
    const hermit::public_api::HttpExecutor json_transcribe_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/extra/music/transcribe");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer kobold-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "music-api");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("audio_data"), "data:audio/wav;base64,d2F2LWRhdGE=");
        EXPECT_EQ(body.at("langcode"), "en");
        EXPECT_FALSE(body.at("suppress_non_speech").get<bool>());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"text":"recognized from JSON","abc":"F G A"})", "application/json" };
    } };
    const nlohmann::json json_transcription = nlohmann::json::parse(
        hermit::llm::TranscribeKcMusic(cfg, json_transcribe_executor, reader));
    EXPECT_EQ(json_transcription.at("text"), "recognized from JSON");
    EXPECT_EQ(json_transcription.at("abc"), "F G A");
}

TEST(llm_backend_parameters, queries_koboldcpp_model_configuration_and_version)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "secret";
    cfg.http_headers = R"({"X-Proxy-Token":"model-info"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::vector<std::pair<std::string, std::string>> actions{
        { "info", "/api/extra/version" }, { "model", "/api/v1/model" },
        { "max-length", "/api/v1/config/max_length" },
        { "max-context-length", "/api/v1/config/max_context_length" },
        { "soft-prompt", "/api/v1/config/soft_prompt" }, { "soft-prompts-list", "/api/v1/config/soft_prompts_list" },
        { "version", "/api/v1/info/version" }, { "true-max-context-length", "/api/extra/true_max_context_length" },
        { "performance", "/api/extra/perf" }, { "preloadstory", "/api/extra/preloadstory" }
    };
    for (const auto& [action, target] : actions)
    {
        cfg.llm.model_action = action;
        const hermit::public_api::HttpExecutor executor{ [&action, &target](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, target);
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "model-info");
            EXPECT_TRUE(request.body.empty());
            if (action == "model") EXPECT_EQ(request.options.authorization, "Bearer secret");
            else EXPECT_FALSE(request.options.authorization.has_value());
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            return hermit::public_api::HttpResponseData{ 200, R"({"ok":true})", "application/json" };
        } };
        EXPECT_EQ(hermit::llm::GetKcInfo(cfg, executor), R"({"ok":true})");
    }
    cfg.llm.model_action = "unknown";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid KoboldCpp info action must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::GetKcInfo(cfg, unused_executor), hermit::CommandLineException);

    cfg.backend_connection.api_key.clear();
    cfg.llm.model_action = "model";
    const hermit::public_api::HttpExecutor protected_model_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/v1/model");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"result":"koboldcpp/protected-model"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetKcInfo(cfg, protected_model_executor), R"({"result":"koboldcpp/protected-model"})");

    cfg.llm.model_action = "max-length";
    const hermit::public_api::HttpExecutor public_config_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/v1/config/max_length");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"value":80})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetKcInfo(cfg, public_config_executor), R"({"value":80})");
}

TEST(llm_backend_parameters, reads_and_validates_koboldcpp_server_context_length)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"context-length"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const hermit::public_api::HttpExecutor valid_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/v1/config/max_context_length");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "context-length");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        return hermit::public_api::HttpResponseData{ 200, R"({"value":12288})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetKcMaxContextLength(cfg, valid_executor), 12288);

    for (const std::string body : { R"({})", R"({"value":"12288"})", R"({"value":0})",
        R"({"value":7})", R"({"value":2147483648})", "not-json" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::GetKcMaxContextLength(cfg, invalid_executor), hermit::CommandLineException) << body;
    }
    const hermit::public_api::HttpExecutor failed_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "unavailable", "text/plain" };
    } };
    EXPECT_THROW(hermit::llm::GetKcMaxContextLength(cfg, failed_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, sends_koboldcpp_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "kobold-token";
    cfg.llm.api_options = R"({"model":"test-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer kobold-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"msg_kobold_1","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"test-model","stop_reason":"end_turn"})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::CreateAnthropicMessages(cfg, executor));
    EXPECT_EQ(response.at("id"), "msg_kobold_1");
}

TEST(llm_backend_parameters, streams_koboldcpp_anthropic_messages_with_bearer_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.api_key = "kobold-token";
    cfg.llm.api_options = R"({"model":"test-model","max_tokens":10,"messages":[{"role":"user","content":"hello"}],"stream":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "streaming must use stream executor";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    std::string received;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/messages");
        EXPECT_EQ(request.options.authorization, "Bearer kobold-token");
        EXPECT_FALSE(request.headers.contains("x-api-key"));
        const std::string event{
            "event: message_start\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"model\":\"m\",\"content\":[],\"stop_reason\":null,\"stop_sequence\":null,\"usage\":{\"input_tokens\":1,\"output_tokens\":0}}}\n\n"
            "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\",\"stop_sequence\":null},\"usage\":{\"output_tokens\":1}}\n\n"
            "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n" };
        EXPECT_TRUE(handler(event));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_TRUE(hermit::llm::CreateAnthropicMessages(cfg, unused_executor, stream_executor, handler).empty());
    EXPECT_NE(received.find("event: message_stop"), std::string::npos);
}

TEST(llm_backend_parameters, checks_koboldcpp_ping_status)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"health"})";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/ping");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "health");
        EXPECT_FALSE(request.headers.contains("Authorization"));
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        return hermit::public_api::HttpResponseData{ 200, "pong" };
    } };
    EXPECT_EQ(hermit::llm::CheckKcHealth(cfg, executor), "pong");

    const hermit::public_api::HttpExecutor unavailable_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "not ready" };
    } };
    EXPECT_THROW(hermit::llm::CheckKcHealth(cfg, unavailable_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, gets_koboldcpp_server_properties_without_password_auth)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "must-not-be-sent";
    cfg.http_headers = R"({"X-Proxy-Token":"properties-token"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 9;
    const std::string properties_body{ R"({"n_ctx":8192,"chat_template":"template","vision":true,"audio":false})" };
    const hermit::public_api::HttpExecutor executor{ [&properties_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/props");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "properties-token");
        return hermit::public_api::HttpResponseData{ 200, properties_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::GetKcProperties(cfg, executor), properties_body);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "[]", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetKcProperties(cfg, invalid_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor invalid_json_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not-json", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetKcProperties(cfg, invalid_json_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, generates_koboldcpp_png_and_validates_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_options = R"({"model":"kcpp","prompt":"blue square","n":4,"size":"512x512","response_format":"b64_json"})";
    cfg.http_headers = R"({"x-proxy-token":"secret"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/generations");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.size(), 1U);
        EXPECT_TRUE(request.headers.contains("x-proxy-token"));
        if (request.headers.contains("x-proxy-token")) EXPECT_EQ(request.headers.at("x-proxy-token"), "secret");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), "blue square");
        EXPECT_EQ(body.at("n"), 4);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1730000000,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData image{ hermit::llm::CreateKcImageGeneration(cfg, executor) };
    EXPECT_EQ(image.content_type, "image/png");
    EXPECT_TRUE(image.is_binary);
    const std::string expected_png{ "\x89PNG\r\n\x1a\n", 8 };
    EXPECT_EQ(image.body, expected_png);

    cfg.llm.api_path = "/images/generations";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/images/generations");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1730000000,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateKcImageGeneration(cfg, alias_executor));

    cfg.llm.api_path = "/sdapi/v1/txt2img";
    cfg.llm.api_options = R"({"prompt":"blue square","width":512,"steps":20,"custom_extension":true})";
    const hermit::public_api::HttpExecutor a1111_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/sdapi/v1/txt2img");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("x-proxy-token"), "secret");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), "blue square");
        EXPECT_EQ(body.at("custom_extension"), true);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":["iVBORw0KGgo="],"parameters":{},"info":"{}","animated":false,"extra_data":"","final_frame":""})",
            "application/json" };
    } };
    const hermit::public_api::HttpResponseData a1111_image{ hermit::llm::CreateKcImageGeneration(cfg, a1111_executor) };
    EXPECT_EQ(a1111_image.content_type, "image/png");
    EXPECT_TRUE(a1111_image.is_binary);

    const hermit::public_api::HttpExecutor animated_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":["iVBORw0KGgo="],"parameters":{},"info":"{}","animated":true,"extra_data":"video","final_frame":"iVBORw0KGgo="})",
            "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateKcImageGeneration(cfg, animated_executor), hermit::CommandLineException);

    cfg.llm.api_path.clear();
    for (const std::string& options : { "{}", R"({"prompt":""})", R"({"prompt":"ok","response_format":"url"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::CreateKcImageGeneration(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"prompt":"blue square"})";
    for (const std::string& response_body : { R"({"data":[]})", R"({"created":0,"data":[{}]})",
        R"({"created":0,"data":[{"b64_json":"aW1hZ2U="}]})",
        R"({"created":0,"data":[{"b64_json":"aW1hZ2U="},{"b64_json":"aW1hZ2U="}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateKcImageGeneration(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, edits_koboldcpp_images_with_openai_multipart_contract)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.image_file = "input.png";
    cfg.llm.image_files = { "reference.jpg" };
    cfg.llm.image_mask_file = "mask.png";
    cfg.llm.api_options = R"({"prompt":"make it blue","model":"kcpp","size":"512x512","response_format":"b64_json"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    std::vector<std::string> read_paths;
    const hermit::filesystem::FileReader reader{ [&read_paths](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        read_paths.push_back(path.filename().string());
        return path.filename() == "input.png" ? "input-image"
            : path.filename() == "reference.jpg" ? "reference-image" : "mask-image";
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/edits");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary=HermitBoundary"));
        const std::string boundary{ request.content_type.substr(request.content_type.find("boundary=") + 9U) };
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"image\"; filename=\"image.jpg\""));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"mask\"; filename=\"image.png\""));
        EXPECT_THAT(request.body, testing::HasSubstr("Content-Type: image/jpeg\r\n\r\nreference-image"));
        EXPECT_THAT(request.body, testing::HasSubstr("\r\n\r\ninput-image\r\n"));
        EXPECT_THAT(request.body, testing::HasSubstr("\r\n\r\nmask-image\r\n"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"prompt\"\r\n\r\nmake it blue\r\n"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"model\"\r\n\r\nkcpp\r\n"));
        EXPECT_THAT(request.body, testing::EndsWith("--" + boundary + "--\r\n"));
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1730000000,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData image{ hermit::llm::EditKcImage(cfg, executor, reader) };
    EXPECT_EQ(image.content_type, "image/png");
    EXPECT_TRUE(image.is_binary);
    const std::string expected_png{ "\x89PNG\r\n\x1a\n", 8 };
    EXPECT_EQ(image.body, expected_png);
    EXPECT_EQ(read_paths, (std::vector<std::string>{ "input.png", "reference.jpg", "mask.png" }));

    cfg.llm.api_path = "/sdapi/v1/img2img";
    cfg.llm.api_options = R"({"prompt":"make it blue","denoising_strength":0.6,"extension_field":{"enabled":true}})";
    const hermit::public_api::HttpExecutor a1111_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/sdapi/v1/img2img");
        EXPECT_EQ(request.content_type, "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), "make it blue");
        EXPECT_EQ(body.at("denoising_strength"), 0.6);
        EXPECT_EQ(body.at("extension_field").at("enabled"), true);
        EXPECT_EQ(body.at("init_images"), nlohmann::json::array({ "aW5wdXQtaW1hZ2U=", "cmVmZXJlbmNlLWltYWdl" }));
        EXPECT_EQ(body.at("mask"), "bWFzay1pbWFnZQ==");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":["iVBORw0KGgo="],"parameters":{},"info":"{}","animated":false,"extra_data":"","final_frame":""})",
            "application/json" };
    } };
    const hermit::public_api::HttpResponseData a1111_image{ hermit::llm::EditKcImage(cfg, a1111_executor, reader) };
    EXPECT_EQ(a1111_image.content_type, "image/png");
    EXPECT_EQ(read_paths, (std::vector<std::string>{ "input.png", "reference.jpg", "mask.png", "input.png", "reference.jpg", "mask.png" }));

    cfg.llm.api_options = R"({"prompt":"edit","init_images":["already-base64"]})";
    EXPECT_THROW(hermit::llm::EditKcImage(cfg, a1111_executor, reader), hermit::CommandLineException);
    cfg.llm.api_options = R"({"prompt":"edit"})";

    cfg.llm.api_path = "/images/edits";
    cfg.http_headers = R"({"x-request-id":"edit-1"})";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/images/edits");
        const auto request_id{ std::find_if(request.headers.begin(), request.headers.end(), [](const auto& header)
        {
            return header.first == "x-request-id";
        }) };
        EXPECT_NE(request_id, request.headers.end());
        EXPECT_EQ(request_id->second, "edit-1");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"created":1730000000,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::EditKcImage(cfg, alias_executor, reader));

    cfg.http_headers.clear();
    for (const std::string& options : { "{}", R"({"prompt":""})", R"({"prompt":"ok","response_format":"url"})",
        R"({"prompt":"ok","image":"not-a-file"})", R"({"prompt":"ok","mask":"not-a-file"})" })
    {
        cfg.llm.api_options = options;
        EXPECT_THROW(hermit::llm::EditKcImage(cfg, executor, reader), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"prompt":"edit"})";
    cfg.llm.image_files.clear();
    cfg.llm.image_file.clear();
    EXPECT_THROW(hermit::llm::EditKcImage(cfg, executor, reader), hermit::CommandLineException);
    cfg.llm.image_file = "input.png";
    cfg.llm.image_mask_file.clear();
    cfg.llm.api_options = R"({"prompt":"edit"})";
    const hermit::filesystem::FileReader absent_reader{};
    EXPECT_THROW(hermit::llm::EditKcImage(cfg, executor, absent_reader), std::invalid_argument);
}

TEST(llm_backend_parameters, interrogates_koboldcpp_images)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"image-proxy"})";
    cfg.llm.image_file = "input.png";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    std::vector<std::string> read_paths;
    const hermit::filesystem::FileReader reader{ [&read_paths](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        read_paths.push_back(path.filename().string());
        return std::string{ "image-bytes" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/sdapi/v1/interrogate");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "image-proxy");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("image"), "aW1hZ2UtYnl0ZXM=");
        EXPECT_EQ(body.at("model"), "clip");
        return hermit::public_api::HttpResponseData{ 200, R"({"caption":"A small blue square."})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::InterrogateKcImage(cfg, executor, reader), "A small blue square.");
    EXPECT_EQ(read_paths, (std::vector<std::string>{ "input.png" }));

    cfg.llm.api_options = R"({"model":"deepdanbooru"})";
    const hermit::public_api::HttpExecutor null_caption_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "deepdanbooru");
        return hermit::public_api::HttpResponseData{ 200, R"({"caption":null})", "application/json" };
    } };
    EXPECT_TRUE(hermit::llm::InterrogateKcImage(cfg, null_caption_executor, reader).empty());

    for (const std::string& response_body : { "{}", R"({"caption":1})" })
    {
        const hermit::public_api::HttpExecutor invalid_response_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::InterrogateKcImage(cfg, invalid_response_executor, reader), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"model":"unknown"})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid interrogation model must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::InterrogateKcImage(cfg, unused_executor, reader), hermit::CommandLineException);
    cfg.llm.api_options = "{}";
    cfg.llm.image_files = { "second.png" };
    EXPECT_THROW(hermit::llm::InterrogateKcImage(cfg, unused_executor, reader), hermit::CommandLineException);
    cfg.llm.image_files.clear();
    const hermit::filesystem::FileReader empty_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{};
    } };
    EXPECT_THROW(hermit::llm::InterrogateKcImage(cfg, unused_executor, empty_reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::InterrogateKcImage(cfg, {}, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, upscales_single_koboldcpp_images)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"upscale-proxy"})";
    cfg.llm.image_file = "input.png";
    cfg.llm.api_options = R"({"upscaler_1":"Lanczos","upscaling_resize":2})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        EXPECT_EQ(path.filename(), "input.png");
        return std::string{ "source-image" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/sdapi/v1/upscale");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "upscale-proxy");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("image"), "c291cmNlLWltYWdl");
        EXPECT_EQ(body.at("upscaler_1"), "Lanczos");
        EXPECT_EQ(body.at("upscaling_resize"), 2);
        EXPECT_EQ(body.at("show_extras_results"), true);
        return hermit::public_api::HttpResponseData{ 200,
            R"({"image":"iVBORw0KGgo=","html_info":"upscaled"})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData png{ hermit::llm::UpscaleKcImage(cfg, executor, reader) };
    EXPECT_EQ(png.content_type, "image/png");
    EXPECT_TRUE(png.is_binary);
    const std::string expected_png{ "\x89PNG\r\n\x1a\n", 8 };
    EXPECT_EQ(png.body, expected_png);

    cfg.llm.api_path = "/sdapi/v1/extra-single-image";
    const hermit::public_api::HttpExecutor alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/sdapi/v1/extra-single-image");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"image":"/9j/","html_info":"upscaled"})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData jpeg{ hermit::llm::UpscaleKcImage(cfg, alias_executor, reader) };
    EXPECT_EQ(jpeg.content_type, "image/jpeg");
    EXPECT_TRUE(jpeg.is_binary);
    const std::string expected_jpeg{ "\xff\xd8\xff", 3 };
    EXPECT_EQ(jpeg.body, expected_jpeg);

    for (const std::string& response_body : { "{}", R"({"image":"not-base64","html_info":"x"})",
        R"({"image":"eHl6","html_info":"x"})", R"({"image":"iVBORw0KGgo=","html_info":false})" })
    {
        const hermit::public_api::HttpExecutor invalid_response_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::UpscaleKcImage(cfg, invalid_response_executor, reader), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"upscaler_1":"Lanczos","upscaling_resize":0})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid upscale options must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::UpscaleKcImage(cfg, unused_executor, reader), hermit::CommandLineException);
    cfg.llm.api_options = R"({"upscaler_1":"Lanczos","upscaling_resize":2})";
    cfg.llm.image_files = { "second.png" };
    EXPECT_THROW(hermit::llm::UpscaleKcImage(cfg, unused_executor, reader), hermit::CommandLineException);
    cfg.llm.image_files.clear();
    const hermit::filesystem::FileReader empty_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{};
    } };
    EXPECT_THROW(hermit::llm::UpscaleKcImage(cfg, unused_executor, empty_reader), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::UpscaleKcImage(cfg, {}, reader), std::invalid_argument);
}

TEST(llm_backend_parameters, upscales_koboldcpp_images_in_a_batch)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.image_file = "first.png";
    cfg.llm.image_files = { "second.jpg" };
    cfg.llm.output_file = "upscaled";
    cfg.llm.api_options = R"({"upscaler_1":"Lanczos","upscaling_resize":2})";
    cfg.http_headers = R"({"X-Proxy-Token":"proxy-token"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;

    std::vector<std::string> read_paths;
    const hermit::filesystem::FileReader reader{ [&read_paths](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        read_paths.push_back(path.filename().string());
        if (path.filename() == "first.png") return std::string{ "first-image" };
        if (path.filename() == "second.jpg") return std::string{ "second-image" };
        ADD_FAILURE() << "unexpected image file: " << path.string();
        return std::string{};
    } };

    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/sdapi/v1/extra-batch-images");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "proxy-token");

        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("imageList").size(), 2U);
        EXPECT_EQ(body.at("imageList").at(0), nlohmann::json::object({ { "name", "first.png" }, { "data", "Zmlyc3QtaW1hZ2U=" } }));
        EXPECT_EQ(body.at("imageList").at(1), nlohmann::json::object({ { "name", "second.jpg" }, { "data", "c2Vjb25kLWltYWdl" } }));
        EXPECT_EQ(body.at("upscaler_1"), "Lanczos");
        EXPECT_EQ(body.at("upscaling_resize"), 2);
        EXPECT_EQ(body.at("show_extras_results"), true);

        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":["iVBORw0KGgo=","/9j/"],"html_info":"upscaled"})", "application/json" };
    } };

    const std::vector<hermit::public_api::HttpResponseData> images{ hermit::llm::UpscaleKcImagesBatch(cfg, executor, reader) };
    ASSERT_EQ(images.size(), 2U);
    EXPECT_EQ(images[0].content_type, "image/png");
    EXPECT_TRUE(images[0].is_binary);
    const std::string expected_png{ "\x89PNG\r\n\x1a\n", 8 };
    EXPECT_EQ(images[0].body, expected_png);
    EXPECT_EQ(images[1].content_type, "image/jpeg");
    EXPECT_TRUE(images[1].is_binary);
    const std::string expected_jpeg{ "\xff\xd8\xff", 3 };
    EXPECT_EQ(images[1].body, expected_jpeg);
    EXPECT_EQ(read_paths, (std::vector<std::string>{ "first.png", "second.jpg" }));

    for (const std::string& response_body : {
        R"({"images":["iVBORw0KGgo="],"html_info":"upscaled"})",
        R"({"images":["iVBORw0KGgo=","/9j/"],"html_info":false})",
        R"({"images":["iVBORw0KGgo=","not-base64!"],"html_info":"upscaled"})",
        R"({"images":["iVBORw0KGgo=","eHl6"],"html_info":"upscaled"})"
    })
    {
        const hermit::public_api::HttpExecutor invalid_response_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::UpscaleKcImagesBatch(cfg, invalid_response_executor, reader), hermit::CommandLineException);
    }

    cfg.llm.image_files.clear();
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid batch input must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::UpscaleKcImagesBatch(cfg, unused_executor, reader), hermit::CommandLineException);

    cfg.llm.image_files = { "second.jpg" };
    cfg.llm.image_mask_file = "mask.png";
    EXPECT_THROW(hermit::llm::UpscaleKcImagesBatch(cfg, unused_executor, reader), hermit::CommandLineException);
    cfg.llm.image_mask_file.clear();
    cfg.llm.api_options = R"({"image":"caller-supplied"})";
    EXPECT_THROW(hermit::llm::UpscaleKcImagesBatch(cfg, unused_executor, reader), hermit::CommandLineException);

    cfg.llm.api_options = R"({"upscaler_1":"Lanczos"})";
    const hermit::filesystem::FileReader empty_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{};
    } };
    EXPECT_THROW(hermit::llm::UpscaleKcImagesBatch(cfg, unused_executor, empty_reader), hermit::CommandLineException);
}

TEST(llm_backend_parameters, koboldcpp_batch_preserves_large_binary_images)
{
    hermit::Config cfg;
    cfg.llm.image_file = "first.png";
    cfg.llm.image_files = { "second.png" };
    std::string image{ "\x89PNG\r\n\x1a\n", 8 };
    image.resize(4 * 1024 * 1024 + 1, '\0');
    for (std::size_t index = 8; index < image.size(); ++index)
        image[index] = static_cast<char>(index % 256);
    const std::string encoded{ hermit::string_utils::Base64Encode(image) };
    const std::string response{ nlohmann::json{ { "images", { encoded, encoded } }, { "html_info", "" } }.dump() };
    const hermit::filesystem::FileReader reader{ [](const auto&, std::ios_base::openmode) { return std::string{ "input" }; } };
    const hermit::public_api::HttpExecutor executor{ [&response](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
    } };
    const auto images{ hermit::llm::UpscaleKcImagesBatch(cfg, executor, reader) };
    ASSERT_EQ(images.size(), 2U);
    EXPECT_TRUE(images[0].body == image);
    EXPECT_TRUE(images[1].body == image);
}

TEST(llm_backend_parameters, koboldcpp_multipart_preserves_large_binary_inputs)
{
    hermit::Config cfg;
    cfg.llm.image_file = "first.png";
    cfg.llm.image_files = { "second.jpg" };
    cfg.llm.image_mask_file = "mask.png";
    cfg.llm.api_options = R"({"prompt":"edit"})";
    std::string first(4 * 1024 * 1024 + 1, '\0');
    std::string second(1024 * 1024 + 3, '\0');
    for (std::size_t index{}; index < first.size(); ++index) first[index] = static_cast<char>(index % 256);
    for (std::size_t index{}; index < second.size(); ++index) second[index] = static_cast<char>(255 - index % 256);
    const std::string mask{ "\0\xFF\0mask", 7 };
    const hermit::filesystem::FileReader reader{ [&](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        if (path.filename() == "first.png") return first;
        if (path.filename() == "second.jpg") return second;
        return mask;
    } };
    std::size_t calls{};
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++calls;
        EXPECT_NE(request.content_type.find("boundary="), std::string::npos);
        if (request.content_type.find("boundary=") == std::string::npos)
            return hermit::public_api::HttpResponseData{ 400 };
        const std::string boundary{ request.content_type.substr(request.content_type.find("boundary=") + 9) };
        const auto first_start = request.body.find("filename=\"image.png\"\r\nContent-Type: image/png\r\n\r\n");
        const auto second_start = request.body.find("filename=\"image.jpg\"\r\nContent-Type: image/jpeg\r\n\r\n");
        const auto mask_start = request.body.find("name=\"mask\"; filename=\"image.png\"\r\nContent-Type: image/png\r\n\r\n");
        EXPECT_LT(first_start, second_start);
        EXPECT_LT(second_start, mask_start);
        if (mask_start == std::string::npos)
            return hermit::public_api::HttpResponseData{ 400 };
        const auto first_data = request.body.find("\r\n\r\n", first_start) + 4;
        const auto second_data = request.body.find("\r\n\r\n", second_start) + 4;
        const auto mask_data = request.body.find("\r\n\r\n", mask_start) + 4;
        EXPECT_TRUE(request.body.compare(first_data, first.size(), first) == 0);
        EXPECT_TRUE(request.body.compare(second_data, second.size(), second) == 0);
        EXPECT_TRUE(request.body.compare(mask_data, mask.size(), mask) == 0);
        EXPECT_EQ(request.body.substr(request.body.size() - boundary.size() - 6), "--" + boundary + "--\r\n");
        // Allow the optional process-memory sampler to observe the live request and input buffers.
        if (std::getenv("HERMIT_SAMPLE_MULTIPART_MEMORY"))
            std::this_thread::sleep_for(std::chrono::milliseconds{ 50 });
        return hermit::public_api::HttpResponseData{ 200, R"({"created":1730000000,"data":[{"b64_json":"iVBORw0KGgo="}]})", "application/json" };
    } };
    const auto result{ hermit::llm::EditKcImage(cfg, executor, reader) };
    EXPECT_TRUE(result.is_binary);
    EXPECT_EQ(calls, 1U);
}

TEST(llm_backend_parameters, lists_koboldcpp_models_through_openai_compatible_endpoint)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    const std::string body{ R"({"object":"list","data":[{"id":"koboldcpp/model.gguf"}]})" };
    const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListOpenaiModels(cfg, executor), body);

    cfg.backend_connection.api_key.clear();
    const hermit::public_api::HttpExecutor public_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListOpenaiModels(cfg, public_executor), body);
}

TEST(llm_backend_parameters, omits_authentication_from_public_koboldcpp_model_list_but_keeps_custom_route_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.models_target = "/api/tags";
    cfg.backend_connection.api_key = "server-password";
    const std::string body{ R"({"models":[]})" };
    const hermit::public_api::HttpExecutor public_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/tags");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, public_executor), body);

    cfg.llm.models_target = "/api/tags?filter=loaded";
    const hermit::public_api::HttpExecutor public_query_executor{ [&body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/tags?filter=loaded");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, public_query_executor), body);

    cfg.llm.models_target = "/api/v1/model";
    const hermit::public_api::HttpExecutor custom_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/v1/model");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        return hermit::public_api::HttpResponseData{ 200, R"({"result":"protected-model"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListModels(cfg, custom_executor), R"({"result":"protected-model"})");
}

TEST(llm_backend_parameters, forwards_koboldcpp_optional_routes_with_their_json_bodies)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    struct RouteCase
    {
        std::string path;
        std::string body;
        std::string response_body;
        std::string response_content_type;
    };
    const std::vector<RouteCase> requests{
        { "/api/extra/websearch", R"({"q":"local inference"})", "[]", "application/json" },
        { "/api/extra/multiplayer/status", R"({"senderbusy":false,"sender":"client-1"})",
            R"({"turn_major":1,"turn_minor":1,"idle":true,"data_format":""})", "application/json" },
        { "/api/extra/multiplayer/getstory", "", "base64_lzma_str", "text/plain" },
        { "/api/extra/multiplayer/setstory", R"({"full_update":true,"sender":"client-1","data_format":"kcpp_lzma_b64","data":"base64_lzma_str"})",
            R"({"success":true,"turn_major":2,"turn_minor":1,"idle":true,"data_format":"kcpp_lzma_b64"})", "application/json" },
        { "/api/extra/data/list", "", R"(["Saved Story 1","Saved Story 2", "", ""])", "application/json" },
        { "/api/extra/data/load", R"({"slot":"1"})",
            R"({"success":true,"data":{"title":"Untitled Story","format":"kcpp_lzma_b64","data":"base64_data"}})", "application/json" },
        { "/api/extra/data/save", R"({"slot":"1","format":"kcpp_lzma_b64","title":"test","data":"base64_data"})",
            R"({"success":true,"error":""})", "application/json" }
    };
    for (const RouteCase& route : requests)
    {
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.body;
        const hermit::public_api::HttpExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, route.path);
            if (route.body.empty()) EXPECT_TRUE(request.body.empty());
            else EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
            return hermit::public_api::HttpResponseData{ 200, route.response_body, route.response_content_type };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.body, route.response_body) << route.path;
        EXPECT_EQ(response.content_type, route.response_content_type) << route.path;
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_admin_and_mcp_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "admin-password";
    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/api/admin/list_options";
    cfg.llm.api_content_type = "application/json";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::vector<std::tuple<std::string, std::string, std::string, std::string>> requests{
        { "GET", "/api/admin/list_options", "", R"(["file1.kcpps","file2.kcpps"])" },
        { "POST", "/api/admin/reload_config", R"({"filename":"unload_model"})", R"({"success":true})" },
        { "POST", "/api/admin/check_state", "", R"({"success":true,"old_states":[{"tokens":10,"size":128}],"new_state_size":256,"new_tokens":20})" },
        { "POST", "/api/admin/save_state", R"({"slot":0})", R"({"success":true,"new_state_size":256,"new_tokens":20})" },
        { "POST", "/api/admin/load_state", R"({"slot":0})", R"({"success":true,"new_tokens":20})" },
        { "POST", "/api/admin/clear_state", "", R"({"success":true})" }
    };
    for (const auto& [method, path, expected_body, response_body] : requests)
    {
        cfg.llm.api_method = method;
        cfg.llm.api_path = path;
        cfg.llm.api_options = expected_body;
        const hermit::public_api::HttpExecutor executor{ [&method, &path, &expected_body, &response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, method == "GET" ? hermit::public_api::HttpMethod::kGet : hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.body, expected_body);
            EXPECT_EQ(request.options.authorization, "Bearer admin-password");
            EXPECT_EQ(request.content_type, "application/json");
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << path;
        EXPECT_EQ(response.content_type, "application/json") << path;
        EXPECT_EQ(response.body, response_body) << path;
    }

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/mcp";
    cfg.backend_connection.api_key = "server-password";
    const std::vector<std::pair<std::string, std::string>> mcp_requests{
        { R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"Hermit test","version":"1"}}})",
            R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2024-11-05","capabilities":{},"serverInfo":{"name":"KoboldCpp","version":"1"}}})" },
        { R"({"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}})",
            R"({"jsonrpc":"2.0","id":2,"result":{"tools":[]}})" },
        { R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"sample","arguments":{"value":"test"}}})",
            R"({"jsonrpc":"2.0","id":3,"result":{"content":[{"type":"text","text":"ok"}],"isError":false}})" }
    };
    for (const auto& [request_body, response_body] : mcp_requests)
    {
        cfg.llm.api_options = request_body;
        const hermit::public_api::HttpExecutor mcp_executor{ [&request_body, &response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, "/mcp");
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(request_body));
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.content_type, "application/json");
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        const hermit::public_api::HttpResponseData mcp_response{ hermit::llm::MakeApiRequest(cfg, mcp_executor) };
        EXPECT_EQ(mcp_response.status_code, 200);
        EXPECT_EQ(mcp_response.content_type, "application/json");
        EXPECT_EQ(mcp_response.body, response_body);
    }
}

TEST(llm_backend_parameters, reloads_koboldcpp_admin_config)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "admin-password";
    cfg.http_headers = R"({"X-Proxy-Token":"admin"})";
    cfg.kc.config_filename = "models/chat.kcpps";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/admin/reload_config");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"filename":"models/chat.kcpps"})"));
        EXPECT_EQ(request.options.authorization, "Bearer admin-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "admin");
        EXPECT_EQ(request.content_type, "application/json");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ReloadKcConfig(cfg, executor), R"({"success":true})");

    cfg.llm.model_action_options = R"({"baseconfig":"base.kcpps"})";
    const hermit::public_api::HttpExecutor base_config_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(
            R"({"filename":"models/chat.kcpps","baseconfig":"base.kcpps"})"));
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ReloadKcConfig(cfg, base_config_executor), R"({"success":true})");

    cfg.llm.model_action_options.clear();
    for (const std::string filename : { "initial_model", "unload_model" })
    {
        cfg.kc.config_filename = filename;
        const hermit::public_api::HttpExecutor special_target_executor{ [&filename](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(nlohmann::json::parse(request.body).at("filename"), filename);
            return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
        } };
        EXPECT_EQ(hermit::llm::ReloadKcConfig(cfg, special_target_executor), R"({"success":true})");
    }
    cfg.kc.config_filename = "models/chat.kcpps";

    for (const std::string invalid_options : { R"([])", R"({"other":"value"})", R"({"baseconfig":""})", R"({"baseconfig":3})" })
    {
        cfg.llm.model_action_options = invalid_options;
        EXPECT_THROW(hermit::llm::ReloadKcConfig(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.model_action_options.clear();
    cfg.kc.config_filename.clear();
    EXPECT_THROW(hermit::llm::ReloadKcConfig(cfg, executor), hermit::CommandLineException);
    cfg.kc.config_filename = "model.kcpps";
    const hermit::public_api::HttpExecutor failed_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"success":false})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ReloadKcConfig(cfg, failed_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, lists_koboldcpp_admin_config_options)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "admin-password";
    cfg.http_headers = R"({"X-Proxy-Token":"admin"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::string response_body{ R"(["chat.kcpps","models/vision.gguf","initial_model","unload_model"])" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/admin/list_options");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer admin-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "admin");
        EXPECT_EQ(request.options.connect_timeout.count(), 3000);
        EXPECT_EQ(request.options.request_timeout.count(), 8000);
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListKcAdminOptions(cfg, executor), response_body);

    for (const std::string invalid_response : { "{}", R"(["valid",""])", R"(["valid",2])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcAdminOptions(cfg, invalid_executor), hermit::CommandLineException);
    }
    cfg.backend_connection.api_key.clear();
    EXPECT_THROW(hermit::llm::ListKcAdminOptions(cfg, executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, manages_koboldcpp_admin_kv_cache_states)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "admin-password";
    cfg.http_headers = R"({"X-Proxy-Token":"admin"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const std::vector<std::tuple<std::string, std::string, std::string, std::string>> actions{
        { "check", "/api/admin/check_state", "", R"({"success":true,"old_states":[{"tokens":10,"size":128}],"new_state_size":256,"new_tokens":20})" },
        { "save", "/api/admin/save_state", R"({"slot":0})", R"({"success":true,"new_state_size":256,"new_tokens":20})" },
        { "load", "/api/admin/load_state", R"({"slot":1})", R"({"success":true,"new_tokens":20})" },
        { "clear", "/api/admin/clear_state", "", R"({"success":true})" }
    };
    for (const auto& [action, target, request_body, response_body] : actions)
    {
        cfg.llm.model_action = action;
        cfg.llm.api_options = request_body;
        const hermit::public_api::HttpExecutor executor{ [&action, &target, &request_body, &response_body](
            const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, target);
            EXPECT_EQ(request.body, request_body);
            EXPECT_EQ(request.options.authorization, "Bearer admin-password");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "admin");
            EXPECT_EQ(request.options.connect_timeout.count(), 3000);
            EXPECT_EQ(request.options.request_timeout.count(), 8000);
            EXPECT_EQ(request.content_type, "application/json");
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::ManageKcAdminState(cfg, executor), response_body) << action;
    }

    cfg.llm.model_action = "save";
    for (const std::string invalid_options : { "[]", R"({"slot":-1})", R"({"slot":1.5})", R"({"slot":0,"extra":true})" })
    {
        cfg.llm.api_options = invalid_options;
        const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
        {
            ADD_FAILURE() << "invalid slot options must not reach the HTTP executor";
            return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ManageKcAdminState(cfg, unused_executor), hermit::CommandLineException);
    }

    cfg.llm.model_action = "check";
    cfg.llm.api_options.clear();
    for (const std::string invalid_response : { R"({"success":false})", R"({"success":true,"new_tokens":"20"})",
        R"({"success":true,"old_states":[{"tokens":10,"size":"128"}]})" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ManageKcAdminState(cfg, invalid_executor), hermit::CommandLineException);
    }
    cfg.backend_connection.api_key.clear();
    EXPECT_THROW(hermit::llm::ManageKcAdminState(cfg, {}), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_koboldcpp_mcp_json_rpc_methods_and_results)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/mcp";
    cfg.llm.api_content_type = "application/json";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"mcp"})";
    const std::vector<std::pair<std::string, std::string>> requests{
        { R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"Hermit test","version":"1"}}})",
            R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2024-11-05","capabilities":{},"serverInfo":{"name":"KoboldCpp","version":"1"}}})" },
        { R"({"jsonrpc":"2.0","id":"list-with-params","method":"tools/list","params":{"cursor":"next"}})",
            R"({"jsonrpc":"2.0","id":"list-with-params","result":{"tools":[{"name":"sample","inputSchema":{"type":"object"}}],"nextCursor":"next-2"}})" },
        { R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})",
            R"({"jsonrpc":"2.0","id":2,"result":{"tools":[]}})" },
        { R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"sample","arguments":{"value":"test"}}})",
            R"({"jsonrpc":"2.0","id":3,"result":{"content":[{"type":"text","text":"ok"}],"isError":false}})" }
    };
    for (const auto& [request_body, response_body] : requests)
    {
        cfg.llm.api_options = request_body;
        const hermit::public_api::HttpExecutor executor{ [&request_body, &response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, "/mcp");
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "mcp");
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::CallKcMcp(cfg, executor) };
        EXPECT_EQ(response.status_code, 200);
        EXPECT_EQ(response.body, response_body);
    }

    cfg.llm.api_options = R"({"jsonrpc":"2.0","id":"tool-error","method":"tools/call","params":{"name":"missing-tool"}})";
    const std::string error_body{ R"({"jsonrpc":"2.0","id":"tool-error","error":{"code":-32602,"message":"Unknown tool"}})" };
    const hermit::public_api::HttpExecutor error_executor{ [&error_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/mcp");
        return hermit::public_api::HttpResponseData{ 200, error_body, "application/json" };
    } };
    const hermit::public_api::HttpResponseData error_response{ hermit::llm::CallKcMcp(cfg, error_executor) };
    EXPECT_EQ(error_response.body, error_body);
}

TEST(llm_backend_parameters, searches_web_with_koboldcpp)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.llm.web_query = "latest release";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"web-search"})";
    const std::string response_body{ R"([{"title":"Release","url":"https://example.test","desc":"Summary","content":"Details"}])" };
    const hermit::public_api::HttpExecutor executor{ [&response_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/extra/websearch");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json({ { "q", "latest release" } }));
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "web-search");
        return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::SearchKcWeb(cfg, executor), response_body);

    cfg.llm.web_query.clear();
    EXPECT_THROW(hermit::llm::SearchKcWeb(cfg, executor), std::invalid_argument);
    cfg.llm.web_query = "query";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::SearchKcWeb(cfg, invalid_response_executor), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor malformed{ [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, R"([{"title":"Release","url":"https://example.test","desc":null,"content":"Details"}])" }; } };
    EXPECT_THROW(hermit::llm::SearchKcWeb(cfg, malformed), hermit::CommandLineException);
}

TEST(llm_backend_parameters, validates_koboldcpp_shared_story_and_server_saves)
{
    struct Case { std::string action; std::string path; std::string request; std::string response; std::string content_type; };
    const std::vector<Case> cases{
        { "shared-story-status", "/api/extra/multiplayer/status", R"({"sender":"client-1","senderbusy":false})",
            R"({"turn_major":1,"turn_minor":2,"idle":true,"data_format":"kcpp_lzma_b64"})", "application/json" },
        { "shared-story-get", "/api/extra/multiplayer/getstory", "", "Y29tcHJlc3NlZC1zdG9yeQ==", "text/plain" },
        { "shared-story-get", "/api/extra/multiplayer/getstory", "", "Y29tcHJlc3NlZC1zdG9yeQ==", "application/json" },
        { "shared-story-set", "/api/extra/multiplayer/setstory",
            R"({"full_update":true,"sender":"client-1","data_format":"kcpp_lzma_b64","data":"eA=="})",
            R"({"success":true,"turn_major":1,"turn_minor":3,"idle":true,"data_format":"kcpp_lzma_b64"})", "application/json" },
        { "server-saves-list", "/api/extra/data/list", "", R"(["Story 1",""])", "application/json" },
        { "server-saves-load", "/api/extra/data/load", R"({"slot":"1"})",
            R"({"success":true,"data":{"title":"Story 1","format":"kcpp_lzma_b64","data":"eA=="}})", "application/json" },
        { "server-saves-save", "/api/extra/data/save",
            R"({"slot":"1","format":"kcpp_lzma_b64","title":"Story 1","data":"eA=="})",
            R"({"success":true,"error":""})", "application/json" }
    };
    for (const auto& test_case : cases)
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "koboldcpp";
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = test_case.path;
        cfg.llm.api_content_type = "application/json";
        cfg.llm.api_options = test_case.request;
        cfg.llm.model_action = test_case.action;
        cfg.backend_connection.host = "kobold-host";
        cfg.backend_connection.port = "5001";
        cfg.backend_connection.api_key = "server-password";
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, test_case.path);
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            if (test_case.request.empty()) EXPECT_TRUE(request.body.empty());
            else EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(test_case.request));
            return hermit::public_api::HttpResponseData{ 200, test_case.response, test_case.content_type };
        } };
        EXPECT_EQ(hermit::llm::ManageKcServerFeature(cfg, executor), test_case.response);
    }

    hermit::Config invalid_cfg;
    invalid_cfg.llm.backend_name = "koboldcpp";
    invalid_cfg.llm.api_method = "POST";
    invalid_cfg.llm.api_path = "/api/extra/data/save";
    invalid_cfg.llm.api_content_type = "application/json";
    invalid_cfg.llm.api_options = R"({"slot":"1","format":"json","title":"title"})";
    invalid_cfg.llm.model_action = "server-saves-save";
    bool request_sent{};
    const hermit::public_api::HttpExecutor tracking_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ManageKcServerFeature(invalid_cfg, tracking_executor), std::invalid_argument);
    EXPECT_FALSE(request_sent);
}

TEST(llm_backend_parameters, rejects_invalid_koboldcpp_mcp_requests_and_responses)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/mcp";
    cfg.llm.api_content_type = "application/json";
    const hermit::public_api::HttpExecutor response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"jsonrpc":"2.0","id":1,"result":{"tools":[]}})", "application/json" };
    } };

    bool request_sent{};
    const hermit::public_api::HttpExecutor tracking_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200, R"({"jsonrpc":"2.0","id":1,"result":{"tools":[]}})", "application/json" };
    } };
    for (const std::string request_body : {
        R"({"jsonrpc":"1.0","id":1,"method":"tools/list","params":{}})",
        R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":2}})",
        R"({"jsonrpc":"2.0","id":1,"method":"notifications/initialized","params":{}})"
    })
    {
        cfg.llm.api_options = request_body;
        request_sent = false;
        EXPECT_THROW(hermit::llm::CallKcMcp(cfg, tracking_executor), std::exception);
        EXPECT_FALSE(request_sent);
    }

    const std::vector<std::pair<std::string, std::string>> invalid_responses{
        { R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}})",
            R"({"jsonrpc":"2.0","id":2,"result":{"tools":[]}})" },
        { R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}})",
            R"({"jsonrpc":"2.0","id":1,"result":{"tools":[{"name":"sample"}]}})" },
        { R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"sample"}})",
            R"({"jsonrpc":"2.0","id":1,"result":{"content":[{"type":2}]}})" },
        { R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}})",
            R"({"jsonrpc":"2.0","id":1,"result":{"tools":[]},"error":{"code":-1,"message":"invalid"}})" }
    };
    for (const auto& [request_body, response_body] : invalid_responses)
    {
        cfg.llm.api_options = request_body;
        const hermit::public_api::HttpExecutor invalid_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CallKcMcp(cfg, invalid_executor), std::invalid_argument);
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_documentation_metadata_and_ui_get_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_method = "GET";
    cfg.llm.api_content_type.clear();
    const std::vector<std::tuple<std::string, std::string>> routes{
        { "/api", "application/json" },
        { "/docs", "text/html" },
        { "/v1", "text/html" },
        { "/props", "application/json" },
        { "/.well-known/serviceinfo", "application/json" },
        { "/", "text/html" },
        { "/noscript", "text/html" },
        { "/lcpp/", "text/html" },
        { "/sdui", "text/html" },
        { "/musicui", "text/html" },
        { "/manifest.json", "application/manifest+json" }
    };
    for (const auto& [path, content_type] : routes)
    {
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor executor{ [&path, &content_type](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, path);
            EXPECT_TRUE(request.body.empty());
            EXPECT_FALSE(request.options.authorization.has_value());
            EXPECT_TRUE(request.content_type.empty());
            const std::string body{ "response for " + path };
            return hermit::public_api::HttpResponseData{ 200, body, content_type };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << path;
        EXPECT_EQ(response.content_type, content_type) << path;
        EXPECT_EQ(response.body, "response for " + path) << path;
    }
}

TEST(llm_backend_parameters, shuts_down_local_koboldcpp_server)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "127.0.0.1";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/extra/shutdown";
    cfg.llm.api_options.clear();
    cfg.llm.api_content_type.clear();
    cfg.llm.model_action = "server-shutdown";
    cfg.backend_connection.api_key = "do-not-forward";

    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "127.0.0.1");
        EXPECT_EQ(request.target, "/api/extra/shutdown");
        EXPECT_TRUE(request.body.empty());
        EXPECT_TRUE(request.content_type.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageKcServerFeature(cfg, executor), R"({"success":true})");

    const hermit::public_api::HttpExecutor failed_shutdown_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/extra/shutdown");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":false,"error":"secret-sentinel"})", "application/json" };
    } };
    try
    {
        hermit::llm::ManageKcServerFeature(cfg, failed_shutdown_executor);
        FAIL() << "Expected a server feature failure";
    }
    catch (const hermit::RuntimeException& error)
    {
        const auto* description{ boost::get_error_info<hermit::error_info::Description>(error) };
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(*description, "KoboldCpp server feature operation failed");
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_legacy_request_and_a1111_catalog_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_content_type = "application/json";
    const std::string mp3_bytes{ "\x49\x44\x33", 3 };
    const std::string png_bytes{ "\x89PNG", 4 };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        if (request.target == "/request")
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"text":"hello","max":32})"));
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.content_type, "application/json");
            return hermit::public_api::HttpResponseData{ 200, R"({"data":{"seqs":["reply"]}})", "application/json" };
        }
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.content_type, "application/json");
        if (request.target == "/sdapi/v1/sd-models")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"title":"stable_diffusion","model_name":"stable_diffusion","hash":"8888888888","sha256":"8888888888888888888888888888888888888888888888888888888888888888","filename":"model.safetensors","config":null}])",
                "application/json" };
        }
        if (request.target == "/sdapi/v1/options")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"({"samples_format":"png","sd_model_checkpoint":"stable_diffusion"})", "application/json" };
        }
        if (request.target == "/sdapi/v1/samplers")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"name":"Euler a","aliases":["k_euler_a","k_euler_ancestral"],"options":{}}])", "application/json" };
        }
        if (request.target == "/sdapi/v1/loras")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"name":"example-lora","path":"loras/example-lora.safetensors"}])", "application/json" };
        }
        if (request.target == "/sdapi/v1/upscalers")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"name":"ESRGAN","model_name":"ESRGAN","model_path":"models/upscaler.pth","model_url":null,"scale":4}])",
                "application/json" };
        }
        if (request.target == "/sdapi/v1/schedulers")
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"([{"name":"Euler","label":"Euler"}])", "application/json" };
        }
        EXPECT_EQ(request.target, "/sdapi/v1/latent-upscale-modes");
        return hermit::public_api::HttpResponseData{ 200, R"([])", "application/json" };
    } };

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/request";
    cfg.backend_connection.api_key = "server-password";
    cfg.llm.api_options = R"({"text":"hello","max":32})";
    const hermit::public_api::HttpResponseData legacy_response{ hermit::llm::MakeApiRequest(cfg, executor) };
    EXPECT_EQ(legacy_response.status_code, 200);
    EXPECT_EQ(legacy_response.content_type, "application/json");
    EXPECT_EQ(nlohmann::json::parse(legacy_response.body), nlohmann::json::parse(R"({"data":{"seqs":["reply"]}})"));

    cfg.llm.api_method = "GET";
    cfg.backend_connection.api_key.clear();
    cfg.llm.api_options.clear();
    struct CatalogRoute
    {
        std::string path;
        std::string expected_body;
    };
    const std::vector<CatalogRoute> routes{
        { "/sdapi/v1/sd-models",
            R"([{"title":"stable_diffusion","model_name":"stable_diffusion","hash":"8888888888","sha256":"8888888888888888888888888888888888888888888888888888888888888888","filename":"model.safetensors","config":null}])" },
        { "/sdapi/v1/options", R"({"samples_format":"png","sd_model_checkpoint":"stable_diffusion"})" },
        { "/sdapi/v1/samplers", R"([{"name":"Euler a","aliases":["k_euler_a","k_euler_ancestral"],"options":{}}])" },
        { "/sdapi/v1/schedulers", R"([{"name":"Euler","label":"Euler"}])" },
        { "/sdapi/v1/loras", R"([{"name":"example-lora","path":"loras/example-lora.safetensors"}])" },
        { "/sdapi/v1/upscalers",
            R"([{"name":"ESRGAN","model_name":"ESRGAN","model_path":"models/upscaler.pth","model_url":null,"scale":4}])" },
        { "/sdapi/v1/latent-upscale-modes", "[]" }
    };
    for (const CatalogRoute& route : routes)
    {
        cfg.llm.api_path = route.path;
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << route.path;
        EXPECT_EQ(nlohmann::json::parse(response.body), nlohmann::json::parse(route.expected_body)) << route.path;
        EXPECT_EQ(response.content_type, "application/json") << route.path;
    }
}

TEST(llm_backend_parameters, forwards_documented_koboldcpp_route_aliases_without_rewriting_paths)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_content_type = "application/json";
    const std::string mp3_bytes{ "\x49\x44\x33", 3 };
    const std::string png_bytes{ "\x89PNG", 4 };
    const std::string audio_multipart{
        "--koboldcpp-audio\r\nContent-Disposition: form-data; name=\"file\"; filename=\"sample.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\nfake-wav-data\r\n--koboldcpp-audio\r\n"
        "Content-Disposition: form-data; name=\"language\"\r\n\r\nen\r\n--koboldcpp-audio--\r\n" };
    const hermit::filesystem::FileReader audio_reader{ [&audio_multipart](const std::filesystem::path&, std::ios_base::openmode)
    {
        return audio_multipart;
    } };
    struct AliasRequest
    {
        std::string method;
        std::string path;
        std::string body;
        bool needs_password;
        bool is_multipart{};
    };
    const std::vector<AliasRequest> aliases{
        { "POST", "/api/latest/generate", R"({"prompt":"hello"})", true },
        { "POST", "/api/extra/tokenize", R"({"prompt":"hello"})", true },
        { "POST", "/v1/completion", R"({"model":"m","prompt":"hello"})", true },
        { "POST", "/completions", R"({"model":"m","prompt":"hello"})", true },
        { "POST", "/chat/completions", R"({"model":"m","messages":[{"role":"user","content":"hello"}]})", true },
        { "POST", "/responses", R"({"model":"m","input":"hello"})", true },
        { "GET", "/api/latest/model", "", true },
        { "GET", "/api/latest/config/max_length", "", false },
        { "GET", "/api/latest/config/max_context_length", "", false },
        { "GET", "/api/latest/info/version", "", false },
        { "GET", "/models", "", false },
        { "POST", "/audio/transcriptions", "", true, true },
        { "POST", "/audio/speech", R"({"model":"m","input":"hello","voice":"alloy"})", true },
        { "GET", "/audio/voices", "", false },
        { "POST", "/images/generations", R"({"prompt":"hello"})", false },
        { "POST", "/images/edits", R"({"image":"aW1hZ2U="})", false },
        { "POST", "/messages", R"({"model":"m","max_tokens":8,"messages":[{"role":"user","content":"hello"}]})", true },
        { "POST", "/api/upload/image", "", false, true },
        { "GET", "/view.png", "", false },
        { "GET", "/api/view", "", false },
        { "GET", "/view_image", "", false },
        { "GET", "/api/history", "", false }
    };
    for (const AliasRequest& alias : aliases)
    {
        cfg.llm.api_method = alias.method;
        cfg.llm.api_path = alias.path;
        cfg.llm.api_options = alias.body;
        cfg.llm.api_body_file = alias.is_multipart ? "audio-form.bin" : "";
        cfg.llm.api_content_type = alias.is_multipart ? "multipart/form-data; boundary=koboldcpp-audio"
            : (alias.body.empty() ? "" : "application/json");
        cfg.backend_connection.api_key = alias.needs_password ? "server-password" : "";
        const hermit::public_api::HttpExecutor executor{ [&alias, &mp3_bytes, &png_bytes, &audio_multipart](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.target, alias.path);
            EXPECT_EQ(request.method, alias.method == "GET" ? hermit::public_api::HttpMethod::kGet : hermit::public_api::HttpMethod::kPost);
            if (alias.is_multipart) EXPECT_EQ(request.body, audio_multipart);
            else if (alias.body.empty()) EXPECT_TRUE(request.body.empty());
            else EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(alias.body));
            EXPECT_EQ(request.content_type, alias.is_multipart ? "multipart/form-data; boundary=koboldcpp-audio"
                : (alias.body.empty() ? "" : "application/json"));
            EXPECT_EQ(request.options.authorization.has_value(), alias.needs_password);
            if (alias.needs_password) EXPECT_EQ(request.options.authorization, "Bearer server-password");
            if (alias.path == "/audio/speech")
            {
                return hermit::public_api::HttpResponseData{ 200, mp3_bytes, "audio/mpeg", true };
            }
            if (alias.path == "/view.png" || alias.path == "/api/view" || alias.path == "/view_image")
            {
                return hermit::public_api::HttpResponseData{ 200, png_bytes, "image/png", true };
            }
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor, audio_reader) };
        EXPECT_EQ(response.status_code, 200) << alias.path;
        if (alias.path == "/audio/speech")
        {
            EXPECT_EQ(response.body, mp3_bytes) << alias.path;
            EXPECT_EQ(response.content_type, "audio/mpeg") << alias.path;
            EXPECT_TRUE(response.is_binary) << alias.path;
        }
        else if (alias.path == "/view.png" || alias.path == "/api/view" || alias.path == "/view_image")
        {
            EXPECT_EQ(response.body, png_bytes) << alias.path;
            EXPECT_EQ(response.content_type, "image/png") << alias.path;
            EXPECT_TRUE(response.is_binary) << alias.path;
        }
        else
        {
            EXPECT_EQ(response.body, "{}") << alias.path;
            EXPECT_EQ(response.content_type, "application/json") << alias.path;
            EXPECT_FALSE(response.is_binary) << alias.path;
        }
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_a1111_progress_and_comfyui_metadata_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_method = "GET";
    cfg.llm.api_content_type.clear();
    struct RouteCase
    {
        std::string path;
        std::string response_body;
    };
    const std::string progress_response{
        R"({"progress":0.5,"eta_relative":2.0,"state":{"job_count":1,"job_no":0,"sampling_step":5,"sampling_steps":10,"interrupted":false,"skipped":false},"current_image":null,"textinfo":"step 5/10"})" };
    const std::vector<RouteCase> routes{
        { "/sdapi/v1/progress", progress_response },
        { "/sdapi/v1/progress?skip_current_image=true", progress_response },
        { "/sdapi/v1/progress?genkey=gen-1&skip_current_image=true", progress_response },
        { "/sdapi/v1/get_last.json?genkey=gen-1",
            R"({"images":["aW1hZ2U="],"parameters":{"prompt":"kobold"},"info":"{}"})" },
        { "/ping", "{}" },
        { "/system_stats", R"({"system":{},"devices":[]})" },
        { "/object_info", "{}" },
        { "/models/checkpoints", R"(["model.safetensors"])" },
        { "/api/models/checkpoints", R"(["model.safetensors"])" },
        { "/models/loras", R"(["detailer.safetensors"])" },
        { "/api/models/loras", R"(["detailer.safetensors"])" }
    };
    for (const RouteCase& route : routes)
    {
        cfg.llm.api_path = route.path;
        const hermit::public_api::HttpExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, route.path);
            EXPECT_TRUE(request.body.empty());
            EXPECT_FALSE(request.options.authorization.has_value());
            EXPECT_TRUE(request.content_type.empty());
            return hermit::public_api::HttpResponseData{ 200, route.response_body, "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << route.path;
        if (route.response_body.starts_with('{') || route.response_body.starts_with('['))
        {
            EXPECT_EQ(nlohmann::json::parse(response.body), nlohmann::json::parse(route.response_body)) << route.path;
        }
        else
        {
            EXPECT_EQ(response.body, route.response_body) << route.path;
        }
        EXPECT_EQ(response.content_type, "application/json") << route.path;
    }

    cfg.llm.api_path = "/sdapi/v1/get_last.json?genkey=not-cached";
    const hermit::public_api::HttpExecutor missing_result_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/sdapi/v1/get_last.json?genkey=not-cached");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 404, "{}", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, missing_result_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, gets_koboldcpp_cached_image_result_and_validates_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.api_options = R"({"genkey":"generation-42"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/get_last.json?genkey=generation-42");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_TRUE(request.content_type.empty());
        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":["aW1hZ2U="],"parameters":{"prompt":"kobold"},"info":"{}","future_field":true})",
            "application/json" };
    } };
    const nlohmann::json result = nlohmann::json::parse(hermit::llm::GetKcImageResult(cfg, executor));
    EXPECT_EQ(result.at("images"), nlohmann::json::array({ "aW1hZ2U=" }));
    EXPECT_TRUE(result.at("future_field").get<bool>());

    for (const std::string& invalid_options : {
        R"({"genkey":""})", R"({"genkey":1})", R"({"genkey":"generation-42","extra":true})" })
    {
        cfg.llm.api_options = invalid_options;
        EXPECT_THROW(hermit::llm::GetKcImageResult(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"genkey":"generation-42"})";

    const hermit::public_api::HttpExecutor malformed_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "[]", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetKcImageResult(cfg, malformed_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor missing_result_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 404, "", "" };
    } };
    EXPECT_THROW(hermit::llm::GetKcImageResult(cfg, missing_result_executor), hermit::HttpStatusException);
}

TEST(llm_backend_parameters, gets_koboldcpp_image_progress_and_validates_contract)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"progress-proxy"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    cfg.llm.api_options = R"({"genkey":"generation-123","skip_current_image":false})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/sdapi/v1/progress?genkey=generation-123&skip_current_image=false");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "progress-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        return hermit::public_api::HttpResponseData{ 200,
            R"({"progress":0.25,"eta_relative":3.5,"state":{"skipped":false},"current_image":null,"textinfo":"sampling","future_field":true})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::GetKcImageProgress(cfg, executor));
    EXPECT_EQ(response.at("progress"), 0.25);
    EXPECT_EQ(response.at("eta_relative"), 3.5);
    EXPECT_FALSE(response.at("state").at("skipped").get<bool>());
    EXPECT_TRUE(response.at("current_image").is_null());
    EXPECT_EQ(response.at("textinfo"), "sampling");
    EXPECT_TRUE(response.at("future_field").get<bool>());

    cfg.llm.api_options.clear();
    const hermit::public_api::HttpExecutor default_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/sdapi/v1/progress");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"progress":0,"eta_relative":0,"state":{},"current_image":"aW1hZ2U=","textinfo":null})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::GetKcImageProgress(cfg, default_executor));

    for (const std::string& invalid_options : {
        R"([])", R"({"genkey":""})", R"({"genkey":1})", R"({"skip_current_image":"false"})",
        R"({"extra":true})", R"({"genkey":"x","skip_current_image":false,"extra":true})" })
    {
        cfg.llm.api_options = invalid_options;
        EXPECT_THROW(hermit::llm::GetKcImageProgress(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.api_options.clear();

    for (const std::string& invalid_response : {
        R"([])", R"({"eta_relative":0,"state":{}})", R"({"progress":1.1,"eta_relative":0,"state":{}})",
        R"({"progress":0,"eta_relative":-1,"state":{}})", R"({"progress":0,"eta_relative":0,"state":[]})",
        R"({"progress":0,"eta_relative":0,"state":{},"current_image":false})",
        R"({"progress":0,"eta_relative":0,"state":{},"textinfo":1})" })
    {
        const hermit::public_api::HttpExecutor malformed_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::GetKcImageProgress(cfg, malformed_executor), hermit::CommandLineException);
    }
    EXPECT_THROW(hermit::llm::GetKcImageProgress(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, forwards_koboldcpp_xtts_settings_and_legacy_voice_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    const std::vector<std::tuple<std::string, std::string, std::string>> routes{
        { "GET", "/get_tts_settings", "" },
        { "POST", "/set_tts_settings", R"({"speed":1.0})" },
        { "GET", "/voice/check", "" },
        { "GET", "/voice/speakers", "" },
        { "GET", "/voice/vits", "" }
    };
    for (const auto& [method, path, body] : routes)
    {
        cfg.llm.api_method = method;
        cfg.llm.api_path = path;
        cfg.llm.api_options = body;
        cfg.llm.api_content_type = body.empty() ? "" : "application/json";
        const hermit::public_api::HttpExecutor executor{ [&method, &path, &body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, method == "GET" ? hermit::public_api::HttpMethod::kGet : hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.body, body);
            EXPECT_FALSE(request.options.authorization.has_value());
            const std::string response_body{ "response for " + path };
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.body, "response for " + path) << path;
        EXPECT_EQ(response.content_type, "application/json") << path;
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_audio_embedding_music_and_speaker_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    struct RouteCase
    {
        std::string path;
        std::string request_body;
        std::string response_body;
        std::string response_content_type;
        bool is_binary{};
    };
    const std::vector<RouteCase> json_requests{
        { "/api/extra/transcribe", R"({"audio_data":"AQID","langcode":"en","prompt":"greeting","suppress_non_speech":true})",
            R"({"text":"hello"})", "application/json", false },
        { "/api/extra/music/transcribe", R"({"audio_data":"AQID","langcode":"en","prompt":"piano","suppress_non_speech":true})",
            R"({"text":"C D E","abc":"X:1\nK:C\nCDE|"})", "application/json", false },
        { "/api/extra/tts", R"({"input":"hello","language":"en","response_format":"mp3"})",
            std::string{ "\x49\x44\x33", 3 }, "audio/mpeg", true },
        { "/api/extra/embeddings", R"({"input":"hello world","truncate":true})",
            R"({"object":"list","data":[{"object":"embedding","index":0,"embedding":[0.1,0.2]}],"model":"embedmodel","usage":{"prompt_tokens":2,"total_tokens":2}})",
            "application/json", false },
        { "/api/extra/music/prepare", R"({"caption":"calm piano","lyrics":"","duration":8,"gen_codes":true})",
            R"({"caption":"calm piano","lyrics":"","bpm":90,"duration":8,"keyscale":"C major","timesignature":"4/4","vocal_language":"en","seed":1})",
            "application/json", false },
        { "/api/extra/music/generate", R"({"caption":"calm piano","lyrics":"","duration":8,"bpm":90,"seed":1})",
            std::string{ "\x52\x49\x46\x46", 4 }, "audio/wav", true }
    };
    for (const RouteCase& route : json_requests)
    {
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        cfg.llm.api_body_file.clear();
        cfg.llm.api_content_type = "application/json";
        const hermit::public_api::HttpExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
            return hermit::public_api::HttpResponseData{ 200, route.response_body, route.response_content_type, route.is_binary };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.body, route.response_body) << route.path;
        EXPECT_EQ(response.content_type, route.response_content_type) << route.path;
        EXPECT_EQ(response.is_binary, route.is_binary) << route.path;
    }

    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/api/extra/speakers_list";
    cfg.llm.api_options.clear();
    cfg.llm.api_content_type.clear();
    cfg.backend_connection.api_key.clear();
    const hermit::public_api::HttpExecutor speakers_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/extra/speakers_list");
        EXPECT_TRUE(request.body.empty());
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"(["kobo","cheery","sleepy","shouty","chatty"])", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, speakers_executor).body, R"(["kobo","cheery","sleepy","shouty","chatty"])");

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/extra/transcribe";
    cfg.llm.api_body_file = "audio.wav";
    cfg.llm.api_content_type = "multipart/form-data; boundary=hermit-test";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios::openmode)
    {
        return std::string{ "--hermit-test\r\nContent-Disposition: form-data; name=\"file\"; filename=\"audio.wav\"\r\n\r\n" }
            + std::string{ "\x01\x02\x03", 3 } + "\r\n--hermit-test--\r\n";
    } };
    const hermit::public_api::HttpExecutor multipart_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/extra/transcribe");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=hermit-test");
        EXPECT_NE(request.body.find(std::string{ "\x01\x02\x03", 3 }), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, R"({"text":"hello"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, multipart_executor, reader).body, R"({"text":"hello"})");

    cfg.llm.api_body_file.clear();
    cfg.llm.api_content_type.clear();
    const hermit::public_api::HttpExecutor audio_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, std::string{ "\x52\x49\x46\x46", 4 }, "audio/wav" };
    } };
    const hermit::public_api::HttpResponseData audio_response{ hermit::llm::MakeApiRequest(cfg, audio_executor) };
    const std::string expected_audio{ "\x52\x49\x46\x46", 4 };
    EXPECT_EQ(audio_response.body, expected_audio);
    EXPECT_EQ(audio_response.content_type, "audio/wav");
}

TEST(llm_backend_parameters, forwards_koboldcpp_openai_routes_with_route_specific_auth)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.llm.api_content_type = "application/json";
    const std::vector<std::pair<std::string, std::string>> protected_json_routes{
        { "/v1/completions", R"({"model":"koboldcpp/model","prompt":"hello"})" },
        { "/v1/chat/completions", R"({"model":"koboldcpp/model","messages":[{"role":"user","content":"hello"}]})" },
        { "/v1/responses", R"({"model":"koboldcpp/model","input":"hello"})" },
        { "/v1/embeddings", R"({"model":"koboldcpp/embeddings","input":"hello","encoding_format":"base64"})" },
        { "/v1/audio/speech", R"({"model":"tts","input":"hello","response_format":"mp3"})" }
    };
    for (const auto& [path, expected_body] : protected_json_routes)
    {
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = path;
        cfg.llm.api_options = expected_body;
        const hermit::public_api::HttpExecutor executor{ [&path, &expected_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(expected_body));
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << path;
        EXPECT_EQ(response.content_type, "application/json") << path;
        EXPECT_EQ(response.body, "{}") << path;
    }

    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "multipart/form-data; boundary=audio";
    cfg.llm.api_options.clear();
    cfg.llm.api_body_file = "audio-form.bin";
    const std::string transcription_body{
        "--audio\r\nContent-Disposition: form-data; name=\"file\"; filename=\"sample.wav\"\r\nContent-Type: audio/wav\r\n\r\n"
        + std::string{ "\x52\x49\x46\x46", 4 } + "\r\n--audio\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\nwhisper-1"
        "\r\n--audio\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\nen"
        "\r\n--audio\r\nContent-Disposition: form-data; name=\"prompt\"\r\n\r\ngreeting"
        "\r\n--audio\r\nContent-Disposition: form-data; name=\"transcript\"\r\n\r\nhello"
        "\r\n--audio\r\nContent-Disposition: form-data; name=\"return_timestamps\"\r\n\r\ntrue\r\n--audio--\r\n" };
    const hermit::filesystem::FileReader audio_reader{ [&transcription_body](const std::filesystem::path&, std::ios::openmode)
    {
        return transcription_body;
    } };
    for (const std::string& path : { "/v1/audio/transcriptions", "/audio/transcriptions" })
    {
        cfg.llm.api_path = path;
        const hermit::public_api::HttpExecutor transcription_executor{ [&transcription_body, &path](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, path);
            EXPECT_EQ(request.content_type, "multipart/form-data; boundary=audio");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.body, transcription_body);
            return hermit::public_api::HttpResponseData{ 200, R"({"text":"hello","words":[{"word":"hello","start":0,"end":1}]})", "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, transcription_executor, audio_reader) };
        EXPECT_EQ(response.body, R"({"text":"hello","words":[{"word":"hello","start":0,"end":1}]})") << path;
    }

    cfg.llm.api_method = "GET";
    cfg.llm.api_path = "/v1/models";
    cfg.llm.api_options.clear();
    cfg.llm.api_body_file.clear();
    cfg.llm.api_content_type = "application/json";
    cfg.backend_connection.api_key.clear();
    const hermit::public_api::HttpExecutor public_get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/models");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"id":"model"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, public_get_executor).status_code, 200);

    cfg.llm.api_path = "/v1/audio/voices";
    const hermit::public_api::HttpExecutor voices_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/audio/voices");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"ok","voices":["alloy","random"]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, voices_executor).body, R"({"status":"ok","voices":["alloy","random"]})");

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/audio/speech";
    cfg.backend_connection.api_key = "server-password";
    cfg.llm.api_options = R"({"model":"tts","input":"hello","voice":"alloy","response_format":"mp3"})";
    cfg.llm.api_content_type = "application/json";
    const std::string speech_bytes{ "\x49\x44\x33", 3 };
    const hermit::public_api::HttpExecutor speech_executor{ [&speech_bytes](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/audio/speech");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("response_format"), "mp3");
        return hermit::public_api::HttpResponseData{ 200, speech_bytes, "audio/mpeg", true };
    } };
    const hermit::public_api::HttpResponseData speech_response{ hermit::llm::MakeApiRequest(cfg, speech_executor) };
    EXPECT_EQ(speech_response.body, speech_bytes);
    EXPECT_EQ(speech_response.content_type, "audio/mpeg");
    EXPECT_TRUE(speech_response.is_binary);

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/images/generations";
    cfg.backend_connection.api_key.clear();
    cfg.llm.api_options.clear();
    cfg.llm.api_options = R"({"prompt":"a blue square","size":"512x512","response_format":"b64_json"})";
    const hermit::public_api::HttpExecutor public_post_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/images/generations");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_EQ(nlohmann::json::parse(request.body).at("response_format"), "b64_json");
        return hermit::public_api::HttpResponseData{ 200, R"({"created":1710000000,"data":[{"b64_json":"aW1hZ2U="}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, public_post_executor).status_code, 200);

    cfg.llm.api_path = "/v1/images/edits";
    cfg.llm.api_options.clear();
    cfg.llm.api_body_file = "image-form.bin";
    cfg.llm.api_content_type = "multipart/form-data; boundary=edit";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios::openmode)
    {
        return std::string{ "--edit\r\nContent-Disposition: form-data; name=\"image\"; filename=\"source.png\"\r\nContent-Type: image/png\r\n\r\n" }
            + std::string{ "\x89PNG", 4 } + "\r\n--edit\r\nContent-Disposition: form-data; name=\"mask\"; filename=\"mask.png\"\r\nContent-Type: image/png\r\n\r\n"
            + std::string{ "\x89PNG", 4 } + "\r\n--edit\r\nContent-Disposition: form-data; name=\"prompt\"\r\n\r\nedit this"
            "\r\n--edit\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\nkcpp"
            "\r\n--edit\r\nContent-Disposition: form-data; name=\"size\"\r\n\r\n512x512"
            "\r\n--edit\r\nContent-Disposition: form-data; name=\"response_format\"\r\n\r\nb64_json\r\n--edit--\r\n";
    } };
    const hermit::public_api::HttpExecutor edit_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/v1/images/edits");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=edit");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_NE(request.body.find(std::string{ "\x89PNG", 4 }), std::string::npos);
        EXPECT_NE(request.body.find("name=\"prompt\""), std::string::npos);
        EXPECT_NE(request.body.find("name=\"mask\""), std::string::npos);
        EXPECT_NE(request.body.find("name=\"response_format\""), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, R"({"created":1710000000,"data":[{"b64_json":"ZWRpdGVk"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, edit_executor, reader).body, R"({"created":1710000000,"data":[{"b64_json":"ZWRpdGVk"}]})");

    cfg.llm.api_path = "/images/edits";
    const hermit::public_api::HttpExecutor edit_alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/images/edits");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=edit");
        EXPECT_FALSE(request.options.authorization.has_value());
        EXPECT_NE(request.body.find(std::string{ "\x89PNG", 4 }), std::string::npos);
        EXPECT_NE(request.body.find("name=\"prompt\""), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, R"({"created":1710000000,"data":[{"b64_json":"ZWRpdGVk"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, edit_alias_executor, reader).status_code, 200);
}

TEST(llm_backend_parameters, streams_koboldcpp_openai_routes_with_their_sse_framing)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"streaming"})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    struct StreamCase
    {
        std::string path;
        std::string request_body;
        std::vector<std::string> chunks;
    };
    const std::vector<StreamCase> routes{
        { "/v1/completions", R"({"model":"kcpp","prompt":"hello","stream":true})",
            { "data: {\"id\":\"cmpl-1\",\"object\":\"text_completion\",\"choices\":[{\"text\":\" world\",\"index\":0,\"finish_reason\":null}]}\n\n",
                "data: [DONE]\n\n" } },
        { "/v1/chat/completions", R"({"model":"kcpp","messages":[{"role":"user","content":"hello"}],"stream":true})",
            { "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"delta\":{\"content\":\"world\"},\"index\":0,\"finish_reason\":null}]}\n\n",
                "data: [DONE]\n\n" } },
        { "/chat/completions", R"({"model":"kcpp","messages":[{"role":"user","content":"hello"}],"stream":true})",
            { "data: {\"id\":\"chatcmpl-1\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"delta\":{\"content\":\"world\"},\"index\":0,\"finish_reason\":null}]}\n\n",
                "data: [DONE]\n\n" } },
        { "/v1/responses", R"({"model":"kcpp","input":"hello","stream":true})",
            { "event: response.created\ndata: {\"type\":\"response.created\"}\n\n",
                "event: response.output_text.delta\ndata: {\"type\":\"response.output_text.delta\",\"delta\":\"world\"}\n\n",
                "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" } }
    };
    for (const StreamCase& route : routes)
    {
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        cfg.llm.api_content_type = "application/json";
        std::string received;
        const hermit::public_api::HttpStreamExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& handler)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_EQ(request.options.authorization, "Bearer server-password");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "streaming");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
            for (const std::string& chunk : route.chunks) EXPECT_TRUE(handler(chunk));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        const hermit::public_api::HttpStreamResponseData response{ hermit::llm::StreamApiRequest(cfg, executor, handler) };
        std::string expected;
        for (const std::string& chunk : route.chunks) expected += chunk;
        EXPECT_EQ(response.content_type, "text/event-stream") << route.path;
        EXPECT_EQ(received, expected) << route.path;
    }
}

TEST(llm_backend_parameters, forwards_koboldcpp_a1111_comfyui_and_xtts_routes)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key.clear();
    cfg.llm.api_content_type = "application/json";
    struct PublicPostRoute
    {
        std::string path;
        std::string request_body;
        std::string response_body;
        std::string response_content_type;
    };
    const std::string xtts_wav_response{ "RIFF\x04\0\0\0WAVE", 12 };
    const std::vector<PublicPostRoute> public_post_routes{
        { "/sdapi/v1/txt2img", R"({"prompt":"blue square","steps":2})",
            R"({"images":["aW1hZ2U="],"parameters":{},"info":"{}","animated":false,"extra_data":"","final_frame":""})", "application/json" },
        { "/sdapi/v1/img2img", R"({"prompt":"blue square","init_images":["aW1hZ2U="]})",
            R"({"images":["aW1hZ2U="],"parameters":{},"info":"{}","animated":false,"extra_data":"","final_frame":""})", "application/json" },
        { "/sdapi/v1/upscale", R"({"image":"aW1hZ2U=","upscaling_resize":2})",
            R"({"html_info":"","image":"aW1hZ2U="})", "application/json" },
        { "/sdapi/v1/extra-single-image", R"({"image":"aW1hZ2U=","upscaler_1":"Lanczos","upscaling_resize":2})",
            R"({"html_info":"","image":"aW1hZ2U="})", "application/json" },
        { "/sdapi/v1/interrogate", R"({"image":"aW1hZ2U=","model":"clip"})",
            R"({"caption":"A blue square."})", "application/json" },
        { "/prompt", R"({"prompt":{"1":{"class_type":"EmptyLatentImage","inputs":{"width":512,"height":512}}},"client_id":"test-client"})",
            R"({"prompt_id":"job-1","number":1,"node_errors":{}})", "application/json" },
        { "/tts_to_audio", R"({"text":"Hello","speaker_id":"speaker-1","language":"en"})", xtts_wav_response, "audio/wav" },
        { "/tts_to_audio", R"({"text":"Hello","speaker_id":"speaker-1","language":"en","response_format":"mp3"})",
            std::string{ "\x49\x44\x33", 3 }, "audio/mpeg" }
    };
    for (const PublicPostRoute& route : public_post_routes)
    {
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = route.path;
        cfg.llm.api_options = route.request_body;
        const hermit::public_api::HttpExecutor executor{ [&route](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.target, route.path);
            EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(route.request_body));
            EXPECT_EQ(request.content_type, "application/json");
            EXPECT_FALSE(request.options.authorization.has_value());
            return hermit::public_api::HttpResponseData{ 200, route.response_body, route.response_content_type };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << route.path;
        EXPECT_EQ(response.content_type, route.response_content_type) << route.path;
        EXPECT_EQ(response.body, route.response_body) << route.path;
    }

    cfg.llm.api_path = "/upload/image";
    cfg.llm.api_options.clear();
    cfg.llm.api_body_file = "image-upload.multipart";
    cfg.llm.api_content_type = "multipart/form-data; boundary=upload";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios::openmode)
    {
        return std::string{ "--upload\r\nContent-Disposition: form-data; name=\"image\"; filename=\"input.png\"\r\n\r\n" }
            + std::string{ "\x89PNG", 4 } + "\r\n--upload--\r\n";
    } };
    const hermit::public_api::HttpExecutor upload_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/upload/image");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=upload");
        EXPECT_NE(request.body.find(std::string{ "\x89PNG", 4 }), std::string::npos);
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"name":"input.png","subfolder":"","type":"input"})", "application/json" };
    } };
    const hermit::public_api::HttpResponseData upload_response{ hermit::llm::MakeApiRequest(cfg, upload_executor, reader) };
    EXPECT_EQ(upload_response.status_code, 200);
    EXPECT_EQ(upload_response.content_type, "application/json");
    EXPECT_EQ(upload_response.body, R"({"name":"input.png","subfolder":"","type":"input"})");

    cfg.llm.api_path = "/api/upload/image";
    const hermit::public_api::HttpExecutor upload_alias_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/upload/image");
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=upload");
        EXPECT_NE(request.body.find(std::string{ "\x89PNG", 4 }), std::string::npos);
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, R"({"name":"input.png"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::MakeApiRequest(cfg, upload_alias_executor, reader).status_code, 200);

    cfg.llm.api_body_file.clear();
    cfg.llm.api_options.clear();
    cfg.llm.api_content_type.clear();
    const std::vector<std::pair<std::string, std::string>> public_get_routes{
        { "GET", "/view?filename=image.png&type=output" }, { "GET", "/history" }, { "GET", "/speakers_list" }
    };
    const std::string expected_image{ "\x89PNG", 4 };
    for (const auto& route : public_get_routes)
    {
        cfg.llm.api_method = route.first;
        cfg.llm.api_path = route.second;
        const hermit::public_api::HttpExecutor executor{ [&route, &expected_image](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, route.second);
            EXPECT_FALSE(request.options.authorization.has_value());
            const bool image_response{ route.second.starts_with("/view") };
            const std::string response_body{ image_response ? expected_image :
                route.second == "/speakers_list" ? R"(["speaker-1"])" : "{}" };
            return hermit::public_api::HttpResponseData{ 200,
                response_body, image_response ? "image/png" : "application/json" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::llm::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.status_code, 200) << route.second;
        EXPECT_EQ(response.content_type, route.second.starts_with("/view") ? "image/png" : "application/json") << route.second;
        if (route.second.starts_with("/view")) EXPECT_EQ(response.body, expected_image);
        else if (route.second == "/speakers_list") EXPECT_EQ(response.body, R"(["speaker-1"])");
        else EXPECT_EQ(response.body, "{}");
    }

    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/api/extra/tts";
    cfg.backend_connection.api_key = "server-password";
    const hermit::public_api::HttpExecutor tts_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/extra/tts");
        EXPECT_TRUE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200, "WAVE", "audio/wav" };
    } };
    const hermit::public_api::HttpResponseData tts_response{ hermit::llm::MakeApiRequest(cfg, tts_executor) };
    EXPECT_EQ(tts_response.body, "WAVE");
    EXPECT_EQ(tts_response.content_type, "audio/wav");
}

TEST(llm_backend_parameters, forwards_continuous_usage_extension_for_koboldcpp_and_llama_cpp)
{
    hermit::Config cfg{};
    cfg.llm.api_path = "/v1/completions";
    cfg.llm.api_method = "POST";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"prompt":"hello","stream":true,"stream_options":{"include_usage":true,"continuous_usage_stats":true}})";
    for (const std::string& backend : { "koboldcpp", "llama-cpp" })
    {
        cfg.llm.backend_name = backend;
        bool executor_called{};
        const hermit::public_api::HttpStreamExecutor executor{ [&executor_called](const hermit::public_api::HttpRequestData& request,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            executor_called = true;
            const nlohmann::json body = nlohmann::json::parse(request.body);
            EXPECT_TRUE(body.at("stream_options").at("continuous_usage_stats").get<bool>());
            EXPECT_TRUE(stream_handler("data: {\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":\"stop\"}]}\n\n"));
            EXPECT_TRUE(stream_handler("data: {\"choices\":[],\"usage\":{\"prompt_tokens\":1,\"completion_tokens\":1,\"total_tokens\":2}}\n\n"));
            EXPECT_TRUE(stream_handler("data: [DONE]\n\n"));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return true; } };
        EXPECT_NO_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler)) << backend;
        EXPECT_TRUE(executor_called) << backend;
    }
}

TEST(llm_backend_parameters, creates_koboldcpp_native_and_openai_embeddings)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.llm.model = "koboldcpp/embed-model";
    cfg.llm.prompt = "single input";
    cfg.llm.embedding_target = "/api/extra/embeddings";
    const std::string native_response{ R"({"object":"list","data":[{"object":"embedding","embedding":[0.1,0.2],"index":0}],"model":"embed-model","usage":{"prompt_tokens":2,"total_tokens":2}})" };
    const hermit::public_api::HttpExecutor native_executor{ [&native_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.target, "/api/extra/embeddings");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), "single input");
        EXPECT_EQ(body.at("model"), "koboldcpp/embed-model");
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200, native_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, native_executor), native_response);

    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.prompt.clear();
    cfg.llm.embedding_inputs = { "first", "second" };
    const std::string openai_response{ R"({"object":"list","data":[{"object":"embedding","embedding":[0.3,0.4],"index":0},{"object":"embedding","embedding":[0.5,0.6],"index":1}],"model":"koboldcpp/embed-model","usage":{"prompt_tokens":4,"total_tokens":4}})" };
    const hermit::public_api::HttpExecutor openai_executor{ [&openai_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/v1/embeddings");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first", "second" }));
        EXPECT_EQ(body.at("model"), "koboldcpp/embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        return hermit::public_api::HttpResponseData{ 200, openai_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, openai_executor), openai_response);

    cfg.llm.embedding_inputs.clear();
    cfg.llm.embedding_options = R"({"input":[{"content":[{"type":"text","text":"multimodal input"}]}]})";
    const hermit::public_api::HttpExecutor multimodal_openai_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input").at(0).at("content").at(0).at("text"), "multimodal input");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"list","data":[{"object":"embedding","embedding":[0.1],"index":0}],"model":"koboldcpp/embed-model","usage":{"prompt_tokens":1,"total_tokens":1}})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::CreateEmbeddings(cfg, multimodal_openai_executor));

    cfg.llm.embedding_inputs = { "first", "second" };
    cfg.llm.embedding_options = R"({"encoding_format":"base64"})";
    const std::string base64_response{
        R"({"object":"list","data":[{"object":"embedding","embedding":"AAAAAA==","index":0},{"object":"embedding","embedding":"AACAPw==","index":1}],"model":"koboldcpp/embed-model","usage":{"prompt_tokens":4,"total_tokens":4}})" };
    const hermit::public_api::HttpExecutor base64_executor{ [&base64_response](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first", "second" }));
        EXPECT_EQ(body.at("encoding_format"), "base64");
        return hermit::public_api::HttpResponseData{ 200, base64_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, base64_executor), base64_response);

    const hermit::public_api::HttpExecutor mismatched_format_executor{ [&openai_response](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, openai_response, "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, mismatched_format_executor), hermit::CommandLineException);

    cfg.llm.embedding_target = "/api/embed";
    cfg.llm.embedding_options = R"({"dimensions":2})";
    const std::string ollama_compatible_response{
        R"({"model":"koboldcpp/embed-model","embeddings":[[0.1,0.2],[0.3,0.4]],"total_duration":12,"prompt_eval_count":4})" };
    const hermit::public_api::HttpExecutor ollama_compatible_executor{ [&ollama_compatible_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/embed");
        EXPECT_EQ(request.options.authorization, "Bearer server-password");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first", "second" }));
        EXPECT_EQ(body.at("model"), "koboldcpp/embed-model");
        EXPECT_EQ(body.at("dimensions"), 2);
        EXPECT_FALSE(body.contains("encoding_format"));
        return hermit::public_api::HttpResponseData{ 200, ollama_compatible_response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, ollama_compatible_executor), ollama_compatible_response);
}

TEST(llm_backend_parameters, tokenizes_and_detokenizes_with_koboldcpp_contracts)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"use_cache":false})";
    cfg.llm.token_ids = { 1, 2 };
    cfg.backend_connection.api_key = "password";
    cfg.http_headers = R"({"X-Proxy-Token":"token-proxy"})";
    cfg.timeout_connect = 1;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor tokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/tokencount");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 1 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), "hello");
        EXPECT_FALSE(body.at("use_cache"));
        return hermit::public_api::HttpResponseData{ 200, R"({"value":2,"tokens":[1,2]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Tokenize(cfg, tokenize_executor), R"({"value":2,"tokens":[1,2]})");
    const hermit::public_api::HttpExecutor ids_executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"value":2,"ids":[1,2],"prompt":"hello"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Tokenize(cfg, ids_executor), R"({"value":2,"ids":[1,2],"prompt":"hello"})");

    cfg.llm.tokenize_options.clear();
    for (const std::string& response_body : std::vector<std::string>{
             R"({"value":"2","tokens":[1,2]})", R"({"value":2,"tokens":[1,"bad"]})", R"({"value":2})",
             R"({"value":1,"value":2,"tokens":[1,2]})" })
    {
        const hermit::public_api::HttpExecutor malformed_tokenize_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::Tokenize(cfg, malformed_tokenize_executor), hermit::CommandLineException);
    }

    const hermit::public_api::HttpExecutor detokenize_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/detokenize");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "token-proxy");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 1 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("ids"), nlohmann::json({ 1, 2 }));
        return hermit::public_api::HttpResponseData{ 200, R"({"result":"hello","success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::Detokenize(cfg, detokenize_executor), R"({"result":"hello","success":true})");

    for (const std::string& response_body : std::vector<std::string>{
             R"({"result":2,"success":true})", R"({"result":"hello"})", R"({"result":"hello","success":"true"})",
             R"({"result":"hello","success":false,"success":true})" })
    {
        const hermit::public_api::HttpExecutor malformed_detokenize_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::Detokenize(cfg, malformed_detokenize_executor), hermit::CommandLineException);
    }

    cfg.llm.tokenize_options = R"({"prompt":"override"})";
    EXPECT_THROW(hermit::llm::Tokenize(cfg, tokenize_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, converts_koboldcpp_json_schema_to_grammar)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "password";
    cfg.http_headers = R"({"X-Proxy-Token":"grammar"})";
    cfg.kc.json_to_grammar_options = R"({"schema":{"type":"object","properties":{"answer":{"type":"string"}}}})";
    cfg.timeout_connect = 3;
    cfg.timeout_request = 8;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/json_to_grammar");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "grammar");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 8 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("schema").at("type"), "object");
        return hermit::public_api::HttpResponseData{ 200, R"({"grammar":"root ::= \"ok\""})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ConvertKcJsonToGrammar(cfg, executor), R"({"grammar":"root ::= \"ok\""})");
    const hermit::public_api::HttpExecutor current_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"result":"root ::= string","success":true})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ConvertKcJsonToGrammar(cfg, current_executor), R"({"result":"root ::= string","success":true})");

    cfg.kc.json_to_grammar_options = R"({"definition":{}})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "missing JSON schema must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::llm::ConvertKcJsonToGrammar(cfg, unused_executor), hermit::CommandLineException);

    cfg.kc.json_to_grammar_options = R"({"schema":[]})";
    EXPECT_THROW(hermit::llm::ConvertKcJsonToGrammar(cfg, unused_executor), hermit::CommandLineException);
    cfg.kc.json_to_grammar_options = R"({"schema":{}})";
    for (const std::string& response_body : std::vector<std::string>{ R"({})", R"({"grammar":1})",
        R"({"result":"error","success":false})", R"({"result":1,"success":true})",
        R"({"grammar":"first","grammar":"second"})" })
    {
        const hermit::public_api::HttpExecutor malformed_grammar_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ConvertKcJsonToGrammar(cfg, malformed_grammar_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, streams_checks_and_aborts_koboldcpp_generation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "password";
    cfg.http_headers = R"({"X-Proxy-Token":"kobold-generation"})";
    cfg.llm.api_options = R"({"prompt":"hello","max_length":12,"genkey":"request-1"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 20;
    std::string received;
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&received](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/generate/stream");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "kobold-generation");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 20 });
        EXPECT_EQ(nlohmann::json::parse(request.body).at("genkey"), "request-1");
        EXPECT_TRUE(handler("event: message\ndata: {\"token\":\"hello\",\"finish_reason\":null}\n\n"));
        EXPECT_TRUE(handler("event: message\ndata: {\"token\":\"\",\"finish_reason\":\"length\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::HttpStreamHandler writer{ [&received](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    } };
    EXPECT_EQ(hermit::llm::StreamKcGeneration(cfg, stream_executor, writer).content_type, "text/event-stream");
    EXPECT_EQ(received,
        "event: message\ndata: {\"token\":\"hello\",\"finish_reason\":null}\n\n"
        "event: message\ndata: {\"token\":\"\",\"finish_reason\":\"length\"}\n\n");

    cfg.kc.generation_action = "check";
    const hermit::public_api::HttpExecutor check_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/generate/check");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("genkey"), "request-1");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "kobold-generation");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 20 });
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[{"text":"partial"}]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageKcGeneration(cfg, check_executor), R"({"results":[{"text":"partial"}]})");

    cfg.llm.api_options.clear();
    const hermit::public_api::HttpExecutor check_get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/extra/generate/check");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "kobold-generation");
        return hermit::public_api::HttpResponseData{ 200, R"({"results":[]})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageKcGeneration(cfg, check_get_executor), R"({"results":[]})");

    cfg.kc.generation_action = "abort";
    cfg.llm.api_options = R"({"prompt":"hello","max_length":12,"genkey":"request-1"})";
    const hermit::public_api::HttpExecutor abort_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/extra/abort");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("genkey"), "request-1");
        EXPECT_EQ(request.options.authorization, "Bearer password");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "kobold-generation");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":"true","done":"true"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageKcGeneration(cfg, abort_executor), R"({"success":"true","done":"true"})");

    for (const std::string& response_body : std::vector<std::string>{
             R"({"success":"true"})", R"({"success":"invalid","done":"true"})",
             R"({"success":"true","done":false})" })
    {
        const hermit::public_api::HttpExecutor invalid_abort_executor{ [&response_body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ManageKcGeneration(cfg, invalid_abort_executor), hermit::CommandLineException);
    }
}

TEST(llm_backend_parameters, gets_koboldcpp_last_generation_logprobs)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "koboldcpp";
    cfg.kc.generation_action = "logprobs";
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "secret";
    cfg.http_headers = R"({"X-Proxy-Token":"kobold-generation"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    for (const auto& [api_options, expected_method, expected_body, response_body] : std::vector<std::tuple<std::string,
        hermit::public_api::HttpMethod, std::string, std::string>>{
            { "", hermit::public_api::HttpMethod::kGet, "",
                R"({"logprobs":{"content":[{"token":" hi","logprob":-0.02,"bytes":[32,104,105],"top_logprobs":[{"token":" hi","logprob":-0.02}]}]}})" },
            { R"({"genkey":"request-1"})", hermit::public_api::HttpMethod::kPost, R"({"genkey":"request-1"})",
                R"({"logprobs":null})" }
        })
    {
        cfg.llm.api_options = api_options;
        const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, expected_method);
            EXPECT_EQ(request.host, "kobold-host");
            EXPECT_EQ(request.port, "5001");
            EXPECT_EQ(request.target, "/api/extra/last_logprobs");
            EXPECT_EQ(request.body, expected_body);
            EXPECT_EQ(request.options.authorization, "Bearer secret");
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "kobold-generation");
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::ManageKcGeneration(cfg, executor), response_body);
    }

    for (const std::string& api_options : std::vector<std::string>{ R"({"genkey":""})", R"({"genkey":1})", R"({"other":"value"})" })
    {
        cfg.llm.api_options = api_options;
        const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
        {
            ADD_FAILURE() << "invalid last_logprobs options must be rejected before transport";
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ManageKcGeneration(cfg, unused_executor), hermit::CommandLineException);
    }

    cfg.llm.api_options.clear();
    for (const std::string& response_body : std::vector<std::string>{ "[]", R"({"logprobs":[]})", R"({"logprobs":"none"})" })
    {
        const hermit::public_api::HttpExecutor invalid_response{ [&response_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            return hermit::public_api::HttpResponseData{ 200, response_body, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ManageKcGeneration(cfg, invalid_response), hermit::CommandLineException) << response_body;
    }
}

TEST(llm_backend_parameters, preserves_kobold_server_seed_default)
{
    hermit::KcParameters parameters;
    const nlohmann::json request = parameters.GetRequestForCompletions("prompt", 20);
    EXPECT_FALSE(request.contains("sampler_seed"));
    parameters.common.sampler_seed = 42;
    EXPECT_EQ(parameters.GetRequestForCompletions("prompt", 20).at("sampler_seed"), 42);
}

TEST(llm_backend_parameters, builds_and_parses_kobold_requests)
{
    hermit::KcParameters parameters;
    parameters.common.max_length_explicit = true;
    parameters.common.max_length = 64;
    parameters.common.max_context_length = 2048;
    parameters.common.temperature = 0.7;
    parameters.common.top_p = 0.9;
    parameters.common.top_k = 40.0;
    parameters.common.min_p = 0.35;
    parameters.common.mirostat = 2.0;
    parameters.common.mirostat_tau = 8.0;
    parameters.common.mirostat_eta = 0.05;
    parameters.common.dry_multiplier = 0.8;
    parameters.common.dry_allowed_length = 4;
    parameters.common.dry_base = 1.9;
    parameters.common.xtc_threshold = 0.25;
    parameters.common.xtc_probability = 0.75;
    parameters.common.smoothing_factor = 0.45;
    parameters.common.tfs = 0.65;
    parameters.common.top_a = 0.35;
    parameters.common.nsigma = 2.5;
    parameters.common.sampler_seed = 42;
    parameters.common.stop_sequence = { "END" };
    parameters.common.rep_pen = 1.15;
    parameters.common.rep_pen_range = 128;
    parameters.common.explicitly_set_fields = {
        "temperature", "top_p", "top_k", "min_p", "mirostat", "mirostat_tau", "mirostat_eta",
        "dry_multiplier", "dry_allowed_length", "dry_base", "xtc_threshold", "xtc_probability",
        "smoothing_factor", "tfs", "top_a", "nsigma", "stop_sequence", "rep_pen", "rep_pen_range"
    };
    const nlohmann::json request = parameters.GetRequestForCompletions("hello", 12) ;
    EXPECT_EQ(request.at("prompt"), "hello");
    EXPECT_EQ(request.at("max_length"), 12);
    EXPECT_EQ(request.at("max_context_length"), 2048);
    EXPECT_DOUBLE_EQ(request.at("temperature").get<double>(), 0.7);
    EXPECT_DOUBLE_EQ(request.at("top_p").get<double>(), 0.9);
    EXPECT_DOUBLE_EQ(request.at("min_p").get<double>(), 0.35);
    EXPECT_DOUBLE_EQ(request.at("tfs").get<double>(), 0.65);
    EXPECT_DOUBLE_EQ(request.at("top_a").get<double>(), 0.35);
    EXPECT_DOUBLE_EQ(request.at("nsigma").get<double>(), 2.5);
    EXPECT_EQ(request.at("top_k"), 40);
    EXPECT_EQ(request.at("sampler_seed"), 42);
    EXPECT_DOUBLE_EQ(request.at("rep_pen").get<double>(), 1.15);
    EXPECT_EQ(request.at("rep_pen_range"), 128);
    EXPECT_EQ(request.at("stop_sequence"), nlohmann::json::array({ "END" }));
    EXPECT_FALSE(request.contains("max_tokens"));
    EXPECT_EQ(parameters.ParseResponseForCompletions(R"({"results":[{"text":"answer"}]})"), "answer");
    EXPECT_EQ(parameters.ParseResponseForTokenCount(R"({"value":9})"), 9);
    EXPECT_EQ(parameters.GetTruncationLength(), 2048);
}

TEST(llm_backend_parameters, rejects_malformed_kobold_generation_responses)
{
    hermit::KcParameters parameters;
    EXPECT_THROW(parameters.ParseResponseForCompletions(R"({})"), std::exception);
    EXPECT_THROW(parameters.ParseResponseForCompletions(R"({"results":[]})"), std::exception);
    EXPECT_THROW(parameters.ParseResponseForCompletions(R"({"results":[{}]})"), std::exception);
    EXPECT_THROW(parameters.ParseResponseForCompletions(R"({"results":[{"text":3}]})"), std::exception);
}

TEST(llm_backend_parameters, maps_kobold_chat_settings_to_openai_fields)
{
    hermit::KcParameters parameters;
    parameters.common.max_length = 64;
    parameters.common.max_length_explicit = true;
    parameters.common.sampler_seed = 19;
    parameters.common.stop_sequence = { "END" };
    const nlohmann::json messages = nlohmann::json::array({ {{"role", "user"}, {"content", "hello"}} });

    const nlohmann::json request = parameters.GetRequestForChatCompletions(messages) ;
    EXPECT_EQ(request.at("max_tokens"), 64);
    EXPECT_EQ(request.at("seed"), 19);
    EXPECT_EQ(request.at("stop"), nlohmann::json::array({ "END", "{{[INPUT]}}", "{{[OUTPUT]}}" }));
    EXPECT_EQ(request.at("stop_sequence"), request.at("stop"));
}

TEST(llm_backend_parameters, maps_kobold_common_generation_options_to_chat_request)
{
    hermit::KcParameters parameters;
    auto& common{ parameters.common };
    common.max_context_length = 8192;
    common.temperature = 0.7;
    common.tfs = 0.65;
    common.top_a = 0.35;
    common.top_k = 40.0;
    common.top_p = 0.9;
    common.min_p = 0.35;
    common.typical = 0.8;
    common.frequency_penalty = 0.3;
    common.presence_penalty = -0.2;
    common.dynatemp_range = 0.4;
    common.smoothing_factor = 0.45;
    common.dynatemp_exponent = 1.4;
    common.mirostat = 2.0;
    common.mirostat_tau = 8.0;
    common.mirostat_eta = 0.05;
    common.dry_multiplier = 0.8;
    common.dry_base = 1.9;
    common.dry_allowed_length = 4;
    common.dry_penalty_last_n = 12;
    common.dry_sequence_breakers = { "STOP", "END" };
    common.xtc_threshold = 0.25;
    common.xtc_probability = 0.75;
    common.nsigma = 2.5;
    common.rep_pen = 1.15;
    common.rep_pen_range = 128;
    common.use_default_badwordsids = true;
    common.banned_tokens = { "bad word", "forbidden" };
    common.sampler_order = { 0, 1, 2, 3, 4, 5 };
    common.sampler_seed = 42;
    common.stop_sequence = { "END" };
    common.genkey = "gen-42";
    common.grammar = R"(root ::= "hello")";
    common.grammar_retain_state = true;
    common.trim_stop = false;
    common.render_special = true;
    common.bypass_eos = true;
    common.logprobs = true;
    common.explicitly_set_fields = {
        "temperature", "tfs", "top_a", "top_k", "top_p", "min_p", "typical", "presence_penalty",
        "dynatemp_range", "smoothing_factor", "dynatemp_exponent", "mirostat", "mirostat_tau", "mirostat_eta",
        "dry_multiplier", "dry_base", "dry_allowed_length", "dry_penalty_last_n", "dry_sequence_breakers",
        "xtc_threshold", "xtc_probability", "nsigma", "rep_pen", "rep_pen_range", "use_default_badwordsids",
        "banned_tokens", "sampler_order", "stop_sequence", "grammar", "grammar_retain_state", "trim_stop",
        "render_special", "bypass_eos", "logprobs"
    };
    const nlohmann::json messages = nlohmann::json::array({ { { "role", "user" }, { "content", "hello" } } });

    const nlohmann::json request = parameters.GetRequestForChatCompletions(messages);
    EXPECT_EQ(request.at("messages"), messages);
    EXPECT_EQ(request.at("max_context_length"), 8192);
    EXPECT_DOUBLE_EQ(request.at("temperature").get<double>(), 0.7);
    EXPECT_DOUBLE_EQ(request.at("tfs").get<double>(), 0.65);
    EXPECT_DOUBLE_EQ(request.at("top_a").get<double>(), 0.35);
    EXPECT_EQ(request.at("top_k"), 40);
    EXPECT_DOUBLE_EQ(request.at("top_p").get<double>(), 0.9);
    EXPECT_DOUBLE_EQ(request.at("min_p").get<double>(), 0.35);
    EXPECT_DOUBLE_EQ(request.at("typical").get<double>(), 0.8);
    EXPECT_FALSE(request.contains("frequency_penalty"));
    EXPECT_DOUBLE_EQ(request.at("presence_penalty").get<double>(), -0.2);
    EXPECT_DOUBLE_EQ(request.at("dynatemp_range").get<double>(), 0.4);
    EXPECT_DOUBLE_EQ(request.at("smoothing_factor").get<double>(), 0.45);
    EXPECT_DOUBLE_EQ(request.at("dynatemp_exponent").get<double>(), 1.4);
    EXPECT_EQ(request.at("mirostat"), 2);
    EXPECT_DOUBLE_EQ(request.at("mirostat_tau").get<double>(), 8.0);
    EXPECT_DOUBLE_EQ(request.at("mirostat_eta").get<double>(), 0.05);
    EXPECT_DOUBLE_EQ(request.at("dry_multiplier").get<double>(), 0.8);
    EXPECT_DOUBLE_EQ(request.at("dry_base").get<double>(), 1.9);
    EXPECT_EQ(request.at("dry_allowed_length"), 4);
    EXPECT_EQ(request.at("dry_penalty_last_n"), 12);
    EXPECT_EQ(request.at("dry_sequence_breakers"), nlohmann::json::array({ "STOP", "END" }));
    EXPECT_DOUBLE_EQ(request.at("xtc_threshold").get<double>(), 0.25);
    EXPECT_DOUBLE_EQ(request.at("xtc_probability").get<double>(), 0.75);
    EXPECT_DOUBLE_EQ(request.at("nsigma").get<double>(), 2.5);
    EXPECT_DOUBLE_EQ(request.at("rep_pen").get<double>(), 1.15);
    EXPECT_EQ(request.at("rep_pen_range"), 128);
    EXPECT_TRUE(request.at("use_default_badwordsids").get<bool>());
    EXPECT_EQ(request.at("banned_tokens"), nlohmann::json::array({ "bad word", "forbidden" }));
    EXPECT_EQ(request.at("sampler_order"), nlohmann::json::array({ 0, 1, 2, 3, 4, 5 }));
    EXPECT_EQ(request.at("sampler_seed"), 42);
    EXPECT_EQ(request.at("seed"), 42);
    EXPECT_EQ(request.at("stop"), nlohmann::json::array({ "END", "{{[INPUT]}}", "{{[OUTPUT]}}" }));
    EXPECT_EQ(request.at("stop_sequence"), request.at("stop"));
    EXPECT_EQ(request.at("genkey"), "gen-42");
    EXPECT_EQ(request.at("grammar"), R"(root ::= "hello")");
    EXPECT_TRUE(request.at("grammar_retain_state").get<bool>());
    EXPECT_FALSE(request.at("trim_stop").get<bool>());
    EXPECT_TRUE(request.at("render_special").get<bool>());
    EXPECT_TRUE(request.at("bypass_eos").get<bool>());
    EXPECT_TRUE(request.at("logprobs").get<bool>());
}

TEST(llm_backend_parameters, omits_unspecified_optional_kobold_fields)
{
    hermit::KcParameters parameters;
    const nlohmann::json messages = nlohmann::json::array({ { { "role", "user" }, { "content", "hello" } } });

    const nlohmann::json completion_request = parameters.GetRequestForCompletions("hello", 16);
    const nlohmann::json chat_request = parameters.GetRequestForChatCompletions(messages);
    for (const auto* field : { "temperature", "tfs", "top_a", "top_k", "top_p", "min_p", "typical",
             "dynatemp_range", "mirostat", "dry_multiplier", "xtc_threshold", "nsigma", "rep_pen",
             "rep_pen_range" })
    {
        EXPECT_FALSE(completion_request.contains(field)) << field;
        EXPECT_FALSE(chat_request.contains(field)) << field;
    }
    EXPECT_FALSE(completion_request.contains("max_tokens"));
    EXPECT_FALSE(chat_request.contains("max_tokens"));
    EXPECT_FALSE(completion_request.contains("max_length"));
    EXPECT_FALSE(chat_request.contains("max_length"));
    EXPECT_EQ(chat_request.at("stop_sequence"), nlohmann::json::array({ "{{[INPUT]}}", "{{[OUTPUT]}}" }));
    EXPECT_FALSE(completion_request.contains("sampler_order"));
    EXPECT_FALSE(chat_request.contains("sampler_order"));
    EXPECT_FALSE(completion_request.contains("genkey"));
    EXPECT_FALSE(chat_request.contains("genkey"));

    parameters.common.sampler_order = { 6, 0, 1, 3, 4, 2, 5 };
    parameters.common.genkey = "request-42";
    parameters.common.explicitly_set_fields = { "sampler_order", "genkey" };
    const nlohmann::json configured_completion_request = parameters.GetRequestForCompletions("hello", 16);
    const nlohmann::json configured_chat_request = parameters.GetRequestForChatCompletions(messages);
    const nlohmann::json expected_order{ 6, 0, 1, 3, 4, 2, 5 };
    EXPECT_EQ(configured_completion_request.at("sampler_order"), expected_order);
    EXPECT_EQ(configured_chat_request.at("sampler_order"), expected_order);
    EXPECT_EQ(configured_completion_request.at("genkey"), "request-42");
    EXPECT_EQ(configured_chat_request.at("genkey"), "request-42");
}

TEST(llm_backend_parameters, attaches_kobold_images_to_chat_user_message)
{
    hermit::KcParameters parameters;
    parameters.chat_completions.images = { "iVBORw0KGgo=" };
    const nlohmann::json messages = nlohmann::json::array({
        {{"role", "system"}, {"content", "rules"}},
        {{"role", "user"}, {"content", "look"}}
    });

    const nlohmann::json request = parameters.GetRequestForChatCompletions(messages) ;
    const nlohmann::json& content{ request.at("messages").at(1).at("content") };
    ASSERT_EQ(content.size(), 2);
    EXPECT_EQ(content.at(0), nlohmann::json({ { "type", "text" }, { "text", "look" } }));
    EXPECT_EQ(content.at(1).at("type"), "image_url");
    EXPECT_EQ(content.at(1).at("image_url").at("url"), "data:image/png;base64,iVBORw0KGgo=");
    EXPECT_FALSE(request.contains("images"));

    parameters.chat_completions.images = { "not-an-image" };
    EXPECT_THROW(parameters.GetRequestForChatCompletions(messages), std::invalid_argument);
}

TEST(llm_backend_parameters, preserves_koboldcpp_stream_generation_error_finish_reason)
{
    for (const bool is_chat : { false, true })
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "koboldcpp";
        cfg.llm.api_method = "POST";
        cfg.llm.api_content_type = "application/json";
        cfg.llm.api_path = is_chat ? "/v1/chat/completions" : "/v1/completions";
        cfg.llm.api_options = is_chat
            ? R"({"messages":[{"role":"user","content":"hi"}],"stream":true})"
            : R"({"prompt":"hi","stream":true})";
        const std::string finish_reason_error_chunk{ is_chat
            ? "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"error\"}]}\n\n"
            : "data: {\"choices\":[{\"index\":0,\"text\":\"\",\"finish_reason\":\"error\"}]}\n\n" };
        const std::string error_object_chunk{ "data: {\"error\":{\"message\":\"generation failed\"}}\n\n" };
        const std::string done_chunk{ "data: [DONE]\n\n" };
        for (const std::pair<std::string, bool> stream_error : {
            std::pair{ finish_reason_error_chunk, true },
            std::pair{ error_object_chunk, true },
            std::pair{ finish_reason_error_chunk, false } })
        {
            std::string received;
            const hermit::public_api::HttpStreamExecutor executor{ [&stream_error, &done_chunk](
                const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler& stream_handler)
            {
                EXPECT_TRUE(stream_handler(stream_error.first));
                if (stream_error.second) EXPECT_TRUE(stream_handler(done_chunk));
                return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
            } };
            const hermit::public_api::HttpStreamHandler handler{ [&received](std::string_view chunk)
            {
                received.append(chunk);
                return true;
            } };

            EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, handler), hermit::CommandLineException);
            EXPECT_EQ(received, stream_error.first + (stream_error.second ? done_chunk : std::string{}));
        }
    }
}

TEST(llm_backend_parameters, gets_koboldcpp_image_options_and_validates_object_response)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"secret"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/options");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(request.headers.size(), 1U);
        EXPECT_TRUE(request.headers.contains("X-Proxy-Token"));
        if (request.headers.contains("X-Proxy-Token")) EXPECT_EQ(request.headers.at("X-Proxy-Token"), "secret");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"sd_model_checkpoint":"model.safetensors","samples_format":"png","extension_field":{"enabled":true}})",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::GetKcImageOptions(cfg, executor));
    EXPECT_EQ(response.at("sd_model_checkpoint"), "model.safetensors");
    EXPECT_EQ(response.at("samples_format"), "png");
    EXPECT_EQ(response.at("extension_field").at("enabled"), true);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "[]", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetKcImageOptions(cfg, invalid_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::GetKcImageOptions(cfg, {}), std::invalid_argument);

    const hermit::public_api::HttpExecutor duplicate_executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"extension_field":{"enabled":false,"enabled":true}})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetKcImageOptions(cfg, duplicate_executor), hermit::CommandLineException);
}

TEST(llm_backend_parameters, classifies_invalid_koboldcpp_image_catalog_responses)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor invalid{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, "null", "application/json" };
    } };
    using Catalog = std::string (*)(const hermit::Config&, const hermit::public_api::HttpExecutor&);
    for (Catalog catalog : { &hermit::llm::GetKcImageOptions, &hermit::llm::ListKcImageUpscalers,
        &hermit::llm::ListKcImageLatentUpscaleModes, &hermit::llm::ListKcImageModels,
        &hermit::llm::ListKcImageLoras, &hermit::llm::ListKcImageSamplers, &hermit::llm::ListKcImageSchedulers })
    {
        try
        {
            catalog(cfg, invalid);
            FAIL() << "Invalid catalog response was accepted";
        }
        catch (const boost::exception& error)
        {
            const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
            const auto* status{ boost::get_error_info<hermit::error_info::FailureExitStatus>(error) };
            ASSERT_NE(origin, nullptr);
            ASSERT_NE(status, nullptr);
            EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
            EXPECT_EQ(*status, 1);
        }
    }
}

TEST(llm_backend_parameters, lists_koboldcpp_empty_latent_upscale_modes)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"secret"})";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/latent-upscale-modes");
        EXPECT_EQ(request.host, "kobold-host");
        EXPECT_EQ(request.port, "5001");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "secret");
        return hermit::public_api::HttpResponseData{ 200, "[]", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ListKcImageLatentUpscaleModes(cfg, executor), "[]");

    const hermit::public_api::HttpExecutor nonempty_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"([{"name":"latent"}])", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ListKcImageLatentUpscaleModes(cfg, nonempty_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::ListKcImageLatentUpscaleModes(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, lists_koboldcpp_image_upscalers_with_schema_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"upscaler-token"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/upscalers");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "upscaler-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"name":"ESRGAN","model_name":"4xESRGAN","model_path":"models/4xESRGAN.pth","model_url":null,"scale":4,"vendor_extension":true},{"name":"Lanczos","model_name":null,"model_path":null,"model_url":null,"scale":null}])",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::ListKcImageUpscalers(cfg, executor));
    ASSERT_EQ(response.size(), 2U);
    EXPECT_EQ(response[0].at("model_name"), "4xESRGAN");
    EXPECT_EQ(response[0].at("scale"), 4);
    EXPECT_TRUE(response[0].at("vendor_extension").get<bool>());
    EXPECT_TRUE(response[1].at("model_url").is_null());

    for (const std::string malformed_response : {
        "{}", "[{}]", R"([{"name":""}])", R"([{"name":1}])",
        R"([{"name":"ESRGAN","model_name":1}])", R"([{"name":"ESRGAN","model_path":false}])",
        R"([{"name":"ESRGAN","model_url":[]}])", R"([{"name":"ESRGAN","scale":"4"}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcImageUpscalers(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }

    const hermit::public_api::HttpExecutor failure_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "unavailable", "text/plain" };
    } };
    EXPECT_THROW(hermit::llm::ListKcImageUpscalers(cfg, failure_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::llm::ListKcImageUpscalers(cfg, {}), std::invalid_argument);
}

TEST(llm_backend_parameters, lists_koboldcpp_image_models_with_schema_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"image-model-token"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/sd-models");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "image-model-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"title":"image model","model_name":"model","hash":null,"sha256":"abc","filename":"model.safetensors","config":null,"vendor_extension":true}])",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::ListKcImageModels(cfg, executor));
    ASSERT_EQ(response.size(), 1U);
    EXPECT_EQ(response[0].at("title"), "image model");
    EXPECT_TRUE(response[0].at("hash").is_null());
    EXPECT_TRUE(response[0].at("vendor_extension").get<bool>());

    for (const std::string malformed_response : {
        "{}", "[{}]", R"([{"title":"model","model_name":"model"}])",
        R"([{"title":1,"model_name":"model","filename":"model.safetensors"}])",
        R"([{"title":"model","model_name":null,"filename":"model.safetensors"}])",
        R"([{"title":"model","model_name":"model","filename":"model.safetensors","hash":1}])",
        R"([{"title":"model","model_name":"model","filename":"model.safetensors","sha256":false}])",
        R"([{"title":"model","model_name":"model","filename":"model.safetensors","config":[]}])",
        R"([{"title":"first","title":"model","model_name":"model","filename":"model.safetensors"}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcImageModels(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
}

TEST(llm_backend_parameters, lists_koboldcpp_image_loras_with_schema_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"image-lora-token"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/loras");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "image-lora-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"name":"style","alias":"style alias","path":"loras/style.safetensors","metadata":{"ss_output_name":"style"},"vendor_extension":true}])",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::ListKcImageLoras(cfg, executor));
    ASSERT_EQ(response.size(), 1U);
    EXPECT_EQ(response[0].at("name"), "style");
    EXPECT_TRUE(response[0].at("vendor_extension").get<bool>());

    for (const std::string malformed_response : {
        "{}", "[{}]", R"([{"name":"","alias":"alias","path":"style.safetensors"}])",
        R"([{"name":"style","alias":1,"path":"style.safetensors"}])",
        R"([{"name":"style","alias":"alias","path":null}])",
        R"([{"name":"style","alias":"alias","path":"style.safetensors","metadata":[]}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcImageLoras(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
}

TEST(llm_backend_parameters, lists_koboldcpp_image_samplers_with_schema_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.http_headers = R"({"X-Proxy-Token":"sampler-token"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/samplers");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "sampler-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"name":"Euler a","aliases":["k_euler_a"],"options":{},"vendor_extension":true}])", "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::ListKcImageSamplers(cfg, executor));
    ASSERT_EQ(response.size(), 1U);
    EXPECT_EQ(response[0].at("name"), "Euler a");
    EXPECT_TRUE(response[0].at("vendor_extension").get<bool>());

    for (const std::string malformed_response : {
        "{}", "[{}]", R"([{"name":""}])", R"([{"name":"Euler","aliases":"invalid"}])",
        R"([{"name":"Euler","options":[]}])", R"([{"name":"Euler","options":{}}])",
        R"([{"name":"Euler","aliases":[]}])",
        R"([{"name":"Euler","aliases":[],"options":{"beta":1}}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcImageSamplers(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
}

TEST(llm_backend_parameters, lists_koboldcpp_image_schedulers_with_schema_validation)
{
    hermit::Config cfg;
    cfg.backend_connection.host = "kobold-host";
    cfg.backend_connection.port = "5001";
    cfg.backend_connection.api_key = "server-password";
    cfg.http_headers = R"({"X-Proxy-Token":"scheduler-token"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/sdapi/v1/schedulers");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "scheduler-token");
        EXPECT_FALSE(request.options.authorization.has_value());
        return hermit::public_api::HttpResponseData{ 200,
            R"([{"name":"Euler","label":"Euler scheduler","aliases":["k_euler"],"default_rho":0.5,"need_inner_model":false,"vendor_extension":true},{"name":"DDIM","label":"DDIM","aliases":null,"default_rho":null,"need_inner_model":null}])",
            "application/json" };
    } };
    const nlohmann::json response = nlohmann::json::parse(hermit::llm::ListKcImageSchedulers(cfg, executor));
    ASSERT_EQ(response.size(), 2U);
    EXPECT_EQ(response[0].at("name"), "Euler");
    EXPECT_EQ(response[0].at("label"), "Euler scheduler");
    EXPECT_EQ(response[0].at("aliases"), nlohmann::json::array({ "k_euler" }));
    EXPECT_DOUBLE_EQ(response[0].at("default_rho").get<double>(), 0.5);
    EXPECT_FALSE(response[0].at("need_inner_model").get<bool>());
    EXPECT_TRUE(response[0].at("vendor_extension").get<bool>());
    EXPECT_TRUE(response[1].at("aliases").is_null());
    EXPECT_TRUE(response[1].at("default_rho").is_null());
    EXPECT_TRUE(response[1].at("need_inner_model").is_null());

    for (const std::string malformed_response : {
        "{}", "[{}]", R"([{"name":""}])", R"([{"name":"Euler"}])",
        R"([{"name":"Euler","label":false}])", R"([{"name":"Euler","label":"Euler","aliases":"bad"}])",
        R"([{"name":"Euler","label":"Euler","default_rho":"bad"}])",
        R"([{"name":"Euler","label":"Euler","need_inner_model":1}])" })
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&malformed_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, malformed_response, "application/json" };
        } };
        EXPECT_THROW(hermit::llm::ListKcImageSchedulers(cfg, invalid_executor), hermit::CommandLineException)
            << malformed_response;
    }
}
