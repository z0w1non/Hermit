#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "config.hpp"
#include "errors.hpp"
#include "generation.hpp"
#include "tcp.hpp"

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
    parameters.assist_text = "assist";
    parameters.style = "calm";
    const std::string url{ hermit::sb::MakeRequestUrl("/voice", parameters, "hello world") };
    EXPECT_THAT(url, testing::HasSubstr("model_name=model"));
    EXPECT_THAT(url, testing::HasSubstr("speaker_name=speaker"));
    EXPECT_THAT(url, testing::HasSubstr("assist_text=assist"));
    EXPECT_THAT(url, testing::HasSubstr("style=calm"));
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
    const hermit::Tcp::RequestExecutor executor = [](std::string_view host, std::string_view port, const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(host, "localhost");
        EXPECT_EQ(port, "5000");
        EXPECT_THAT(std::string{ request.target() }, testing::HasSubstr("text=hello"));
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = "audio-data";
        response.prepare_payload();
        return response;
    };
    EXPECT_EQ(hermit::sb::SendRequest(cfg, "hello", executor), "audio-data");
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
    std::vector<hermit::public_api::HttpRequestData> requests;
    const hermit::public_api::HttpExecutor executor{ [&requests](const hermit::public_api::HttpRequestData& request)
    {
        requests.push_back(request);
        return hermit::public_api::HttpResponseData{ 200, R"({"ok":true})" };
    } };

    EXPECT_EQ(hermit::sb::GetModelsInfo(cfg, executor).at("ok"), true);
    EXPECT_EQ(hermit::sb::GetStatus(cfg, executor).at("ok"), true);
    EXPECT_EQ(hermit::sb::GetPhonemes(cfg, "こんにちは 世界", executor).at("ok"), true);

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

TEST(sb, refreshes_models_with_post_json_and_returns_model_listing)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/models/refresh");
        EXPECT_EQ(request.body, "{}");
        EXPECT_EQ(request.content_type, "application/json");
        return hermit::public_api::HttpResponseData{ 200, R"({"0":{"model_path":"model.pth"}})" };
    } };

    EXPECT_EQ(hermit::sb::RefreshModels(cfg, executor).at("0").at("model_path"), "model.pth");
}

TEST(sb, exposes_post_voice_and_binary_audio_download)
{
    hermit::Config cfg;
    cfg.sb.target = "/voice";
    std::vector<hermit::public_api::HttpRequestData> requests;
    const hermit::public_api::HttpExecutor executor{ [&requests](const hermit::public_api::HttpRequestData& request)
    {
        requests.push_back(request);
        return hermit::public_api::HttpResponseData{ 200, std::string{ "\0\1\2", 3 }, "audio/wav", true };
    } };

    EXPECT_EQ(hermit::sb::SendPostRequest(cfg, "hello", executor), std::string("\0\1\2", 3));
    EXPECT_EQ(hermit::sb::GetAudio(cfg, "C:\\models\\speech.wav", executor), std::string("\0\1\2", 3));

    ASSERT_EQ(requests.size(), 2);
    EXPECT_EQ(requests[0].method, hermit::public_api::HttpMethod::kPost);
    EXPECT_THAT(requests[0].target, testing::HasSubstr("/voice?text=hello"));
    EXPECT_EQ(requests[1].method, hermit::public_api::HttpMethod::kGet);
    EXPECT_THAT(requests[1].target, testing::HasSubstr("/tools/GetAudio?path="));
    EXPECT_THAT(requests[1].target, testing::Not(testing::HasSubstr("C:\\models\\speech.wav")));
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

    EXPECT_THROW(hermit::sb::GetModelsInfo(cfg, failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::RefreshModels(cfg, failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::GetStatus(cfg, failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::GetPhonemes(cfg, "text", failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::SendPostRequest(cfg, "text", failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::GetAudio(cfg, "audio.wav", failed_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sb::GetStatus(cfg, invalid_json_executor), nlohmann::json::exception);
}
