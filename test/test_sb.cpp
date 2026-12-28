#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "config.hpp"
#include "errors.hpp"
#include "generation.hpp"
#include "tcp.hpp"

namespace
{
    std::string MakeWavResponseBody()
    {
        return std::string{ "RIFF\0\0\0\0WAVE", 12 };
    }
}

TEST(sb, request_url)
{
    hermit::SbParameters parameters;
    parameters.host = "127.0.0.1";
    parameters.port = "5000";
    const std::string url{ hermit::sb::MakeRequestUrl("/voice", parameters, "hello world") };
    EXPECT_FALSE(url.empty());
    EXPECT_THAT(url, testing::HasSubstr("hello"));
}

TEST(sb, request_url_includes_optional_parameters)
{
    hermit::SbParameters parameters;
    parameters.host = "localhost";
    parameters.port = "5001";
    parameters.model_name = "model";
    parameters.speaker_name = "speaker";
    parameters.encoding = "utf-8";
    parameters.sdp_ratio = 0.35;
    parameters.noise = 0.45;
    parameters.noisew = 0.55;
    parameters.length = 1.25;
    parameters.language = "JP";
    parameters.auto_split = false;
    parameters.split_interval = 0.75;
    parameters.assist_text = "assist";
    parameters.assist_text_weight = 0.65;
    parameters.style = "calm";
    parameters.style_weight = 0.85;
    parameters.reference_audio_path = "reference.wav";
    const std::string url{ hermit::sb::MakeRequestUrl("/voice", parameters, "hello world") };
    EXPECT_THAT(url, testing::HasSubstr("model_name=model"));
    EXPECT_THAT(url, testing::HasSubstr("speaker_name=speaker"));
    EXPECT_THAT(url, testing::HasSubstr("encoding=utf-8"));
    EXPECT_THAT(url, testing::HasSubstr("sdp_ratio=0.35"));
    EXPECT_THAT(url, testing::HasSubstr("noise=0.45"));
    EXPECT_THAT(url, testing::HasSubstr("noisew=0.55"));
    EXPECT_THAT(url, testing::HasSubstr("length=1.25"));
    EXPECT_THAT(url, testing::HasSubstr("language=JP"));
    EXPECT_THAT(url, testing::HasSubstr("auto_split=false"));
    EXPECT_THAT(url, testing::HasSubstr("split_interval=0.75"));
    EXPECT_THAT(url, testing::HasSubstr("assist_text=assist"));
    EXPECT_THAT(url, testing::HasSubstr("assist_text_weight=0.65"));
    EXPECT_THAT(url, testing::HasSubstr("style=calm"));
    EXPECT_THAT(url, testing::HasSubstr("style_weight=0.85"));
    EXPECT_THAT(url, testing::HasSubstr("reference_audio_path=reference.wav"));
}

TEST(sb, omits_optional_voice_parameters_when_unspecified)
{
    const std::string url{ hermit::sb::MakeRequestUrl("/voice", hermit::SbParameters{}, "hello") };
    EXPECT_THAT(url, testing::Not(testing::HasSubstr("language=")));
    EXPECT_THAT(url, testing::Not(testing::HasSubstr("assist_text=")));
    EXPECT_THAT(url, testing::Not(testing::HasSubstr("assist_text_weight=")));
    EXPECT_THAT(url, testing::Not(testing::HasSubstr("style=")));
    EXPECT_THAT(url, testing::Not(testing::HasSubstr("style_weight=")));
    EXPECT_THAT(url, testing::Not(testing::HasSubstr("reference_audio_path=")));
}

TEST(sb, request_url_uses_ids_when_names_are_empty)
{
    hermit::SbParameters parameters;
    parameters.model_id = 2;
    parameters.speaker_id = 7;
    const std::string url{ hermit::sb::MakeRequestUrl("/voice", parameters, "hello") };
    EXPECT_THAT(url, testing::HasSubstr("model_id=2"));
    EXPECT_THAT(url, testing::HasSubstr("speaker_id=7"));
    EXPECT_THAT(url, testing::Not(testing::HasSubstr("model_name=")));
    EXPECT_THAT(url, testing::Not(testing::HasSubstr("speaker_name=")));
}

TEST(sb, injects_request_executor)
{
    hermit::Config cfg;
    cfg.sb.host = "localhost";
    cfg.sb.port = "5000";
    cfg.sb.target = "/voice";
    cfg.http_headers = R"({"X-Proxy-Token":"style-bert-vits2"})";
    const hermit::Tcp::RequestExecutor executor = [](std::string_view host, std::string_view port, const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(host, "localhost");
        EXPECT_EQ(port, "5000");
        EXPECT_THAT(std::string{ request.target() }, testing::HasSubstr("text=hello"));
        EXPECT_EQ(request["X-Proxy-Token"], "style-bert-vits2");
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = MakeWavResponseBody();
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.prepare_payload();
        return response;
    };
    EXPECT_EQ(hermit::sb::SendRequest(cfg, "hello", executor), MakeWavResponseBody());
}

TEST(sb, rejects_non_success_status_from_injected_executors)
{
    hermit::Config cfg;
    const hermit::Tcp::RequestExecutor tcp_executor{ [](std::string_view, std::string_view, const hermit::Tcp::Request&)
    {
        return hermit::Tcp::Response{ boost::beast::http::status::internal_server_error, 0 };
    } };
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 500, "server error" };
    } };

    EXPECT_THROW(hermit::sb::SendRequest(cfg, "text", tcp_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::SendRequest(cfg, "text", http_executor), hermit::HttpStatusException);
}

TEST(sb, injects_read_only_model_status_and_phoneme_requests)
{
    hermit::Config cfg;
    cfg.sb.host = "sb.example";
    cfg.sb.port = "5001";
    const std::string model_info{ R"({"0":{"config_path":"models/model/config.json","model_path":"models/model/G_1000.pth","device":"cuda:0","spk2id":{"speaker":0},"id2spk":{"0":"speaker"},"style2id":{"Neutral":0},"loader":"future"}})" };
    const std::string status{ R"({"devices":["cpu","cuda:0"],"cpu_percent":15.2,"memory_total":16000,"memory_available":8000,"memory_used":8000,"memory_percent":50.0,"gpu":[{"gpu_id":0,"gpu_load":0.5,"gpu_memory":{"total":8192.0,"used":1024.5,"free":7167.5}}],"vendor_extension":{"active":true}})" };
    const std::string phonemes{ R"([["コ",0],["ン",1],["ニ",1],["チ",1],["ハ",0]])" };
    std::vector<hermit::public_api::HttpRequestData> requests;
    const hermit::public_api::HttpExecutor executor{ [&requests, &model_info, &status, &phonemes](const hermit::public_api::HttpRequestData& request)
    {
        requests.push_back(request);
        const std::string& body{ request.target == "/models/info" ? model_info
            : request.target == "/status" ? status : phonemes };
        return hermit::public_api::HttpResponseData{ 200, body };
    } };

    EXPECT_EQ(hermit::sb::GetModelsInfo(cfg, executor).at("0").at("spk2id").at("speaker"), 0);
    const nlohmann::json status_result = hermit::sb::GetStatus(cfg, executor) ;
    EXPECT_EQ(status_result.at("gpu").at(0).at("gpu_memory").at("free"), 7167.5);
    EXPECT_EQ(status_result.at("vendor_extension").at("active"), true);
    EXPECT_EQ(hermit::sb::GetPhonemes(cfg, "こんにちは 世界", executor), nlohmann::json::parse(phonemes));

    ASSERT_EQ(requests.size(), 3);
    EXPECT_EQ(requests[0].method, hermit::public_api::HttpMethod::kGet);
    EXPECT_EQ(requests[0].target, "/models/info");
    EXPECT_EQ(requests[1].method, hermit::public_api::HttpMethod::kGet);
    EXPECT_EQ(requests[1].target, "/status");
    EXPECT_EQ(requests[2].method, hermit::public_api::HttpMethod::kPost);
    EXPECT_THAT(requests[2].target, testing::HasSubstr("/g2p?text="));
    EXPECT_THAT(requests[2].target, testing::Not(testing::HasSubstr("こんにちは 世界")));
    EXPECT_EQ(requests[2].body, "");
}

TEST(sb, forwards_proxy_headers_to_typed_fastapi_operations)
{
    hermit::Config cfg;
    cfg.http_headers = R"({"X-Proxy-Token":"style-bert-vits2"})";
    cfg.sb.target = "/voice";
    std::vector<hermit::public_api::HttpRequestData> requests;
    const std::string model_info{ R"({"0":{"config_path":"config.json","model_path":"model.pth","device":"cpu","spk2id":{},"id2spk":{},"style2id":{}}})" };
    const std::string status{ R"({"devices":[],"cpu_percent":0,"memory_total":0,"memory_available":0,"memory_used":0,"memory_percent":0,"gpu":[]})" };
    const hermit::public_api::HttpExecutor executor{ [&requests, &model_info, &status](const hermit::public_api::HttpRequestData& request)
    {
        requests.push_back(request);
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "style-bert-vits2");
        if (request.target == "/models/info" || request.target == "/models/refresh")
            return hermit::public_api::HttpResponseData{ 200, model_info };
        if (request.target == "/status") return hermit::public_api::HttpResponseData{ 200, status };
        if (request.target.starts_with("/g2p?")) return hermit::public_api::HttpResponseData{ 200, "[]" };
        return hermit::public_api::HttpResponseData{ 200, MakeWavResponseBody(), "audio/wav", true };
    } };

    EXPECT_EQ(hermit::sb::SendRequest(cfg, "hello", executor), MakeWavResponseBody());
    EXPECT_EQ(hermit::sb::SendPostRequest(cfg, "hello", executor), MakeWavResponseBody());
    EXPECT_TRUE(hermit::sb::GetModelsInfo(cfg, executor).contains("0"));
    EXPECT_TRUE(hermit::sb::RefreshModels(cfg, executor).contains("0"));
    EXPECT_TRUE(hermit::sb::GetStatus(cfg, executor).contains("gpu"));
    EXPECT_TRUE(hermit::sb::GetPhonemes(cfg, "hello", executor).empty());
    EXPECT_EQ(hermit::sb::GetAudio(cfg, "audio.wav", executor), MakeWavResponseBody());
    EXPECT_EQ(requests.size(), 7U);
}

TEST(sb, rejects_malformed_g2p_response_entries)
{
    hermit::Config cfg{};
    for (const std::string& body : {
        "{}",
        "[\"コ\"]",
        "[[\"コ\"]]",
        "[[\"コ\",\"1\"]]",
        "[[\"\",1]]",
        "[[\"コ\",1,2]]"
    })
    {
        const hermit::public_api::HttpExecutor executor{ [&body](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, body };
        } };
        EXPECT_THROW(hermit::sb::GetPhonemes(cfg, "text", executor), hermit::CommandLineException) << body;
    }
}

TEST(sb, refreshes_models_with_post_json_and_returns_model_listing)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/models/refresh");
        EXPECT_EQ(request.body, "{}");
        EXPECT_EQ(request.content_type, "application/json");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"0":{"config_path":"models/model/config.json","model_path":"models/model/G_1000.pth","device":"cpu","spk2id":{},"id2spk":{},"style2id":{}}})" };
    } };

    EXPECT_EQ(hermit::sb::RefreshModels(cfg, executor).at("0").at("model_path"), "models/model/G_1000.pth");
}

TEST(sb, exposes_post_voice_and_binary_audio_download)
{
    hermit::Config cfg;
    cfg.sb.target = "/voice";
    std::vector<hermit::public_api::HttpRequestData> requests;
    const hermit::public_api::HttpExecutor executor{ [&requests](const hermit::public_api::HttpRequestData& request)
    {
        requests.push_back(request);
        return hermit::public_api::HttpResponseData{ 200, MakeWavResponseBody(), "audio/wav", true };
    } };

    EXPECT_EQ(hermit::sb::SendPostRequest(cfg, "hello", executor), MakeWavResponseBody());
    EXPECT_EQ(hermit::sb::GetAudio(cfg, "/srv/models/speech clip.wav", executor), MakeWavResponseBody());

    ASSERT_EQ(requests.size(), 2);
    EXPECT_EQ(requests[0].method, hermit::public_api::HttpMethod::kPost);
    EXPECT_THAT(requests[0].target, testing::HasSubstr("/voice?text=hello"));
    EXPECT_EQ(requests[1].method, hermit::public_api::HttpMethod::kGet);
    EXPECT_THAT(requests[1].target, testing::HasSubstr("/tools/get_audio?path="));
    EXPECT_THAT(requests[1].target, testing::Not(testing::HasSubstr("/srv/models/speech clip.wav")));
}

TEST(sb, requests_audio_with_configured_route_and_encoded_path)
{
    hermit::Config cfg{};
    cfg.sb.audio_target = "/tools/GetAudio";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_THAT(request.target, testing::StartsWith("/tools/GetAudio?path="));
        EXPECT_THAT(request.target, testing::Not(testing::HasSubstr("/srv/models/speech clip.wav")));
        return hermit::public_api::HttpResponseData{ 200, MakeWavResponseBody(), "audio/wav", true };
    } };
    EXPECT_EQ(hermit::sb::GetAudio(cfg, "/srv/models/speech clip.wav", executor), MakeWavResponseBody());
}

TEST(sb, retrieves_audio_through_injected_tcp_executor)
{
    hermit::Config cfg{};
    cfg.sb.host = "sb.example";
    cfg.sb.port = "5001";
    const hermit::Tcp::RequestExecutor executor{ [](std::string_view host, std::string_view port, const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(host, "sb.example");
        EXPECT_EQ(port, "5001");
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_THAT(std::string{ request.target() }, testing::StartsWith("/tools/get_audio?path="));
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = MakeWavResponseBody();
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.prepare_payload();
        return response;
    } };
    EXPECT_EQ(hermit::sb::GetAudio(cfg, "/srv/models/speech.wav", executor), MakeWavResponseBody());
}

TEST(sb, rejects_audio_responses_with_invalid_content_type_or_wav_signature)
{
    hermit::Config cfg{};
    const hermit::public_api::HttpExecutor invalid_content_type_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, MakeWavResponseBody(), "application/octet-stream", true };
    } };
    const hermit::public_api::HttpExecutor invalid_wav_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not a wav file", "audio/wav", true };
    } };
    const hermit::Tcp::RequestExecutor invalid_tcp_wav_executor{ [](std::string_view, std::string_view,
        const hermit::Tcp::Request&)
    {
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = "not a wav file";
        response.set(boost::beast::http::field::content_type, "audio/wav");
        response.prepare_payload();
        return response;
    } };

    EXPECT_THROW(hermit::sb::SendRequest(cfg, "text", invalid_content_type_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::sb::SendPostRequest(cfg, "text", invalid_wav_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::sb::GetAudio(cfg, "audio.wav", invalid_content_type_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::sb::GetAudio(cfg, "audio.wav", invalid_tcp_wav_executor), hermit::CommandLineException);
}

TEST(sb, metadata_and_status_operations_propagate_http_and_json_errors)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor failed_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 503, "unavailable" };
    } };
    const hermit::public_api::HttpExecutor invalid_json_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not-json" };
    } };
    const hermit::public_api::HttpExecutor invalid_schema_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"ok":true})" };
    } };

    EXPECT_THROW(hermit::sb::GetModelsInfo(cfg, failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::RefreshModels(cfg, failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::GetStatus(cfg, failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::GetPhonemes(cfg, "text", failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::SendPostRequest(cfg, "text", failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::GetAudio(cfg, "audio.wav", failed_executor), hermit::HttpStatusException);
    try { hermit::sb::GetStatus(cfg, invalid_json_executor); FAIL(); }
    catch (const hermit::CommandLineException& error)
    {
        const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
        ASSERT_NE(origin, nullptr);
        EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
    }
    EXPECT_THROW(hermit::sb::GetModelsInfo(cfg, invalid_schema_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::sb::RefreshModels(cfg, invalid_schema_executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::sb::GetStatus(cfg, invalid_schema_executor), hermit::CommandLineException);
}

TEST(sb, backend_response_errors_do_not_echo_server_data)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"private-server-value":{}})" };
    } };
    try { hermit::sb::GetModelsInfo(cfg, executor); FAIL(); }
    catch (const hermit::CommandLineException& error)
    {
        const auto* description{ boost::get_error_info<hermit::error_info::Description>(error) };
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(description->find("private-server-value"), std::string::npos);
    }
}
