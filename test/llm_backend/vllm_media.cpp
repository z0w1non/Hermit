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
        const std::string events{ "data: {\"object\":\"image.edit.chunk\",\"type\":\"ar_delta\",\"created\":1,\"model\":\"fixture\",\"delta\":\"edited text\"}\n\n"
            "data: {\"object\":\"image.edit.chunk\",\"type\":\"image\",\"created\":1,\"model\":\"fixture\",\"output_format\":\"png\",\"size\":\"1x1\",\"data\":[{\"b64_json\":\"" + png_base64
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
    const hermit::public_api::HttpExecutor wrong_delete_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"other","deleted":true})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::DeleteVllmOmniVideo(cfg, wrong_delete_executor), hermit::CommandLineException);

    const hermit::public_api::HttpExecutor wrong_id_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"other","status":"completed"})", "application/json" };
    } };
    try
    {
        hermit::llm::GetVllmOmniVideo(cfg, wrong_id_executor);
        FAIL() << "Expected a backend response failure";
    }
    catch (const hermit::CommandLineException& error)
    {
        const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
        ASSERT_NE(origin, nullptr);
        EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
    }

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

    no_depth_response.erase("inverse");
    no_depth_response.erase("cameras");
    no_depth_response.erase("frame_indices");
    const hermit::llm::VllmOmniVideoDepthResult upstream_result{
        hermit::llm::EstimateVllmOmniVideoDepth(cfg, no_depth_executor, reader) };
    EXPECT_EQ(upstream_result.video_data, video);
    cfg.llm.api_options = R"({"frame_stride":2})";
    EXPECT_THROW(hermit::llm::EstimateVllmOmniVideoDepth(cfg, no_depth_executor, reader), hermit::CommandLineException);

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

