#include "scoped_temp_directory.hpp"
#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include <filesystem>
#include <functional>
#include <tuple>
#include <vector>

#include "config.hpp"
#include "errors.hpp"
#include "generation.hpp"
#include "tcp.hpp"
#include "filesystem.hpp"
#include "public_http_adapter.hpp"
#include "backend_failure_internal.hpp"
#include "sd_gradio_api_internal.hpp"

TEST(sd, encodes_gradio_file_paths_as_url_segments_with_slashes)
{
    EXPECT_EQ(hermit::sd::internal::EncodeGradioFilePath("C:\\dir/a b#%?.png"),
        "C%3A%5Cdir/a%20b%23%25%3F.png");
    EXPECT_EQ(hermit::sd::internal::EncodeGradioFilePath("/tmp/~a_-.png"), "/tmp/~a_-.png");
    EXPECT_THROW(hermit::sd::internal::EncodeGradioFilePath("/tmp/../file"), std::invalid_argument);
}

TEST(sd, rejects_duplicate_api_json_before_transport)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_action = "request";
    cfg.stable_diffusion.api_method = "POST";
    cfg.stable_diffusion.api_path = "/fixture";
    cfg.stable_diffusion.api_options = R"({"key":1,"\u006bey":2})";
    const hermit::public_api::HttpExecutor executor{ [](const auto&) -> hermit::public_api::HttpResponseData
        { ADD_FAILURE() << "Unexpected HTTP request"; return {}; } };
    EXPECT_THROW(hermit::sd::MakeApiRequest(cfg, executor), std::invalid_argument);
}

TEST(sd, stream_preserves_retry_after_metadata)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_method = "GET";
    cfg.stable_diffusion.api_path = "/fixture";
    const hermit::public_api::HttpStreamExecutor executor{ [](const auto&, const auto&)
    {
        return hermit::public_api::HttpStreamResponseData{ 429, "text/plain", false, 0, { { "Retry-After", "17" } } };
    } };
    try
    {
        hermit::sd::StreamApiRequest(cfg, executor, [](std::string_view) { return true; });
        FAIL() << "Expected status failure";
    }
    catch (const hermit::HttpStatusException& error)
    {
        const auto* seconds = boost::get_error_info<hermit::internal::RetryAfterSeconds>(error);
        ASSERT_NE(seconds, nullptr);
        EXPECT_EQ(*seconds, 17U);
    }
}

TEST(sd, png_parameter_serialization)
{
    hermit::StableDiffusionParameters parameters;
    parameters.common.steps = 20;
    parameters.common.cfg_scale = 7.5;
    const std::string result{ hermit::sd::MakePngParameters(parameters, "prompt", "negative") };
    EXPECT_THAT(result, testing::HasSubstr("prompt"));
    EXPECT_THAT(result, testing::HasSubstr("negative"));
    EXPECT_THAT(result, testing::HasSubstr("Steps: 20"));
}

TEST(sd, builds_txt2img_request_with_optional_scripts)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.common.sampler_name = "Euler a";
    cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable = true;
    cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_model = "face_yolov8n.pt";
    cfg.stable_diffusion.abg_remover_enable = true;
    const nlohmann::json request = hermit::sd::MakeRequest(cfg, "prompt", "negative") ;
    EXPECT_EQ(request.at("prompt"), "prompt");
    EXPECT_EQ(request.at("negative_prompt"), "negative");
    EXPECT_EQ(request.at("sampler_name"), "Euler a");
    EXPECT_EQ(request.at("alwayson_scripts").at("ADetailer").at("args").at(2).at("ad_model"), "face_yolov8n.pt");
    EXPECT_EQ(request.at("script_name"), "abg remover");
}

TEST(sd, rejects_disabled_image_return_in_request_configuration)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.common.send_images = false;
    EXPECT_THROW(hermit::sd::MakeRequest(cfg, "prompt", "negative"), std::invalid_argument);
}

TEST(sd, rejects_disabled_image_return_from_generation_options)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.generation_options = R"({"send_images":false})";
    EXPECT_THROW(hermit::sd::MakeRequest(cfg, "prompt", "negative"), std::invalid_argument);
}

TEST(sd, rejects_non_boolean_image_return_from_generation_options)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    for (const char* value : { R"({"send_images":null})", R"({"send_images":"false"})",
        R"({"send_images":0})", R"({"send_images":{}})" })
    {
        cfg.stable_diffusion.generation_options = value;
        EXPECT_THROW(hermit::sd::MakeRequest(cfg, "prompt", "negative"), std::invalid_argument);
    }
    cfg.stable_diffusion.generation_options = R"({"send_images":true,"custom_extension":{"enabled":true}})";
    const auto request = hermit::sd::MakeRequest(cfg, "prompt", "negative");
    EXPECT_EQ(request.at("send_images"), true);
    EXPECT_EQ(request.at("custom_extension").at("enabled"), true);
}

TEST(sd, serializes_shared_generation_seed_for_txt2img_and_img2img)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.common.seed = 731;
    const nlohmann::json txt2img_request = hermit::sd::MakeRequest(cfg, "prompt", "negative");
    EXPECT_EQ(txt2img_request.at("seed"), 731);

    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kImg2img;
    cfg.stable_diffusion.img2img.init_images = { "init.png" };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "image" };
    } };
    const nlohmann::json img2img_request = hermit::sd::MakeRequest(cfg, "prompt", "negative", reader);
    EXPECT_EQ(img2img_request.at("seed"), 731);
}

TEST(sd, omits_unspecified_seed_to_preserve_upstream_random_default)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    const nlohmann::json txt2img_request = hermit::sd::MakeRequest(cfg, "prompt", "negative");
    EXPECT_FALSE(txt2img_request.contains("seed"));

    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kImg2img;
    cfg.stable_diffusion.img2img.init_images = { "init.png" };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "image" };
    } };
    const nlohmann::json img2img_request = hermit::sd::MakeRequest(cfg, "prompt", "negative", reader);
    EXPECT_FALSE(img2img_request.contains("seed"));
}

TEST(sd, serializes_classifier_free_guidance_scales)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.common.cfg_scale = 8.5;
    const nlohmann::json txt2img_request = hermit::sd::MakeRequest(cfg, "prompt", "negative");
    EXPECT_DOUBLE_EQ(txt2img_request.at("cfg_scale").get<double>(), 8.5);

    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kImg2img;
    cfg.stable_diffusion.img2img.init_images = { "init.png" };
    cfg.stable_diffusion.img2img.image_cfg_scale = 0.75;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "image" };
    } };
    const nlohmann::json img2img_request = hermit::sd::MakeRequest(cfg, "prompt", "negative", reader);
    EXPECT_DOUBLE_EQ(img2img_request.at("cfg_scale").get<double>(), 8.5);
    EXPECT_DOUBLE_EQ(img2img_request.at("image_cfg_scale").get<double>(), 0.75);
}

TEST(sd, calls_queued_gradio_function_over_websocket)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "https://localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_gradio_fn_index = 1;
    cfg.stable_diffusion.api_options = R"(["hello",7])";
    cfg.stable_diffusion.api_gradio_session_hash = "shared-session";
    cfg.stable_diffusion.api_gradio_path_prefix = "/webui/";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        EXPECT_EQ(request.target, "/webui/config");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        response.body = R"({"version":"3.41.2","enable_queue":true,"dependencies":[{}, {"backend_fn":true,"inputs":[],"queue":true}]})";
        return response;
    } };
    std::vector<std::string> received;
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "localhost");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.target, "/webui/queue/join");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        std::string outgoing;
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(handler({ R"({"msg":"send_hash"})", false }));
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        EXPECT_EQ(nlohmann::json::parse(outgoing), nlohmann::json({ {"fn_index",1}, {"session_hash","shared-session"} }));
        EXPECT_TRUE(handler({ R"({"msg":"send_data"})", false }));
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kMessage);
        const nlohmann::json sent = nlohmann::json::parse(outgoing);
        EXPECT_EQ(sent.at("data"), nlohmann::json::array({ "hello", 7 }));
        EXPECT_EQ(sent.at("fn_index"), 1);
        EXPECT_FALSE(handler({ R"({"msg":"process_completed","success":true,"output":{"data":["result"]}})", false }));
        EXPECT_EQ(source(outgoing), hermit::public_api::WebsocketMessageSourceResult::kDone);
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [&](const hermit::public_api::WebsocketMessage& message)
    {
        received.push_back(message.data);
        return true;
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, {}, {}));
    EXPECT_EQ(http_calls, 1);
    EXPECT_EQ(received.size(), 3U);
}

TEST(sd, rejects_duplicate_gradio_websocket_message_type)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = "[]";
    const hermit::public_api::HttpExecutor http{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"version":"3.41.2","enable_queue":true,"dependencies":[{"backend_fn":true,"inputs":[],"queue":true}]})" };
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket{ [](const auto&, const auto&, const auto& receive)
    {
        receive({ R"({"msg":"send_hash","m\u0073g":"send_data"})", false });
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&)
    {
        ADD_FAILURE() << "Duplicate message type must not reach the consumer";
        return true;
    } };
    EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http, websocket, {}, handler, {}, {}), std::invalid_argument);
}

TEST(sd, calls_modern_gradio_api_and_consumes_sse_result)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_gradio_session_hash = "shared-session";
    cfg.stable_diffusion.api_gradio_path_prefix = "/mounted";
    cfg.stable_diffusion.api_options = R"(["hello",7])";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/mounted/call/predict");
        EXPECT_EQ(request.content_type, "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("data"), nlohmann::json::array({ "hello", 7 }));
        EXPECT_EQ(body.at("session_hash"), "shared-session");
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        response.body = R"({"event_id":"event-123"})";
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        ADD_FAILURE() << "Modern Gradio call must use HTTP and SSE";
    } };
    std::vector<std::string> output;
    const hermit::public_api::WebsocketMessageHandler handler{ [&](const hermit::public_api::WebsocketMessage& message)
    {
        EXPECT_FALSE(message.binary);
        output.push_back(message.data);
        return true;
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/mounted/call/predict/event-123");
        EXPECT_TRUE(stream_handler("event: gener"));
        EXPECT_TRUE(stream_handler("ating\r\ndata: [\"partial\"]\r"));
        EXPECT_TRUE(stream_handler("\n\r\n"));
        EXPECT_TRUE(stream_handler("event: complete\ndata: [\"done\",42]\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream; charset=utf-8" };
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, stream_executor, handler, {}, {}));
    EXPECT_EQ(http_calls, 1);
    EXPECT_EQ(output, (std::vector<std::string>{ R"(["done",42])" }));
}

TEST(sd, uploads_local_files_for_modern_gradio_calls_and_forwards_headers)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_gradio_path_prefix = "/mounted";
    cfg.stable_diffusion.api_options = R"([null,null,{"file":{"path":"input.png"},"files":[{"path":"second.wav"}],"url":{"path":"https://example.test/image.png"}}])";
    cfg.stable_diffusion.api_gradio_files = R"({"0":"indexed.png","1":["front.png","back.png"]})";
    cfg.http_headers = R"({"Cookie":"session=123"})";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        EXPECT_EQ(request.headers.at("Cookie"), "session=123");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        if (request.target == "/mounted/gradio_api/upload")
        {
            EXPECT_TRUE(request.content_type.starts_with("multipart/form-data; boundary="));
            EXPECT_NE(request.body.find("name=\"files\"; filename=\"indexed.png\""), std::string::npos);
            EXPECT_NE(request.body.find("name=\"files\"; filename=\"front.png\""), std::string::npos);
            EXPECT_NE(request.body.find("name=\"files\"; filename=\"back.png\""), std::string::npos);
            EXPECT_NE(request.body.find("name=\"files\"; filename=\"input.png\""), std::string::npos);
            EXPECT_NE(request.body.find("name=\"files\"; filename=\"second.wav\""), std::string::npos);
            EXPECT_NE(request.body.find("INDEXEDDATA"), std::string::npos);
            EXPECT_NE(request.body.find("FRONTDATA"), std::string::npos);
            EXPECT_NE(request.body.find("BACKDATA"), std::string::npos);
            EXPECT_NE(request.body.find("PNGDATA"), std::string::npos);
            EXPECT_NE(request.body.find("AUDIODATA"), std::string::npos);
            response.body = R"(["/tmp/gradio/indexed.png","/tmp/gradio/front.png","/tmp/gradio/back.png","/tmp/gradio/uploaded.png","/tmp/gradio/uploaded.wav"])";
        }
        else
        {
            EXPECT_EQ(request.target, "/mounted/call/predict");
            EXPECT_EQ(request.content_type, "application/json");
            const nlohmann::json body = nlohmann::json::parse(request.body);
            const auto file = [](const char* path) { return nlohmann::json{
                { "path", path }, { "meta", { { "_type", "gradio.FileData" } } } }; };
            EXPECT_EQ(body.at("data"), nlohmann::json::array({ file("/tmp/gradio/indexed.png"),
                nlohmann::json::array({ file("/tmp/gradio/front.png"), file("/tmp/gradio/back.png") }), nlohmann::json::object({
                { "file", file("/tmp/gradio/uploaded.png") },
                { "files", nlohmann::json::array({ file("/tmp/gradio/uploaded.wav") }) },
                { "url", nlohmann::json{ { "path", "https://example.test/image.png" } } }
            }) }));
            response.body = R"({"event_id":"event-123"})";
        }
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        ADD_FAILURE() << "Modern Gradio call must use HTTP and SSE";
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.headers.at("Cookie"), "session=123");
        EXPECT_EQ(request.target, "/mounted/call/predict/event-123");
        EXPECT_TRUE(stream_handler("event: complete\ndata: [\"done\"]\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage& message)
    {
        EXPECT_EQ(message.data, R"(["done"])");
        EXPECT_FALSE(message.binary);
        return true;
    } };
    const hermit::filesystem::FileReader file_reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        const std::string filename{ path.filename().string() };
        if (filename == "indexed.png") return std::string{ "INDEXEDDATA" };
        if (filename == "front.png") return std::string{ "FRONTDATA" };
        if (filename == "back.png") return std::string{ "BACKDATA" };
        if (filename == "input.png") return std::string{ "PNGDATA" };
        EXPECT_EQ(filename, "second.wav");
        return std::string{ "AUDIODATA" };
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, stream_executor, handler, file_reader, {}));
    EXPECT_EQ(http_calls, 2);
}

TEST(sd, saves_modern_gradio_file_outputs)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_gradio_output_dir = "saved";
    cfg.stable_diffusion.api_options = "[]";
    int http_calls{};
    std::vector<std::pair<std::string, std::string>> saved_files{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        if (request.method == hermit::public_api::HttpMethod::kPost)
        {
            EXPECT_EQ(request.target, "/call/predict");
            response.body = R"({"event_id":"event-123"})";
        }
        else
        {
            EXPECT_EQ(request.target, "/c/file=/tmp/gradio/result.png");
            response.body = "PNGDATA";
        }
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Modern Gradio call must use HTTP and SSE";
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const auto&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_TRUE(stream_handler(R"(event: complete
data: [{"path":"/tmp/gradio/result.png","url":"https://gradio.example.test/c/file=/tmp/gradio/result.png","orig_name":"result.png","meta":{"_type":"gradio.FileData"}}]

)"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage& message)
    {
        EXPECT_EQ(message.data, R"(["saved/gradio-output-0.png"])");
        return true;
    } };
    const hermit::public_api::BinaryStorage storage{ [&](std::string_view path, std::string_view bytes)
    {
        saved_files.emplace_back(path, bytes);
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, stream_executor, handler, {}, storage));
    EXPECT_EQ(http_calls, 2);
    ASSERT_EQ(saved_files.size(), 1);
    EXPECT_EQ(saved_files.front().first, "saved/gradio-output-0.png");
    EXPECT_EQ(saved_files.front().second, "PNGDATA");
}

TEST(sd, rejects_invalid_modern_gradio_upload_response)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_options = R"([{"path":"input.png"}])";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        EXPECT_EQ(request.target, "/gradio_api/upload");
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        response.body = "[]";
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&) {} };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const auto&, const auto&)
    {
        ADD_FAILURE() << "Invalid upload response must prevent the Gradio call";
        return hermit::public_api::HttpStreamResponseData{};
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&)
    {
        ADD_FAILURE() << "Invalid upload response must not emit a result";
        return true;
    } };
    const hermit::filesystem::FileReader file_reader{ [](const auto&, auto)
    {
        return std::string{ "PNGDATA" };
    } };
    EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, stream_executor, handler, file_reader, {}),
        std::invalid_argument);
    EXPECT_EQ(http_calls, 1);
}

TEST(sd, rejects_unusable_gradio_upload_paths_and_event_ids)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_options = R"([{"path":"input.png"}])";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{ "image" }; } };
    const hermit::public_api::WebsocketSessionExecutor websocket{ [](const auto&, const auto&, const auto&) {} };
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto&)
        { ADD_FAILURE() << "Unexpected stream"; return hermit::public_api::HttpStreamResponseData{}; } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { return true; } };
    for (const auto* response : { R"([""])", R"(["bad\npath"])", R"([null])",
        R"(["../other"])", R"(["https://other/file"])", R"(["//other/file"])" })
    {
        int calls{};
        const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
        {
            ++calls;
            EXPECT_EQ(request.target, "/gradio_api/upload");
            return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
        } };
        EXPECT_THROW(hermit::sd::CallGradioApi(cfg, executor, websocket, stream, handler, reader, {}), std::invalid_argument);
        EXPECT_EQ(calls, 1);
    }
    cfg.stable_diffusion.api_options = R"(["text"])";
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        ++calls;
        EXPECT_EQ(request.target, "/call/predict");
        return hermit::public_api::HttpResponseData{ 200, R"({"event_id":"../other"})", "application/json" };
    } };
    EXPECT_THROW(hermit::sd::CallGradioApi(cfg, executor, websocket, stream, handler, reader, {}), std::invalid_argument);
    EXPECT_EQ(calls, 1);
}

TEST(sd, does_not_delete_or_retry_gradio_upload_after_submission_failure)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_options = R"([{"path":"input.png"}])";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{ "image" }; } };
    const hermit::public_api::WebsocketSessionExecutor websocket{ [](const auto&, const auto&, const auto&) {} };
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto&)
        { ADD_FAILURE() << "Unexpected stream"; return hermit::public_api::HttpStreamResponseData{}; } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { return true; } };
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        ++calls;
        if (calls == 1)
        {
            EXPECT_EQ(request.target, "/gradio_api/upload");
            return hermit::public_api::HttpResponseData{ 200, R"(["/server/input.png"])", "application/json" };
        }
        EXPECT_EQ(calls, 2);
        EXPECT_EQ(request.target, "/call/predict");
        return hermit::public_api::HttpResponseData{ 500, "failure", "application/json" };
    } };
    EXPECT_ANY_THROW(hermit::sd::CallGradioApi(cfg, executor, websocket, stream, handler, reader, {}));
    EXPECT_EQ(calls, 2);
}

TEST(sd, validates_modern_gradio_route_and_storage_before_upload)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "../predict";
    cfg.stable_diffusion.api_options = R"([{"path":"input.png"}])";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto)
        { ADD_FAILURE() << "Unexpected file read"; return std::string{}; } };
    const hermit::public_api::HttpExecutor http{ [](const auto&) -> hermit::public_api::HttpResponseData
        { ADD_FAILURE() << "Unexpected HTTP request"; return {}; } };
    const hermit::public_api::WebsocketSessionExecutor websocket{ [](const auto&, const auto&, const auto&) {} };
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto&)
        { ADD_FAILURE() << "Unexpected stream"; return hermit::public_api::HttpStreamResponseData{}; } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { return true; } };
    for (const auto& name : { std::string{ "../predict" }, std::string{ "predict\n" } })
    {
        cfg.stable_diffusion.api_gradio_api_name = name;
        EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http, websocket, stream, handler, reader, {}), std::invalid_argument);
    }
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_gradio_output_dir = "output";
    EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http, websocket, stream, handler, reader, {}), std::invalid_argument);
}

TEST(sd, rejects_unsafe_gradio_mount_prefix_before_requests)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_options = R"(["text"])";
    const hermit::public_api::HttpExecutor http{ [](const auto&) -> hermit::public_api::HttpResponseData
        { ADD_FAILURE() << "Unexpected HTTP request"; return {}; } };
    const hermit::public_api::WebsocketSessionExecutor websocket{ [](const auto&, const auto&, const auto&) {} };
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto&)
        { ADD_FAILURE() << "Unexpected stream"; return hermit::public_api::HttpStreamResponseData{}; } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { return true; } };
    for (const auto* prefix : { "/a/../b", "/a/%2e%2e/b", "/a/%00", "/a/%5c", "/a/%zz", "/%2fhost" })
    {
        SCOPED_TRACE(prefix);
        cfg.stable_diffusion.api_gradio_path_prefix = prefix;
        EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http, websocket, stream, handler, {}, {}), std::invalid_argument);
    }
}

TEST(sd, rejects_duplicate_gradio_file_indexes_before_requests)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_options = R"([null])";
    cfg.stable_diffusion.api_gradio_files = R"({"0":"first.png","\u0030":"second.png"})";
    const hermit::public_api::HttpExecutor http{ [](const auto&) -> hermit::public_api::HttpResponseData
        { ADD_FAILURE() << "Unexpected HTTP request"; return {}; } };
    const hermit::public_api::WebsocketSessionExecutor websocket{ [](const auto&, const auto&, const auto&) {} };
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto&)
        { ADD_FAILURE() << "Unexpected stream"; return hermit::public_api::HttpStreamResponseData{}; } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { return true; } };
    EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http, websocket, stream, handler, {}, {}), std::invalid_argument);
    cfg.stable_diffusion.api_action = "gradio";
    cfg.stable_diffusion.api_gradio_api_name.clear();
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http, websocket, stream, handler, {}, {}), std::invalid_argument);
}

TEST(sd, rejects_ambiguous_gradio_file_indexes_before_upload)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_options = R"([null])";
    cfg.stable_diffusion.api_gradio_files = R"({"0":"first.png","00":"second.png"})";
    const hermit::public_api::HttpExecutor http{ [](const auto&) -> hermit::public_api::HttpResponseData
        { ADD_FAILURE() << "Ambiguous inputs must not be uploaded"; return {}; } };
    const hermit::public_api::WebsocketSessionExecutor websocket{ [](const auto&, const auto&, const auto&) {} };
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto&)
        { ADD_FAILURE() << "Unexpected stream"; return hermit::public_api::HttpStreamResponseData{}; } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { return true; } };
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{ "image" }; } };
    EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http, websocket, stream, handler, reader, {}), std::invalid_argument);
}

TEST(sd, rejects_modern_gradio_sse_without_complete_event)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_options = "[]";
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        response.body = R"({"event_id":"event-123"})";
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&) {} };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        stream_handler("event: generating\ndata: [\"partial\"]\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { ADD_FAILURE() << "Incomplete SSE must not emit a result"; return true; } };
    EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, stream_executor, handler, {}, {}), std::runtime_error);
}

TEST(sd, rejects_modern_gradio_error_and_unknown_sse_events)
{
    const auto invoke{ [](std::string_view event)
    {
        hermit::Config cfg{};
        cfg.stable_diffusion.api_action = "gradio-call";
        cfg.stable_diffusion.api_gradio_api_name = "predict";
        cfg.stable_diffusion.api_options = "[]";
        const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
        {
            hermit::public_api::HttpResponseData response;
            response.status_code = 200;
            response.body = R"({"event_id":"event-123"})";
            return response;
        } };
        const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&) {} };
        const hermit::public_api::HttpStreamExecutor stream_executor{ [event](const hermit::public_api::HttpRequestData&,
            const hermit::public_api::HttpStreamHandler& stream_handler)
        {
            EXPECT_TRUE(stream_handler(event));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { ADD_FAILURE() << "Invalid SSE must not emit output"; return true; } };
        EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, stream_executor, handler, {}, {}), std::exception);
    } };
    invoke("event: error\ndata: generation failed\n\n");
    invoke("event: custom\ndata: []\n\n");
    invoke("event: complete\ndata: [{\"file\":\"first\",\"f\\u0069le\":\"second\"}]\n\n");
}

TEST(sd, rejects_duplicate_modern_gradio_submission_id_before_streaming)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_options = "[]";
    const hermit::public_api::HttpExecutor http{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"event_id":"first","event_\u0069d":"second"})" };
    } };
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto&)
    {
        ADD_FAILURE() << "Duplicate event ID must not be used for streaming";
        return hermit::public_api::HttpStreamResponseData{};
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket{ [](const auto&, const auto&, const auto&) {} };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { return true; } };
    EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http, websocket, stream, handler, {}, {}), std::invalid_argument);
}

TEST(sd, bounds_multiline_modern_gradio_sse_events)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_action = "gradio-call";
    cfg.stable_diffusion.api_gradio_api_name = "predict";
    cfg.stable_diffusion.api_options = "[]";
    const hermit::public_api::HttpExecutor http_executor{ [](const auto&)
    {
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        response.body = R"({"event_id":"event-123"})";
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&) {} };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const auto&, const auto& stream_handler)
    {
        stream_handler("event: generating\n");
        const std::string line{ "data: " + std::string(1024 * 1024, 'x') + "\n" };
        for (int index{}; index < 17; ++index) stream_handler(line);
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&)
    {
        ADD_FAILURE() << "Oversized SSE must not emit output";
        return true;
    } };
    EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, stream_executor, handler, {}, {}),
        std::length_error);
}

TEST(sd, calls_unqueued_gradio_function_over_http)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = R"(["hello"])";
    cfg.stable_diffusion.api_gradio_path_prefix = "/";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        if (http_calls == 1)
        {
            EXPECT_EQ(request.target, "/config");
            response.body = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[],"queue":true}]})";
        }
        else
        {
            EXPECT_EQ(request.target, "/api/predict/");
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            const nlohmann::json payload = nlohmann::json::parse(request.body);
            EXPECT_EQ(payload.at("data"), nlohmann::json::array({ "hello" }));
            EXPECT_EQ(payload.at("fn_index"), 0);
            response.body = R"({"data":["result"]})";
        }
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    std::string output{};
    const hermit::public_api::WebsocketMessageHandler handler{ [&](const hermit::public_api::WebsocketMessage& message)
    {
        output = message.data;
        return true;
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, {}, {}));
    EXPECT_EQ(http_calls, 2);
    EXPECT_EQ(nlohmann::json::parse(output).at("data"), nlohmann::json::array({ "result" }));
}

TEST(sd, resolves_gradio_function_by_api_name)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_gradio_api_name = "/predict";
    cfg.stable_diffusion.api_options = R"(["hello"])";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        if (http_calls == 1)
            response.body = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"api_name":"/other","backend_fn":true,"inputs":[],"queue":false},{"api_name":"/predict","backend_fn":true,"inputs":[],"queue":false}]})";
        else
        {
            const nlohmann::json payload = nlohmann::json::parse(request.body);
            EXPECT_EQ(request.target, "/api/predict/");
            EXPECT_EQ(payload.at("fn_index"), 1);
            response.body = R"({"data":["result"]})";
        }
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage&)
    {
        return true;
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, {}, {}));
    EXPECT_EQ(http_calls, 2);
}
TEST(sd, uploads_gradio_file_input_before_calling_http_function)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = R"([null])";
    cfg.stable_diffusion.api_gradio_files = R"({"0":"input.png"})";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        if (http_calls == 1)
        {
            response.body = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[8],"queue":false}],"components":[{"id":8,"type":"file"}]})";
        }
        else if (http_calls == 2)
        {
            EXPECT_EQ(request.target, "/upload");
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary=----HermitGradio"));
            EXPECT_THAT(request.body, testing::HasSubstr("name=\"files\"; filename=\"input.png\""));
            EXPECT_THAT(request.body, testing::HasSubstr("mock-image-bytes"));
            response.body = R"(["/tmp/gradio/uploaded.png"])";
        }
        else
        {
            EXPECT_EQ(request.target, "/api/predict/");
            const nlohmann::json payload = nlohmann::json::parse(request.body);
            EXPECT_EQ(payload.at("data").at(0), nlohmann::json({ {"is_file",true}, {"name","/tmp/gradio/uploaded.png"},
                {"orig_name","input.png"}, {"data",nullptr} }));
            response.body = R"({"data":["done"]})";
        }
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage&)
    {
        return true;
    } };
    const hermit::filesystem::FileReader file_reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename().string(), "input.png");
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "mock-image-bytes" };
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, file_reader, {}));
    EXPECT_EQ(http_calls, 3);
}

TEST(sd, gradio_component_lookup_preserves_first_matching_id)
{
    for (const std::string& components : {
        R"([{"id":3,"type":"image"},{"id":3,"type":"json"}])",
        R"([{"id":3.0,"type":"image"},{"id":3,"type":"json"}])" })
    {
        hermit::Config cfg{};
        cfg.stable_diffusion.api_gradio_fn_index = 0;
        cfg.stable_diffusion.api_options = "[null]";
        cfg.stable_diffusion.api_gradio_files = R"({"0":"input.png"})";
        int calls{};
        const hermit::public_api::HttpExecutor http{ [&](const auto& request)
        {
            hermit::public_api::HttpResponseData response;
            response.status_code = 200;
            if (++calls == 1)
                response.body = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[3],"queue":false}],"components":)"
                    + components + "}";
            else
            {
                EXPECT_EQ(nlohmann::json::parse(request.body).at("data").at(0), "data:image/png;base64,aW1hZ2U=");
                response.body = R"({"data":["done"]})";
            }
            return response;
        } };
        const hermit::public_api::WebsocketSessionExecutor websocket{ [](const auto&, const auto&, const auto&)
        {
            FAIL() << "Unqueued Gradio function should use HTTP";
        } };
        const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { return true; } };
        const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{ "image" }; } };
        EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http, websocket, {}, handler, reader, {}));
        EXPECT_EQ(calls, 2);
    }
}

TEST(sd, serializes_gradio_image_and_json_file_inputs)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = R"([null,null])";
    cfg.stable_diffusion.api_gradio_files = R"({"0":"input.png","1":"data.json"})";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        if (http_calls == 1)
            response.body = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[3,4],"queue":false}],"components":[{"id":3,"type":"image"},{"id":4,"type":"json"}]})";
        else
        {
            EXPECT_EQ(request.target, "/api/predict/");
            const nlohmann::json payload = nlohmann::json::parse(request.body);
            EXPECT_EQ(payload.at("data").at(0), "data:image/png;base64,aW1hZ2U=");
            EXPECT_EQ(payload.at("data").at(1), nlohmann::json({ {"question","value"} }));
            response.body = R"({"data":["done"]})";
        }
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage&)
    {
        return true;
    } };
    const hermit::filesystem::FileReader file_reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        if (path.filename() == "input.png") return std::string{ "image" };
        if (path.filename() == "data.json") return std::string{ R"({"question":"value"})" };
        ADD_FAILURE() << "Unexpected Gradio file input";
        return std::string{};
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, file_reader, {}));
    EXPECT_EQ(http_calls, 2);
}

TEST(sd, serializes_gradio_audio_file_input_as_file_data)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = R"([null])";
    cfg.stable_diffusion.api_gradio_files = R"({"0":"input.wav"})";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        if (http_calls == 1)
        {
            response.body = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[7],"queue":false}],"components":[{"id":7,"type":"audio","serializer":"FileSerializable"}]})";
        }
        else
        {
            EXPECT_EQ(request.target, "/api/predict/");
            const nlohmann::json payload = nlohmann::json::parse(request.body);
            EXPECT_EQ(payload.at("data").at(0), nlohmann::json({ {"name","input.wav"}, {"data","data:audio/wav;base64,YXVkaW8="},
                {"orig_name","input.wav"}, {"is_file",false}, {"size",5} }));
            response.body = R"({"data":["done"]})";
        }
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage&)
    {
        return true;
    } };
    const hermit::filesystem::FileReader file_reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename().string(), "input.wav");
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "audio" };
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, file_reader, {}));
    EXPECT_EQ(http_calls, 2);
}
TEST(sd, serializes_gradio_video_file_input_as_file_data_tuple)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = R"([null])";
    cfg.stable_diffusion.api_gradio_files = R"({"0":"clip.mp4"})";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        if (http_calls == 1)
        {
            response.body = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[7],"queue":false}],"components":[{"id":7,"type":"video","serializer":"VideoSerializable"}]})";
        }
        else
        {
            EXPECT_EQ(request.target, "/api/predict/");
            const nlohmann::json payload = nlohmann::json::parse(request.body);
            EXPECT_EQ(payload.at("data").at(0), nlohmann::json::array({
                nlohmann::json({ {"name","clip.mp4"}, {"data","data:video/mp4;base64,dmlkZW8="},
                    {"orig_name","clip.mp4"}, {"is_file",false}, {"size",5} }), nullptr }));
            response.body = R"({"data":["done"]})";
        }
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage&)
    {
        return true;
    } };
    const hermit::filesystem::FileReader file_reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename().string(), "clip.mp4");
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "video" };
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, file_reader, {}));
    EXPECT_EQ(http_calls, 2);
}
TEST(sd, forwards_caller_serialized_values_for_custom_gradio_serializers)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = R"([{"vendor_payload":{"items":[1,2,3]}}])";
    cfg.stable_diffusion.api_gradio_output_dir = "saved";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        if (http_calls == 1)
            response.body = R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[7],"outputs":[8],"queue":false}],"components":[{"id":7,"type":"vendor_input","serializer":"VendorInputSerializable"},{"id":8,"type":"vendor_output","serializer":"VendorOutputSerializable"}]})";
        else
        {
            EXPECT_EQ(request.target, "/api/predict/");
            const nlohmann::json payload = nlohmann::json::parse(request.body);
            EXPECT_EQ(payload.at("data").at(0), nlohmann::json({ {"vendor_payload", {{"items", {1, 2, 3}}}} }));
            response.body = R"({"data":[{"vendor_result":{"value":"ready"}}]})";
        }
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    std::string output{};
    const hermit::public_api::WebsocketMessageHandler handler{ [&](const hermit::public_api::WebsocketMessage& message)
    {
        output = message.data;
        return true;
    } };
    const hermit::public_api::BinaryStorage storage{ [](std::string_view, std::string_view)
    {
        ADD_FAILURE() << "Unknown custom output serializer must remain caller-visible JSON";
    } };

    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, {}, storage));
    EXPECT_EQ(http_calls, 2);
    EXPECT_EQ(nlohmann::json::parse(output).at("data").at(0),
        nlohmann::json({ {"vendor_result", {{"value", "ready"}}} }));
}

TEST(sd, saves_gradio_image_output_and_rewrites_response_path)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = "[]";
    cfg.stable_diffusion.api_gradio_output_dir = "saved";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData&)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        response.body = http_calls == 1
            ? R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[],"outputs":[7],"queue":false}],"components":[{"id":7,"type":"image"}]})"
            : R"({"data":["data:image/png;base64,aW1hZ2U="]})";
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    std::string output{};
    const hermit::public_api::WebsocketMessageHandler handler{ [&](const hermit::public_api::WebsocketMessage& message)
    {
        output = message.data;
        return true;
    } };
    std::string saved_path{};
    std::string saved_data{};
    const hermit::public_api::BinaryStorage storage{ [&](std::string_view path, std::string_view data)
    {
        saved_path = path;
        saved_data = data;
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, {}, storage));
    EXPECT_EQ(saved_path, "saved/gradio-output-0.png");
    EXPECT_EQ(saved_data, "image");
    EXPECT_EQ(nlohmann::json::parse(output).at("data").at(0), saved_path);
}

TEST(sd, saves_gradio_video_output_and_ignores_subtitle_file)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = "[]";
    cfg.stable_diffusion.api_gradio_output_dir = "saved";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData&)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        response.body = http_calls == 1
            ? R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[],"outputs":[7],"queue":false}],"components":[{"id":7,"type":"video","serializer":"VideoSerializable"}]})"
            : R"({"data":[[{"is_file":false,"data":"data:video/mp4;base64,dmlkZW8=","orig_name":"clip.mp4"},{"is_file":false,"data":"data:text/plain;base64,Y2FwdGlvbg==","orig_name":"clip.srt"}]]})";
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    std::string output{};
    const hermit::public_api::WebsocketMessageHandler handler{ [&](const hermit::public_api::WebsocketMessage& message)
    {
        output = message.data;
        return true;
    } };
    std::string saved_path{};
    std::string saved_data{};
    const hermit::public_api::BinaryStorage storage{ [&](std::string_view path, std::string_view data)
    {
        saved_path = path;
        saved_data = data;
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, {}, storage));
    EXPECT_EQ(saved_path, "saved/gradio-output-0.mp4");
    EXPECT_EQ(saved_data, "video");
    EXPECT_EQ(nlohmann::json::parse(output).at("data").at(0), saved_path);
    EXPECT_EQ(http_calls, 2);
}
TEST(sd, serializes_gradio_gallery_directory_input)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = "[null]";
    cfg.stable_diffusion.api_gradio_files = R"({"0":"gallery"})";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        response.body = http_calls == 1
            ? R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[7],"outputs":[],"queue":false}],"components":[{"id":7,"type":"gallery","serializer":"GallerySerializable"}]})"
            : R"({"data":[]})";
        if (http_calls == 2)
        {
            const nlohmann::json payload = nlohmann::json::parse(request.body);
            const nlohmann::json& items{ payload.at("data").at(0) };
            EXPECT_EQ(items.size(), 1);
            EXPECT_EQ(items.at(0).at(0).at("name"), "gallery/image.png");
            EXPECT_EQ(items.at(0).at(0).at("data"), "data:image/png;base64,aW1hZ2U=");
            EXPECT_EQ(items.at(0).at(1), "caption");
        }
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage&) { return true; } };
    const hermit::filesystem::FileReader file_reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        return path.filename() == "captions.json" ? std::string{ R"({"gallery/image.png":"caption"})" } : std::string{ "image" };
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, file_reader, {}));
    EXPECT_EQ(http_calls, 2);
}

TEST(sd, rejects_duplicate_gradio_file_json_before_generation)
{
    for (const bool gallery : { false, true })
    {
        hermit::Config cfg{};
        cfg.stable_diffusion.api_gradio_fn_index = 0;
        cfg.stable_diffusion.api_options = "[null]";
        cfg.stable_diffusion.api_gradio_files = gallery ? R"({"0":"gallery"})" : R"({"0":"data.json"})";
        int http_calls{};
        const hermit::public_api::HttpExecutor http{ [&](const auto&)
        {
            ++http_calls;
            return hermit::public_api::HttpResponseData{ 200, gallery
                ? R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[7],"outputs":[],"queue":false}],"components":[{"id":7,"type":"gallery","serializer":"GallerySerializable"}]})"
                : R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[7],"outputs":[],"queue":false}],"components":[{"id":7,"type":"json","serializer":"JSONSerializable"}]})" };
        } };
        const hermit::public_api::WebsocketSessionExecutor websocket{ [](const auto&, const auto&, const auto&)
            { ADD_FAILURE() << "Unexpected WebSocket"; } };
        const hermit::public_api::WebsocketMessageHandler handler{ [](const auto&) { return true; } };
        const hermit::filesystem::FileReader reader{ [](const auto&, auto)
            { return std::string{ R"({"key":1,"\u006bey":2})" }; } };
        EXPECT_THROW(hermit::sd::CallGradioApi(cfg, http, websocket, {}, handler, reader, {}), std::invalid_argument);
        EXPECT_EQ(http_calls, 1);
    }
}

TEST(sd, saves_gradio_gallery_output_directory_and_captions)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = "[]";
    cfg.stable_diffusion.api_gradio_output_dir = "saved";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData&)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        response.body = http_calls == 1
            ? R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[],"outputs":[7],"queue":false}],"components":[{"id":7,"type":"gallery","serializer":"GallerySerializable"}]})"
            : R"({"data":[[[{"is_file":false,"data":"data:image/png;base64,aW1hZ2U=","orig_name":"image.png"},"caption"]]]})";
        return response;
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    std::string output{};
    const hermit::public_api::WebsocketMessageHandler handler{ [&](const hermit::public_api::WebsocketMessage& message)
    {
        output = message.data;
        return true;
    } };
    std::vector<std::pair<std::string, std::string>> saved_files{};
    const hermit::public_api::BinaryStorage storage{ [&](std::string_view path, std::string_view data)
    {
        saved_files.emplace_back(path, data);
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, {}, handler, {}, storage));
    ASSERT_EQ(saved_files.size(), 2);
    EXPECT_EQ(saved_files.at(0), (std::pair<std::string, std::string>{ "saved/gradio-output-0/image-0.png", "image" }));
    const nlohmann::json captions = nlohmann::json::parse(saved_files.at(1).second);
    EXPECT_EQ(saved_files.at(1).first, "saved/gradio-output-0/captions.json");
    EXPECT_EQ(captions.at("saved/gradio-output-0/image-0.png"), "caption");
    EXPECT_EQ(nlohmann::json::parse(output).at("data").at(0), "saved/gradio-output-0");
}

TEST(sd, saves_gradio_streamed_file_data_output)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.api_gradio_fn_index = 0;
    cfg.stable_diffusion.api_options = "[]";
    cfg.stable_diffusion.api_gradio_session_hash = "shared-session";
    cfg.stable_diffusion.api_gradio_output_dir = "saved";
    int http_calls{};
    const hermit::public_api::HttpExecutor http_executor{ [&](const hermit::public_api::HttpRequestData&)
    {
        ++http_calls;
        hermit::public_api::HttpResponseData response;
        response.status_code = 200;
        response.body = http_calls == 1
            ? R"({"version":"3.41.2","enable_queue":false,"dependencies":[{"backend_fn":true,"inputs":[],"outputs":[7],"queue":false}],"components":[{"id":7,"type":"file","serializer":"FileSerializable"}]})"
            : R"({"data":[{"is_stream":true,"name":"shared-session/0/7","orig_name":"audio.wav"}]})";
        return response;
    } };
    const hermit::public_api::HttpStreamExecutor stream_executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& stream_handler)
    {
        EXPECT_EQ(request.target, "/stream/shared-session/0/7");
        EXPECT_TRUE(stream_handler("audio "));
        EXPECT_TRUE(stream_handler("bytes"));
        return hermit::public_api::HttpStreamResponseData{ 200, "application/octet-stream" };
    } };
    const hermit::public_api::WebsocketSessionExecutor websocket_executor{ [](const auto&, const auto&, const auto&)
    {
        FAIL() << "Unqueued Gradio function should use HTTP";
    } };
    std::string output{};
    const hermit::public_api::WebsocketMessageHandler handler{ [&](const hermit::public_api::WebsocketMessage& message)
    {
        output = message.data;
        return true;
    } };
    std::string saved_path{};
    std::string saved_data{};
    const hermit::public_api::BinaryStorage storage{ [&](std::string_view path, std::string_view data)
    {
        saved_path = path;
        saved_data = data;
    } };
    EXPECT_NO_THROW(hermit::sd::CallGradioApi(cfg, http_executor, websocket_executor, stream_executor, handler, {}, storage));
    EXPECT_EQ(saved_path, "saved/gradio-output-0.wav");
    EXPECT_EQ(saved_data, "audio bytes");
    EXPECT_EQ(nlohmann::json::parse(output).at("data").at(0), saved_path);
}

TEST(sd, forwards_additional_dynamic_generation_fields)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.common.steps = 30;
    cfg.stable_diffusion.generation_options = R"({"steps":47,"hr_prompt":"hires prompt","custom_extension_field":{"enabled":true}})";
    nlohmann::json txt2img_request;
    try { txt2img_request = hermit::sd::MakeRequest(cfg, "prompt", "negative"); }
    catch (const std::exception& error) { FAIL() << error.what(); }
    EXPECT_EQ(txt2img_request.at("steps"), 47);
    EXPECT_EQ(txt2img_request.at("hr_prompt"), "hires prompt");
    EXPECT_EQ(txt2img_request.at("custom_extension_field").at("enabled"), true);

    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kImg2img;
    cfg.stable_diffusion.img2img.init_images = { "init.png" };
    cfg.stable_diffusion.generation_options = R"({"image_cfg_scale":1.75,"custom_img2img_field":"value"})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "image" };
    } };
    const nlohmann::json img2img_request = hermit::sd::MakeRequest(cfg, "prompt", "negative", reader) ;
    EXPECT_EQ(img2img_request.at("image_cfg_scale"), 1.75);
    EXPECT_EQ(img2img_request.at("custom_img2img_field"), "value");
}

TEST(sd, replaces_top_level_fields_without_merging_nested_generation_options)
{
    hermit::Config cfg;
    cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable = true;
    cfg.stable_diffusion.generation_options = R"({"prompt":"replacement","steps":47,"alwayson_scripts":{"custom":{"args":[null]}},"extension":null})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "image" };
    } };
    for (const auto mode : { hermit::StableDiffusionMode::kTxt2img, hermit::StableDiffusionMode::kImg2img })
    {
        cfg.stable_diffusion.mode = mode;
        cfg.stable_diffusion.img2img.init_images = { "init.png" };
        const auto request = hermit::sd::MakeRequest(cfg, "original", "negative", reader);
        EXPECT_EQ(request.at("prompt"), "replacement");
        EXPECT_EQ(request.at("steps"), 47);
        EXPECT_EQ(request.at("alwayson_scripts"), nlohmann::json::parse(R"({"custom":{"args":[null]}})"));
        EXPECT_TRUE(request.at("extension").is_null());
        EXPECT_EQ(request.at("negative_prompt"), "negative");
    }
}

TEST(sd, rejects_non_object_generation_options)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.generation_options = "[]";
    EXPECT_THROW(hermit::sd::MakeRequest(cfg, "prompt", "negative"), std::invalid_argument);
}

TEST(sd, rejects_ambiguous_generation_options_and_preserves_distinct_objects)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    for (const auto options : { R"({"steps":1,"steps":2})", R"({"extension":{"a":1,"\u0061":2}})" })
    {
        cfg.stable_diffusion.generation_options = options;
        EXPECT_THROW(hermit::sd::MakeRequest(cfg, "prompt", "negative"), std::invalid_argument);
    }
    cfg.stable_diffusion.generation_options = R"({"extension":{"a":1},"other":{"a":2}})";
    const auto request = hermit::sd::MakeRequest(cfg, "prompt", "negative");
    EXPECT_EQ(request.at("extension").at("a"), 1);
    EXPECT_EQ(request.at("other").at("a"), 2);
}

TEST(sd, forwards_one_sided_high_resolution_resize_dimensions_and_rejects_negative_values)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.txt2img.hr_resize_x = 1001;
    const nlohmann::json width_only = hermit::sd::MakeRequest(cfg, "prompt", "negative");
    EXPECT_EQ(width_only.at("hr_resize_x"), 1001);
    EXPECT_EQ(width_only.at("hr_resize_y"), 0);

    cfg.stable_diffusion.txt2img.hr_resize_x = 0;
    cfg.stable_diffusion.txt2img.hr_resize_y = 901;
    const nlohmann::json height_only = hermit::sd::MakeRequest(cfg, "prompt", "negative");
    EXPECT_EQ(height_only.at("hr_resize_x"), 0);
    EXPECT_EQ(height_only.at("hr_resize_y"), 901);

    cfg.stable_diffusion.txt2img.hr_resize_x = -1;
    EXPECT_THROW(hermit::sd::MakeRequest(cfg, "prompt", "negative"), std::invalid_argument);
    cfg.stable_diffusion.txt2img.hr_resize_x = 0;
    cfg.stable_diffusion.txt2img.hr_resize_y = -1;
    EXPECT_THROW(hermit::sd::MakeRequest(cfg, "prompt", "negative"), std::invalid_argument);
}

TEST(sd, injects_request_executor)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.txt2img.target = "/sdapi/v1/txt2img";
    const hermit::Tcp::RequestExecutor executor = [](std::string_view host, std::string_view port, const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(host, "localhost");
        EXPECT_EQ(port, "7860");
        EXPECT_EQ(request.target(), "/sdapi/v1/txt2img");
        EXPECT_THAT(request.body(), testing::HasSubstr("\"prompt\":\"prompt\""));
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = R"({"images":["bW9ja19pbWFnZQ=="]})";
        response.prepare_payload();
        return response;
    };
    EXPECT_EQ(hermit::sd::SendRequest(cfg, "prompt", "negative", executor), "mock_image");
}

TEST(sd, rejects_duplicate_image_response_keys)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"images":[],"images":["bW9ja19pbWFnZQ=="]})", "application/json" };
    } };
    EXPECT_THROW(hermit::sd::SendRequest(cfg, "prompt", "negative", executor), hermit::CommandLineException);
}

TEST(sd, classifies_invalid_generated_images_as_backend_responses_on_both_transports)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.txt2img.target = "/sdapi/v1/txt2img";
    for (const std::string body : { "{", "{}", R"({"images":[]})", R"({"images":[null]})",
        R"({"images":[""]})", R"({"images":["invalid!"]})" })
    {
        const hermit::public_api::HttpExecutor http{ [&](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, body, "application/json" }; } };
        const hermit::Tcp::RequestExecutor tcp{ [&](std::string_view, std::string_view, const auto&)
        {
            hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
            response.body() = body;
            response.prepare_payload();
            return response;
        } };
        for (const auto& run : std::vector<std::function<void()>>{
            [&] { hermit::sd::SendRequest(cfg, "prompt", "negative", http); },
            [&] { hermit::sd::SendRequest(cfg, "prompt", "negative", tcp); } })
        {
            try { run(); FAIL() << "Invalid image response accepted"; }
            catch (const hermit::CommandLineException& error)
            {
                const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
                ASSERT_NE(origin, nullptr);
                EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
            }
        }
    }
}

TEST(sd, forwards_proxy_headers_to_image_generation)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.host = "image-host";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.txt2img.target = "/sdapi/v1/txt2img";
    cfg.http_headers = R"({"X-Proxy-Token":"image-generation"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "image-host");
        EXPECT_EQ(request.target, "/sdapi/v1/txt2img");
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "image-generation");
        return hermit::public_api::HttpResponseData{ 200, R"({"images":["bW9ja19pbWFnZQ=="]})" };
    } };

    EXPECT_EQ(hermit::sd::SendRequest(cfg, "prompt", "negative", executor), "mock_image");

    const hermit::Tcp::RequestExecutor tcp_executor{ [](std::string_view host, std::string_view port,
        const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(host, "image-host");
        EXPECT_EQ(port, "7860");
        EXPECT_EQ(request.target(), "/sdapi/v1/txt2img");
        EXPECT_EQ(request["X-Proxy-Token"], "image-generation");
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = R"({"images":["bW9ja19pbWFnZQ=="]})";
        response.prepare_payload();
        return response;
    } };
    EXPECT_EQ(hermit::sd::SendRequest(cfg, "prompt", "negative", tcp_executor), "mock_image");
}

TEST(sd, injects_image_reader_into_request_executor)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kImg2img;
    cfg.base_path = "images-root";
    cfg.stable_diffusion.img2img.init_images = { "init.png" };
    cfg.stable_diffusion.img2img.mask = "mask.png";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(mode, std::ios::binary);
        EXPECT_TRUE(path.string().starts_with("images-root"));
        return std::string{ "image-data" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("init_images").at(0), "aW1hZ2UtZGF0YQ==");
        EXPECT_EQ(body.at("mask"), "aW1hZ2UtZGF0YQ==");
        return hermit::public_api::HttpResponseData{ 200, R"({"images":["bW9ja19pbWFnZQ=="]})" };
    } };

    EXPECT_EQ(hermit::sd::SendRequest(cfg, "prompt", "negative", executor, reader), "mock_image");
}

TEST(sd, rejects_non_success_status_from_injected_executors)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    const hermit::Tcp::RequestExecutor tcp_executor{ [](std::string_view, std::string_view, const hermit::Tcp::Request&)
    {
        return hermit::Tcp::Response{ boost::beast::http::status::internal_server_error, 0 };
    } };
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 500, "server error" };
    } };

    EXPECT_THROW(hermit::sd::SendRequest(cfg, "prompt", "negative", tcp_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::sd::SendRequest(cfg, "prompt", "negative", http_executor), hermit::HttpStatusException);
}

TEST(sd, manages_progress_interrogate_and_control_api_contracts)
{
    hermit::Config cfg;
    cfg.stable_diffusion.host = "stable-diffusion-webui-host";
    cfg.stable_diffusion.port = "7860";
    const std::vector<std::tuple<std::string, std::string, hermit::public_api::HttpMethod, std::string, std::string>> cases
    {
        { "options", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/options", "" },
        { "options-set", R"({"samples_save":false})", hermit::public_api::HttpMethod::kPost,
            "/sdapi/v1/options", R"({"samples_save":false})" },
        { "create-embedding", R"({"opaque":"pass-through"})", hermit::public_api::HttpMethod::kPost,
            "/sdapi/v1/create/embedding", R"({"opaque":"pass-through"})" },
        { "create-hypernetwork", R"({"opaque":"pass-through"})", hermit::public_api::HttpMethod::kPost,
            "/sdapi/v1/create/hypernetwork", R"({"opaque":"pass-through"})" },
        { "train-embedding", R"({"opaque":"pass-through"})", hermit::public_api::HttpMethod::kPost,
            "/sdapi/v1/train/embedding", R"({"opaque":"pass-through"})" },
        { "train-hypernetwork", R"({"opaque":"pass-through"})", hermit::public_api::HttpMethod::kPost,
            "/sdapi/v1/train/hypernetwork", R"({"opaque":"pass-through"})" },
        { "memory", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/memory", "" },
        { "scripts", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/scripts", "" },
        { "script-info", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/script-info", "" },
        { "extensions", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/extensions", "" },
        { "unload-checkpoint", "", hermit::public_api::HttpMethod::kPost, "/sdapi/v1/unload-checkpoint", "" },
        { "reload-checkpoint", "", hermit::public_api::HttpMethod::kPost, "/sdapi/v1/reload-checkpoint", "" },
        { "server-kill", "", hermit::public_api::HttpMethod::kPost, "/sdapi/v1/server-kill", "" },
        { "server-restart", "", hermit::public_api::HttpMethod::kPost, "/sdapi/v1/server-restart", "" },
        { "server-stop", "", hermit::public_api::HttpMethod::kPost, "/sdapi/v1/server-stop", "" },
        { "cmd-flags", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/cmd-flags", "" },
        { "samplers", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/samplers", "" },
        { "schedulers", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/schedulers", "" },
        { "upscalers", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/upscalers", "" },
        { "latent-upscale-modes", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/latent-upscale-modes", "" },
        { "stable-diffusion-webui-models", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/sd-models", "" },
        { "stable-diffusion-webui-vae", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/sd-vae", "" },
        { "hypernetworks", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/hypernetworks", "" },
        { "face-restorers", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/face-restorers", "" },
        { "realesrgan-models", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/realesrgan-models", "" },
        { "prompt-styles", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/prompt-styles", "" },
        { "embeddings", "", hermit::public_api::HttpMethod::kGet, "/sdapi/v1/embeddings", "" },
        { "refresh-embeddings", "", hermit::public_api::HttpMethod::kPost, "/sdapi/v1/refresh-embeddings", "" },
        { "refresh-checkpoints", "", hermit::public_api::HttpMethod::kPost, "/sdapi/v1/refresh-checkpoints", "" },
        { "refresh-vae", "", hermit::public_api::HttpMethod::kPost, "/sdapi/v1/refresh-vae", "" },
        { "progress", R"({"skip_current_image":true})", hermit::public_api::HttpMethod::kGet,
            "/sdapi/v1/progress?skip_current_image=true", "" },
        { "interrupt", "", hermit::public_api::HttpMethod::kPost, "/sdapi/v1/interrupt", "" },
        { "skip", "", hermit::public_api::HttpMethod::kPost, "/sdapi/v1/skip", "" },
        { "interrogate", R"({"image":"aW1hZ2U=","model":"clip"})", hermit::public_api::HttpMethod::kPost,
            "/sdapi/v1/interrogate", R"({"image":"aW1hZ2U=","model":"clip"})" },
        { "extra-single-image", R"({"image":"aW1hZ2U=","upscaling_resize":2})", hermit::public_api::HttpMethod::kPost,
            "/sdapi/v1/extra-single-image", R"({"image":"aW1hZ2U=","upscaling_resize":2})" },
        { "extra-batch-images", R"({"imageList":[{"data":"aW1hZ2U=","name":"input.png"}]})", hermit::public_api::HttpMethod::kPost,
            "/sdapi/v1/extra-batch-images", R"({"imageList":[{"data":"aW1hZ2U=","name":"input.png"}]})" },
        { "png-info", R"({"image":"aW1hZ2U="})", hermit::public_api::HttpMethod::kPost,
            "/sdapi/v1/png-info", R"({"image":"aW1hZ2U="})" }
    };
    for (const auto& [action, options, method, target, body] : cases)
    {
        cfg.stable_diffusion.api_action = action;
        cfg.stable_diffusion.api_options = options;
        const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.host, "stable-diffusion-webui-host");
            EXPECT_EQ(request.port, "7860");
            EXPECT_EQ(request.method, method);
            EXPECT_EQ(request.target, target);
            EXPECT_EQ(request.body, body);
            return hermit::public_api::HttpResponseData{ 200, R"({"ok":true})" };
        } };
        EXPECT_EQ(hermit::sd::ManageApi(cfg, executor), R"({"ok":true})") << action;
    }
}

TEST(sd, retrieves_and_validates_gradio_api_info)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_action = "gradio-info";
    cfg.stable_diffusion.api_options = R"({"serialize":false})";
    cfg.stable_diffusion.api_gradio_path_prefix = "/webui/";
    cfg.http_headers = R"({"Cookie":"access-token-unsecure=test-cookie"})";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/webui/info?serialize=false");
        EXPECT_EQ(request.headers.at("Cookie"), "access-token-unsecure=test-cookie");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"named_endpoints":{"/predict":{"parameters":[],"returns":[]}},"unnamed_endpoints":{"1":{"parameters":[],"returns":[]}}})" };
    } };
    const nlohmann::json info = nlohmann::json::parse(hermit::sd::ManageApi(cfg, executor));
    EXPECT_TRUE(info.at("named_endpoints").contains("/predict"));
    EXPECT_TRUE(info.at("unnamed_endpoints").contains("1"));

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"named_endpoints":{},"unnamed_endpoints":{"0":{}}})" };
    } };
    EXPECT_THROW(hermit::sd::ManageApi(cfg, invalid_executor), std::invalid_argument);
}

TEST(sd, retrieves_and_validates_gradio_queue_status)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_action = "gradio-queue-status";
    cfg.stable_diffusion.api_gradio_path_prefix = "/webui";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/webui/queue/status");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"msg":"estimation","queue_size":2,"avg_event_process_time":1.5,"avg_event_concurrent_process_time":0.75,"rank_eta":2.25,"queue_eta":1.5})" };
    } };
    const nlohmann::json status = nlohmann::json::parse(hermit::sd::ManageApi(cfg, executor));
    EXPECT_EQ(status.at("queue_size"), 2);
    EXPECT_DOUBLE_EQ(status.at("queue_eta").get<double>(), 1.5);

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"queue_size":-1,"queue_eta":0})" };
    } };
    EXPECT_THROW(hermit::sd::ManageApi(cfg, invalid_executor), std::invalid_argument);
}

TEST(sd, triggers_and_validates_gradio_startup_events)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_action = "gradio-startup-events";
    cfg.stable_diffusion.api_gradio_path_prefix = "/webui/";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/webui/startup-events");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, "true", "application/json" };
    } };
    EXPECT_EQ(hermit::sd::ManageApi(cfg, executor), "true");

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"started":true})", "application/json" };
    } };
    EXPECT_THROW(hermit::sd::ManageApi(cfg, invalid_executor), std::invalid_argument);
}

TEST(sd, resets_and_validates_gradio_iterator)
{
    hermit::Config cfg{};
    cfg.stable_diffusion.host = "localhost";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_action = "gradio-reset";
    cfg.stable_diffusion.api_options = R"({"session_hash":"shared-session","fn_index":3})";
    cfg.stable_diffusion.api_gradio_path_prefix = "/webui/";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/webui/reset");
        EXPECT_EQ(request.body, R"({"fn_index":3,"session_hash":"shared-session"})");
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})" };
    } };
    const nlohmann::json result = nlohmann::json::parse(hermit::sd::ManageApi(cfg, executor));
    EXPECT_TRUE(result.at("success").get<bool>());

    const hermit::public_api::HttpExecutor invalid_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"success":"yes"})" };
    } };
    EXPECT_THROW(hermit::sd::ManageApi(cfg, invalid_executor), std::invalid_argument);
    cfg.stable_diffusion.api_options = R"({"session_hash":"shared-session","fn_index":-1})";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, executor), std::invalid_argument);
}

TEST(sd, rejects_invalid_api_action_options_and_http_status)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_action = "interrogate";
    cfg.stable_diffusion.api_options = R"({"image":"abc","model":"unknown"})";
    const hermit::public_api::HttpExecutor success_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
    cfg.stable_diffusion.api_action = "progress";
    cfg.stable_diffusion.api_options = R"({"skip_current_image":"yes"})";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
    cfg.stable_diffusion.api_options = R"({"unknown":true})";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
    cfg.stable_diffusion.api_action = "gradio-info";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
    cfg.stable_diffusion.api_action = "interrupt";
    cfg.stable_diffusion.api_options.clear();
    const hermit::public_api::HttpExecutor failing_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 500, "error" };
    } };
    EXPECT_THROW(hermit::sd::ManageApi(cfg, failing_executor), hermit::HttpStatusException);
    cfg.stable_diffusion.api_action = "extra-batch-images";
    cfg.stable_diffusion.api_options = R"({"image":"not-an-array"})";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
    cfg.stable_diffusion.api_action = "options-set";
    cfg.stable_diffusion.api_options = "[]";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
    cfg.stable_diffusion.api_action = "refresh-checkpoints";
    cfg.stable_diffusion.api_options = R"({"force":true})";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
    cfg.stable_diffusion.api_action = "unload-checkpoint";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
    cfg.stable_diffusion.api_action = "server-stop";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
    cfg.stable_diffusion.api_action = "train-embedding";
    cfg.stable_diffusion.api_options = "{}";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
    cfg.stable_diffusion.api_options = "[]";
    EXPECT_THROW(hermit::sd::ManageApi(cfg, success_executor), std::invalid_argument);
}

TEST(sd, invokes_runtime_discovered_routes_and_generic_methods)
{
    hermit::Config cfg;
    cfg.stable_diffusion.host = "stable-diffusion-webui-host";
    cfg.stable_diffusion.port = "7860";
    const std::vector<std::tuple<std::string, hermit::public_api::HttpMethod, std::string, std::string>> routes
    {
        { "routes", hermit::public_api::HttpMethod::kGet, "/openapi.json", "" },
        { "pending-tasks", hermit::public_api::HttpMethod::kGet, "/internal/pending-tasks", "" },
        { "quicksettings-hint", hermit::public_api::HttpMethod::kGet, "/internal/quicksettings-hint", "" },
        { "ping", hermit::public_api::HttpMethod::kGet, "/internal/ping", "" },
        { "profile-startup", hermit::public_api::HttpMethod::kGet, "/internal/profile-startup", "" },
        { "sysinfo", hermit::public_api::HttpMethod::kGet, "/internal/sysinfo", "" },
        { "sysinfo-download", hermit::public_api::HttpMethod::kGet, "/internal/sysinfo-download", "" },
        { "internal-progress", hermit::public_api::HttpMethod::kPost, "/internal/progress", R"({"id_task":"task-1"})" }
    };
    for (const auto& [action, method, target, body] : routes)
    {
        cfg.stable_diffusion.api_action = action;
        cfg.stable_diffusion.api_options = action == "internal-progress" ? R"({"id_task":"task-1"})" : "";
        const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, method);
            EXPECT_EQ(request.target, target);
            EXPECT_EQ(request.body, body);
            return hermit::public_api::HttpResponseData{ 200, "{}" };
        } };
        EXPECT_EQ(hermit::sd::ManageApi(cfg, executor), "{}") << action;
    }

    for (const auto& [method_name, method] : std::vector<std::pair<std::string, hermit::public_api::HttpMethod>>
        {{"GET", hermit::public_api::HttpMethod::kGet}, {"POST", hermit::public_api::HttpMethod::kPost},
        {"PUT", hermit::public_api::HttpMethod::kPut}, {"PATCH", hermit::public_api::HttpMethod::kPatch},
        {"DELETE", hermit::public_api::HttpMethod::kDelete}, {"HEAD", hermit::public_api::HttpMethod::kHead},
        {"OPTIONS", hermit::public_api::HttpMethod::kOptions}})
    {
        cfg.stable_diffusion.api_method = method_name;
        cfg.stable_diffusion.api_path = "/extension/custom";
        cfg.stable_diffusion.api_options = R"({"value":1})";
        const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, method);
            EXPECT_EQ(request.target, "/extension/custom");
            EXPECT_EQ(request.body, R"({"value":1})");
            return hermit::public_api::HttpResponseData{ 200, "ok" };
        } };
        EXPECT_EQ(hermit::sd::MakeApiRequest(cfg, executor).body, "ok");
    }

    for (const std::string bad_path : {"", "relative", "/../private", "/api/./private", "/api\\evil",
        "/api#fragment", "/api\nheader", "/%2e%2e/private", "/api/%2E%2E/private", "/%2f%2fevil"})
    {
        cfg.stable_diffusion.api_path = bad_path;
        EXPECT_THROW(hermit::sd::MakeApiRequest(cfg, [](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, "" };
        }), std::invalid_argument);
    }
}

TEST(sd, forwards_fastapi_documentation_routes_generically)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_method = "GET";
    const std::vector<std::pair<std::string, std::string>> routes{
        { "/docs", "<!doctype html><title>Swagger UI</title>" },
        { "/redoc", "<!doctype html><title>ReDoc</title>" }
    };
    for (const auto& [path, body] : routes)
    {
        cfg.stable_diffusion.api_path = path;
        const hermit::public_api::HttpExecutor executor{ [&path, &body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, path);
            EXPECT_TRUE(request.body.empty());
            return hermit::public_api::HttpResponseData{ 200, body, "text/html; charset=utf-8" };
        } };
        const hermit::public_api::HttpResponseData response{ hermit::sd::MakeApiRequest(cfg, executor) };
        EXPECT_EQ(response.body, body) << path;
        EXPECT_EQ(response.content_type, "text/html; charset=utf-8") << path;
        EXPECT_FALSE(response.is_binary) << path;
    }
}

TEST(sd, supports_binary_api_request_body_headers_and_response)
{
    hermit::Config cfg;
    cfg.stable_diffusion.host = "stable-diffusion-webui-host";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_method = "POST";
    cfg.stable_diffusion.api_path = "/upload/image";
    cfg.stable_diffusion.api_body_file = "request.bin";
    cfg.stable_diffusion.api_content_type = "multipart/form-data; boundary=hermit-test";
    cfg.http_headers = R"({"Authorization":"Bearer test-token","X-Trace":"trace-1"})";
    const std::string binary_body{ "\0\x01payload\0", 10 };
    std::filesystem::path read_path;
    const hermit::filesystem::FileReader reader{ [&](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        read_path = path;
        EXPECT_EQ(mode, std::ios::binary);
        return binary_body;
    } };
    const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/upload/image");
        EXPECT_EQ(request.body, binary_body);
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=hermit-test");
        EXPECT_EQ(request.headers.at("Authorization"), "Bearer test-token");
        EXPECT_EQ(request.headers.at("X-Trace"), "trace-1");
        return hermit::public_api::HttpResponseData{ 200, std::string{ "\0\x01\x02", 3 }, "image/png", true };
    } };
    const hermit::public_api::HttpResponseData response{ hermit::sd::MakeApiRequest(cfg, executor, reader) };
    EXPECT_EQ(read_path.filename(), "request.bin");
    EXPECT_EQ(response.body, std::string("\0\x01\x02", 3));
    EXPECT_TRUE(response.is_binary);
}

TEST(sd, forwards_gradio_builtin_http_route_families_generically)
{
    struct RouteCase
    {
        hermit::public_api::HttpMethod method;
        std::string method_name;
        std::string path;
    };
    const std::vector<RouteCase> routes{
        { hermit::public_api::HttpMethod::kHead, "HEAD", "/" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/user" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/login_check" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/token" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/app_id" },
        { hermit::public_api::HttpMethod::kPost, "POST", "/login" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/info" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/config" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/static/assets/example.js" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/assets/example.js" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/webui-assets/example.js" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/favicon.ico" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/file=outputs/example.png" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/file/outputs/example.png" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/stream/session/1/2" },
        { hermit::public_api::HttpMethod::kPost, "POST", "/reset" },
        { hermit::public_api::HttpMethod::kPost, "POST", "/run/predict" },
        { hermit::public_api::HttpMethod::kPost, "POST", "/run/predict/" },
        { hermit::public_api::HttpMethod::kPost, "POST", "/api/predict" },
        { hermit::public_api::HttpMethod::kPost, "POST", "/api/predict/" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/queue/status" },
        { hermit::public_api::HttpMethod::kPost, "POST", "/upload" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/startup-events" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/theme.css" },
        { hermit::public_api::HttpMethod::kGet, "GET", "/robots.txt" },
    };

    for (const RouteCase& route : routes)
    {
        hermit::Config cfg;
        cfg.stable_diffusion.api_method = route.method_name;
        cfg.stable_diffusion.api_path = route.path;
        cfg.stable_diffusion.api_options = route.method == hermit::public_api::HttpMethod::kPost ? "{}" : "";
        bool request_was_forwarded{};
        const hermit::public_api::HttpExecutor executor{ [&](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, route.method);
            EXPECT_EQ(request.target, route.path);
            request_was_forwarded = true;
            return hermit::public_api::HttpResponseData{ 200, "{}" };
        } };

        EXPECT_NO_THROW(hermit::sd::MakeApiRequest(cfg, executor));
        EXPECT_TRUE(request_was_forwarded) << route.method_name << " " << route.path;
    }
}

TEST(sd, streams_generic_api_response_chunks_and_preserves_request_contract)
{
    hermit::Config cfg;
    cfg.stable_diffusion.host = "stable-diffusion-webui-host";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_method = "POST";
    cfg.stable_diffusion.api_path = "/extension/events";
    cfg.stable_diffusion.api_options = R"({"stream":true})";
    cfg.stable_diffusion.api_content_type = "application/json";
    cfg.http_headers = R"({"X-Trace":"trace-1"})";
    std::string streamed;
    const hermit::public_api::HttpStreamHandler handler{ [&](std::string_view chunk)
    {
        streamed.append(chunk);
        return true;
    } };
    const hermit::public_api::HttpStreamExecutor executor{ [&](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::HttpStreamHandler& response_handler)
    {
        EXPECT_EQ(request.host, "stable-diffusion-webui-host");
        EXPECT_EQ(request.port, "7860");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/extension/events");
        EXPECT_EQ(request.body, R"({"stream":true})");
        EXPECT_EQ(request.content_type, "application/json");
        EXPECT_EQ(request.headers.at("X-Trace"), "trace-1");
        EXPECT_TRUE(response_handler("data: {\"n\":1}\n\n"));
        EXPECT_TRUE(response_handler("data: [DONE]\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };

    const hermit::public_api::HttpStreamResponseData response{ hermit::sd::StreamApiRequest(cfg, executor, handler) };
    EXPECT_EQ(response.status_code, 200);
    EXPECT_EQ(response.content_type, "text/event-stream");
    EXPECT_EQ(streamed, "data: {\"n\":1}\n\ndata: [DONE]\n\n");
}

TEST(sd, sends_and_receives_generic_websocket_messages)
{
    hermit::Config cfg;
    cfg.stable_diffusion.host = "stable-diffusion-webui-host";
    cfg.stable_diffusion.port = "7860";
    cfg.stable_diffusion.api_method = "GET";
    cfg.stable_diffusion.api_path = "/queue/join?session_hash=abc";
    cfg.http_headers = R"({"X-Trace":"trace-1"})";
    cfg.stable_diffusion.api_websocket_messages = { R"({"fn_index":0,"session_hash":"abc"})" };
    cfg.stable_diffusion.api_websocket_binary_files = { "payload.bin" };
    cfg.stable_diffusion.api_websocket_receive_count = 2;
    std::vector<hermit::public_api::WebsocketMessage> received;
    const hermit::public_api::WebsocketMessageHandler handler{ [&](const hermit::public_api::WebsocketMessage& message)
    {
        received.push_back(message);
        return true;
    } };
    const hermit::public_api::WebsocketExecutor executor{ [&](const hermit::public_api::HttpRequestData& request,
        const std::vector<hermit::public_api::WebsocketMessage>& messages, std::size_t receive_count,
        const hermit::public_api::WebsocketMessageHandler& message_handler)
    {
        EXPECT_EQ(request.host, "stable-diffusion-webui-host");
        EXPECT_EQ(request.port, "7860");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/queue/join?session_hash=abc");
        EXPECT_EQ(request.headers.at("X-Trace"), "trace-1");
        ASSERT_EQ(messages.size(), cfg.stable_diffusion.api_websocket_messages.size() + 1);
        EXPECT_EQ(messages.front().data, cfg.stable_diffusion.api_websocket_messages.front());
        EXPECT_FALSE(messages.front().binary);
        EXPECT_EQ(messages.back().data, (std::string{ "\xFE\x00", 2 }));
        EXPECT_TRUE(messages.back().binary);
        EXPECT_EQ(receive_count, 2);
        EXPECT_TRUE(message_handler({ "{\"msg\":\"process_completed\"}", false }));
        EXPECT_TRUE(message_handler({ std::string{ "\x01\x02", 2 }, true }));
    } };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "\xFE\x00", 2 };
    } };
    hermit::sd::PerformApiWebsocket(cfg, executor, reader, handler);
    ASSERT_EQ(received.size(), 2);
    EXPECT_FALSE(received[0].binary);
    EXPECT_TRUE(received[1].binary);
}

TEST(sd, rejects_invalid_generic_websocket_configuration)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_method = "GET";
    cfg.stable_diffusion.api_path = "/queue/join";
    cfg.stable_diffusion.api_websocket_receive_count = 1;
    const hermit::public_api::WebsocketExecutor executor{ [](const hermit::public_api::HttpRequestData&,
        const std::vector<hermit::public_api::WebsocketMessage>&, std::size_t, const hermit::public_api::WebsocketMessageHandler&) {} };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage&) { return true; } };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode) { return std::string{}; } };
    EXPECT_THROW(hermit::sd::PerformApiWebsocket(cfg, {}, reader, handler), std::invalid_argument);
    EXPECT_THROW(hermit::sd::PerformApiWebsocket(cfg, executor, reader, {}), std::invalid_argument);
    cfg.stable_diffusion.api_websocket_receive_count = 0;
    EXPECT_THROW(hermit::sd::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
    cfg.stable_diffusion.api_websocket_receive_count = 1;
    cfg.stable_diffusion.api_websocket_messages = { "[]" };
    EXPECT_THROW(hermit::sd::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
    cfg.stable_diffusion.api_websocket_messages.clear();
    cfg.http_headers = R"({"Sec-WebSocket-Key":"custom"})";
    EXPECT_THROW(hermit::sd::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
}

TEST(sd, rejects_stream_api_without_executor_or_handler)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_path = "/extension/events";
    EXPECT_THROW(hermit::sd::StreamApiRequest(cfg, {}, [](std::string_view) { return true; }), std::invalid_argument);
    EXPECT_THROW(hermit::sd::StreamApiRequest(cfg, [](const hermit::public_api::HttpRequestData&, const hermit::public_api::HttpStreamHandler&)
    {
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    }, {}), std::invalid_argument);
}

TEST(sd, rejects_invalid_generic_api_request_metadata_without_sending)
{
    hermit::Config cfg;
    cfg.stable_diffusion.api_method = "POST";
    cfg.stable_diffusion.api_path = "/extension/custom";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "invalid request must be rejected before transport";
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    cfg.stable_diffusion.api_body_file = "body.bin";
    cfg.stable_diffusion.api_options = "{}";
    EXPECT_THROW(hermit::sd::MakeApiRequest(cfg, executor, {}), std::invalid_argument);
    cfg.stable_diffusion.api_body_file.clear();
    cfg.http_headers = R"({"Content-Length":"100"})";
    EXPECT_THROW(hermit::sd::MakeApiRequest(cfg, executor), std::invalid_argument);
    cfg.http_headers = R"({"X-Test":"bad\r\nvalue"})";
    EXPECT_THROW(hermit::sd::MakeApiRequest(cfg, executor), std::invalid_argument);
    for (const auto headers : { R"({"X-Test":"first","x-test":"second"})",
        R"({"X-Test":"first","X-\u0054est":"second"})" })
    {
        cfg.http_headers = headers;
        EXPECT_THROW(hermit::sd::MakeApiRequest(cfg, executor), std::invalid_argument);
    }
    cfg.http_headers.clear();
    cfg.stable_diffusion.api_content_type = "multipart/form-data\r\nX-Evil: true";
    EXPECT_THROW(hermit::sd::MakeApiRequest(cfg, executor), std::invalid_argument);
    cfg.stable_diffusion.api_content_type = std::string{ "application/json\0X", 18 };
    EXPECT_THROW(hermit::sd::MakeApiRequest(cfg, executor), std::invalid_argument);
}

TEST(sd, builds_img2img_request_with_init_images_and_masks)
{
    hermit::Config cfg;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& base_path = temporary_directory.path();
    cfg.base_path = base_path.string();
    const std::string image{ "image" };
    const std::string second_image{ "second" };
    const std::string mask{ "mask" };
    hermit::filesystem::WriteFile(cfg, image, "init.png", std::ios::binary);
    hermit::filesystem::WriteFile(cfg, second_image, "second.png", std::ios::binary);
    hermit::filesystem::WriteFile(cfg, mask, "mask.png", std::ios::binary);
    cfg.stable_diffusion.img2img.init_images = { "init.png", "second.png" };
    cfg.stable_diffusion.img2img.mask = "mask.png";

    const nlohmann::json request = hermit::sd::MakeImg2ImgRequest(cfg, "prompt", "negative") ;
    EXPECT_EQ(request.at("init_images"), nlohmann::json::array({ "aW1hZ2U=", "c2Vjb25k" }));
    EXPECT_EQ(request.at("mask"), "bWFzaw==");

    cfg.stable_diffusion.img2img.mask_blur = 5;
    const nlohmann::json scalar_blur_request = hermit::sd::MakeImg2ImgRequest(cfg, "prompt", "negative");
    EXPECT_EQ(scalar_blur_request.at("mask_blur"), 5);
    EXPECT_FALSE(scalar_blur_request.contains("mask_blur_x"));
    EXPECT_FALSE(scalar_blur_request.contains("mask_blur_y"));
}

TEST(sd, omits_unconfigured_img2img_mask)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kImg2img;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& base_path = temporary_directory.path();
    cfg.base_path = base_path.string();
    hermit::filesystem::WriteFile(cfg, "image", "init.png", std::ios::binary);
    cfg.stable_diffusion.img2img.init_images = { "init.png" };

    const nlohmann::json request = hermit::sd::MakeImg2ImgRequest(cfg, "prompt", "negative");
    EXPECT_EQ(request.at("init_images"), nlohmann::json::array({ "aW1hZ2U=" }));
    EXPECT_FALSE(request.contains("mask"));
    EXPECT_FALSE(request.contains("image_cfg_scale"));
    EXPECT_FALSE(request.contains("mask_blur_x"));
    EXPECT_FALSE(request.contains("mask_blur_y"));
    EXPECT_FALSE(request.contains("mask_blur"));
    EXPECT_FALSE(request.contains("initial_noise_multiplier"));

    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode)
    {
        EXPECT_EQ(path.filename(), "init.png");
        return std::string{ "image" };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        const nlohmann::json body = nlohmann::json::parse(request.body);
        EXPECT_FALSE(body.contains("mask"));
        return hermit::public_api::HttpResponseData{ 200, R"({"images":["bW9ja19pbWFnZQ=="]})" };
    } };
    EXPECT_EQ(hermit::sd::SendRequest(cfg, "prompt", "negative", executor, reader), "mock_image");
}

TEST(sd, img2img_seed_resize_uses_common_values_unless_overridden)
{
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kImg2img;
    cfg.stable_diffusion.img2img.init_images = { "init.png" };
    cfg.stable_diffusion.common.seed_resize_from_h = 512;
    cfg.stable_diffusion.common.seed_resize_from_w = 768;
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "image" };
    } };

    const nlohmann::json common_values = hermit::sd::MakeRequest(cfg, "prompt", "negative", reader) ;
    EXPECT_EQ(common_values.at("seed_resize_from_h"), 512);
    EXPECT_EQ(common_values.at("seed_resize_from_w"), 768);

    cfg.stable_diffusion.img2img.seed_resize_from_h = 640;
    cfg.stable_diffusion.img2img.seed_resize_from_w = 896;
    const nlohmann::json img2img_values = hermit::sd::MakeRequest(cfg, "prompt", "negative", reader) ;
    EXPECT_EQ(img2img_values.at("seed_resize_from_h"), 640);
    EXPECT_EQ(img2img_values.at("seed_resize_from_w"), 896);
}

TEST(sd, rejects_missing_img2img_input_files)
{
    hermit::Config cfg;
    const hermit::test::ScopedTempDirectory temporary_directory{};
    const auto& base_path = temporary_directory.path();
    cfg.base_path = base_path.string();
    cfg.stable_diffusion.img2img.init_images = { "missing.png" };
    cfg.stable_diffusion.img2img.mask = "missing-mask.png";

    EXPECT_THROW(hermit::sd::MakeImg2ImgRequest(cfg, "prompt", "negative"), std::exception);
    hermit::filesystem::WriteFile(cfg, "mask", "mask.png", std::ios::binary);
    cfg.stable_diffusion.img2img.init_images.clear();
    cfg.stable_diffusion.img2img.mask = "mask.png";
    EXPECT_THROW(hermit::sd::MakeImg2ImgRequest(cfg, "prompt", "negative"), std::exception);
    cfg.stable_diffusion.img2img.mask = "missing-mask.png";
    EXPECT_THROW(hermit::sd::MakeImg2ImgRequest(cfg, "prompt", "negative"), std::exception);
}
